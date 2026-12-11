#include "danmaku/DanmakuRenderNodeItem.hpp"
#ifdef NICONEON_ATLAS_REASON_QA
#include "danmaku/DanmakuAtlasBackingDelta.hpp"
#include <QCryptographicHash>
#endif

#include "danmaku/DanmakuAtlasPacker.hpp"
#include "danmaku/DanmakuAtlasPlacementPolicy.hpp"
#include "danmaku/DanmakuController.hpp"
#include "danmaku/DanmakuRenderFrame.hpp"
#include "danmaku/DanmakuRenderStyle.hpp"

#include <QColor>
#include <QDateTime>
#include <QDebug>
#include <QHash>
#include <QImage>
#include <QMetaObject>
#include <QMutex>
#include <QMutexLocker>
#include <QOpenGLBuffer>
#include <QOpenGLContext>
#include <QOpenGLExtraFunctions>
#include <QOpenGLPixelTransferOptions>
#include <QOpenGLShader>
#include <QOpenGLShaderProgram>
#include <QOpenGLTexture>
#include <QOpenGLTimerQuery>
#include <QPainter>
#include <QQuickWindow>
#include <QRectF>
#include <QSGNode>
#include <QSGRenderNode>
#include <QScopeGuard>
#include <QSet>
#include <QSharedPointer>
#include <QSize>
#include <QSurfaceFormat>
#include <QVector>
#include <QtGlobal>
#include <rhi/qrhi.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <limits>
#include <memory>
#include <optional>
#include <utility>

struct DanmakuRenderDiagnosticsState {
    QMutex mutex;
    DanmakuRenderDiagnosticsBatch pending;
    qsizetype framesRead = 0;
    qsizetype submissionsRead = 0;
    qsizetype placementsRead = 0;
    // Render-thread-only identity index survives scene graph node recreation.
    QSet<QString> submittedIds;
    QMutex residencyMutex;
    std::unique_ptr<DanmakuAtlasResidencyTrace> residency;
    bool tryJointRepack = false;
    bool placementPolicy = false;
#ifdef NICONEON_ATLAS_REASON_QA
    bool traceRejections = false;
    bool freeRectanglePlacement = false;
    bool backingDelta = false;
    bool backingRowCopy = false;
    bool backingFootprint = false;
    bool backingReplay = false;
    bool backingReplayPageReadback = false;
#endif
    int placementPageLimit = 8;
    QHash<quint64, DanmakuSpriteId> placementByInstance; // Render owner only; zero is a terminal skip.
    DanmakuAtlasInteractionUpdate placementInteraction;

    DanmakuRenderDiagnosticsState() {
        pending.enabled = true;
        pending.frames.reserve(DanmakuRenderDiagnosticsBatch::FrameCapacity);
        pending.submissions.reserve(DanmakuRenderDiagnosticsBatch::SubmissionCapacity);
        submittedIds.reserve(DanmakuRenderDiagnosticsBatch::SubmissionCapacity);
    }
};

namespace {
constexpr int kAtlasPagePixelSize = 2048;
constexpr int kMaxAtlasPages = 8;
constexpr int kAtlasTraceEntryMargin = 64;
constexpr qint64 kPerfLogWindowMs = 2000;
using DiagnosticClock = std::chrono::steady_clock;
qint64 diagnosticElapsedNs(DiagnosticClock::time_point started) {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(DiagnosticClock::now() - started).count();
}

#ifdef NICONEON_ATLAS_REASON_QA
void appendReplayValue(quint64 &digest, quint64 value) {
    digest = (digest ^ value) * 1099511628211ULL;
}

void appendReplayRect(quint64 &digest, const QRect &rect) {
    appendReplayValue(digest, rect.x());
    appendReplayValue(digest, rect.y());
    appendReplayValue(digest, rect.width());
    appendReplayValue(digest, rect.height());
}
#endif

enum class DanmakuRendererBackend {
    Atlas,
    FrameImage,
};

DanmakuRendererBackend rendererBackendFromEnv() {
    const QString raw = qEnvironmentVariable("NICONEON_DANMAKU_RENDERER").trimmed().toLower();
    if (raw == QStringLiteral("frame_image")) {
        return DanmakuRendererBackend::FrameImage;
    }
    return DanmakuRendererBackend::Atlas;
}

const char *rendererBackendName(DanmakuRendererBackend backend) {
    switch (backend) {
    case DanmakuRendererBackend::Atlas:
        return "atlas";
    case DanmakuRendererBackend::FrameImage:
        return "frame_image";
    }
    return "atlas";
}

QImage normalizedImageForAtlas(const QImage &image) {
    if (image.isNull()) {
        return {};
    }

    QImage normalized = image.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    normalized.setDevicePixelRatio(1.0);
    return normalized;
}

QImage colorizeSpriteImage(const QImage &source, const QColor &color) {
    if (source.isNull()) {
        return {};
    }

    QImage tinted(source.size(), QImage::Format_RGBA8888_Premultiplied);
    tinted.setDevicePixelRatio(source.devicePixelRatio());
    tinted.fill(Qt::transparent);

    QPainter painter(&tinted);
    painter.drawImage(QPoint(0, 0), source);
    painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
    painter.fillRect(QRect(QPoint(0, 0), source.size()), color);
    return tinted;
}

class DanmakuRenderNode final : public QSGRenderNode, protected QOpenGLExtraFunctions {
  public:
    explicit DanmakuRenderNode(QSharedPointer<DanmakuRenderDiagnosticsState> diagnostics)
        : m_quadVbo(QOpenGLBuffer::VertexBuffer), m_instanceVbo(QOpenGLBuffer::VertexBuffer),
          m_frameVbo(QOpenGLBuffer::VertexBuffer), m_diagnostics(std::move(diagnostics)) {}

    ~DanmakuRenderNode() override {
        releaseResources();
    }

    void setFrame(const DanmakuRenderFrameConstPtr &frame, const QVector<DanmakuSpriteUpload> &uploads,
                  const QSize &itemSize, qreal devicePixelRatio, DanmakuRendererBackend backend) {
        const auto syncStarted = m_diagnostics ? DiagnosticClock::now() : DiagnosticClock::time_point{};
        if (m_diagnostics)
            m_frameDiagnostics = {};
        if (m_requestedBackend != backend) {
            m_requestedBackend = backend;
            m_runtimeBackend = backend;
            m_atlasInstancingUnsupported = false;
        }
        m_itemSize = itemSize;
        m_devicePixelRatio = std::max(devicePixelRatio, 1.0);
        m_frameSnapshot = frame;
        ++m_frameSequence;
        ++m_perfFrameCount;

        for (const DanmakuSpriteUpload &upload : uploads) {
            if (upload.spriteId == 0 || upload.image.isNull()) {
                continue;
            }
            if (m_diagnostics) {
                ++m_frameDiagnostics.receivedSprites;
                m_frameDiagnostics.receivedSpriteBytes += upload.image.sizeInBytes();
            }

            SpriteRecord &record = m_sprites[upload.spriteId];
            record.spriteId = upload.spriteId;
            record.logicalSize = upload.logicalSize;
            const auto normalizeStarted = m_diagnostics ? DiagnosticClock::now() : DiagnosticClock::time_point{};
            record.image = normalizedImageForAtlas(upload.image);
            if (m_diagnostics)
                m_frameDiagnostics.normalizeNs += diagnosticElapsedNs(normalizeStarted);
            record.hoverImage = {};
            record.lastUsedFrame = m_frameSequence;
            for (qsizetype index = 0; index < record.tiles.size(); ++index)
                removeSpriteFromPage(tileKey(upload.spriteId, index), record.tiles[index].pageIndex);
            record.tiles.clear();
            for (const auto &region : danmakuAtlasTiles(record.image, kAtlasPagePixelSize))
                record.tiles.push_back({region, -1, {}});
            ++m_perfSpriteUploadCount;
            m_perfSpriteUploadBytes += static_cast<qulonglong>(record.image.sizeInBytes());
        }

        if (m_diagnostics && m_diagnostics->placementPolicy) {
            const auto residencyStarted = DiagnosticClock::now();
            applyPlacementPolicy();
            m_frameDiagnostics.residencyNs += diagnosticElapsedNs(residencyStarted);
        }
        const auto &instances = currentInstances();
        m_perfInstanceTotal += instances.size();

        bool hasPendingResidency = false;
        for (const DanmakuRenderInstance &instance : instances) {
            auto spriteIt = m_sprites.find(instance.spriteId);
            if (spriteIt != m_sprites.end()) {
                spriteIt->lastUsedFrame = m_frameSequence;
                if (!fullyResident(*spriteIt) && !spriteIt->image.isNull()) {
                    hasPendingResidency = true;
                }
            }
        }

        if (m_runtimeBackend == DanmakuRendererBackend::Atlas) {
            if (hasPendingResidency && (!m_diagnostics || !m_diagnostics->placementPolicy)) {
                const auto residencyStarted = m_diagnostics ? DiagnosticClock::now() : DiagnosticClock::time_point{};
                ensureActiveSpritesResident();
                if (m_diagnostics)
                    m_frameDiagnostics.residencyNs += diagnosticElapsedNs(residencyStarted);
            }
            if (m_atlasInstancingUnsupported) {
                buildAtlasVertices();
                clearPageInstanceBuffers();
            } else {
                buildAtlasInstances();
                clearPageVertexBuffers();
            }
        } else {
            composeFrameImage();
        }
        if (m_diagnostics) {
            m_snapshotUsesAtlas = m_runtimeBackend == DanmakuRendererBackend::Atlas;
            m_frameDiagnostics.frameSequence = m_frameSequence;
            m_frameDiagnostics.setFrameNs = diagnosticElapsedNs(syncStarted);
            m_frameDiagnostics.activeInstances = instances.size();
            QSet<DanmakuSpriteId> uniqueIds;
            uniqueIds.reserve(instances.size());
            for (const auto &instance : instances)
                uniqueIds.insert(instance.spriteId);
            m_frameDiagnostics.activeUniqueSprites = uniqueIds.size();
            m_frameDiagnostics.atlasPageCount = m_atlasPages.size();
            for (const auto id : std::as_const(uniqueIds)) {
                const auto sprite = m_sprites.constFind(id);
                if (sprite != m_sprites.constEnd())
                    m_frameDiagnostics.activeAtlasPageMask |= spritePageMask(*sprite);
                if (sprite == m_sprites.constEnd() || sprite->image.isNull())
                    ++m_frameDiagnostics.missingImageUnique;
                else if (m_runtimeBackend == DanmakuRendererBackend::Atlas && !fullyResident(*sprite))
                    ++m_frameDiagnostics.unresidentUnique;
            }
        }
    }

    RenderingFlags flags() const override {
        return BoundedRectRendering;
    }

    StateFlags changedStates() const override {
        return ViewportState | BlendState | ScissorState | DepthState | StencilState | ColorState | CullState;
    }

    QRectF rect() const override {
        return QRectF(QPointF(0.0, 0.0), QSizeF(m_itemSize));
    }

    void render(const RenderState *state) override {
        const auto renderStarted = m_diagnostics ? DiagnosticClock::now() : DiagnosticClock::time_point{};
        QVector<bool> submittedPages;
        if (m_diagnostics)
            submittedPages.fill(false, m_atlasPages.size());
        bool submittedFrameImage = false;
        const auto diagnosticsGuard = qScopeGuard([&] {
            if (m_diagnostics)
                publishDiagnostics(renderStarted, submittedPages, submittedFrameImage);
        });
        if (m_itemSize.width() <= 0 || m_itemSize.height() <= 0) {
            return;
        }
        auto *ctx = QOpenGLContext::currentContext();
        if (!ctx) {
            return;
        }
        ensureGlFunctionsInitialized(ctx);

        const QMatrix4x4 *projection = state ? state->projectionMatrix() : nullptr;
        if (!projection) {
            return;
        }

        // Qt 6 does not establish dynamic GL state before a custom render node.
        // Query the actual target, including layer FBOs and high-DPI surfaces.
        const auto *target = renderTarget();
        if (!target || target->pixelSize().isEmpty()) {
            return;
        }
        const QSize targetSize = target->pixelSize();
        glViewport(0, 0, targetSize.width(), targetSize.height());

        glDisable(GL_DEPTH_TEST);
        glDisable(GL_CULL_FACE);
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);

        if (state && state->scissorEnabled()) {
            const QRect scissor = state->scissorRect();
            glEnable(GL_SCISSOR_TEST);
            glScissor(scissor.x(), scissor.y(), scissor.width(), scissor.height());
        } else {
            glDisable(GL_SCISSOR_TEST);
        }

        QMatrix4x4 mvp = *projection;
        const QMatrix4x4 *model = matrix();
        if (model) {
            mvp *= *model;
        }

        int drawCallsThisFrame = 0;
        const int gpuSlot = beginGpuTiming(ctx);
        auto gpuGuard = qScopeGuard([&] { endGpuTiming(gpuSlot, drawCallsThisFrame); });
        DanmakuRendererBackend backendForRender = m_runtimeBackend;
        if (backendForRender == DanmakuRendererBackend::Atlas) {
            const bool useInstancing = !m_atlasInstancingUnsupported && supportsAtlasInstancing(ctx);
            if (useInstancing) {
                if (!ensureAtlasGlResources() || !updateAtlasTextures() || !m_atlasProgram) {
                    activateFrameImageFallback(QStringLiteral("atlas_gl_resources_unavailable"));
                    backendForRender = m_runtimeBackend;
                } else {
                    m_atlasProgram->bind();
                    m_atlasProgram->setUniformValue(m_atlasMatrixLoc, mvp);
                    m_atlasProgram->setUniformValue(m_atlasTextureLoc, 0);

                    m_quadVbo.bind();
                    m_atlasProgram->enableAttributeArray(m_atlasLocalPositionLoc);
                    m_atlasProgram->enableAttributeArray(m_atlasLocalUvLoc);
                    m_atlasProgram->setAttributeBuffer(m_atlasLocalPositionLoc, GL_FLOAT, offsetof(QuadVertex, x), 2,
                                                       sizeof(QuadVertex));
                    m_atlasProgram->setAttributeBuffer(m_atlasLocalUvLoc, GL_FLOAT, offsetof(QuadVertex, u), 2,
                                                       sizeof(QuadVertex));

                    m_instanceVbo.bind();
                    m_atlasProgram->enableAttributeArray(m_atlasRectLoc);
                    m_atlasProgram->enableAttributeArray(m_atlasUvRectLoc);
                    m_atlasProgram->enableAttributeArray(m_atlasColorLoc);
                    m_atlasProgram->setAttributeBuffer(m_atlasRectLoc, GL_FLOAT, offsetof(InstanceData, x), 4,
                                                       sizeof(InstanceData));
                    m_atlasProgram->setAttributeBuffer(m_atlasUvRectLoc, GL_FLOAT, offsetof(InstanceData, u0), 4,
                                                       sizeof(InstanceData));
                    m_atlasProgram->setAttributeBuffer(m_atlasColorLoc, GL_FLOAT, offsetof(InstanceData, r), 4,
                                                       sizeof(InstanceData));
                    glVertexAttribDivisor(static_cast<GLuint>(m_atlasRectLoc), 1);
                    glVertexAttribDivisor(static_cast<GLuint>(m_atlasUvRectLoc), 1);
                    glVertexAttribDivisor(static_cast<GLuint>(m_atlasColorLoc), 1);

                    for (int pageIndex = 0; pageIndex < m_pageInstances.size(); ++pageIndex) {
                        const QVector<InstanceData> &instances = m_pageInstances[pageIndex];
                        if (instances.isEmpty()) {
                            continue;
                        }
                        AtlasPage &page = m_atlasPages[pageIndex];
                        if (!page.texture) {
                            continue;
                        }
                        page.texture->bind(0);
                        m_instanceVbo.allocate(instances.constData(),
                                               instances.size() * static_cast<int>(sizeof(InstanceData)));
                        glDrawArraysInstanced(GL_TRIANGLES, 0, 6, instances.size());
                        if (m_diagnostics) {
                            submittedPages[pageIndex] = true;
                            m_frameDiagnostics.submittedQuads += instances.size();
#ifdef NICONEON_ATLAS_REASON_QA
                            recordReplayDraw(pageIndex, instances.size());
#endif
                        }
                        page.texture->release();
                        ++drawCallsThisFrame;
                    }

                    glVertexAttribDivisor(static_cast<GLuint>(m_atlasRectLoc), 0);
                    glVertexAttribDivisor(static_cast<GLuint>(m_atlasUvRectLoc), 0);
                    glVertexAttribDivisor(static_cast<GLuint>(m_atlasColorLoc), 0);
                    m_atlasProgram->disableAttributeArray(m_atlasLocalPositionLoc);
                    m_atlasProgram->disableAttributeArray(m_atlasLocalUvLoc);
                    m_atlasProgram->disableAttributeArray(m_atlasRectLoc);
                    m_atlasProgram->disableAttributeArray(m_atlasUvRectLoc);
                    m_atlasProgram->disableAttributeArray(m_atlasColorLoc);
                    m_instanceVbo.release();
                    m_quadVbo.release();
                    m_atlasProgram->release();
                }
            } else {
                activateAtlasVertexFallback(QStringLiteral("instancing_unavailable"));
                if (m_pageVertices.size() != m_atlasPages.size()) {
                    buildAtlasVertices();
                }
                if (!ensureFrameGlResources() || !updateAtlasTextures() || !m_frameProgram) {
                    activateFrameImageFallback(QStringLiteral("atlas_vertex_path_unavailable"));
                    backendForRender = m_runtimeBackend;
                } else {
                    m_frameProgram->bind();
                    m_frameProgram->setUniformValue(m_frameMatrixLoc, mvp);
                    m_frameProgram->setUniformValue(m_frameTextureLoc, 0);
                    m_frameVbo.bind();
                    m_frameProgram->enableAttributeArray(m_framePositionLoc);
                    m_frameProgram->enableAttributeArray(m_frameUvLoc);
                    m_frameProgram->enableAttributeArray(m_frameColorLoc);
                    m_frameProgram->setAttributeBuffer(m_framePositionLoc, GL_FLOAT, offsetof(Vertex, x), 2,
                                                       sizeof(Vertex));
                    m_frameProgram->setAttributeBuffer(m_frameUvLoc, GL_FLOAT, offsetof(Vertex, u), 2, sizeof(Vertex));
                    m_frameProgram->setAttributeBuffer(m_frameColorLoc, GL_FLOAT, offsetof(Vertex, r), 4,
                                                       sizeof(Vertex));

                    for (int pageIndex = 0; pageIndex < m_pageVertices.size(); ++pageIndex) {
                        const QVector<Vertex> &vertices = m_pageVertices[pageIndex];
                        if (vertices.isEmpty()) {
                            continue;
                        }
                        AtlasPage &page = m_atlasPages[pageIndex];
                        if (!page.texture) {
                            continue;
                        }
                        page.texture->bind(0);
                        m_frameVbo.allocate(vertices.constData(), vertices.size() * static_cast<int>(sizeof(Vertex)));
                        glDrawArrays(GL_TRIANGLES, 0, vertices.size());
                        if (m_diagnostics) {
                            submittedPages[pageIndex] = true;
                            m_frameDiagnostics.submittedQuads += vertices.size() / 6;
#ifdef NICONEON_ATLAS_REASON_QA
                            recordReplayDraw(pageIndex, vertices.size() / 6);
#endif
                        }
                        page.texture->release();
                        ++drawCallsThisFrame;
                    }

                    m_frameProgram->disableAttributeArray(m_framePositionLoc);
                    m_frameProgram->disableAttributeArray(m_frameUvLoc);
                    m_frameProgram->disableAttributeArray(m_frameColorLoc);
                    m_frameVbo.release();
                    m_frameProgram->release();
                }
            }
        }

        if (backendForRender == DanmakuRendererBackend::FrameImage) {
            if (!ensureFrameGlResources() || !updateFrameTexture() || !m_frameTexture ||
                m_frameQuadVertices.isEmpty()) {
                return;
            }

            m_frameProgram->bind();
            m_frameProgram->setUniformValue(m_frameMatrixLoc, mvp);
            m_frameProgram->setUniformValue(m_frameTextureLoc, 0);
            m_frameVbo.bind();
            m_frameProgram->enableAttributeArray(m_framePositionLoc);
            m_frameProgram->enableAttributeArray(m_frameUvLoc);
            m_frameProgram->enableAttributeArray(m_frameColorLoc);
            m_frameProgram->setAttributeBuffer(m_framePositionLoc, GL_FLOAT, offsetof(Vertex, x), 2, sizeof(Vertex));
            m_frameProgram->setAttributeBuffer(m_frameUvLoc, GL_FLOAT, offsetof(Vertex, u), 2, sizeof(Vertex));
            m_frameProgram->setAttributeBuffer(m_frameColorLoc, GL_FLOAT, offsetof(Vertex, r), 4, sizeof(Vertex));
            m_frameTexture->bind(0);
            m_frameVbo.allocate(m_frameQuadVertices.constData(),
                                m_frameQuadVertices.size() * static_cast<int>(sizeof(Vertex)));
            glDrawArrays(GL_TRIANGLES, 0, m_frameQuadVertices.size());
            submittedFrameImage = true;
            m_frameTexture->release();
            drawCallsThisFrame = m_frameQuadVertices.isEmpty() ? 0 : 1;

            m_frameProgram->disableAttributeArray(m_framePositionLoc);
            m_frameProgram->disableAttributeArray(m_frameUvLoc);
            m_frameProgram->disableAttributeArray(m_frameColorLoc);
            m_frameVbo.release();
            m_frameProgram->release();
        }

        endGpuTiming(gpuSlot, drawCallsThisFrame);
        gpuGuard.dismiss(); // Keep log/CPU observer publication outside the GL interval.
        m_perfDrawCalls += drawCallsThisFrame;
        if (m_diagnostics)
            m_frameDiagnostics.drawCalls = drawCallsThisFrame;
        maybeWritePerfLog();
    }

  private:
    struct GpuQuerySlot {
        std::unique_ptr<QOpenGLTimerQuery> start;
        std::unique_ptr<QOpenGLTimerQuery> end;
        bool pending = false;
        quint64 sequence = 0;
        qint64 cpuStartNs = 0;
        int drawCalls = 0;
    };
    static constexpr int kGpuQueryCapacity = 8;
    void releaseGpuQueries() {
        // QSGRenderNode guarantees its OpenGL context is current for both
        // releaseResources() and destruction. No context switching is attempted.
        for (auto &slot : m_gpuQueries)
            slot = {};
        m_gpuQueryRead = m_gpuQueryWrite = 0;
        m_gpuQueriesAttempted = m_gpuQueriesSupported = false;
    }
    int beginGpuTiming(QOpenGLContext *context) {
        if (!m_gpuTimingRequested)
            return -1;
        // A snapshot can render more than once without setFrame(). Clear only
        // this render's observer result so unavailable queries never repeat data.
        m_frameDiagnostics.gpuResultAvailable = false;
        m_frameDiagnostics.gpuElapsedNs = 0;
        m_frameDiagnostics.gpuMeasuredFrameSequence = 0;
        m_frameDiagnostics.gpuMeasuredCpuStartNs = 0;
        m_frameDiagnostics.gpuMeasuredDrawCalls = 0;
        m_frameDiagnostics.gpuSkippedQueries = 0;
        m_frameDiagnostics.gpuInvalidResults = 0;
        m_frameDiagnostics.gpuTimingRequested = true;
        if (!m_gpuQueriesAttempted) {
            m_gpuQueriesAttempted = true;
            const auto version = context->format().version();
            if (context->isOpenGLES() ||
                (version < qMakePair(3, 3) && !context->hasExtension(QByteArrayLiteral("GL_ARB_timer_query"))))
                return -1;
            bool created = true;
            for (auto &slot : m_gpuQueries) {
                slot.start = std::make_unique<QOpenGLTimerQuery>();
                if (!slot.start->create()) {
                    created = false;
                    break;
                }
                slot.end = std::make_unique<QOpenGLTimerQuery>();
                if (!slot.end->create()) {
                    created = false;
                    break;
                }
            }
            if (!created) {
                releaseGpuQueries();
                m_gpuQueriesAttempted = true; // Unsupported/allocation failure is not retried per frame.
                return -1;
            }
            m_gpuQueriesSupported = true;
        }
        m_frameDiagnostics.gpuTimingSupported = m_gpuQueriesSupported;
        if (!m_gpuQueriesSupported)
            return -1;
        auto &read = m_gpuQueries[m_gpuQueryRead];
        // Read at most one completed pair per frame. Never wait for an unfinished
        // result, reuse a pending ID, issue glFinish, or spin an event/callback.
        if (read.pending && read.start->isResultAvailable() && read.end->isResultAvailable()) {
            const auto start = read.start->waitForResult();
            const auto end = read.end->waitForResult();
            if (end >= start && end - start <= quint64(std::numeric_limits<qint64>::max())) {
                m_frameDiagnostics.gpuResultAvailable = true;
                m_frameDiagnostics.gpuElapsedNs = qint64(end - start);
                m_frameDiagnostics.gpuMeasuredFrameSequence = read.sequence;
                m_frameDiagnostics.gpuMeasuredCpuStartNs = read.cpuStartNs;
                m_frameDiagnostics.gpuMeasuredDrawCalls = read.drawCalls;
            } else {
                ++m_frameDiagnostics.gpuInvalidResults;
            }
            read.pending = false;
            m_gpuQueryRead = (m_gpuQueryRead + 1) % kGpuQueryCapacity;
        }
        auto &write = m_gpuQueries[m_gpuQueryWrite];
        if (write.pending) {
            ++m_frameDiagnostics.gpuSkippedQueries;
            m_frameDiagnostics.gpuPendingQueries = kGpuQueryCapacity;
            return -1;
        }
        write.sequence = m_frameSequence;
        write.cpuStartNs =
            std::chrono::duration_cast<std::chrono::nanoseconds>(DiagnosticClock::now().time_since_epoch()).count();
        write.start->recordTimestamp(); // Non-nesting GL_TIMESTAMP, not GL_TIME_ELAPSED.
        write.pending = true;
        return m_gpuQueryWrite;
    }
    void endGpuTiming(int index, int drawCalls) {
        if (index < 0)
            return;
        auto &slot = m_gpuQueries[index];
        slot.drawCalls = drawCalls;
        slot.end->recordTimestamp();
        m_gpuQueryWrite = (m_gpuQueryWrite + 1) % kGpuQueryCapacity;
        m_frameDiagnostics.gpuPendingQueries = int(
            std::count_if(m_gpuQueries.begin(), m_gpuQueries.end(), [](const auto &entry) { return entry.pending; }));
    }

    void activateAtlasVertexFallback(const QString &reason) {
        if (m_atlasInstancingUnsupported) {
            return;
        }
        qWarning().noquote() << QString("[danmaku-render] fallback=atlas_vertices reason=%1 requested=%2")
                                    .arg(reason)
                                    .arg(QString::fromLatin1(rendererBackendName(m_requestedBackend)));
        m_atlasInstancingUnsupported = true;
    }

    void activateFrameImageFallback(const QString &reason) {
        if (m_runtimeBackend == DanmakuRendererBackend::FrameImage) {
            return;
        }
        qWarning().noquote() << QString("[danmaku-render] fallback=frame_image reason=%1 requested=%2")
                                    .arg(reason)
                                    .arg(QString::fromLatin1(rendererBackendName(m_requestedBackend)));
        m_runtimeBackend = DanmakuRendererBackend::FrameImage;
        composeFrameImage();
    }

    void ensureGlFunctionsInitialized(QOpenGLContext *ctx) {
        if (!ctx) {
            return;
        }
        if (m_glContext == ctx && m_glInitialized) {
            return;
        }

        initializeOpenGLFunctions();
        m_glContext = ctx;
        m_glInitialized = true;
    }

    struct QuadVertex {
        float x = 0.0f;
        float y = 0.0f;
        float u = 0.0f;
        float v = 0.0f;
    };

    struct Vertex {
        float x = 0.0f;
        float y = 0.0f;
        float u = 0.0f;
        float v = 0.0f;
        float r = 1.0f;
        float g = 1.0f;
        float b = 1.0f;
        float a = 1.0f;
    };

    struct InstanceData {
        float x = 0.0f;
        float y = 0.0f;
        float width = 0.0f;
        float height = 0.0f;
        float u0 = 0.0f;
        float v0 = 0.0f;
        float u1 = 0.0f;
        float v1 = 0.0f;
        float r = 1.0f;
        float g = 1.0f;
        float b = 1.0f;
        float a = 1.0f;
    };

    struct SpriteTile {
        DanmakuAtlasTileRegion region;
        int pageIndex = -1;
        QRect pixelRect;
    };
    struct SpriteRecord {
        DanmakuSpriteId spriteId = 0;
        QSize logicalSize;
        QImage image;
        QImage hoverImage;
        quint64 lastUsedFrame = 0;
        QVector<SpriteTile> tiles;
    };

    struct AtlasPage {
        DanmakuAtlasPacker packer;
        QImage image;
        QOpenGLTexture *texture = nullptr;
        bool textureDirty = true;
        QSet<quint64> residents;
#ifdef NICONEON_ATLAS_REASON_QA
        std::optional<QRegion> writtenBacking = QRegion{};
#endif
    };

    static quint64 tileKey(DanmakuSpriteId spriteId, qsizetype index) {
        return (quint64(spriteId) << 32) | quint32(index);
    }
    static DanmakuSpriteId tileOwner(quint64 key) {
        return DanmakuSpriteId(key >> 32);
    }
    SpriteTile *tile(quint64 key) {
        auto owner = m_sprites.find(tileOwner(key));
        const auto index = quint32(key);
        return owner != m_sprites.end() && index < owner->tiles.size() ? &owner->tiles[index] : nullptr;
    }
    const SpriteTile *tile(quint64 key) const {
        const auto owner = m_sprites.constFind(tileOwner(key));
        const auto index = quint32(key);
        return owner != m_sprites.constEnd() && index < owner->tiles.size() ? &owner->tiles[index] : nullptr;
    }
    static bool fullyResident(const SpriteRecord &sprite) {
        return !sprite.tiles.empty() && std::all_of(sprite.tiles.begin(), sprite.tiles.end(),
                                                    [](const auto &part) { return part.pageIndex >= 0; });
    }
    static quint32 spritePageMask(const SpriteRecord &sprite) {
        quint32 mask = 0;
        for (const auto &part : sprite.tiles)
            if (part.pageIndex >= 0 && part.pageIndex < kMaxAtlasPages)
                mask |= quint32(1) << part.pageIndex;
        return mask;
    }

    bool ensureAtlasGlResources() {
        auto *ctx = QOpenGLContext::currentContext();
        if (!ctx) {
            return false;
        }
        ensureGlFunctionsInitialized(ctx);

        if (!m_atlasProgram) {
            const bool isGles = ctx->isOpenGLES();
            const char *vertexSource = isGles ? R"(
                    precision mediump float;
                    attribute vec2 a_localPos;
                    attribute vec2 a_localUv;
                    attribute vec4 a_instanceRect;
                    attribute vec4 a_instanceUvRect;
                    attribute vec4 a_instanceColor;
                    uniform mat4 u_matrix;
                    varying vec2 v_uv;
                    varying vec4 v_color;
                    void main() {
                        vec2 position = a_instanceRect.xy + (a_localPos * a_instanceRect.zw);
                        vec2 uv = mix(a_instanceUvRect.xy, a_instanceUvRect.zw, a_localUv);
                        v_uv = uv;
                        v_color = a_instanceColor;
                        gl_Position = u_matrix * vec4(position, 0.0, 1.0);
                    }
                )"
                                              : R"(
                    #version 150
                    in vec2 a_localPos;
                    in vec2 a_localUv;
                    in vec4 a_instanceRect;
                    in vec4 a_instanceUvRect;
                    in vec4 a_instanceColor;
                    uniform mat4 u_matrix;
                    out vec2 v_uv;
                    out vec4 v_color;
                    void main() {
                        vec2 position = a_instanceRect.xy + (a_localPos * a_instanceRect.zw);
                        vec2 uv = mix(a_instanceUvRect.xy, a_instanceUvRect.zw, a_localUv);
                        v_uv = uv;
                        v_color = a_instanceColor;
                        gl_Position = u_matrix * vec4(position, 0.0, 1.0);
                    }
                )";

            const char *fragmentSource = isGles ? R"(
                    precision mediump float;
                    varying vec2 v_uv;
                    varying vec4 v_color;
                    uniform sampler2D u_texture;
                    void main() {
                        vec4 tex = texture2D(u_texture, v_uv);
                        if (tex.a == 0.0) discard;
                        // Preserve intrinsic color unless the NG SourceIn tint is active.
                        // RGB and alpha must both receive opacity for premultiplied blending.
                        vec3 rgb = all(equal(v_color.rgb, vec3(1.0))) ? tex.rgb : v_color.rgb * tex.a;
                        gl_FragColor = vec4(rgb * v_color.a, tex.a * v_color.a);
                    }
                )"
                                                : R"(
                    #version 150
                    in vec2 v_uv;
                    in vec4 v_color;
                    uniform sampler2D u_texture;
                    out vec4 fragColor;
                    void main() {
                        vec4 tex = texture(u_texture, v_uv);
                        if (tex.a == 0.0) discard;
                        // Preserve intrinsic color unless the NG SourceIn tint is active.
                        // RGB and alpha must both receive opacity for premultiplied blending.
                        vec3 rgb = all(equal(v_color.rgb, vec3(1.0))) ? tex.rgb : v_color.rgb * tex.a;
                        fragColor = vec4(rgb * v_color.a, tex.a * v_color.a);
                    }
                )";

            m_atlasProgram = new QOpenGLShaderProgram();
            if (!m_atlasProgram->addShaderFromSourceCode(QOpenGLShader::Vertex, vertexSource) ||
                !m_atlasProgram->addShaderFromSourceCode(QOpenGLShader::Fragment, fragmentSource)) {
                delete m_atlasProgram;
                m_atlasProgram = nullptr;
                return false;
            }

            m_atlasProgram->bindAttributeLocation("a_localPos", 0);
            m_atlasProgram->bindAttributeLocation("a_localUv", 1);
            m_atlasProgram->bindAttributeLocation("a_instanceRect", 2);
            m_atlasProgram->bindAttributeLocation("a_instanceUvRect", 3);
            m_atlasProgram->bindAttributeLocation("a_instanceColor", 4);
            if (!m_atlasProgram->link()) {
                delete m_atlasProgram;
                m_atlasProgram = nullptr;
                return false;
            }

            m_atlasLocalPositionLoc = 0;
            m_atlasLocalUvLoc = 1;
            m_atlasRectLoc = 2;
            m_atlasUvRectLoc = 3;
            m_atlasColorLoc = 4;
            m_atlasMatrixLoc = m_atlasProgram->uniformLocation("u_matrix");
            m_atlasTextureLoc = m_atlasProgram->uniformLocation("u_texture");
        }

        if (!m_quadVbo.isCreated()) {
            m_quadVbo.create();
            m_quadVbo.bind();
            m_quadVbo.setUsagePattern(QOpenGLBuffer::StaticDraw);
            const QuadVertex quadVertices[] = {
                {0.0f, 0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 1.0f, 0.0f}, {0.0f, 1.0f, 0.0f, 1.0f},
                {0.0f, 1.0f, 0.0f, 1.0f}, {1.0f, 0.0f, 1.0f, 0.0f}, {1.0f, 1.0f, 1.0f, 1.0f},
            };
            m_quadVbo.allocate(quadVertices, static_cast<int>(sizeof(quadVertices)));
            m_quadVbo.release();
        }
        if (!m_instanceVbo.isCreated()) {
            m_instanceVbo.create();
            m_instanceVbo.setUsagePattern(QOpenGLBuffer::DynamicDraw);
        }
        return true;
    }

    bool supportsAtlasInstancing(QOpenGLContext *ctx) const {
        if (!ctx) {
            return false;
        }
        const QSurfaceFormat format = ctx->format();
        if (ctx->isOpenGLES()) {
            return (format.majorVersion() > 3 || (format.majorVersion() == 3 && format.minorVersion() >= 0)) ||
                   ctx->hasExtension(QByteArrayLiteral("GL_EXT_instanced_arrays")) ||
                   ctx->hasExtension(QByteArrayLiteral("GL_ANGLE_instanced_arrays"));
        }

        const bool hasGlsl150 = format.majorVersion() > 3 || (format.majorVersion() == 3 && format.minorVersion() >= 2);
        const bool hasInstancingApi = format.majorVersion() > 3 ||
                                      (format.majorVersion() == 3 && format.minorVersion() >= 3) ||
                                      ctx->hasExtension(QByteArrayLiteral("GL_ARB_instanced_arrays"));
        return hasGlsl150 && hasInstancingApi;
    }

    bool ensureFrameGlResources() {
        auto *ctx = QOpenGLContext::currentContext();
        if (!ctx) {
            return false;
        }
        ensureGlFunctionsInitialized(ctx);

        if (!m_frameProgram) {
            const bool isGles = ctx->isOpenGLES();
            const char *vertexSource = isGles ? R"(
                    precision mediump float;
                    attribute vec2 a_position;
                    attribute vec2 a_uv;
                    attribute vec4 a_color;
                    uniform mat4 u_matrix;
                    varying vec2 v_uv;
                    varying vec4 v_color;
                    void main() {
                        v_uv = a_uv;
                        v_color = a_color;
                        gl_Position = u_matrix * vec4(a_position, 0.0, 1.0);
                    }
                )"
                                              : R"(
                    #version 150
                    in vec2 a_position;
                    in vec2 a_uv;
                    in vec4 a_color;
                    uniform mat4 u_matrix;
                    out vec2 v_uv;
                    out vec4 v_color;
                    void main() {
                        v_uv = a_uv;
                        v_color = a_color;
                        gl_Position = u_matrix * vec4(a_position, 0.0, 1.0);
                    }
                )";

            const char *fragmentSource = isGles ? R"(
                    precision mediump float;
                    varying vec2 v_uv;
                    varying vec4 v_color;
                    uniform sampler2D u_texture;
                    void main() {
                        vec4 tex = texture2D(u_texture, v_uv);
                        if (tex.a == 0.0) discard;
                        // Preserve intrinsic color unless the NG SourceIn tint is active.
                        // RGB and alpha must both receive opacity for premultiplied blending.
                        vec3 rgb = all(equal(v_color.rgb, vec3(1.0))) ? tex.rgb : v_color.rgb * tex.a;
                        gl_FragColor = vec4(rgb * v_color.a, tex.a * v_color.a);
                    }
                )"
                                                : R"(
                    #version 150
                    in vec2 v_uv;
                    in vec4 v_color;
                    uniform sampler2D u_texture;
                    out vec4 fragColor;
                    void main() {
                        vec4 tex = texture(u_texture, v_uv);
                        if (tex.a == 0.0) discard;
                        // Preserve intrinsic color unless the NG SourceIn tint is active.
                        // RGB and alpha must both receive opacity for premultiplied blending.
                        vec3 rgb = all(equal(v_color.rgb, vec3(1.0))) ? tex.rgb : v_color.rgb * tex.a;
                        fragColor = vec4(rgb * v_color.a, tex.a * v_color.a);
                    }
                )";

            m_frameProgram = new QOpenGLShaderProgram();
            if (!m_frameProgram->addShaderFromSourceCode(QOpenGLShader::Vertex, vertexSource) ||
                !m_frameProgram->addShaderFromSourceCode(QOpenGLShader::Fragment, fragmentSource)) {
                delete m_frameProgram;
                m_frameProgram = nullptr;
                return false;
            }

            m_frameProgram->bindAttributeLocation("a_position", 0);
            m_frameProgram->bindAttributeLocation("a_uv", 1);
            m_frameProgram->bindAttributeLocation("a_color", 2);
            if (!m_frameProgram->link()) {
                delete m_frameProgram;
                m_frameProgram = nullptr;
                return false;
            }

            m_framePositionLoc = 0;
            m_frameUvLoc = 1;
            m_frameColorLoc = 2;
            m_frameMatrixLoc = m_frameProgram->uniformLocation("u_matrix");
            m_frameTextureLoc = m_frameProgram->uniformLocation("u_texture");
        }

        if (!m_frameVbo.isCreated()) {
            m_frameVbo.create();
            m_frameVbo.setUsagePattern(QOpenGLBuffer::DynamicDraw);
        }
        return true;
    }

    bool updateTextureFromImage(QOpenGLTexture *&texture, const QImage &image) {
        if (image.isNull()) {
            return false;
        }

        if (!texture) {
            texture = new QOpenGLTexture(QOpenGLTexture::Target2D);
            texture->setFormat(QOpenGLTexture::RGBA8_UNorm);
        }
        if (!texture->isCreated() && !texture->create()) {
            return false;
        }
        if (texture->width() != image.width() || texture->height() != image.height()) {
            texture->destroy();
            if (!texture->create()) {
                return false;
            }
            // destroy() resets sampler parameters to Nearest/Repeat in Qt.
            // Apply these to the newly created object, not the discarded one.
            texture->setWrapMode(QOpenGLTexture::ClampToEdge);
            texture->setMinMagFilters(QOpenGLTexture::Linear, QOpenGLTexture::Linear);
            texture->setFormat(QOpenGLTexture::RGBA8_UNorm);
            texture->setSize(image.width(), image.height());
            texture->setMipLevels(1);
            const auto allocationStarted = m_diagnostics ? DiagnosticClock::now() : DiagnosticClock::time_point{};
            texture->allocateStorage(QOpenGLTexture::RGBA, QOpenGLTexture::UInt8);
            if (m_diagnostics) {
                m_frameDiagnostics.glAllocationNs += diagnosticElapsedNs(allocationStarted);
                m_frameDiagnostics.glAllocationBytes += quint64(image.width()) * image.height() * 4;
                ++m_frameDiagnostics.glAllocationCount;
            }
        }

        QOpenGLPixelTransferOptions options;
        options.setAlignment(1);
        options.setRowLength(image.bytesPerLine() / 4);
        const auto uploadStarted = m_diagnostics ? DiagnosticClock::now() : DiagnosticClock::time_point{};
        texture->setData(QOpenGLTexture::RGBA, QOpenGLTexture::UInt8, image.constBits(), &options);
        if (m_diagnostics) {
            m_frameDiagnostics.glUploadNs += diagnosticElapsedNs(uploadStarted);
            m_frameDiagnostics.glUploadBytes += quint64(image.width()) * image.height() * 4;
            ++m_frameDiagnostics.glUploadCount;
        }
        return true;
    }

    bool updateAtlasTextures() {
        for (AtlasPage &page : m_atlasPages) {
            if (!page.textureDirty) {
                continue;
            }
            if (!updateTextureFromImage(page.texture, page.image)) {
                return false;
            }
            if (m_diagnostics)
                ++m_frameDiagnostics.atlasPagesUploaded;
            page.textureDirty = false;
        }
        return true;
    }

    bool updateFrameTexture() {
        if (!m_frameTextureDirty) {
            return true;
        }
        if (!updateTextureFromImage(m_frameTexture, m_frameImage)) {
            return false;
        }
        m_frameTextureDirty = false;
        return true;
    }

    const QVector<DanmakuRenderInstance> &currentInstances() const {
        static const QVector<DanmakuRenderInstance> emptyInstances;
        if (m_diagnostics && m_diagnostics->placementPolicy)
            return m_placementInstances;
        return m_frameSnapshot ? m_frameSnapshot->instances : emptyInstances;
    }

    void clearPageInstanceBuffers() {
        for (QVector<InstanceData> &instances : m_pageInstances) {
            instances.clear();
        }
    }

    void clearPageVertexBuffers() {
        for (QVector<Vertex> &vertices : m_pageVertices) {
            vertices.clear();
        }
    }

    DanmakuAtlasPlacementPolicy::Sprite placementCandidate(DanmakuSpriteId id) const {
        const auto sprite = m_sprites.constFind(id);
        if (sprite == m_sprites.cend() || sprite->image.isNull())
            return {};
        DanmakuAtlasPlacementPolicy::Sprite candidate{id, fullyResident(*sprite), {}};
        if (!candidate.alreadyPlaced)
            for (qsizetype index = 0; index < sprite->tiles.size(); ++index) {
                const auto &part = sprite->tiles.at(index);
                if (part.pageIndex < 0)
                    candidate.tiles.push_back({tileKey(id, index), part.region.source.size()});
            }
        return candidate;
    }

    bool commitPlacement(const QVector<DanmakuAtlasPlacementPolicy::Page> &plans) {
        const QRect pageBounds(0, 0, kAtlasPagePixelSize, kAtlasPagePixelSize);
        QSet<quint64> plannedTiles;
        for (const auto &plan : plans) {
            for (const auto &placement : plan.placed) {
                const auto *part = tile(placement.spriteId);
                if (!part || part->region.source.size() != placement.rect.size() ||
                    !pageBounds.contains(placement.rect) || plannedTiles.contains(placement.spriteId))
                    return false;
                plannedTiles.insert(placement.spriteId);
            }
        }
        const auto oldPageCount = m_atlasPages.size();
        while (m_atlasPages.size() < plans.size()) {
            createAtlasPage();
            if (m_atlasPages.last().image.isNull()) {
                m_atlasPages.resize(oldPageCount);
                return false;
            }
        }
        // All backing now exists. Rebuild inactive shelves in place using
        // immutable sprite CPU images. No additional backing is needed.
        for (int index = 0; index < plans.size(); ++index) {
            auto &page = m_atlasPages[index];
            const auto &plan = plans.at(index);
            bool overwrite = false;
#ifdef NICONEON_ATLAS_REASON_QA
            if (m_diagnostics->backingReplay) {
                auto &digest = m_frameDiagnostics.replayShelfDigest;
                auto placed = plan.placed;
                std::sort(placed.begin(), placed.end(), [](const auto &a, const auto &b) {
                    return a.spriteId < b.spriteId;
                });
                appendReplayValue(digest, index);
                appendReplayValue(digest, plan.rebuild);
                appendReplayValue(digest, placed.size());
                for (const auto &entry : std::as_const(placed)) {
                    appendReplayValue(digest, entry.spriteId);
                    appendReplayRect(digest, entry.rect);
                }
            }
            if (m_diagnostics->freeRectanglePlacement) {
                const bool changesPixels = std::any_of(plan.placed.cbegin(), plan.placed.cend(), [&](const auto &p) {
                    const auto *part = tile(p.spriteId);
                    return part->pageIndex != index || part->pixelRect != p.rect;
                });
                if (changesPixels) {
                    // Free shelves ignore unprotected occupancy. Retire old
                    // allocations on changed pages before their pixels can
                    // be reused. The CPU image cache is kept.
                    page.residents.removeIf([&](quint64 key) {
                        if (plannedTiles.contains(key))
                            return false;
                        if (auto *part = tile(key)) {
                            part->pageIndex = -1;
                            part->pixelRect = {};
                        }
                        ++m_frameDiagnostics.inactiveMappingsCleared;
                        return true;
                    });
                }
            }
#endif
            if (plan.rebuild) {
#ifdef NICONEON_ATLAS_REASON_QA
                if (m_diagnostics->backingDelta)
                    overwrite = preserveBackingForPlan(index, plan.placed, pageBounds);
#endif
                if (!overwrite) {
                    for (const auto key : std::as_const(page.residents))
                        if (auto *part = tile(key)) {
                            part->pageIndex = -1;
                            part->pixelRect = {};
                        }
                    page.residents.clear();
                    const auto clearStarted = DiagnosticClock::now();
                    page.image.fill(Qt::transparent);
#ifdef NICONEON_ATLAS_REASON_QA
                    if (m_diagnostics->backingFootprint)
                        page.writtenBacking = QRegion{};
#endif
                    m_frameDiagnostics.pageClearNs += diagnosticElapsedNs(clearStarted);
                    m_frameDiagnostics.pageClearBytes += page.image.sizeInBytes();
                }
                page.textureDirty = true;
                ++m_frameDiagnostics.repackSuccesses;
            }
            page.packer = plan.packer;
            for (const auto &placement : plan.placed) {
                const auto *part = tile(placement.spriteId);
                if (part && (part->pageIndex != index || part->pixelRect != placement.rect))
                    placeSpriteOnPage(index, placement.spriteId, placement.rect, overwrite);
            }
#ifdef NICONEON_ATLAS_REASON_QA
            if (plan.rebuild && m_diagnostics->backingReplayPageReadback) {
                const QByteArrayView bytes(reinterpret_cast<const char *>(page.image.constBits()),
                                           page.image.sizeInBytes());
                m_frameDiagnostics.replayRebuiltPageSha256 +=
                    QString::number(index) + QLatin1Char(':') +
                    QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
            }
#endif
        }
        return true;
    }

#ifdef NICONEON_ATLAS_REASON_QA
    bool preserveBackingForPlan(int index, const QVector<DanmakuAtlasPlacement> &placements, const QRect &pageBounds) {
        auto &page = m_atlasPages[index];
        const auto started = DiagnosticClock::now();
        const auto occupied = page.image.format() == QImage::Format_RGBA8888_Premultiplied &&
                                      page.image.devicePixelRatio() == 1.0 && page.image.rect() == pageBounds
                                  ? danmakuAtlasOccupiedRegion(pageBounds, placements)
                                  : std::nullopt;
        std::optional<QRegion> holes;
        if (occupied && m_diagnostics->backingFootprint && page.writtenBacking)
            holes = danmakuAtlasSubtractRegion(*page.writtenBacking, *occupied);
        const bool usedFootprint = holes.has_value();
        if (m_diagnostics->backingFootprint && !usedFootprint)
            ++m_frameDiagnostics.backingFootprintFallbacks;
        if (occupied && !holes)
            holes = danmakuAtlasSubtractRegion(QRegion(pageBounds), *occupied);
        if (!holes) {
            m_frameDiagnostics.backingPlanNs += diagnosticElapsedNs(started);
            ++m_frameDiagnostics.backingDeltaFallbacks;
            return false;
        }
        QSet<quint64> preserved;
        for (const auto &placement : placements) {
            const auto *part = tile(placement.spriteId);
            // Upload replacement clears the old residency before assigning
            // source rectangles. A live mapping proves the same source.
            if (page.residents.contains(placement.spriteId) && part->pageIndex == index &&
                part->pixelRect == placement.rect)
                preserved.insert(placement.spriteId);
        }
        page.residents.removeIf([&](quint64 key) {
            if (preserved.contains(key))
                return false;
            if (auto *part = tile(key); part && part->pageIndex == index) {
                part->pageIndex = -1;
                part->pixelRect = {};
            }
            return true;
        });
        m_frameDiagnostics.backingPlanNs += diagnosticElapsedNs(started);
        const auto clearStarted = DiagnosticClock::now();
        const auto cleared = danmakuClearAtlasHoles(page.image, *holes);
        m_frameDiagnostics.pageClearBytes += cleared;
        m_frameDiagnostics.pageClearNs += diagnosticElapsedNs(clearStarted);
        if (m_diagnostics->backingFootprint) {
            if (usedFootprint) {
                ++m_frameDiagnostics.backingFootprintRebuilds;
                m_frameDiagnostics.backingFootprintClearBytes += cleared;
            }
            page.writtenBacking = *occupied;
        }
        m_frameDiagnostics.backingTilesPreserved += preserved.size();
        ++m_frameDiagnostics.backingDeltaRebuilds;
        return true;
    }
#endif

    void applyPlacementPolicy() {
        using Batch = DanmakuRenderDiagnosticsBatch;
        using Outcome = Batch::Placement;
        auto &known = m_diagnostics->placementByInstance;
        m_placementInstances.clear();
        const auto *snapshot = m_frameSnapshot.data();
        if (!snapshot) {
            known.clear();
            return;
        }
        const auto &source = snapshot->instances;
        const auto selectDrawable = [&] {
            for (const auto &instance : source) {
                const auto selected = known.value(instance.placementInstance);
                if (!selected)
                    continue;
                auto sprite = m_sprites.find(selected);
                if (sprite == m_sprites.end() || !fullyResident(*sprite)) {
                    ++m_frameDiagnostics.adoptedWithoutResidentImage;
                    continue;
                }
                sprite->lastUsedFrame = m_frameSequence;
                auto effective = instance;
                effective.spriteId = selected;
                m_placementInstances.push_back(std::move(effective));
            }
        };
        if (source.size() > Batch::SubmissionCapacity) {
            selectDrawable();
            QMutexLocker locker(&m_diagnostics->mutex);
            ++m_diagnostics->pending.placementFailures;
            return;
        }
        QSet<quint64> live;
        QSet<QString> ids;
        QSet<DanmakuSpriteId> pinned;
        QVector<const DanmakuRenderInstance *> ready;
        bool needsPlacement = false;
        for (const auto &instance : source) {
            live.insert(instance.placementInstance);
            const auto prior = known.constFind(instance.placementInstance);
            if (prior != known.cend() && !*prior)
                continue;
            if (prior != known.cend()) {
                pinned.insert(*prior);
                ids.insert(instance.commentId);
                const auto previous = m_sprites.constFind(*prior);
                needsPlacement |=
                    previous == m_sprites.cend() || !fullyResident(*previous) || *prior != instance.spriteId;
            }
            const auto sprite = m_sprites.constFind(instance.spriteId);
            if (sprite == m_sprites.cend() || sprite->image.isNull())
                continue;
            // Protect any parts already present, including a partially resident
            // sprite during recovery. The trial then completes its remaining tiles.
            pinned.insert(instance.spriteId);
            if (prior == known.cend() && instance.placementInstance)
                ready.push_back(&instance);
        }
        known.removeIf([&](QHash<quint64, DanmakuSpriteId>::iterator entry) { return !live.contains(entry.key()); });

        if (ready.isEmpty() && !needsPlacement) {
            selectDrawable();
            return;
        }

        QVector<DanmakuAtlasPlacementPolicy::Page> pages;
        pages.reserve(kMaxAtlasPages);
        for (const auto &page : std::as_const(m_atlasPages)) {
            DanmakuAtlasPlacementPolicy::Page copy{page.packer, {}, 0, false};
            for (const auto key : page.residents) {
                const auto *part = tile(key);
                if (!part)
                    continue;
                if (pinned.contains(tileOwner(key)))
                    copy.placed.push_back({key, part->pixelRect});
                else
                    copy.inactivePixels += quint64(part->pixelRect.width()) * part->pixelRect.height();
            }
            pages.push_back(std::move(copy));
        }
        DanmakuAtlasPlacementPolicy plan(QSize(kAtlasPagePixelSize, kAtlasPagePixelSize),
                                         m_diagnostics->placementPageLimit, std::move(pages));
#ifdef NICONEON_ATLAS_REASON_QA
        if (m_diagnostics->traceRejections)
            plan.enableRejectionDiagnostics();
        if (m_diagnostics->freeRectanglePlacement)
            plan.enableFreeRectanglePlacement();
#endif
        QHash<quint64, DanmakuSpriteId> replacements;
        for (const auto &instance : source) {
            const auto prior = known.value(instance.placementInstance);
            if (!prior)
                continue;
            plan.place(placementCandidate(prior));
            if (prior != instance.spriteId && plan.place(placementCandidate(instance.spriteId)))
                replacements.insert(instance.placementInstance, instance.spriteId);
        }
        std::sort(ready.begin(), ready.end(),
                  [](const auto *a, const auto *b) { return a->placementInstance < b->placementInstance; });
        const auto readyAt =
            std::chrono::duration_cast<std::chrono::nanoseconds>(DiagnosticClock::now().time_since_epoch()).count();
        const auto qualifiedTick = [readyAt](const DanmakuRenderInstance &instance) {
            return DanmakuAtlasPlacementPolicy::eligibleTick(instance.sourceTick, instance.placementPriorityDeadlineNs,
                                                             readyAt);
        };
        QVector<Batch::PlacementEvent> events;
        for (qsizetype start = 0; start < ready.size();) {
            const quint64 tick = qualifiedTick(*ready.at(start));
            qsizetype end = start + 1;
            while (tick && end < ready.size() && qualifiedTick(*ready.at(end)) == tick)
                ++end;
            QVector<DanmakuAtlasPlacementPolicy::Sprite> trial;
            QVector<const DanmakuRenderInstance *> eligible;
            for (qsizetype index = start; index < end; ++index) {
                const auto *instance = ready.at(index);
                if (ids.contains(instance->commentId)) {
                    events.push_back({instance->commentId, instance->placementInstance, instance->spriteId, tick,
                                      Outcome::DuplicateId});
                    continue;
                }
                ids.insert(instance->commentId);
                trial.push_back(placementCandidate(instance->spriteId));
                eligible.push_back(instance);
            }
            const auto result = plan.placeTick(trial);
            m_frameDiagnostics.placementPressureTicks += result.pressured;
            for (const qsizetype index : result.attemptOrder) {
                const auto &instance = *eligible.at(index);
                Batch::PlacementEvent event{instance.commentId,
                                            instance.placementInstance,
                                            instance.spriteId,
                                            tick,
                                            result.accepted.at(index) ? Outcome::Adopted : Outcome::CapacitySkip,
                                            result.pressured,
                                            result.reusePriority.at(index),
                                            m_frameSequence};
#ifdef NICONEON_ATLAS_REASON_QA
                const auto rejection = result.rejections.constFind(index);
                if (rejection != result.rejections.cend())
                    event.rejection = *rejection;
#endif
                events.push_back(std::move(event));
            }
            start = end;
        }

        const bool committed = commitPlacement(plan.pages());
#ifdef NICONEON_ATLAS_REASON_QA
        if (m_diagnostics->freeRectanglePlacement) {
            const auto &meter = plan.freeRectangleMeter();
            m_frameDiagnostics.freeRectTests = meter.tests;
            m_frameDiagnostics.freeRectPeak = meter.peakRectangles;
            m_frameDiagnostics.freeRectRectangleStops = meter.rectangleLimitHits;
            m_frameDiagnostics.freeRectWorkStops = meter.workLimitHits;
        }
#endif
        if (committed) {
            for (auto it = replacements.cbegin(); it != replacements.cend(); ++it)
                known.insert(it.key(), it.value());
        }
        for (auto &event : events) {
            if (!committed && event.outcome != Outcome::DuplicateId)
                event.outcome = Outcome::AllocationFailure;
            known.insert(event.instance, event.outcome == Outcome::Adopted ? event.sprite : 0);
        }
        selectDrawable();
        if (events.isEmpty() && committed)
            return;
        QMutexLocker locker(&m_diagnostics->mutex);
        auto &observed = m_diagnostics->pending;
        observed.placementFailures += !committed;
        constexpr qsizetype interactionMailboxCapacity = 1024;
        for (auto &event : events) {
            auto &interactive = m_diagnostics->placementInteraction;
            if (interactive.adopted.size() + interactive.skipped.size() < interactionMailboxCapacity)
                (event.outcome == Outcome::Adopted ? interactive.adopted : interactive.skipped)
                    .push_back(event.instance);
            else
                ++observed.placementFailures;
            if (observed.placements.size() < Batch::SubmissionCapacity)
                observed.placements.push_back(std::move(event));
            else
                ++observed.placementFailures;
        }
    }

    void ensureActiveSpritesResident() {
        const bool tracing = m_diagnostics && m_diagnostics->residency;
        auto &trace = m_frameDiagnostics.residencyTrace;
        if (tracing)
            trace.allocationAttempted = true;
        QSet<quint64> activeTiles;
        QSet<DanmakuSpriteId> seen;
        QSet<DanmakuSpriteId> visible;
        QSet<DanmakuSpriteId> nearEntry;
        QVector<DanmakuAtlasRepackCandidate> pending;
        if (tracing) {
            for (const auto &instance : currentInstances()) {
                const auto sprite = m_sprites.constFind(instance.spriteId);
                if (sprite == m_sprites.cend() || sprite->image.isNull() || instance.alpha <= 0 ||
                    instance.y >= m_itemSize.height() || instance.y + sprite->logicalSize.height() <= 0)
                    continue;
                if (instance.x < m_itemSize.width() && instance.x + sprite->logicalSize.width() > 0)
                    visible.insert(instance.spriteId);
                else if (instance.x >= m_itemSize.width() && instance.x < m_itemSize.width() + kAtlasTraceEntryMargin)
                    nearEntry.insert(instance.spriteId);
            }
        }
        for (const auto &instance : currentInstances()) {
            if (seen.contains(instance.spriteId))
                continue;
            seen.insert(instance.spriteId);
            auto sprite = m_sprites.find(instance.spriteId);
            if (sprite == m_sprites.end() || sprite->image.isNull())
                continue;
            for (qsizetype index = 0; index < sprite->tiles.size(); ++index) {
                const auto key = tileKey(instance.spriteId, index);
                activeTiles.insert(key);
                auto &part = sprite->tiles[index];
                if (tracing) {
                    const auto pixels = quint64(part.region.source.width()) * part.region.source.height();
                    trace.activeTilePixels += pixels;
                    if (visible.contains(instance.spriteId))
                        trace.visibleTilePixels += pixels;
                    else if (nearEntry.contains(instance.spriteId))
                        trace.nearEntryOnlyTilePixels += pixels;
                }
                if (part.pageIndex >= 0)
                    continue;
                const auto size = part.region.source.size();
                bool placed = false;
                for (int pageIndex = 0; pageIndex < m_atlasPages.size(); ++pageIndex) {
                    const auto rect = m_atlasPages[pageIndex].packer.insert(size);
                    if (!rect.isValid())
                        continue;
                    placeSpriteOnPage(pageIndex, key, rect);
                    placed = true;
                    break;
                }
                if (!placed && m_atlasPages.size() < kMaxAtlasPages) {
                    createAtlasPage();
                    const auto rect = m_atlasPages.last().packer.insert(size);
                    if (rect.isValid()) {
                        placeSpriteOnPage(m_atlasPages.size() - 1, key, rect);
                        placed = true;
                    }
                }
                if (!placed)
                    pending.push_back({key, size});
            }
        }
        if (tracing)
            trace.unplacedTilesBeforeRepack = pending.size();
        if (pending.empty())
            return;
        struct ReclaimablePage {
            int index;
            quint64 bytes;
        };
        QVector<ReclaimablePage> reclaimable;
        for (int pageIndex = 0; pageIndex < m_atlasPages.size(); ++pageIndex) {
            quint64 bytes = 0;
            for (const auto key : m_atlasPages[pageIndex].residents) {
                const auto *part = tile(key);
                if (!activeTiles.contains(key) && part)
                    bytes += quint64(part->region.source.width()) * part->region.source.height() * 4;
            }
            if (bytes)
                reclaimable.push_back({pageIndex, bytes});
        }
        if (tracing)
            trace.reclaimablePages = reclaimable.size();
        std::sort(reclaimable.begin(), reclaimable.end(), [](const auto &a, const auto &b) {
            return a.bytes != b.bytes ? a.bytes > b.bytes : a.index < b.index;
        });
        for (const auto &page : std::as_const(reclaimable)) {
            if (repackPageForSprites(page.index, pending, activeTiles))
                pending.removeIf([this](const auto &candidate) {
                    const auto *part = tile(candidate.spriteId);
                    return part && part->pageIndex >= 0;
                });
            if (pending.empty())
                break;
        }
        if (tracing) {
            trace.unplacedTilesAfterRepack = pending.size();
            QMutexLocker locker(&m_diagnostics->residencyMutex);
            if (auto *snapshot = m_diagnostics->residency->replacePeakPressure(m_frameSequence, pending.size(),
                                                                               activeTiles.size())) {
                for (const auto key : std::as_const(activeTiles)) {
                    const auto *part = tile(key);
                    Q_ASSERT(part);
                    snapshot->activeTiles.push_back(
                        {key, part->region.source.size(), part->pageIndex, part->pixelRect});
                }
            }
        }
    }

    void placeSpriteOnPage(int pageIndex, quint64 key, const QRect &rect, [[maybe_unused]] bool overwrite = false) {
        auto *part = tile(key);
        const auto owner = m_sprites.constFind(tileOwner(key));
        if (!part || owner == m_sprites.constEnd() || pageIndex < 0 || pageIndex >= m_atlasPages.size())
            return;
        auto &page = m_atlasPages[pageIndex];
        const auto started = m_diagnostics ? DiagnosticClock::now() : DiagnosticClock::time_point{};
        bool copied = false;
#ifdef NICONEON_ATLAS_REASON_QA
        if (overwrite && m_diagnostics->backingRowCopy) {
            copied = danmakuCopyAtlasTileRows(page.image, rect, owner->image, part->region.source);
            if (copied) {
                ++m_frameDiagnostics.backingRowCopies;
                m_frameDiagnostics.backingRowCopyBytes += quint64(rect.width()) * rect.height() * 4;
            } else {
                ++m_frameDiagnostics.backingRowCopyFallbacks;
            }
        }
#endif
        if (!copied) {
            QPainter painter(&page.image);
#ifdef NICONEON_ATLAS_REASON_QA
            if (overwrite || (m_diagnostics && m_diagnostics->freeRectanglePlacement))
                painter.setCompositionMode(QPainter::CompositionMode_Source);
#endif
            painter.drawImage(rect, owner->image, part->region.source);
        }
        if (m_diagnostics) {
            m_frameDiagnostics.spriteCopyNs += diagnosticElapsedNs(started);
            m_frameDiagnostics.spriteCopyBytes += quint64(rect.width()) * rect.height() * 4;
        }
#ifdef NICONEON_ATLAS_REASON_QA
        if (m_diagnostics && m_diagnostics->backingFootprint && !overwrite && page.writtenBacking) {
            const auto bookkeeping = DiagnosticClock::now();
            danmakuMarkAtlasWrite(page.writtenBacking, rect);
            if (page.writtenBacking)
                m_frameDiagnostics.backingFootprintRectsPeak =
                    std::max(m_frameDiagnostics.backingFootprintRectsPeak, qsizetype(page.writtenBacking->rectCount()));
            m_frameDiagnostics.backingFootprintWriteNs += diagnosticElapsedNs(bookkeeping);
        }
#endif
        part->pageIndex = pageIndex;
        part->pixelRect = rect;
        page.residents.insert(key);
        page.textureDirty = true;
    }

    void removeSpriteFromPage(quint64 spriteId, int pageIndex) {
        if (pageIndex < 0 || pageIndex >= m_atlasPages.size()) {
            return;
        }

        AtlasPage &page = m_atlasPages[pageIndex];
        if (!page.residents.contains(spriteId)) {
            return;
        }

        page.residents.remove(spriteId);
        page.textureDirty = true;
    }

    bool repackPageForSprites(int pageIndex, const QVector<DanmakuAtlasRepackCandidate> &pending,
                              const QSet<quint64> &activeSpriteIds) {
        const auto repackStarted = m_diagnostics ? DiagnosticClock::now() : DiagnosticClock::time_point{};
        const auto repackGuard = qScopeGuard([&] {
            if (m_diagnostics)
                m_frameDiagnostics.repackNs += diagnosticElapsedNs(repackStarted);
        });
        if (m_diagnostics) {
            ++m_frameDiagnostics.repackPageAttempts;
            ++m_frameDiagnostics.repackAttempts;
        }
        AtlasPage &page = m_atlasPages[pageIndex];
        QVector<DanmakuAtlasRepackCandidate> protectedSprites;
        protectedSprites.reserve(page.residents.size());
        for (const auto id : page.residents) {
            if (!activeSpriteIds.contains(id))
                continue;
            const auto *part = tile(id);
            if (!part)
                return false;
            protectedSprites.push_back({id, part->region.source.size()});
        }
        QSet<DanmakuSpriteId> protectedOwners;
        if (m_diagnostics)
            for (const auto &candidate : std::as_const(protectedSprites))
                protectedOwners.insert(tileOwner(candidate.spriteId));
        const QSize pageSize(kAtlasPagePixelSize, kAtlasPagePixelSize);
        const bool tryJoint = m_diagnostics && m_diagnostics->tryJointRepack && !protectedSprites.isEmpty();
        auto plan =
            planDanmakuAtlasRepack(pageSize, tryJoint ? protectedSprites : std::move(protectedSprites), pending);
        if (tryJoint && !plan.canCommit) {
            auto &trace = m_frameDiagnostics.residencyTrace;
            ++trace.jointRepackAttempts;
            plan = planDanmakuAtlasJointRepack(pageSize, std::move(protectedSprites), pending);
            trace.jointRepackSuccesses += plan.canCommit;
        }
        if (!plan.canCommit)
            return false;

        // Build a complete replacement privately. Allocation/planning failure
        // cannot invalidate active UVs or mutate the old page. At most one
        // extra 16 MiB CPU page exists at a time, with no extra GL texture.
        QImage rebuilt(page.image.size(), QImage::Format_RGBA8888_Premultiplied);
        if (rebuilt.isNull())
            return false;
        const auto clearStarted = m_diagnostics ? DiagnosticClock::now() : DiagnosticClock::time_point{};
        rebuilt.fill(Qt::transparent);
        if (m_diagnostics) {
            m_frameDiagnostics.pageClearNs += diagnosticElapsedNs(clearStarted);
            m_frameDiagnostics.pageClearBytes += rebuilt.sizeInBytes();
        }
        quint64 copiedBytes = 0;
        const auto copyStarted = m_diagnostics ? DiagnosticClock::now() : DiagnosticClock::time_point{};
        {
            QPainter painter(&rebuilt);
            if (!painter.isActive())
                return false;
            for (const auto &placement : std::as_const(plan.placements)) {
                const auto sprite = m_sprites.constFind(tileOwner(placement.spriteId));
                const auto *part = tile(placement.spriteId);
                if (!part || sprite == m_sprites.constEnd() || sprite->image.isNull())
                    return false;
                painter.drawImage(placement.rect, sprite->image, part->region.source);
                copiedBytes += quint64(placement.rect.width()) * placement.rect.height() * 4;
            }
        }
        if (m_diagnostics) {
            m_frameDiagnostics.spriteCopyNs += diagnosticElapsedNs(copyStarted);
            m_frameDiagnostics.spriteCopyBytes += copiedBytes;
        }

        // Commit the image, packing state, and every affected UV in one render
        // sync. All current-frame active residents are present in the plan.
        for (const auto id : page.residents) {
            if (auto *part = tile(id)) {
                part->pageIndex = -1;
                part->pixelRect = {};
            }
        }
        page.packer = std::move(plan.packer);
        page.image = std::move(rebuilt);
#ifdef NICONEON_ATLAS_REASON_QA
        if (m_diagnostics && m_diagnostics->backingFootprint)
            page.writtenBacking = danmakuAtlasOccupiedRegion(page.image.rect(), plan.placements);
#endif
        page.residents.clear();
        for (const auto &placement : std::as_const(plan.placements)) {
            auto *part = tile(placement.spriteId);
            part->pageIndex = pageIndex;
            part->pixelRect = placement.rect;
            page.residents.insert(placement.spriteId);
        }
        page.textureDirty = true;
        if (m_diagnostics) {
            ++m_frameDiagnostics.repackSuccesses;
            m_frameDiagnostics.repackedSprites += plan.placements.size();
            m_frameDiagnostics.repackProtectedSprites += protectedOwners.size();
        }
        return true;
    }

    void createAtlasPage() {
        AtlasPage page;
        page.packer.reset(QSize(kAtlasPagePixelSize, kAtlasPagePixelSize));
        page.image = QImage(QSize(kAtlasPagePixelSize, kAtlasPagePixelSize), QImage::Format_RGBA8888_Premultiplied);
        const auto clearStarted = m_diagnostics ? DiagnosticClock::now() : DiagnosticClock::time_point{};
        page.image.fill(Qt::transparent);
        if (m_diagnostics) {
            m_frameDiagnostics.pageClearNs += diagnosticElapsedNs(clearStarted);
            m_frameDiagnostics.pageClearBytes += page.image.sizeInBytes();
        }
        page.textureDirty = true;
        m_atlasPages.push_back(std::move(page));
    }

    template <class Consumer> void forEachAtlasInstance(Consumer consume) {
        for (const auto &instance : currentInstances()) {
            const auto sprite = m_sprites.constFind(instance.spriteId);
            if (sprite == m_sprites.constEnd() || !fullyResident(*sprite))
                continue; // Never present only half of a logical text sprite.
            const float alpha = static_cast<float>(std::clamp(instance.alpha, 0.0, 1.0));
            for (const auto &part : sprite->tiles) {
                if (part.pageIndex < 0 || part.pageIndex >= m_atlasPages.size())
                    continue;
                const auto pageSize = m_atlasPages[part.pageIndex].image.size();
                if (pageSize.isEmpty())
                    continue;
                const auto target = danmakuAtlasTileLogicalRect(part.region.core, sprite->image.size(),
                                                                sprite->logicalSize, {instance.x, instance.y});
                const QRect pixels(part.pixelRect.topLeft() + part.region.core.topLeft() - part.region.source.topLeft(),
                                   part.region.core.size());
                consume(part.pageIndex,
                        InstanceData{static_cast<float>(target.x()), static_cast<float>(target.y()),
                                     static_cast<float>(target.width()), static_cast<float>(target.height()),
                                     float(pixels.left()) / pageSize.width(), float(pixels.top()) / pageSize.height(),
                                     float(pixels.right() + 1) / pageSize.width(),
                                     float(pixels.bottom() + 1) / pageSize.height(), 1.0f,
                                     instance.ngDropHovered ? 0.4f : 1.0f,
                                     instance.ngDropHovered ? 119.0f / 255.0f : 1.0f, alpha},
                        instance, pixels);
            }
        }
    }
    void buildAtlasInstances() {
        m_pageInstances.resize(m_atlasPages.size());
        clearPageInstanceBuffers();
#ifdef NICONEON_ATLAS_REASON_QA
        if (m_diagnostics && m_diagnostics->backingReplay)
            for (auto &page : m_replayQuads)
                page.clear();
#endif
        forEachAtlasInstance([this](int page, const InstanceData &instance,
                                    [[maybe_unused]] const DanmakuRenderInstance &source,
                                    [[maybe_unused]] const QRect &pixels) {
            m_pageInstances[page].push_back(instance);
#ifdef NICONEON_ATLAS_REASON_QA
            recordReplayQuad(page, source, pixels);
#endif
        });
    }
    void buildAtlasVertices() {
        m_pageVertices.resize(m_atlasPages.size());
        clearPageVertexBuffers();
#ifdef NICONEON_ATLAS_REASON_QA
        if (m_diagnostics && m_diagnostics->backingReplay)
            for (auto &page : m_replayQuads)
                page.clear();
#endif
        forEachAtlasInstance([this](int page, const InstanceData &instance,
                                    [[maybe_unused]] const DanmakuRenderInstance &source,
                                    [[maybe_unused]] const QRect &pixels) {
            const auto &i = instance;
            auto &vertices = m_pageVertices[page];
            const float right = i.x + i.width, bottom = i.y + i.height;
            vertices.append({Vertex{i.x, i.y, i.u0, i.v0, i.r, i.g, i.b, i.a},
                             Vertex{right, i.y, i.u1, i.v0, i.r, i.g, i.b, i.a},
                             Vertex{i.x, bottom, i.u0, i.v1, i.r, i.g, i.b, i.a},
                             Vertex{i.x, bottom, i.u0, i.v1, i.r, i.g, i.b, i.a},
                             Vertex{right, i.y, i.u1, i.v0, i.r, i.g, i.b, i.a},
                             Vertex{right, bottom, i.u1, i.v1, i.r, i.g, i.b, i.a}});
#ifdef NICONEON_ATLAS_REASON_QA
            recordReplayQuad(page, source, pixels);
#endif
        });
    }

#ifdef NICONEON_ATLAS_REASON_QA
    void recordReplayQuad(int page, const DanmakuRenderInstance &source, const QRect &pixels) {
        if (!m_diagnostics || !m_diagnostics->backingReplay)
            return;
        auto &quads = m_replayQuads[page];
        if (quads.size() < 64)
            quads.push_back({source.placementInstance, source.spriteId, pixels});
    }

    void recordReplayDraw(int page, qsizetype submittedQuads) {
        if (!m_diagnostics->backingReplay)
            return;
        auto &digest = m_frameDiagnostics.replaySubmissionDigest;
        const auto &quads = m_replayQuads[page];
        m_frameDiagnostics.replaySubmissionInvalid |= quads.size() != submittedQuads;
        appendReplayValue(digest, page);
        appendReplayValue(digest, quads.size());
        for (const auto &quad : quads) {
            m_frameDiagnostics.replaySubmittedIds.push_back(quad.instance);
            appendReplayValue(digest, quad.instance);
            appendReplayValue(digest, quad.sprite);
            appendReplayRect(digest, quad.pixels);
        }
    }
#endif

    void composeFrameImage() {
        const QSize imageSize(std::max(1, static_cast<int>(std::ceil(m_itemSize.width() * m_devicePixelRatio))),
                              std::max(1, static_cast<int>(std::ceil(m_itemSize.height() * m_devicePixelRatio))));
        m_frameImage = QImage(imageSize, QImage::Format_RGBA8888_Premultiplied);
        m_frameImage.setDevicePixelRatio(m_devicePixelRatio);
        m_frameImage.fill(Qt::transparent);

        QPainter painter(&m_frameImage);
        for (const DanmakuRenderInstance &instance : currentInstances()) {
            const auto spriteIt = m_sprites.find(instance.spriteId);
            if (spriteIt == m_sprites.end() || spriteIt->image.isNull()) {
                continue;
            }
            const QRectF targetRect(instance.x, instance.y, spriteIt->logicalSize.width(),
                                    spriteIt->logicalSize.height());
            painter.setOpacity(std::clamp(instance.alpha, 0.0, 1.0));
            if (instance.ngDropHovered) {
                if (spriteIt->hoverImage.isNull()) {
                    spriteIt->hoverImage = colorizeSpriteImage(spriteIt->image, QColor(QStringLiteral("#FFFF6677")));
                }
                painter.drawImage(targetRect, spriteIt->hoverImage);
            } else {
                painter.drawImage(targetRect, spriteIt->image);
            }
        }

        const float width = static_cast<float>(m_itemSize.width());
        const float height = static_cast<float>(m_itemSize.height());
        m_frameQuadVertices = {
            Vertex{0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f},
            Vertex{width, 0.0f, 1.0f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f},
            Vertex{0.0f, height, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f},
            Vertex{0.0f, height, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f},
            Vertex{width, 0.0f, 1.0f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f},
            Vertex{width, height, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f},
        };
        m_frameTextureDirty = true;
    }

    void publishDiagnostics(DiagnosticClock::time_point renderStarted, const QVector<bool> &submittedPages,
                            bool submittedFrameImage) {
        m_frameDiagnostics.capturedAtNs =
            std::chrono::duration_cast<std::chrono::nanoseconds>(DiagnosticClock::now().time_since_epoch()).count();
        m_frameDiagnostics.renderCpuNs = diagnosticElapsedNs(renderStarted);
        QVector<DanmakuRenderSubmissionEvent> submissions;
        quint64 droppedObservations = 0;
        auto &trace = m_frameDiagnostics.residencyTrace;
        std::optional<QMutexLocker<QMutex>> residencyLock;
        if (m_diagnostics->residency) {
            residencyLock.emplace(&m_diagnostics->residencyMutex);
            trace.renderSequence = m_diagnostics->residency->beginPass();
        }
        QHash<DanmakuSpriteId, unsigned> unresidentPhases;
#ifdef NICONEON_ATLAS_REASON_QA
        if (m_diagnostics->backingReplay)
            m_frameDiagnostics.replaySubmittedAtlas = !submittedFrameImage;
#endif
        for (const auto &instance : currentInstances()) {
            const auto sprite = m_sprites.constFind(instance.spriteId);
            const bool imageReady = sprite != m_sprites.constEnd() && !sprite->image.isNull();
            const bool placed = imageReady && (trace.renderSequence || !submittedFrameImage) && fullyResident(*sprite);
            const bool submitted =
                imageReady &&
                (submittedFrameImage ||
                 (placed && std::all_of(sprite->tiles.begin(), sprite->tiles.end(), [&](const auto &part) {
                      return part.pageIndex < submittedPages.size() && submittedPages[part.pageIndex];
                  })));
            if (trace.renderSequence) {
                using Observation = DanmakuAtlasResidencyTrace::Observation;
                const bool drewBefore = m_diagnostics->submittedIds.contains(instance.commentId);
                auto observation = Observation::PlacedWithoutDraw;
                if (!imageReady) {
                    observation = Observation::MissingImage;
                    ++trace.missingImageComments;
                } else if (m_snapshotUsesAtlas && !placed) {
                    unresidentPhases[instance.spriteId] |= drewBefore ? 2u : 1u;
                    ++(drewBefore ? trace.unresidentCommentsAfterFirstDraw : trace.unresidentCommentsBeforeFirstDraw);
                    if (submitted) {
                        ++trace.fallbackDrawsWhileUnresident;
                        observation = Observation::UnresidentWithFallbackDraw;
                    } else {
                        observation = Observation::Unresident;
                    }
                } else if (submitted) {
                    observation = Observation::Submitted;
                } else {
                    ++trace.placedWithoutDrawComments;
                }
                m_diagnostics->residency->observe(instance.commentId, observation, drewBefore,
                                                  m_frameDiagnostics.capturedAtNs);
            }
            if (!submitted)
                continue;
            ++m_frameDiagnostics.submittedInstances;
            if (m_diagnostics->submittedIds.contains(instance.commentId))
                continue;
            if (m_diagnostics->submittedIds.size() >= DanmakuRenderDiagnosticsBatch::SubmissionCapacity) {
                ++droppedObservations;
                continue;
            }
            m_diagnostics->submittedIds.insert(instance.commentId);
            submissions.push_back({m_frameDiagnostics.frameSequence, m_frameDiagnostics.capturedAtNs,
                                   instance.commentId, instance.spriteId,
                                   submittedFrameImage ? 0u : spritePageMask(*sprite)});
        }
        for (const auto phases : std::as_const(unresidentPhases)) {
            trace.unresidentSpritesBeforeFirstDraw += phases == 1;
            trace.unresidentSpritesAfterFirstDraw += phases == 2;
            trace.unresidentSpritesMixed += phases == 3;
        }
        {
            QMutexLocker locker(&m_diagnostics->mutex);
            auto &pending = m_diagnostics->pending;
            if (pending.recordedFrames < DanmakuRenderDiagnosticsBatch::FrameCapacity) {
                pending.frames.push_back(m_frameDiagnostics);
                ++pending.recordedFrames;
            } else {
                ++pending.droppedFrames;
            }
            pending.recordedSubmissions += submissions.size();
            pending.submissions.append(std::move(submissions));
            pending.droppedSubmissionObservations += droppedObservations;
        }
        // The GUI freezes a trace before its last regular-batch drain. Keep
        // the same boundary for per-ID trace state and per-pass publication.
        residencyLock.reset();
        // render() can run again without a new sync. Retain the snapshot's
        // identity/counts but never charge its sync/upload work twice.
        DanmakuRenderFrameDiagnostics next;
        next.frameSequence = m_frameDiagnostics.frameSequence;
        next.activeInstances = m_frameDiagnostics.activeInstances;
        next.activeUniqueSprites = m_frameDiagnostics.activeUniqueSprites;
        next.missingImageUnique = m_frameDiagnostics.missingImageUnique;
        next.unresidentUnique = m_frameDiagnostics.unresidentUnique;
        next.atlasPageCount = m_frameDiagnostics.atlasPageCount;
        next.activeAtlasPageMask = m_frameDiagnostics.activeAtlasPageMask;
        m_frameDiagnostics = next;
    }

    void maybeWritePerfLog() {
        const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
        if (m_perfWindowStartMs <= 0) {
            m_perfWindowStartMs = nowMs;
            return;
        }

        const qint64 elapsedMs = nowMs - m_perfWindowStartMs;
        if (elapsedMs < kPerfLogWindowMs) {
            return;
        }

        qInfo().noquote() << QString("[perf-render] backend=%1 window_ms=%2 frame_count=%3 instances=%4 "
                                     "sprite_upload_count=%5 sprite_upload_bytes=%6 atlas_pages=%7 draw_calls=%8")
                                 .arg(QString::fromLatin1(rendererBackendName(m_runtimeBackend)))
                                 .arg(elapsedMs)
                                 .arg(m_perfFrameCount)
                                 .arg(m_perfInstanceTotal)
                                 .arg(m_perfSpriteUploadCount)
                                 .arg(m_perfSpriteUploadBytes)
                                 .arg(m_atlasPages.size())
                                 .arg(m_perfDrawCalls);

        m_perfWindowStartMs = nowMs;
        m_perfFrameCount = 0;
        m_perfInstanceTotal = 0;
        m_perfSpriteUploadCount = 0;
        m_perfSpriteUploadBytes = 0;
        m_perfDrawCalls = 0;
    }

    void releaseResources() override {
        releaseGpuQueries();
        for (AtlasPage &page : m_atlasPages) {
            delete page.texture;
            page.texture = nullptr;
        }
        m_atlasPages.clear();
        for (auto &sprite : m_sprites)
            for (auto &part : sprite.tiles) {
                part.pageIndex = -1;
                part.pixelRect = {};
            }
        if (m_frameTexture) {
            delete m_frameTexture;
            m_frameTexture = nullptr;
        }
        if (m_atlasProgram) {
            delete m_atlasProgram;
            m_atlasProgram = nullptr;
        }
        if (m_frameProgram) {
            delete m_frameProgram;
            m_frameProgram = nullptr;
        }
        if (m_quadVbo.isCreated()) {
            m_quadVbo.destroy();
        }
        if (m_instanceVbo.isCreated()) {
            m_instanceVbo.destroy();
        }
        if (m_frameVbo.isCreated()) {
            m_frameVbo.destroy();
        }
    }

    QSize m_itemSize;
    qreal m_devicePixelRatio = 1.0;
    DanmakuRendererBackend m_requestedBackend = DanmakuRendererBackend::Atlas;
    DanmakuRendererBackend m_runtimeBackend = DanmakuRendererBackend::Atlas;
    DanmakuRenderFrameConstPtr m_frameSnapshot;
    QHash<DanmakuSpriteId, SpriteRecord> m_sprites;
    QVector<AtlasPage> m_atlasPages;
    QVector<QVector<InstanceData>> m_pageInstances;
    QVector<QVector<Vertex>> m_pageVertices;
#ifdef NICONEON_ATLAS_REASON_QA
    struct ReplayQuad {
        quint64 instance;
        DanmakuSpriteId sprite;
        QRect pixels;
    };
    std::array<QVector<ReplayQuad>, kMaxAtlasPages> m_replayQuads;
#endif
    QVector<Vertex> m_frameQuadVertices;
    QImage m_frameImage;
    bool m_glInitialized = false;
    QOpenGLContext *m_glContext = nullptr;
    bool m_atlasInstancingUnsupported = false;
    bool m_frameTextureDirty = true;
    quint64 m_frameSequence = 0;

    QOpenGLShaderProgram *m_atlasProgram = nullptr;
    QOpenGLShaderProgram *m_frameProgram = nullptr;
    QOpenGLTexture *m_frameTexture = nullptr;
    QOpenGLBuffer m_quadVbo;
    QOpenGLBuffer m_instanceVbo;
    QOpenGLBuffer m_frameVbo;
    int m_atlasLocalPositionLoc = -1;
    int m_atlasLocalUvLoc = -1;
    int m_atlasRectLoc = -1;
    int m_atlasUvRectLoc = -1;
    int m_atlasColorLoc = -1;
    int m_atlasMatrixLoc = -1;
    int m_atlasTextureLoc = -1;
    int m_framePositionLoc = -1;
    int m_frameUvLoc = -1;
    int m_frameColorLoc = -1;
    int m_frameMatrixLoc = -1;
    int m_frameTextureLoc = -1;

    qint64 m_perfWindowStartMs = 0;
    int m_perfFrameCount = 0;
    qulonglong m_perfInstanceTotal = 0;
    qulonglong m_perfSpriteUploadCount = 0;
    qulonglong m_perfSpriteUploadBytes = 0;
    qulonglong m_perfDrawCalls = 0;
    QSharedPointer<DanmakuRenderDiagnosticsState> m_diagnostics;
    QVector<DanmakuRenderInstance> m_placementInstances;
    DanmakuRenderFrameDiagnostics m_frameDiagnostics;
    bool m_snapshotUsesAtlas = false;
    const bool m_gpuTimingRequested = m_diagnostics && qEnvironmentVariableIntValue("NICONEON_RENDER_GPU_TIMING") == 1;
    std::array<GpuQuerySlot, kGpuQueryCapacity> m_gpuQueries;
    int m_gpuQueryRead = 0;
    int m_gpuQueryWrite = 0;
    bool m_gpuQueriesAttempted = false;
    bool m_gpuQueriesSupported = false;
};
} // namespace

DanmakuRenderNodeItem::DanmakuRenderNodeItem(QQuickItem *parent) : QQuickItem(parent) {
    if (qEnvironmentVariableIntValue("NICONEON_RENDER_DIAGNOSTICS") == 1)
        m_diagnostics = QSharedPointer<DanmakuRenderDiagnosticsState>::create();
    setFlag(QQuickItem::ItemHasContents, true);
    connect(this, &QQuickItem::windowChanged, this, &DanmakuRenderNodeItem::handleWindowChanged);
}

DanmakuRenderDiagnosticsBatch DanmakuRenderNodeItem::takeRenderDiagnostics() {
    DanmakuRenderDiagnosticsBatch result;
    if (!m_diagnostics)
        return result;
    QMutexLocker locker(&m_diagnostics->mutex);
    const auto &pending = m_diagnostics->pending;
    result.enabled = true;
    result.recordedFrames = pending.recordedFrames;
    result.recordedSubmissions = pending.recordedSubmissions;
    result.droppedFrames = pending.droppedFrames;
    result.droppedSubmissionObservations = pending.droppedSubmissionObservations;
    result.placementFailures = pending.placementFailures;
    // Copy only unread values into independent output buffers. Sharing the
    // retained QVector would trigger detach/copies on the render thread.
    result.frames.reserve(pending.frames.size() - m_diagnostics->framesRead);
    while (m_diagnostics->framesRead < pending.frames.size())
        result.frames.push_back(pending.frames[m_diagnostics->framesRead++]);
    result.submissions.reserve(pending.submissions.size() - m_diagnostics->submissionsRead);
    while (m_diagnostics->submissionsRead < pending.submissions.size())
        result.submissions.push_back(pending.submissions[m_diagnostics->submissionsRead++]);
    result.placements.reserve(pending.placements.size() - m_diagnostics->placementsRead);
    while (m_diagnostics->placementsRead < pending.placements.size())
        result.placements.push_back(pending.placements[m_diagnostics->placementsRead++]);
    return result;
}

void DanmakuRenderNodeItem::configureAtlasDiagnostics(bool traceResidency, bool tryJointRepack, bool placementPolicy,
                                                      int placementPageLimit) {
    Q_ASSERT(m_diagnostics && !m_diagnostics->residency);
    if (traceResidency)
        m_diagnostics->residency = std::make_unique<DanmakuAtlasResidencyTrace>();
    m_diagnostics->tryJointRepack = tryJointRepack;
    m_diagnostics->placementPolicy = placementPolicy;
    m_diagnostics->placementPageLimit = std::clamp(placementPageLimit, 1, kMaxAtlasPages);
}

#ifdef NICONEON_ATLAS_REASON_QA
void DanmakuRenderNodeItem::enableAtlasRejectionDiagnostics(bool freeRectangles, bool backingDelta,
                                                           bool backingRowCopy, bool backingFootprint) {
    Q_ASSERT(m_diagnostics && m_diagnostics->placementPolicy);
    m_diagnostics->traceRejections = true;
    m_diagnostics->freeRectanglePlacement = freeRectangles;
    m_diagnostics->backingDelta = backingDelta;
    m_diagnostics->backingRowCopy = backingDelta && backingRowCopy;
    m_diagnostics->backingFootprint = backingDelta && backingFootprint;
}

void DanmakuRenderNodeItem::enableBackingReplayPageReadback() {
    Q_ASSERT(m_diagnostics);
    m_diagnostics->backingReplayPageReadback = true;
}

void DanmakuRenderNodeItem::setAtlasBackingReplayFrame(DanmakuRenderFrameConstPtr frame,
                                                      QVector<DanmakuSpriteUpload> uploads) {
    Q_ASSERT(!m_controller && m_diagnostics && m_diagnostics->placementPolicy);
    m_diagnostics->backingReplay = true;
    m_replayFrame = std::move(frame);
    m_replayUploads = std::move(uploads);
    update();
}
#endif

DanmakuAtlasInteractionUpdate DanmakuRenderNodeItem::takeAtlasPlacementInteraction() {
    if (!m_diagnostics || !m_diagnostics->mutex.tryLock())
        return {};
    const auto unlock = qScopeGuard([&] { m_diagnostics->mutex.unlock(); });
    return std::exchange(m_diagnostics->placementInteraction, {});
}

DanmakuAtlasResidencyTrace::Result
DanmakuRenderNodeItem::finishAtlasResidencyTrace(DanmakuRenderDiagnosticsBatch *batch) {
    QMutexLocker locker(&m_diagnostics->residencyMutex);
    if (batch)
        *batch = takeRenderDiagnostics();
    return m_diagnostics->residency->finish();
}

DanmakuController *DanmakuRenderNodeItem::controller() const {
    return m_controller.data();
}

void DanmakuRenderNodeItem::setController(DanmakuController *controller) {
    if (m_controller == controller) {
        return;
    }

    if (m_controller) {
        disconnect(m_controller, &DanmakuController::renderSnapshotChanged, this,
                   &DanmakuRenderNodeItem::handleControllerRenderSnapshotChanged);
    }

    m_controller = controller;
    m_pendingPresentedFrame.store(false, std::memory_order_release);

    if (m_controller) {
        connect(m_controller, &DanmakuController::renderSnapshotChanged, this,
                &DanmakuRenderNodeItem::handleControllerRenderSnapshotChanged, Qt::QueuedConnection);
        if (window()) {
            const qreal dpr = std::max(window()->effectiveDevicePixelRatio(), 1.0);
            m_controller->setRenderDevicePixelRatio(dpr);
            m_lastRenderDevicePixelRatio = dpr;
        }
    }

    emit controllerChanged();
    update();
}

QSGNode *DanmakuRenderNodeItem::updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *updatePaintNodeData) {
    Q_UNUSED(updatePaintNodeData)

    auto *node = static_cast<DanmakuRenderNode *>(oldNode);
    if (!node) {
        node = new DanmakuRenderNode(m_diagnostics);
    }

    const int itemWidth = static_cast<int>(std::ceil(width()));
    const int itemHeight = static_cast<int>(std::ceil(height()));
    const qreal devicePixelRatio = window() ? std::max(window()->effectiveDevicePixelRatio(), 1.0) : 1.0;
    if (m_controller && !qFuzzyCompare(m_lastRenderDevicePixelRatio, devicePixelRatio)) {
        m_lastRenderDevicePixelRatio = devicePixelRatio;
        QMetaObject::invokeMethod(
            m_controller,
            [controller = QPointer<DanmakuController>(m_controller), devicePixelRatio]() {
                if (controller) {
                    controller->setRenderDevicePixelRatio(devicePixelRatio);
                }
            },
            Qt::QueuedConnection);
    }
    if (itemWidth <= 0 || itemHeight <= 0 || !window()) {
        m_pendingPresentedFrame.store(false, std::memory_order_release);
        node->setFrame({}, {}, QSize(1, 1), 1.0, rendererBackendFromEnv());
        return node;
    }

    QVector<DanmakuSpriteUpload> uploads;
    DanmakuRenderFrameConstPtr snapshot;
#ifdef NICONEON_ATLAS_REASON_QA
    if (m_replayFrame) {
        snapshot = m_replayFrame;
        uploads = std::exchange(m_replayUploads, {});
    } else
#endif
    if (m_controller) {
        snapshot = m_controller->renderSnapshot();
        uploads = m_controller->takePendingSpriteUploads();
    }
    m_pendingPresentedFrame.store(snapshot && !snapshot->instances.isEmpty(), std::memory_order_release);
    node->setFrame(snapshot, uploads, QSize(itemWidth, itemHeight), devicePixelRatio, rendererBackendFromEnv());
    return node;
}

void DanmakuRenderNodeItem::handleControllerRenderSnapshotChanged() {
    update();
}

void DanmakuRenderNodeItem::handleWindowChanged(QQuickWindow *window) {
    if (m_frameSwappedConnection) {
        disconnect(m_frameSwappedConnection);
        m_frameSwappedConnection = {};
    }
    m_pendingPresentedFrame.store(false, std::memory_order_release);
    if (!window) {
        return;
    }
    if (m_controller) {
        const qreal dpr = std::max(window->effectiveDevicePixelRatio(), 1.0);
        m_controller->setRenderDevicePixelRatio(dpr);
        m_lastRenderDevicePixelRatio = dpr;
    }
    m_frameSwappedConnection = connect(window, &QQuickWindow::frameSwapped, this,
                                       &DanmakuRenderNodeItem::handleWindowFrameSwapped, Qt::DirectConnection);
}

void DanmakuRenderNodeItem::handleWindowFrameSwapped() {
    if (!m_pendingPresentedFrame.exchange(false, std::memory_order_acq_rel)) {
        return;
    }
    const QPointer<DanmakuController> controller = m_controller;
    if (!controller) {
        return;
    }
    const qint64 presentedAtMs = QDateTime::currentMSecsSinceEpoch();
    QMetaObject::invokeMethod(
        this,
        [controller, presentedAtMs]() {
            if (controller) {
                controller->recordPresentedCommentFrame(presentedAtMs);
            }
        },
        Qt::QueuedConnection);
}
