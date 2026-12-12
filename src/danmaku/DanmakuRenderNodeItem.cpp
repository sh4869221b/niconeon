#include "danmaku/DanmakuRenderNodeItem.hpp"

#include "danmaku/DanmakuAtlasPacker.hpp"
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
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <utility>

struct DanmakuRenderDiagnosticsState {
    QMutex mutex;
    DanmakuRenderDiagnosticsBatch pending;
    qsizetype framesRead = 0;
    qsizetype submissionsRead = 0;
    // Render-thread-only identity index survives scene graph node recreation.
    QSet<QString> submittedIds;
    QMutex residencyMutex;
    std::unique_ptr<DanmakuAtlasResidencyTrace> residency;
    bool tryJointRepack = false;
    bool forceAtlasVerticesForReplay = false;
    bool rejectAtlasResourcesForReplay = false;
    int arrayLayerBudgetForReplay = 0;
    int arrayRejectUploadLayerForReplay = -1;
    int samplerUnitLimitForReplay = 0;
    std::function<void(bool)> checkTextureStateForReplay;
    DanmakuRenderNodeItem::AtlasQaMode atlasQaMode = DanmakuRenderNodeItem::AtlasQaMode::Control;

    DanmakuRenderDiagnosticsState() {
        pending.enabled = true;
        pending.frames.reserve(DanmakuRenderDiagnosticsBatch::FrameCapacity);
        pending.submissions.reserve(DanmakuRenderDiagnosticsBatch::SubmissionCapacity);
        submittedIds.reserve(DanmakuRenderDiagnosticsBatch::SubmissionCapacity);
    }
};

namespace {
constexpr int kAtlasPagePixelSize = 2048;
constexpr int kDefaultAtlasPages = 8;
constexpr int kMaxAtlasPages = 12; // QA draw timestamps and receipt mask storage, never a default.
constexpr qint64 kPerfLogWindowMs = 2000;
using DiagnosticClock = std::chrono::steady_clock;
qint64 diagnosticNowNs() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(DiagnosticClock::now().time_since_epoch()).count();
}
qint64 diagnosticElapsedNs(DiagnosticClock::time_point started) {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(DiagnosticClock::now() - started).count();
}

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
          m_frameVbo(QOpenGLBuffer::VertexBuffer), m_arrayLayerVbo(QOpenGLBuffer::VertexBuffer),
          m_diagnostics(std::move(diagnostics)) {}

    ~DanmakuRenderNode() override {
        releaseResources();
    }

    void setFrame(const DanmakuRenderFrameConstPtr &frame, const QVector<DanmakuSpriteUpload> &uploads,
                  const QSize &itemSize, qreal devicePixelRatio, DanmakuRendererBackend backend, qint64 handedAt = 0) {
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
        m_atlasVerticesPrepared = false;
        m_orderedRuns.clear();
        const QVector<DanmakuRenderInstance> &instances = currentInstances();
        ++m_frameSequence;
        ++m_perfFrameCount;
        m_perfInstanceTotal += instances.size();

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
            if (handedAt && !record.image.isNull()) {
                record.mailboxAt = upload.diagnosticMailboxAtNs;
                record.handedAt = handedAt;
                record.receivedAt = diagnosticNowNs();
            }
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
            if (hasPendingResidency) {
                const auto residencyStarted = m_diagnostics ? DiagnosticClock::now() : DiagnosticClock::time_point{};
                ensureActiveSpritesResident();
                if (m_diagnostics)
                    m_frameDiagnostics.residencyNs += diagnosticElapsedNs(residencyStarted);
            }
            observeStageSync(instances, true);
            if (m_atlasInstancingUnsupported || (m_diagnostics && m_diagnostics->forceAtlasVerticesForReplay)) {
                buildAtlasVertices();
                clearPageInstanceBuffers();
            } else {
                buildAtlasInstances();
                clearPageVertexBuffers();
            }
        } else {
            observeStageSync(instances, false);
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
        std::array<qint64, kMaxAtlasPages> stageDrawTimes{};
        m_orderedRunDrawTimes.clear();
        const auto diagnosticsGuard = qScopeGuard([&] {
            if (m_diagnostics)
                publishDiagnostics(renderStarted, submittedPages, submittedFrameImage, stageDrawTimes);
        });
        if (m_itemSize.width() <= 0 || m_itemSize.height() <= 0) {
            return;
        }
        auto *ctx = QOpenGLContext::currentContext();
        if (!ctx) {
            return;
        }
        ensureGlFunctionsInitialized(ctx);
        if (auto *trace = stageTrace(); trace && !m_stageGlDescribed) {
            const auto stringFor = [&](GLenum name) {
                return QString::fromLatin1(reinterpret_cast<const char *>(glGetString(name)));
            };
            QMutexLocker locker(&m_diagnostics->residencyMutex);
            trace->describeGl(stringFor(GL_VENDOR), stringFor(GL_RENDERER), stringFor(GL_VERSION));
            m_stageGlDescribed = true;
        }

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
        // Keep this guard alive across a transition to frame_image and
        // subsequent passes there. Qt may have left an unpack PBO bound.
        const auto version = ctx->format().version();
        const bool guard = wantsSingleDraw() && version >= (ctx->isOpenGLES() ? qMakePair(3, 0) : qMakePair(3, 3));
        const bool probe = guard && bool(m_diagnostics->checkTextureStateForReplay);
        if (probe)
            m_diagnostics->checkTextureStateForReplay(true);
        if (guard && wantsSamplers() && (!m_samplerUnitLimit || m_arrayContext != ctx)) {
            GLint fragment = 0, combined = 0;
            glGetIntegerv(GL_MAX_TEXTURE_IMAGE_UNITS, &fragment);
            glGetIntegerv(GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS, &combined);
            m_samplerUnitLimit = std::min(fragment, combined);
            if (m_diagnostics->samplerUnitLimitForReplay)
                m_samplerUnitLimit = std::min(m_samplerUnitLimit, m_diagnostics->samplerUnitLimitForReplay);
        }
        const bool canBindPages = wantsSamplers() && !m_arrayFailure && m_samplerUnitLimit >= atlasPageLimit();
        const int units = !guard ? 0 : canBindPages ? std::max(1, int(m_atlasPages.size())) : 1;
        std::array<GLint, kMaxAtlasPages> textures{}, samplers{};
        GLint activeUnit = 0, previousPbo = 0;
        constexpr std::array<GLenum, 6> unpack{GL_UNPACK_ALIGNMENT,   GL_UNPACK_ROW_LENGTH,   GL_UNPACK_SKIP_ROWS,
                                               GL_UNPACK_SKIP_PIXELS, GL_UNPACK_IMAGE_HEIGHT, GL_UNPACK_SKIP_IMAGES};
        std::array<GLint, unpack.size()> unpackState{};
        if (guard) {
            glGetIntegerv(GL_ACTIVE_TEXTURE, &activeUnit);
            for (int unit = units - 1; unit >= 0; --unit) {
                glActiveTexture(GL_TEXTURE0 + unit);
                glGetIntegerv(GL_TEXTURE_BINDING_2D, &textures[unit]);
                glGetIntegerv(GL_SAMPLER_BINDING, &samplers[unit]);
                glBindSampler(unit, 0);
            }
            glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &previousPbo);
            glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
            for (unsigned i = 0; i < unpack.size(); ++i) {
                glGetIntegerv(unpack[i], &unpackState[i]);
                glPixelStorei(unpack[i], i == 0 ? 1 : 0);
            }
        }
        const auto restore = qScopeGuard([&] {
            if (!guard)
                return;
            for (int unit = 0; unit < units; ++unit) {
                glActiveTexture(GL_TEXTURE0 + unit);
                glBindTexture(GL_TEXTURE_2D, GLuint(textures[unit]));
                glBindSampler(unit, GLuint(samplers[unit]));
            }
            glActiveTexture(GLenum(activeUnit));
            for (unsigned i = 0; i < unpack.size(); ++i)
                glPixelStorei(unpack[i], unpackState[i]);
            glBindBuffer(GL_PIXEL_UNPACK_BUFFER, GLuint(previousPbo));
            if (probe)
                m_diagnostics->checkTextureStateForReplay(false);
        });
        if (backendForRender == DanmakuRendererBackend::Atlas) {
            const bool useInstancing = !m_atlasInstancingUnsupported &&
                                       !(m_diagnostics && m_diagnostics->forceAtlasVerticesForReplay) &&
                                       supportsAtlasInstancing(ctx);
            if (useInstancing) {
                const bool ready =
                    !(m_diagnostics && m_diagnostics->rejectAtlasResourcesForReplay) && ensureAtlasGlResources();
                const bool array =
                    ready && wantsSingleDraw() && !m_orderedInstances.isEmpty() && prepareAtlasArray(ctx);
                const bool idleArray = wantsSingleDraw() && !m_arrayFailure && m_orderedInstances.isEmpty();
                if (!ready || (!array && !idleArray && !updateAtlasTextures()) || !m_atlasProgram) {
                    activateFrameImageFallback(QStringLiteral("atlas_gl_resources_unavailable"));
                    backendForRender = m_runtimeBackend;
                } else {
                    auto *program = array ? m_atlasArrayProgram.get() : m_atlasProgram;
                    program->bind();
                    program->setUniformValue(array ? m_arrayMatrixLoc : m_atlasMatrixLoc, mvp);
                    if (!array || !wantsSamplers())
                        program->setUniformValue(array ? m_arraySamplerLoc : m_atlasTextureLoc, 0);

                    m_quadVbo.bind();
                    program->enableAttributeArray(m_atlasLocalPositionLoc);
                    program->enableAttributeArray(m_atlasLocalUvLoc);
                    program->setAttributeBuffer(m_atlasLocalPositionLoc, GL_FLOAT, offsetof(QuadVertex, x), 2,
                                                sizeof(QuadVertex));
                    program->setAttributeBuffer(m_atlasLocalUvLoc, GL_FLOAT, offsetof(QuadVertex, u), 2,
                                                sizeof(QuadVertex));

                    m_instanceVbo.bind();
                    program->enableAttributeArray(m_atlasRectLoc);
                    program->enableAttributeArray(m_atlasUvRectLoc);
                    program->enableAttributeArray(m_atlasColorLoc);
                    const auto instanceAttributes = [&](int first) {
                        const int base = first * int(sizeof(InstanceData));
                        program->setAttributeBuffer(m_atlasRectLoc, GL_FLOAT, base + offsetof(InstanceData, x), 4,
                                                    sizeof(InstanceData));
                        program->setAttributeBuffer(m_atlasUvRectLoc, GL_FLOAT, base + offsetof(InstanceData, u0), 4,
                                                    sizeof(InstanceData));
                        program->setAttributeBuffer(m_atlasColorLoc, GL_FLOAT, base + offsetof(InstanceData, r), 4,
                                                    sizeof(InstanceData));
                    };
                    glVertexAttribDivisor(static_cast<GLuint>(m_atlasRectLoc), 1);
                    glVertexAttribDivisor(static_cast<GLuint>(m_atlasUvRectLoc), 1);
                    glVertexAttribDivisor(static_cast<GLuint>(m_atlasColorLoc), 1);

                    if (array) {
                        instanceAttributes(0);
                        drawCallsThisFrame += submitAtlasArray(*program, submittedPages, stageDrawTimes);
                    } else {
                        if (!preserveAtlasOrder())
                            instanceAttributes(0);
                        drawCallsThisFrame +=
                            submitAtlasBatches(m_instanceVbo, m_pageInstances, m_orderedInstances, submittedPages,
                                               stageDrawTimes, 1, [&](int first, int count) {
                                                   if (preserveAtlasOrder())
                                                       instanceAttributes(first);
                                                   glDrawArraysInstanced(GL_TRIANGLES, 0, 6, count);
                                               });
                    }

                    if (m_diagnostics)
                        m_frameDiagnostics.atlasInstancedDrawCalls = drawCallsThisFrame;
                    glVertexAttribDivisor(static_cast<GLuint>(m_atlasRectLoc), 0);
                    glVertexAttribDivisor(static_cast<GLuint>(m_atlasUvRectLoc), 0);
                    glVertexAttribDivisor(static_cast<GLuint>(m_atlasColorLoc), 0);
                    program->disableAttributeArray(m_atlasLocalPositionLoc);
                    program->disableAttributeArray(m_atlasLocalUvLoc);
                    program->disableAttributeArray(m_atlasRectLoc);
                    program->disableAttributeArray(m_atlasUvRectLoc);
                    program->disableAttributeArray(m_atlasColorLoc);
                    m_instanceVbo.release();
                    m_quadVbo.release();
                    program->release();
                }
            } else {
                if (wantsSingleDraw() && !m_arrayFailure)
                    disableAtlasArray(1);
                if (!(m_diagnostics && m_diagnostics->forceAtlasVerticesForReplay))
                    activateAtlasVertexFallback(QStringLiteral("instancing_unavailable"));
                if (!m_atlasVerticesPrepared) {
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

                    drawCallsThisFrame += submitAtlasBatches(
                        m_frameVbo, m_pageVertices, m_orderedVertices, submittedPages, stageDrawTimes, 6,
                        [&](int first, int count) { glDrawArrays(GL_TRIANGLES, first, count); });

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
        if (m_diagnostics) {
            m_frameDiagnostics.atlasOrderPreserved =
                backendForRender == DanmakuRendererBackend::Atlas && preserveAtlasOrder();
            if (wantsSamplers()) {
                m_frameDiagnostics.atlasSamplerUnits = m_samplerPages;
                m_frameDiagnostics.atlasSamplerUnitLimit = m_samplerUnitLimit;
            }
            m_frameDiagnostics.atlasArrayLayers = m_arrayLayers;
            m_frameDiagnostics.atlasArrayFailure = m_arrayFailure;
            m_frameDiagnostics.atlasArrayGlError = m_arrayGlError;
            m_frameDiagnostics.atlasArrayStorageBytes = quint64(m_arrayLayers) * kArrayLayerBytes;
            m_frameDiagnostics.orderedGeometryCapacityBytes =
                quint64(m_orderedInstances.capacity()) * sizeof(InstanceData) +
                quint64(m_orderedVertices.capacity()) * sizeof(Vertex) +
                quint64(m_orderedRuns.capacity()) * sizeof(AtlasRun) +
                quint64(m_orderedRunDrawTimes.capacity()) * sizeof(qint64) +
                quint64(m_orderedLayers.capacity()) * sizeof(float);
        }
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

    struct AtlasRun {
        int page = -1;
        int first = 0;
        int count = 0;
    };

    template <class Geometry, class Draw>
    int submitAtlasBatches(QOpenGLBuffer &buffer, const QVector<QVector<Geometry>> &byPage,
                           const QVector<Geometry> &ordered, QVector<bool> &submittedPages,
                           std::array<qint64, kMaxAtlasPages> &stageDrawTimes, int elementsPerQuad, Draw draw) {
        int draws = 0;
        const auto upload = [&](const QVector<Geometry> &elements) {
            const int bytes = int(elements.size() * sizeof(Geometry));
            buffer.allocate(elements.constData(), bytes);
            if (m_diagnostics)
                m_frameDiagnostics.geometryUploadBytes += bytes;
        };
        const auto submit = [&](int pageIndex, int first, int count, int orderIndex = -1) {
            auto *texture = m_atlasPages[pageIndex].texture;
            if (!texture || !count)
                return;
            texture->bind(0);
            draw(first, count);
            if (stageTrace()) {
                const auto at = diagnosticNowNs();
                stageDrawTimes[pageIndex] = at;
                if (orderIndex >= 0)
                    m_orderedRunDrawTimes[orderIndex] = at;
            }
            if (m_diagnostics) {
                submittedPages[pageIndex] = true;
                m_frameDiagnostics.submittedQuads += count / elementsPerQuad;
            }
            texture->release();
            ++draws;
        };
        if (preserveAtlasOrder()) {
            if (!ordered.isEmpty())
                upload(ordered);
            if (stageTrace())
                m_orderedRunDrawTimes.fill(0, m_orderedRuns.size());
            for (int index = 0; index < m_orderedRuns.size(); ++index) {
                const auto &run = m_orderedRuns[index];
                submit(run.page, run.first, run.count, index);
            }
        } else {
            for (int page = 0; page < byPage.size(); ++page) {
                if (byPage[page].isEmpty() || !m_atlasPages[page].texture)
                    continue;
                upload(byPage[page]);
                submit(page, 0, int(byPage[page].size()));
            }
        }
        return draws;
    }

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
        qint64 mailboxAt = 0;
        qint64 handedAt = 0;
        qint64 receivedAt = 0;
    };

    struct AtlasPage {
        DanmakuAtlasPacker packer;
        QImage image;
        QOpenGLTexture *texture = nullptr;
        bool textureDirty = true;
        bool arrayDirty = true;
        QSet<quint64> residents;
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
        // A desktop Qt build can also create ES contexts. Its optional pixel
        // transfer wrapper queries desktop-only UNPACK_LSB_FIRST on ES. This
        // guarded path already selected tightly packed RGBA with no unpack PBO.
        const bool packedEs = wantsSingleDraw() && m_glContext->isOpenGLES() &&
                              m_glContext->format().majorVersion() >= 3 && image.bytesPerLine() == image.width() * 4;
        texture->setData(QOpenGLTexture::RGBA, QOpenGLTexture::UInt8, image.constBits(), packedEs ? nullptr : &options);
        if (m_diagnostics) {
            m_frameDiagnostics.glUploadNs += diagnosticElapsedNs(uploadStarted);
            m_frameDiagnostics.glUploadBytes += quint64(image.width()) * image.height() * 4;
            ++m_frameDiagnostics.glUploadCount;
        }
        return true;
    }

    static constexpr quint64 kArrayLayerBytes = quint64(kAtlasPagePixelSize) * kAtlasPagePixelSize * 4;
    static constexpr int kArrayLayerLocation = 5;

    void releaseAtlasArray() {
        if (m_arrayTexture && m_arrayContext == QOpenGLContext::currentContext())
            glDeleteTextures(1, &m_arrayTexture);
        m_arrayTexture = 0;
        m_arrayLayers = 0;
        m_samplerPages = 0;
        m_atlasArrayProgram.reset();
        if (m_arrayLayerVbo.isCreated())
            m_arrayLayerVbo.destroy();
        m_arrayContext = nullptr;
    }

    bool disableAtlasArray(int reason, GLenum error = GL_NO_ERROR) {
        releaseAtlasArray();
        m_arrayFailure = reason;
        m_arrayGlError = error;
        return false;
    }

    bool ensureArrayProgram(bool es) {
        if (m_atlasArrayProgram)
            return true;
        const QByteArray prefix =
            es ? "#version 300 es\nprecision mediump float;\nprecision highp int;\nprecision lowp sampler2DArray;\n"
               : "#version 330 core\n";
        const QByteArray vertex = prefix + R"(
            layout(location = 0) in vec2 a_localPos;
            layout(location = 1) in vec2 a_localUv;
            layout(location = 2) in vec4 a_instanceRect;
            layout(location = 3) in vec4 a_instanceUvRect;
            layout(location = 4) in vec4 a_instanceColor;
            layout(location = 5) in float a_layer;
            uniform mat4 u_matrix;
            out vec2 v_uv;
            out vec4 v_color;
            flat out int v_layer;
            void main() {
                vec2 position = a_instanceRect.xy + (a_localPos * a_instanceRect.zw);
                v_uv = mix(a_instanceUvRect.xy, a_instanceUvRect.zw, a_localUv);
                v_color = a_instanceColor;
                v_layer = int(a_layer);
                gl_Position = u_matrix * vec4(position, 0.0, 1.0);
            }
        )";
        QByteArray fragment = prefix + R"(
            in vec2 v_uv;
            in vec4 v_color;
            flat in int v_layer;
            uniform sampler2DArray u_texture;
            out vec4 fragColor;
            void main() {
                vec4 tex = texture(u_texture, vec3(v_uv, float(v_layer)));
                if (tex.a == 0.0) discard;
                vec3 rgb = all(equal(v_color.rgb, vec3(1.0))) ? tex.rgb : v_color.rgb * tex.a;
                fragColor = vec4(rgb * v_color.a, tex.a * v_color.a);
            }
        )";
        if (wantsSamplers()) {
            // These are separate, statically named uniforms. Sampling occurs
            // in non-uniform control flow, so never use implicit derivatives.
            QByteArray uniforms;
            QByteArray select = "vec4 tex; switch (v_layer) {";
            for (int page = 0; page < atlasPageLimit(); ++page) {
                const auto index = QByteArray::number(page);
                uniforms += "uniform sampler2D u_page" + index + ";\n";
                select += "case " + index + ": tex = textureLod(u_page" + index + ", v_uv, 0.0); break;\n";
            }
            select += "default: discard; }";
            fragment.replace("uniform sampler2DArray u_texture;", uniforms);
            fragment.replace("vec4 tex = texture(u_texture, vec3(v_uv, float(v_layer)));", select);
        }
        auto program = std::make_unique<QOpenGLShaderProgram>();
        if (!program->addShaderFromSourceCode(QOpenGLShader::Vertex, vertex) ||
            !program->addShaderFromSourceCode(QOpenGLShader::Fragment, fragment) || !program->link())
            return false;
        m_arrayMatrixLoc = program->uniformLocation("u_matrix");
        if (wantsSamplers()) {
            for (int page = 0; page < atlasPageLimit(); ++page) {
                const auto name = QByteArray("u_page") + QByteArray::number(page);
                m_pageLoc[page] = program->uniformLocation(name.constData());
                if (m_pageLoc[page] < 0)
                    return false;
            }
        } else {
            m_arraySamplerLoc = program->uniformLocation("u_texture");
        }
        m_atlasArrayProgram = std::move(program);
        if (!m_arrayLayerVbo.create())
            return false;
        m_arrayLayerVbo.setUsagePattern(QOpenGLBuffer::DynamicDraw);
        return true;
    }

    bool prepareAtlasArray(QOpenGLContext *ctx) {
        if (!updateAtlasArrayTextures(ctx))
            return false;
        if (!m_atlasArrayProgram->bind() || !m_instanceVbo.bind())
            return disableAtlasArray(3);
        m_atlasArrayProgram->release();
        const int instanceBytes = int(m_orderedInstances.size() * sizeof(InstanceData));
        m_instanceVbo.allocate(m_orderedInstances.constData(), instanceBytes);
        m_frameDiagnostics.geometryUploadBytes += instanceBytes;
        if (!m_arrayLayerVbo.bind())
            return disableAtlasArray(3);
        const int layerBytes = int(m_orderedLayers.size() * sizeof(float));
        m_arrayLayerVbo.allocate(m_orderedLayers.constData(), layerBytes);
        m_frameDiagnostics.geometryUploadBytes += layerBytes;
        m_arrayLayerVbo.release();
        if (const GLenum error = glGetError(); error != GL_NO_ERROR)
            return disableAtlasArray(4, error);
        return true;
    }

    bool updateNamedSamplers(QOpenGLContext *ctx) {
        if (!m_atlasArrayProgram) {
            GLint size = 0;
            glGetIntegerv(GL_MAX_TEXTURE_SIZE, &size);
            if (m_samplerUnitLimit < atlasPageLimit() || size < kAtlasPagePixelSize)
                return disableAtlasArray(7);
            if (!ensureArrayProgram(ctx->isOpenGLES()))
                return disableAtlasArray(3);
        }
        if (m_samplerPages != m_atlasPages.size()) {
            if (!m_atlasArrayProgram->bind())
                return disableAtlasArray(3);
            // Inactive uniforms alias the complete texture on unit zero.
            for (int page = 0; page < atlasPageLimit(); ++page)
                glUniform1i(m_pageLoc[page], page < m_atlasPages.size() ? page : 0);
            m_atlasArrayProgram->release();
        }
        for (int i = 0; i < m_atlasPages.size(); ++i) {
            auto &page = m_atlasPages[i];
            if (!page.textureDirty && page.texture)
                continue;
            if (i == m_diagnostics->arrayRejectUploadLayerForReplay)
                return disableAtlasArray(5);
            const bool ready = updateTextureFromImage(page.texture, page.image);
            const GLenum error = glGetError();
            if (!ready || error != GL_NO_ERROR || !page.texture || !page.texture->isStorageAllocated()) {
                delete page.texture;
                page.texture = nullptr;
                page.textureDirty = true;
                return disableAtlasArray(4, error);
            }
            ++m_frameDiagnostics.atlasSamplerUploads;
            ++m_frameDiagnostics.atlasPagesUploaded;
            page.textureDirty = false;
        }
        m_samplerPages = int(m_atlasPages.size());
        return true;
    }

    bool updateAtlasArrayTextures(QOpenGLContext *ctx) {
        if (m_arrayFailure) {
            if (m_arrayTexture || m_atlasArrayProgram)
                releaseAtlasArray();
            return false;
        }
        const auto [major, minor] = ctx->format().version();
        if (major < 3 || (!ctx->isOpenGLES() && major == 3 && minor < 3) ||
            m_orderedLayers.size() != m_orderedInstances.size())
            return disableAtlasArray(1);
        if (m_arrayContext != ctx) {
            releaseAtlasArray();
            m_arrayContext = ctx;
        }

        if (wantsSamplers())
            return updateNamedSamplers(ctx);
        const bool grow = m_atlasPages.size() > m_arrayLayers;
        int capacity = m_arrayLayers;
        if (grow) {
            GLint layers = 0, size = 0;
            glGetIntegerv(GL_MAX_ARRAY_TEXTURE_LAYERS, &layers);
            glGetIntegerv(GL_MAX_TEXTURE_SIZE, &size);
            layers = std::min(layers, atlasPageLimit());
            if (layers < m_atlasPages.size() || size < kAtlasPagePixelSize)
                return disableAtlasArray(1);
            if (preallocatedArray() && layers < atlasPageLimit())
                return disableAtlasArray(1);
            capacity = preallocatedArray() ? atlasPageLimit() : 1;
            while (capacity < m_atlasPages.size())
                capacity = std::min(capacity * 2, int(layers));
            if (m_diagnostics->arrayLayerBudgetForReplay && capacity > m_diagnostics->arrayLayerBudgetForReplay)
                return disableAtlasArray(2);
        }
        if (!ensureArrayProgram(ctx->isOpenGLES()))
            return disableAtlasArray(3);
        if (!grow && std::none_of(m_atlasPages.cbegin(), m_atlasPages.cend(),
                                  [](const AtlasPage &page) { return page.arrayDirty; }))
            return true;

        GLint previous = 0;
        glGetIntegerv(GL_TEXTURE_BINDING_2D_ARRAY, &previous);
        const auto restore = qScopeGuard([&] { glBindTexture(GL_TEXTURE_2D_ARRAY, GLuint(previous)); });
        const auto fail = [&](int reason, GLenum error = GL_NO_ERROR) {
            if (GLuint(previous) == m_arrayTexture)
                previous = 0;
            return disableAtlasArray(reason, error);
        };
        if (const GLenum error = glGetError(); error != GL_NO_ERROR)
            return fail(4, error);

        if (grow) {
            // Discard the old GL name first. CPU backing holds the canonical
            // pixels. No second atlas is intentionally kept during growth.
            if (GLuint(previous) == m_arrayTexture)
                previous = 0;
            if (m_arrayTexture)
                glDeleteTextures(1, &m_arrayTexture);
            m_arrayTexture = 0;
            m_arrayLayers = 0;
            const auto started = DiagnosticClock::now();
            glGenTextures(1, &m_arrayTexture);
            if (const GLenum error = glGetError(); error != GL_NO_ERROR || !m_arrayTexture)
                return fail(4, error);
            glBindTexture(GL_TEXTURE_2D_ARRAY, m_arrayTexture);
            glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_RGBA8, kAtlasPagePixelSize, kAtlasPagePixelSize, capacity, 0,
                         GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
            if (const GLenum error = glGetError(); error != GL_NO_ERROR)
                return fail(4, error);
            m_arrayLayers = capacity;
            m_frameDiagnostics.glAllocationNs += diagnosticElapsedNs(started);
            m_frameDiagnostics.glAllocationBytes += quint64(capacity) * kArrayLayerBytes;
            ++m_frameDiagnostics.glAllocationCount;
        } else {
            glBindTexture(GL_TEXTURE_2D_ARRAY, m_arrayTexture);
        }
        for (int index = 0; index < m_atlasPages.size(); ++index) {
            auto &page = m_atlasPages[index];
            if (!grow && !page.arrayDirty)
                continue;
            if (index == m_diagnostics->arrayRejectUploadLayerForReplay)
                return fail(5);
            if (page.image.isNull() || page.image.bytesPerLine() != kAtlasPagePixelSize * 4)
                return fail(3);
            const auto started = DiagnosticClock::now();
            glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, index, kAtlasPagePixelSize, kAtlasPagePixelSize, 1, GL_RGBA,
                            GL_UNSIGNED_BYTE, page.image.constBits());
            if (const GLenum error = glGetError(); error != GL_NO_ERROR)
                return fail(4, error);
            page.arrayDirty = false;
            m_frameDiagnostics.glUploadNs += diagnosticElapsedNs(started);
            m_frameDiagnostics.glUploadBytes += kArrayLayerBytes;
            ++m_frameDiagnostics.glUploadCount;
            ++m_frameDiagnostics.atlasPagesUploaded;
            ++m_frameDiagnostics.atlasArrayUploadedLayers;
        }
        return true;
    }

    int submitAtlasArray(QOpenGLShaderProgram &program, QVector<bool> &submittedPages,
                         std::array<qint64, kMaxAtlasPages> &stageDrawTimes) {
        const auto count = int(m_orderedInstances.size());
        m_arrayLayerVbo.bind();
        program.enableAttributeArray(kArrayLayerLocation);
        program.setAttributeBuffer(kArrayLayerLocation, GL_FLOAT, 0, 1, sizeof(float));
        glVertexAttribDivisor(kArrayLayerLocation, 1);
        GLint previous = 0;
        if (wantsSamplers()) {
            for (int unit = 0; unit < m_samplerPages; ++unit) {
                glActiveTexture(GL_TEXTURE0 + unit);
                glBindTexture(GL_TEXTURE_2D, m_atlasPages[unit].texture->textureId());
            }
        } else {
            glGetIntegerv(GL_TEXTURE_BINDING_2D_ARRAY, &previous);
            glBindTexture(GL_TEXTURE_2D_ARRAY, m_arrayTexture);
        }
        glDrawArraysInstanced(GL_TRIANGLES, 0, 6, count);
        const auto error = glGetError();
        if (error == GL_NO_ERROR && stageTrace()) {
            const auto at = diagnosticNowNs();
            stageDrawTimes.fill(at);
            m_orderedRunDrawTimes.fill(at, m_orderedRuns.size());
        }
        if (error == GL_NO_ERROR) {
            for (const auto &run : std::as_const(m_orderedRuns))
                submittedPages[run.page] = true;
            m_frameDiagnostics.submittedQuads += count;
            if (wantsSamplers())
                m_frameDiagnostics.atlasSamplerDrawCalls = 1;
            else
                m_frameDiagnostics.atlasArrayDrawCalls = 1;
        }
        if (!wantsSamplers())
            glBindTexture(GL_TEXTURE_2D_ARRAY, GLuint(previous));
        glVertexAttribDivisor(kArrayLayerLocation, 0);
        program.disableAttributeArray(kArrayLayerLocation);
        m_arrayLayerVbo.release();
        // Never draw a second overlay after attempting a draw, even on driver
        // error. Keep the failure visible and fall back on the next pass.
        if (error != GL_NO_ERROR) {
            m_arrayFailure = 6;
            m_arrayGlError = error;
            return 0;
        }
        return 1;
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
        return m_frameSnapshot ? m_frameSnapshot->instances : emptyInstances;
    }

    void clearPageInstanceBuffers() {
        m_orderedInstances.clear();
        m_orderedLayers.clear();
        for (QVector<InstanceData> &instances : m_pageInstances) {
            instances.clear();
        }
    }

    void clearPageVertexBuffers() {
        m_orderedVertices.clear();
        for (QVector<Vertex> &vertices : m_pageVertices) {
            vertices.clear();
        }
    }

    bool wantsSamplers() const {
        using Mode = DanmakuRenderNodeItem::AtlasQaMode;
        return m_diagnostics &&
               (m_diagnostics->atlasQaMode == Mode::Samplers8 || m_diagnostics->atlasQaMode == Mode::Samplers12);
    }

    bool preallocatedArray() const {
        return m_diagnostics && m_diagnostics->atlasQaMode == DanmakuRenderNodeItem::AtlasQaMode::Preallocated12;
    }

    bool wantsSingleDraw() const {
        using Mode = DanmakuRenderNodeItem::AtlasQaMode;
        return m_diagnostics && (m_diagnostics->atlasQaMode == Mode::Array8 ||
                                 m_diagnostics->atlasQaMode == Mode::Array12 || preallocatedArray() || wantsSamplers());
    }

    bool preserveAtlasOrder() const {
        using Mode = DanmakuRenderNodeItem::AtlasQaMode;
        return m_diagnostics && (m_diagnostics->atlasQaMode == Mode::Ordered8 ||
                                 m_diagnostics->atlasQaMode == Mode::Ordered12 || wantsSingleDraw());
    }

    int atlasPageLimit() const {
        using Mode = DanmakuRenderNodeItem::AtlasQaMode;
        return m_diagnostics &&
                       (m_diagnostics->atlasQaMode == Mode::Cap12 || m_diagnostics->atlasQaMode == Mode::Ordered12 ||
                        m_diagnostics->atlasQaMode == Mode::Array12 || preallocatedArray() ||
                        m_diagnostics->atlasQaMode == Mode::Samplers12)
                   ? kMaxAtlasPages
                   : kDefaultAtlasPages;
    }

    void ensureActiveSpritesResident() {
        const bool tracing = m_diagnostics && m_diagnostics->residency;
        auto &trace = m_frameDiagnostics.residencyTrace;
        if (tracing)
            trace.allocationAttempted = true;
        QSet<quint64> activeTiles;
        QSet<DanmakuSpriteId> seen;
        QVector<DanmakuAtlasRepackCandidate> pending;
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
                if (tracing)
                    trace.activeTilePixels += quint64(part.region.source.width()) * part.region.source.height();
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
                if (!placed && m_atlasPages.size() < atlasPageLimit()) {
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
        if (!pending.isEmpty() && m_diagnostics &&
            m_diagnostics->atlasQaMode == DanmakuRenderNodeItem::AtlasQaMode::ShelfGap8 &&
            m_atlasPages.size() == atlasPageLimit()) {
            ++m_shelfGapAttempts;
            const auto candidate = pending.first();
            for (int pageIndex = 0; pageIndex < m_atlasPages.size(); ++pageIndex) {
                const auto &page = m_atlasPages[pageIndex];
                if (page.residents.size() > 4096)
                    continue;
                QVector<QRect> occupied;
                occupied.reserve(page.residents.size());
                for (const auto key : page.residents) {
                    if (const auto *part = tile(key))
                        occupied.push_back(part->pixelRect);
                }
                const auto rect = page.packer.findShortColumnGap(candidate.size, occupied);
                if (rect.isValid()) {
                    placeSpriteOnPage(pageIndex, candidate.spriteId, rect, true);
                    pending.removeFirst();
                    ++m_shelfGapPlacements;
                    break;
                }
            }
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

    void placeSpriteOnPage(int pageIndex, quint64 key, const QRect &rect, bool shelfGap = false) {
        auto *part = tile(key);
        const auto owner = m_sprites.constFind(tileOwner(key));
        if (!part || owner == m_sprites.constEnd() || pageIndex < 0 || pageIndex >= m_atlasPages.size())
            return;
        auto &page = m_atlasPages[pageIndex];
        const auto started = m_diagnostics ? DiagnosticClock::now() : DiagnosticClock::time_point{};
        if (shelfGap) {
            paintDanmakuAtlasGap(page.image, rect, owner->image, part->region.source);
        } else {
            QPainter painter(&page.image);
            painter.drawImage(rect, owner->image, part->region.source);
        }
        part->pageIndex = pageIndex;
        part->pixelRect = rect;
        page.residents.insert(key);
        page.textureDirty = true;
        page.arrayDirty = true;
        if (m_diagnostics) {
            m_frameDiagnostics.spriteCopyNs += diagnosticElapsedNs(started);
            m_frameDiagnostics.spriteCopyBytes += quint64(rect.width()) * rect.height() * 4;
        }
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
        page.arrayDirty = true;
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
        page.residents.clear();
        for (const auto &placement : std::as_const(plan.placements)) {
            auto *part = tile(placement.spriteId);
            part->pageIndex = pageIndex;
            part->pixelRect = placement.rect;
            page.residents.insert(placement.spriteId);
        }
        page.textureDirty = true;
        page.arrayDirty = true;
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
        page.arrayDirty = true;
        m_atlasPages.push_back(std::move(page));
    }

    DanmakuAtlasStageTrace *stageTrace() const {
        return m_diagnostics && m_diagnostics->residency ? m_diagnostics->residency->stages() : nullptr;
    }

    void observeStageSync(const QVector<DanmakuRenderInstance> &instances, bool atlas) {
        auto *trace = stageTrace();
        if (!trace)
            return;
        QMutexLocker locker(&m_diagnostics->residencyMutex);
        const auto sync = trace->beginSync(m_stageNode, diagnosticNowNs());
        const auto maxArea = quint64(atlasPageLimit()) * kAtlasPagePixelSize * kAtlasPagePixelSize;
        quint64 backingBytes = 0;
        for (const auto &page : std::as_const(m_atlasPages))
            backingBytes += page.image.sizeInBytes();
        trace->describeCapacity(atlasPageLimit(), m_atlasPages.size(), backingBytes, m_shelfGapAttempts,
                                m_shelfGapPlacements);
        const auto &placement = m_frameDiagnostics.residencyTrace;
        if (!instances.isEmpty())
            trace->describeSync(m_itemSize, m_devicePixelRatio, placement.activeTilePixels);
        using Pressure = DanmakuAtlasStageTrace::Pressure;
        const auto pressure = placement.activeTilePixels > maxArea ? Pressure::ActiveAreaOverBudget
                              : placement.allocationAttempted && m_atlasPages.size() == atlasPageLimit() &&
                                      placement.unplacedTilesAfterRepack > 0
                                  ? Pressure::NoFitAtPageLimit
                                  : Pressure::Unknown;
        for (const auto &instance : instances) {
            const auto sprite = m_sprites.constFind(instance.spriteId);
            using Stage = DanmakuAtlasStageTrace::Stage;
            const bool image = sprite != m_sprites.cend() && !sprite->image.isNull();
            const auto stage = !atlas                   ? Stage::OtherBackend
                               : !image                 ? Stage::ImageAbsent
                               : fullyResident(*sprite) ? Stage::Placed
                                                        : Stage::WaitingForPlacement;
            trace->observe(sync, m_stageNode, instance.commentId, instance.spriteId, stage,
                           image ? sprite->mailboxAt : 0, image ? sprite->handedAt : 0, image ? sprite->receivedAt : 0,
                           pressure);
        }
    }

    template <class Consumer> void forEachAtlasInstance(Consumer consume) {
        const bool trace = stageTrace();
        if (trace) {
            m_stageBatches.clear();
            m_stageBatchOverflow = false;
        }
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
                const int run = consume(
                    part.pageIndex,
                    InstanceData{static_cast<float>(target.x()), static_cast<float>(target.y()),
                                 static_cast<float>(target.width()), static_cast<float>(target.height()),
                                 float(pixels.left()) / pageSize.width(), float(pixels.top()) / pageSize.height(),
                                 float(pixels.right() + 1) / pageSize.width(),
                                 float(pixels.bottom() + 1) / pageSize.height(), 1.0f,
                                 instance.ngDropHovered ? 0.4f : 1.0f, instance.ngDropHovered ? 119.0f / 255.0f : 1.0f,
                                 alpha});
                if (trace) {
                    auto batch = m_stageBatches.find(instance.commentId);
                    if (batch == m_stageBatches.end() && m_stageBatches.size() < DanmakuAtlasStageTrace::Capacity)
                        batch = m_stageBatches.insert(instance.commentId, {});
                    if (batch == m_stageBatches.end()) {
                        m_stageBatchOverflow = true;
                    } else {
                        batch->pageMask |= quint32(1) << part.pageIndex;
                        ++batch->tiles;
                        batch->lastRun = run;
                    }
                }
            }
        }
    }
    void appendAtlasRun(int page, int first, int count) {
        if (!m_orderedRuns.isEmpty() && m_orderedRuns.last().page == page)
            m_orderedRuns.last().count += count;
        else
            m_orderedRuns.push_back({page, first, count});
    }

    void buildAtlasInstances() {
        clearPageInstanceBuffers();
        m_orderedRuns.clear();
        const bool ordered = preserveAtlasOrder();
        if (!ordered)
            m_pageInstances.resize(m_atlasPages.size());
        forEachAtlasInstance([&](int page, const InstanceData &instance) {
            if (ordered) {
                appendAtlasRun(page, int(m_orderedInstances.size()), 1);
                m_orderedInstances.push_back(instance);
                if (wantsSingleDraw() && !m_arrayFailure)
                    m_orderedLayers.push_back(float(page));
                return int(m_orderedRuns.size()) - 1;
            }
            m_pageInstances[page].push_back(instance);
            return -1;
        });
    }

    void buildAtlasVertices() {
        clearPageVertexBuffers();
        m_orderedRuns.clear();
        const bool ordered = preserveAtlasOrder();
        if (!ordered)
            m_pageVertices.resize(m_atlasPages.size());
        forEachAtlasInstance([&](int page, const InstanceData &i) {
            auto &vertices = ordered ? m_orderedVertices : m_pageVertices[page];
            if (ordered)
                appendAtlasRun(page, int(vertices.size()), 6);
            const float right = i.x + i.width, bottom = i.y + i.height;
            vertices.append({Vertex{i.x, i.y, i.u0, i.v0, i.r, i.g, i.b, i.a},
                             Vertex{right, i.y, i.u1, i.v0, i.r, i.g, i.b, i.a},
                             Vertex{i.x, bottom, i.u0, i.v1, i.r, i.g, i.b, i.a},
                             Vertex{i.x, bottom, i.u0, i.v1, i.r, i.g, i.b, i.a},
                             Vertex{right, i.y, i.u1, i.v0, i.r, i.g, i.b, i.a},
                             Vertex{right, bottom, i.u1, i.v1, i.r, i.g, i.b, i.a}});
            return ordered ? int(m_orderedRuns.size()) - 1 : -1;
        });
        m_atlasVerticesPrepared = true;
    }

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
                            bool submittedFrameImage, const std::array<qint64, kMaxAtlasPages> &stageDrawTimes) {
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
        auto *stageObserver = stageTrace();
        if (stageObserver && submittedFrameImage)
            stageObserver->fallbackPass();
        if (stageObserver && m_stageBatchOverflow)
            stageObserver->overflowedBatch();
        QHash<DanmakuSpriteId, unsigned> unresidentPhases;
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
            if (stageObserver && !submittedFrameImage && placed) {
                const auto batch = m_stageBatches.value(instance.commentId);
                if (batch.pageMask && batch.tiles == sprite->tiles.size()) {
                    qint64 lastDraw = 0;
                    bool complete = true;
                    for (unsigned page = 0; page < stageDrawTimes.size(); ++page) {
                        if (!(batch.pageMask & (quint32(1) << page)))
                            continue;
                        if (stageDrawTimes[page] <= 0) {
                            complete = false;
                            break;
                        }
                        lastDraw = std::max(lastDraw, stageDrawTimes[page]);
                    }
                    if (complete && preserveAtlasOrder())
                        lastDraw = m_orderedRunDrawTimes.value(batch.lastRun, 0);
                    if (complete && lastDraw)
                        stageObserver->submit(instance.commentId, instance.spriteId, lastDraw);
                }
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
        releaseAtlasArray();
        m_arrayFailure = 0;
        m_arrayGlError = 0;
        for (AtlasPage &page : m_atlasPages) {
            delete page.texture;
            page.texture = nullptr;
        }
        m_atlasPages.clear();
        m_pageInstances = {};
        m_pageVertices = {};
        m_orderedInstances = {};
        m_orderedLayers = {};
        m_orderedVertices = {};
        m_orderedRuns = {};
        m_orderedRunDrawTimes = {};
        m_atlasVerticesPrepared = false;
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
    struct StageBatch {
        quint32 pageMask = 0;
        qsizetype tiles = 0;
        int lastRun = -1;
    };
    QHash<QString, StageBatch> m_stageBatches;
    quint64 m_stageNode = 0;
    bool m_stageBatchOverflow = false;
    bool m_stageGlDescribed = false;
    QHash<DanmakuSpriteId, SpriteRecord> m_sprites;
    QVector<AtlasPage> m_atlasPages;
    quint64 m_shelfGapAttempts = 0;
    quint64 m_shelfGapPlacements = 0;
    QVector<QVector<InstanceData>> m_pageInstances;
    QVector<QVector<Vertex>> m_pageVertices;
    QVector<InstanceData> m_orderedInstances;
    QVector<float> m_orderedLayers;
    QVector<Vertex> m_orderedVertices;
    QVector<AtlasRun> m_orderedRuns;
    QVector<qint64> m_orderedRunDrawTimes;
    bool m_atlasVerticesPrepared = false;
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
    QOpenGLBuffer m_arrayLayerVbo;
    std::unique_ptr<QOpenGLShaderProgram> m_atlasArrayProgram;
    GLuint m_arrayTexture = 0;
    QOpenGLContext *m_arrayContext = nullptr;
    std::array<GLint, kMaxAtlasPages> m_pageLoc{};
    int m_samplerPages = 0;
    int m_samplerUnitLimit = 0;
    int m_arrayLayers = 0;
    int m_arrayFailure = 0;
    GLenum m_arrayGlError = GL_NO_ERROR;
    int m_arrayMatrixLoc = -1;
    int m_arraySamplerLoc = -1;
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
    // Copy only unread values into independent output buffers. Sharing the
    // retained QVector would trigger detach/copies on the render thread.
    result.frames.reserve(pending.frames.size() - m_diagnostics->framesRead);
    while (m_diagnostics->framesRead < pending.frames.size())
        result.frames.push_back(pending.frames[m_diagnostics->framesRead++]);
    result.submissions.reserve(pending.submissions.size() - m_diagnostics->submissionsRead);
    while (m_diagnostics->submissionsRead < pending.submissions.size())
        result.submissions.push_back(pending.submissions[m_diagnostics->submissionsRead++]);
    return result;
}

void DanmakuRenderNodeItem::configureAtlasDiagnostics(bool traceResidency, bool tryJointRepack, AtlasQaMode mode) {
    Q_ASSERT(m_diagnostics && !m_diagnostics->residency);
    if (traceResidency) {
        m_diagnostics->residency = std::make_unique<DanmakuAtlasResidencyTrace>();
        if (qEnvironmentVariableIntValue("NICONEON_ATLAS_STAGE_TRACE") == 1)
            m_diagnostics->residency->enableStages();
    }
    m_diagnostics->tryJointRepack = tryJointRepack;
    if (m_diagnostics->residency && m_diagnostics->residency->stages() && !tryJointRepack)
        m_diagnostics->atlasQaMode = mode;
}

DanmakuAtlasResidencyTrace::Result
DanmakuRenderNodeItem::finishAtlasResidencyTrace(DanmakuRenderDiagnosticsBatch *batch) {
    QMutexLocker locker(&m_diagnostics->residencyMutex);
    if (batch)
        *batch = takeRenderDiagnostics();
    return m_diagnostics->residency->finish(diagnosticNowNs());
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
    if (m_controller) {
        snapshot = m_controller->renderSnapshot();
        uploads = m_controller->takePendingSpriteUploads();
    }
    m_pendingPresentedFrame.store(snapshot && !snapshot->instances.isEmpty(), std::memory_order_release);
    const qint64 handedAt =
        !uploads.isEmpty() && m_diagnostics && m_diagnostics->residency && m_diagnostics->residency->stages()
            ? diagnosticNowNs()
            : 0;
    node->setFrame(snapshot, uploads, QSize(itemWidth, itemHeight), devicePixelRatio, rendererBackendFromEnv(),
                   handedAt);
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
