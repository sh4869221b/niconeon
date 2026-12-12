// QA-only: use the exact private scene graph node with fixed uploads and
// snapshots, bypassing media, admission, window timing and font availability.
#include "danmaku/DanmakuRenderNodeItem.cpp"
#include "playback/GraphicsEnvironment.hpp"

#include <QCryptographicHash>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QOffscreenSurface>
#include <QOpenGLFramebufferObject>
#include <QQuickGraphicsDevice>
#include <QQuickRenderControl>
#include <QQuickRenderTarget>
#include <QSGSimpleRectNode>
#include <QSaveFile>
#include <QTemporaryDir>

namespace {
const QSize Viewport(256, 144);
const QColor Background(25, 45, 80);
using Mode = DanmakuRenderNodeItem::AtlasQaMode;
using Backend = DanmakuRendererBackend;

class ReplayItem final : public QQuickItem {
  public:
    ReplayItem(QQuickItem *parent, Mode mode, Backend backend, bool forceVertices, int layerBudget, int rejectUpload)
        : QQuickItem(parent), diagnostics(QSharedPointer<DanmakuRenderDiagnosticsState>::create()), backend(backend) {
        diagnostics->atlasQaMode = mode;
        diagnostics->forceAtlasVerticesForReplay = forceVertices;
        diagnostics->arrayLayerBudgetForReplay = layerBudget;
        diagnostics->arrayRejectUploadLayerForReplay = rejectUpload;
        diagnostics->residency = std::make_unique<DanmakuAtlasResidencyTrace>();
        diagnostics->residency->enableStages();
        setFlag(ItemHasContents);
        setSize(Viewport);
    }
    QSharedPointer<DanmakuRenderDiagnosticsState> diagnostics;
    DanmakuRenderFramePtr frame;
    QVector<DanmakuSpriteUpload> uploads;

  protected:
    QSGNode *updatePaintNode(QSGNode *previous, UpdatePaintNodeData *) override {
        auto *node = previous ? static_cast<DanmakuRenderNode *>(previous) : new DanmakuRenderNode(diagnostics);
        node->setFrame(frame, uploads, Viewport, 1, backend, diagnosticNowNs());
        return node;
    }
    Backend backend;
};

class BackgroundItem final : public QQuickItem {
  public:
    explicit BackgroundItem(QQuickItem *parent) : QQuickItem(parent) {
        setFlag(ItemHasContents);
        setSize(Viewport);
    }

  protected:
    QSGNode *updatePaintNode(QSGNode *previous, UpdatePaintNodeData *) override {
        return previous ? previous : new QSGSimpleRectNode(boundingRect(), Background);
    }
};

DanmakuRenderInstance makeInstance(int id, int sprite, QPoint point, qreal alpha = .5, bool hover = false) {
    return {QString::number(id), DanmakuSpriteId(sprite), qreal(point.x()), qreal(point.y()), alpha, 64, hover};
}

DanmakuSpriteUpload whiteSprite(int id, QSize imageSize, QSize logicalSize) {
    QImage image(imageSize, QImage::Format_RGBA8888_Premultiplied);
    image.fill(Qt::white);
    return {DanmakuSpriteId(id), logicalSize, image, diagnosticNowNs()};
}

struct Cohort {
    DanmakuRenderFramePtr seed = DanmakuRenderFramePtr::create();
    QVector<DanmakuSpriteUpload> seedUploads;
    DanmakuRenderFramePtr frame = DanmakuRenderFramePtr::create();
    QVector<DanmakuSpriteUpload> uploads;
};

Cohort makeCohort(bool wide, bool reverse) {
    Cohort data;
    const int count = wide ? 2 : 8;
    const auto dimensions = wide ? QSize(2046, 2020) : QSize(2046, 2046);
    auto seedImage = whiteSprite(1, dimensions, {32, 32});
    for (int id = 1; id <= count; ++id) {
        seedImage.spriteId = DanmakuSpriteId(id);
        data.seedUploads.push_back(seedImage);
        data.seed->instances.push_back(makeInstance(id, id, {300, 300}));
    }
    auto colored = whiteSprite(99, wide ? QSize(4092, 24) : QSize(400, 400), wide ? QSize(64, 32) : QSize(32, 32));
    colored.image.fill(QColor(91, 221, 173, 192));
    data.uploads.push_back(colored);
    data.frame->instances.push_back(makeInstance(99, 99, {8, 8}));
    data.frame->instances.push_back(makeInstance(2, 2, wide ? QPoint(24, 8) : QPoint(8, 8), .5, true));
    data.frame->instances.push_back(makeInstance(100, 99, wide ? QPoint(8, 32) : QPoint(16, 16), .25));
    for (int id = 3; id <= count; ++id)
        data.frame->instances.push_back(makeInstance(id, id, id == count ? QPoint(96, 8) : QPoint(300, 300)));
    if (reverse)
        std::reverse(data.frame->instances.begin(), data.frame->instances.end());
    return data;
}

QJsonObject describeFrame(const DanmakuRenderFrameDiagnostics &f) {
    return {{"active", f.activeInstances},
            {"submitted", f.submittedInstances},
            {"quads", f.submittedQuads},
            {"draw_calls", f.drawCalls},
            {"instanced_draw_calls", f.atlasInstancedDrawCalls},
            {"sampler_draw_calls", f.atlasSamplerDrawCalls},
            {"sampler_pages", f.atlasSamplerUnits},
            {"sampler_unit_limit", f.atlasSamplerUnitLimit},
            {"sampler_uploads", f.atlasSamplerUploads},
            {"allocation_bytes", qint64(f.glAllocationBytes)},
            {"allocation_ns", f.glAllocationNs},
            {"upload_ns", f.glUploadNs},
            {"array_draw_calls", f.atlasArrayDrawCalls},
            {"array_layers", f.atlasArrayLayers},
            {"array_layers_uploaded", f.atlasArrayUploadedLayers},
            {"array_failure", f.atlasArrayFailure},
            {"array_gl_error", qint64(f.atlasArrayGlError)},
            {"array_storage_bytes", qint64(f.atlasArrayStorageBytes)},
            {"atlas_pages", f.atlasPageCount},
            {"repack_successes", f.repackSuccesses},
            {"geometry_upload_bytes", qint64(f.geometryUploadBytes)},
            {"ordered_cpu_geometry_capacity_bytes", qint64(f.orderedGeometryCapacityBytes)},
            {"texture_upload_bytes", qint64(f.glUploadBytes)},
            {"sync_cpu_ns", f.setFrameNs},
            {"render_cpu_ns", f.renderCpuNs}};
}

QJsonObject distribution(QVector<qint64> samples) {
    if (samples.isEmpty())
        return {};
    std::sort(samples.begin(), samples.end());
    const auto at = [&](int percent) { return samples[(samples.size() * percent + 99) / 100 - 1]; };
    return {{"p50_ns", at(50)}, {"p95_ns", at(95)}, {"p99_ns", at(99)}, {"max_ns", samples.last()}};
}

struct Evidence {
    QImage image;
    QJsonObject report;
    bool complete = false;
    quint32 page99 = 0;
    quint32 page2 = 0;
    bool splitPageTimestampsOrdered = false;
    DanmakuRenderFrameDiagnostics measured;
    DanmakuRenderFrameDiagnostics seed;
    DanmakuRenderFrameDiagnostics first;
};

Evidence replay(const Cohort &data, Mode mode, Backend backend, bool vertices, int frames, int layerBudget = 0,
                int rejectUpload = -1, int unitLimit = 0, bool probeState = false, bool rejectResources = false) {
    Evidence out;
    QOpenGLContext context;
    QSurfaceFormat format;
    format.setDepthBufferSize(24);
    format.setStencilBufferSize(8);
    context.setFormat(format);
    if (!context.create()) {
        qCritical("Atlas replay could not create its OpenGL context");
        return out;
    }
    QOffscreenSurface surface;
    surface.setFormat(context.format());
    surface.create();
    if (!context.makeCurrent(&surface)) {
        qCritical("Atlas replay could not make its offscreen context current");
        return out;
    }
    const auto glInfo = [&](GLenum key) {
        return QString::fromLatin1(reinterpret_cast<const char *>(context.functions()->glGetString(key)));
    };
    const auto renderer = glInfo(GL_RENDERER);
    const auto version = glInfo(GL_VERSION);
    QOpenGLFramebufferObject target(Viewport, QOpenGLFramebufferObject::CombinedDepthStencil);
    QQuickRenderControl control;
    QQuickWindow window(&control);
    window.setGeometry(0, 0, Viewport.width(), Viewport.height());
    window.setGraphicsDevice(QQuickGraphicsDevice::fromOpenGLContext(&context));
    auto renderTarget = QQuickRenderTarget::fromOpenGLTexture(target.texture(), Viewport);
    renderTarget.setDevicePixelRatio(1);
    window.setRenderTarget(renderTarget);
    if (!target.isValid() || !control.initialize() || window.effectiveDevicePixelRatio() != 1 ||
        window.rendererInterface()->graphicsApi() != QSGRendererInterface::OpenGL) {
        qCritical("Atlas replay could not initialize its Qt Quick OpenGL target at DPR 1");
        return out;
    }
    auto *background = new BackgroundItem(window.contentItem());
    auto *item = new ReplayItem(window.contentItem(), mode, backend, vertices, layerBudget, rejectUpload);
    item->setZ(background->z() + 1);
    item->diagnostics->samplerUnitLimitForReplay = unitLimit;
    item->diagnostics->rejectAtlasResourcesForReplay = rejectResources;
    int stateChecks = 0;
    bool stateOk = true;
    if (probeState) {
        // Deliberately contaminate only the private replay context. Check
        // restoration directly around the overlay, before Qt can reset it.
        auto *gl = context.extraFunctions();
        item->diagnostics->checkTextureStateForReplay =
            [&, gl, foreign = std::array<GLuint, kMaxAtlasPages>{}, sampler = GLuint{}, pbo = GLuint{},
             saved = std::array<GLint, kMaxAtlasPages>{}, oldSamplers = std::array<GLint, kMaxAtlasPages>{},
             oldActive = GLint{}, oldPbo = GLint{}, oldRow = GLint{}](bool before) mutable {
                const auto read = [gl](GLenum name) {
                    GLint result = 0;
                    gl->glGetIntegerv(name, &result);
                    return result;
                };
                if (before) {
                    oldActive = read(GL_ACTIVE_TEXTURE);
                    oldPbo = read(GL_PIXEL_UNPACK_BUFFER_BINDING);
                    oldRow = read(GL_UNPACK_ROW_LENGTH);
                    gl->glGenTextures(kMaxAtlasPages, foreign.data());
                    gl->glGenSamplers(1, &sampler);
                    gl->glGenBuffers(1, &pbo);
                    gl->glBindBuffer(GL_PIXEL_UNPACK_BUFFER, pbo);
                    gl->glPixelStorei(GL_UNPACK_ROW_LENGTH, 41);
                    for (int i = 0; i < kMaxAtlasPages; ++i) {
                        gl->glActiveTexture(GL_TEXTURE0 + i);
                        saved[i] = read(GL_TEXTURE_BINDING_2D);
                        oldSamplers[i] = read(GL_SAMPLER_BINDING);
                        gl->glBindTexture(GL_TEXTURE_2D, foreign[i]);
                        gl->glBindSampler(i, sampler);
                    }
                    return;
                }
                ++stateChecks;
                stateOk &= read(GL_ACTIVE_TEXTURE) == GL_TEXTURE0 + kMaxAtlasPages - 1 &&
                           read(GL_PIXEL_UNPACK_BUFFER_BINDING) == GLint(pbo) && read(GL_UNPACK_ROW_LENGTH) == 41;
                for (int i = 0; i < kMaxAtlasPages; ++i) {
                    gl->glActiveTexture(GL_TEXTURE0 + i);
                    stateOk &=
                        read(GL_TEXTURE_BINDING_2D) == GLint(foreign[i]) && read(GL_SAMPLER_BINDING) == GLint(sampler);
                    gl->glBindTexture(GL_TEXTURE_2D, saved[i]);
                    gl->glBindSampler(i, oldSamplers[i]);
                }
                gl->glActiveTexture(oldActive);
                gl->glBindBuffer(GL_PIXEL_UNPACK_BUFFER, oldPbo);
                gl->glPixelStorei(GL_UNPACK_ROW_LENGTH, oldRow);
                gl->glDeleteBuffers(1, &pbo);
                gl->glDeleteSamplers(1, &sampler);
                gl->glDeleteTextures(kMaxAtlasPages, foreign.data());
                stateOk &= gl->glGetError() == GL_NO_ERROR;
            };
    }
    const auto render = [&](const DanmakuRenderFramePtr &next, const QVector<DanmakuSpriteUpload> &uploads = {}) {
        if (!context.makeCurrent(&surface))
            return false;
        const auto &framesSoFar = item->diagnostics->pending.frames;
        const auto before = framesSoFar.size();
        const auto previous = before ? framesSoFar.last().frameSequence : 0;
        item->frame = next;
        item->uploads = uploads;
        item->update();
        control.polishItems();
        control.beginFrame();
        const bool synced = control.sync();
        control.render();
        control.endFrame();
        return synced && framesSoFar.size() == before + 1 && framesSoFar.last().frameSequence > previous;
    };
    const auto &pending = item->diagnostics->pending;
    const bool seeded = render(data.seed, data.seedUploads);
    if (seeded)
        out.seed = pending.frames.last();
    const bool primed = render(data.frame, data.uploads);
    if (!seeded || !primed) {
        control.invalidate();
        return out;
    }
    const auto first = pending.frames.last();
    out.first = first;
    out.image = target.toImage().convertToFormat(QImage::Format_RGBA8888);
    for (const auto &receipt : pending.submissions) {
        if (receipt.commentId == QStringLiteral("99"))
            out.page99 = receipt.atlasPageMask;
        if (receipt.commentId == QStringLiteral("2"))
            out.page2 = receipt.atlasPageMask;
    }
    const auto expected = data.frame->instances.size();
    const bool sampler = mode == Mode::Samplers8 || mode == Mode::Samplers12;
    const bool single = sampler || mode == Mode::Array8 || mode == Mode::Array12 || mode == Mode::Preallocated12;
    const bool ordered = mode == Mode::Ordered8 || mode == Mode::Ordered12 || single;
    const bool requireSingle =
        single && !rejectResources && !vertices && !unitLimit && !layerBudget && rejectUpload < 0;
    const auto singlePass = [&](const DanmakuRenderFrameDiagnostics &f) {
        return !requireSingle || (f.drawCalls == 1 && !f.atlasArrayFailure && !f.atlasArrayGlError &&
                                  (sampler ? f.atlasSamplerDrawCalls == 1 && !f.atlasArrayDrawCalls
                                           : f.atlasArrayDrawCalls == 1 && !f.atlasSamplerDrawCalls));
    };
    const auto valid = [&](const DanmakuRenderFrameDiagnostics &f) {
        if (rejectResources)
            return f.activeInstances == expected && f.submittedInstances == expected && f.drawCalls == 1 &&
                   !f.atlasOrderPreserved && !f.atlasSamplerDrawCalls && !f.atlasArrayDrawCalls;
        return singlePass(f) && f.activeInstances == expected && f.submittedInstances == expected &&
               (backend == Backend::FrameImage ||
                (f.activeAtlasPageMask && f.submittedQuads >= expected && f.drawCalls > 0 &&
                 f.atlasInstancedDrawCalls == (vertices ? 0 : f.drawCalls) && f.atlasOrderPreserved == ordered));
    };
    bool complete = !out.image.isNull() && valid(first) && singlePass(out.seed);
    QSet<QString> ids;
    for (const auto &row : data.seed->instances)
        ids.insert(row.commentId);
    for (const auto &row : data.frame->instances)
        ids.insert(row.commentId);
    complete &= item->diagnostics->submittedIds == ids;
    QVector<qint64> cpuSync, cpuRender;
    quint64 drawTotal = 0, quadTotal = 0, geometryTotal = 0, textureTotal = 0, stagingPeak = 0;
    for (int i = 0; i < frames; ++i) {
        if (!render(data.frame))
            break;
        const auto &row = pending.frames.last();
        complete &= valid(row) && row.submittedQuads == first.submittedQuads && !row.glUploadBytes;
        cpuSync.push_back(row.setFrameNs);
        cpuRender.push_back(row.renderCpuNs);
        drawTotal += row.drawCalls;
        quadTotal += row.submittedQuads;
        geometryTotal += row.geometryUploadBytes;
        textureTotal += row.glUploadBytes;
        stagingPeak = std::max(stagingPeak, row.orderedGeometryCapacityBytes);
        out.measured = row;
    }
    complete &= cpuSync.size() == frames;
    const bool emptied = render(DanmakuRenderFramePtr::create());
    const auto blank = target.toImage();
    const auto afterEmpty = pending.frames.last();
    bool cleared = emptied && !blank.isNull() && !afterEmpty.submittedQuads && !afterEmpty.submittedInstances;
    for (int y = 0; y < blank.height(); ++y)
        for (int x = 0; x < blank.width(); ++x)
            cleared &= blank.pixelColor(x, y) == Background;
    const bool renderedAgain = render(data.frame);
    complete &= cleared && renderedAgain && valid(pending.frames.last()) &&
                out.image == target.toImage().convertToFormat(QImage::Format_RGBA8888);
    const auto result = item->diagnostics->residency->finish(diagnosticNowNs()).stages;
    // Re-entering the same fixed IDs after the deliberate blank is outside the
    // natural-playback one-life ledger contract. Judge this replay's own frame receipts.
    complete &= !pending.droppedFrames && !pending.droppedSubmissionObservations;
    if (rejectResources)
        complete &= result.fallbackPasses >= 3;
    else if (backend == Backend::Atlas)
        complete &= !result.fallbackPasses;
    complete &= !probeState || (stateOk && stateChecks >= frames + 4);
    out.complete = complete;
    const auto firstSubmit = result.rows.value(QStringLiteral("99")).submittedAt;
    const auto secondSubmit = result.rows.value(QStringLiteral("100")).submittedAt;
    out.splitPageTimestampsOrdered = firstSubmit > 0 && secondSubmit > firstSubmit;
    const auto imageBytes =
        QByteArrayView(reinterpret_cast<const char *>(out.image.constBits()), out.image.sizeInBytes());
    out.report = {{"complete", complete},
                  {"renderer", renderer},
                  {"state_checks", stateChecks},
                  {"state_matched", stateChecks > 0 && stateOk},
                  {"exact_unique_receipts", item->diagnostics->submittedIds == ids},
                  {"gl_version", version},
                  {"probe_page_mask", qint64(out.page99)},
                  {"tint_page_mask", qint64(out.page2)},
                  {"empty_then_restore", cleared && renderedAgain},
                  {"split_page_timestamps_distinct_and_ordered", out.splitPageTimestampsOrdered},
                  {"viewport_sha256",
                   QString::fromLatin1(QCryptographicHash::hash(imageBytes, QCryptographicHash::Sha256).toHex())},
                  {"seed", describeFrame(out.seed)},
                  {"first_frame", describeFrame(first)},
                  {"samples", cpuSync.size()},
                  {"sync_cpu", distribution(cpuSync)},
                  {"render_cpu", distribution(cpuRender)},
                  {"draw_calls_total", qint64(drawTotal)},
                  {"quads_total", qint64(quadTotal)},
                  {"geometry_upload_bytes", qint64(geometryTotal)},
                  {"texture_upload_bytes", qint64(textureTotal)},
                  {"ordered_cpu_geometry_peak_bytes", qint64(stagingPeak)},
                  {"retained_atlas_cpu_bytes", qint64(result.peakAtlasBackingBytes)}};
    control.invalidate();
    return out;
}

bool closeAt(const QImage &a, const QImage &b, QPoint point) {
    if (!a.rect().contains(point) || !b.rect().contains(point))
        return false;
    const auto ca = a.pixelColor(point), cb = b.pixelColor(point);
    return std::abs(ca.red() - cb.red()) <= 2 && std::abs(ca.green() - cb.green()) <= 2 &&
           std::abs(ca.blue() - cb.blue()) <= 2;
}

Cohort coloredPages(int seed, int total) {
    Cohort data;
    for (int id = 1; id <= total; ++id) {
        auto upload = whiteSprite(id, {2046, 2046}, {24, 24});
        upload.image.fill(QColor(10 + id * 17, 245 - id * 15, id * 11));
        const auto row = makeInstance(id, id, {8 + (id - 1) % 6 * 40, 8 + (id - 1) / 6 * 60}, 1);
        data.frame->instances.push_back(row);
        if (id <= seed) {
            data.seed->instances.push_back(row);
            data.seedUploads.push_back(upload);
        } else {
            data.uploads.push_back(upload);
        }
    }
    return data;
}

Cohort alternatingCohort() {
    Cohort data;
    for (int i = 1; i <= 2; ++i) {
        data.seedUploads.push_back(whiteSprite(i, {2046, 2046}, {8, 8}));
        data.seed->instances.push_back(makeInstance(i, i, {300, 300}));
    }
    for (int i = 0; i < 256; ++i)
        data.frame->instances.push_back(makeInstance(1000 + i, i % 2 + 1, {i % 24 * 10, i / 24 * 10}));
    return data;
}
} // namespace

int main(int argc, char **argv) {
    niconeon::configureGraphicsEnvironment();
    qputenv("QT_DISABLE_SHADER_DISK_CACHE", "1");
    qputenv("QSG_RHI_DISABLE_SHADER_DISK_CACHE", "1");
    QGuiApplication app(argc, argv);
    QQuickWindow::setGraphicsApi(QSGRendererInterface::OpenGL);
    if (app.arguments().size() != 3)
        return 2;
    bool ok = false;
    const int frames = app.arguments().at(2).toInt(&ok);
    if (!ok || frames < 8 || frames > 500)
        return 2;

    const auto cohort = makeCohort(false, false);
    const auto grouped8 = replay(cohort, Mode::Control, Backend::Atlas, false, 0);
    const auto grouped12 = replay(cohort, Mode::Cap12, Backend::Atlas, false, 0);
    const auto ordered8 = replay(cohort, Mode::Ordered8, Backend::Atlas, false, 0);
    const auto ordered12 = replay(cohort, Mode::Ordered12, Backend::Atlas, false, 0);
    const auto vertices8 = replay(cohort, Mode::Ordered8, Backend::Atlas, true, 0);
    const auto vertices12 = replay(cohort, Mode::Ordered12, Backend::Atlas, true, 0);
    const auto reference = replay(cohort, Mode::Control, Backend::FrameImage, false, 0);
    const auto reverse = replay(makeCohort(false, true), Mode::Ordered12, Backend::Atlas, false, 0);
    const auto reverseReference = replay(makeCohort(false, true), Mode::Control, Backend::FrameImage, false, 0);
    const QPoint overlap(21, 22);
    const bool orderPassed =
        grouped8.complete && grouped12.complete && ordered8.complete && ordered12.complete && vertices8.complete &&
        vertices12.complete && reference.complete && reverse.complete &&
        ordered8.report["first_frame"].toObject()["repack_successes"].toInt() == 1 &&
        ordered12.report["first_frame"].toObject()["repack_successes"].toInt() == 0 && reverseReference.complete &&
        grouped8.page99 == 1 && grouped12.page99 == 256 && ordered8.page99 == 1 && ordered12.page99 == 256 &&
        ordered8.page2 == 2 && ordered12.page2 == 2 && grouped8.image != grouped12.image &&
        ordered8.splitPageTimestampsOrdered && ordered12.splitPageTimestampsOrdered &&
        vertices8.splitPageTimestampsOrdered && vertices12.splitPageTimestampsOrdered &&
        !grouped8.splitPageTimestampsOrdered && !grouped12.splitPageTimestampsOrdered &&
        ordered8.image == ordered12.image && ordered8.image == vertices8.image && ordered12.image == vertices12.image &&
        closeAt(ordered12.image, reference.image, overlap) && closeAt(reverse.image, reverseReference.image, overlap) &&
        ordered12.image.pixel(overlap) != reverse.image.pixel(overlap);

    const auto wide = makeCohort(true, false);
    const auto wide8 = replay(wide, Mode::Ordered8, Backend::Atlas, false, 0);
    const auto wide12 = replay(wide, Mode::Ordered12, Backend::Atlas, false, 0);
    const auto wideVertices = replay(wide, Mode::Ordered8, Backend::Atlas, true, 0);
    const auto wideReference = replay(wide, Mode::Control, Backend::FrameImage, false, 0);
    const bool widePassed = wide8.complete && wide12.complete && wideVertices.complete && wideReference.complete &&
                            wide8.report["first_frame"].toObject()["quads"].toInt() == 5 && wide8.page99 == 3 &&
                            wide12.page99 == 3 && wide8.image == wide12.image && wide8.image == wideVertices.image &&
                            closeAt(wide8.image, wideReference.image, {38, 20}) &&
                            closeAt(wide8.image, wideReference.image, {41, 20});

    const auto alternating = alternatingCohort();
    const auto costA = replay(alternating, Mode::Control, Backend::Atlas, false, frames);
    const auto costB = replay(alternating, Mode::Ordered8, Backend::Atlas, false, frames);
    const auto costB2 = replay(alternating, Mode::Ordered8, Backend::Atlas, false, frames);
    const auto costA2 = replay(alternating, Mode::Control, Backend::Atlas, false, frames);
    const bool timingPassed = costA.complete && costA2.complete && costB.complete && costB2.complete &&
                              costA.image == costB.image && costA2.image == costB2.image &&
                              costA.measured.drawCalls == 2 && costA2.measured.drawCalls == 2 &&
                              costB.measured.drawCalls == 256 && costB2.measured.drawCalls == 256 &&
                              costA.measured.geometryUploadBytes == costB.measured.geometryUploadBytes &&
                              costA2.measured.geometryUploadBytes == costB2.measured.geometryUploadBytes;

    const auto array8 = replay(cohort, Mode::Array8, Backend::Atlas, false, 0);
    const auto array12 = replay(cohort, Mode::Array12, Backend::Atlas, false, 0);
    const auto arrayReverse = replay(makeCohort(false, true), Mode::Array12, Backend::Atlas, false, 0);
    const auto arrayWide = replay(wide, Mode::Array8, Backend::Atlas, false, 0);
    const auto rejected = replay(cohort, Mode::Array12, Backend::Atlas, false, 0, 8);
    const auto uploadRejected = replay(cohort, Mode::Array12, Backend::Atlas, false, 0, 0, 8);
    const auto vertexRejected = replay(cohort, Mode::Array12, Backend::Atlas, true, 0);
    constexpr quint64 layerBytes = 2048ULL * 2048 * 4;
    const auto arrayUsed = [](const Evidence &e) {
        return e.complete && e.first.atlasArrayDrawCalls == 1 && e.first.drawCalls == 1 && !e.first.atlasArrayFailure &&
               !e.first.atlasArrayGlError;
    };
    const bool arrayPixelsPassed = arrayUsed(array8) && arrayUsed(array12) && arrayUsed(arrayReverse) &&
                                   arrayUsed(arrayWide) && array8.image == ordered8.image &&
                                   array12.image == ordered12.image && arrayReverse.image == reverse.image &&
                                   arrayWide.image == wide8.image && arrayWide.first.submittedQuads == 5 &&
                                   array8.page99 == 1 && array12.page99 == 256 && arrayWide.page99 == 3 &&
                                   array8.seed.atlasArrayLayers == 8 && array8.first.atlasArrayLayers == 8 &&
                                   array8.first.atlasArrayUploadedLayers == 1 && array12.seed.atlasArrayLayers == 8 &&
                                   array12.first.atlasArrayLayers == 12 && array12.first.atlasArrayUploadedLayers == 9;
    const bool fallbackPassed =
        rejected.complete && uploadRejected.complete && vertexRejected.complete &&
        rejected.seed.atlasArrayDrawCalls == 1 && uploadRejected.seed.atlasArrayDrawCalls == 1 &&
        rejected.first.atlasArrayFailure == 2 && uploadRejected.first.atlasArrayFailure == 5 &&
        vertexRejected.first.atlasArrayFailure == 1 && !rejected.first.atlasArrayLayers &&
        !uploadRejected.first.atlasArrayLayers && !vertexRejected.first.atlasArrayLayers &&
        !rejected.first.atlasArrayDrawCalls && !uploadRejected.first.atlasArrayDrawCalls &&
        !vertexRejected.first.atlasArrayDrawCalls && uploadRejected.first.atlasArrayUploadedLayers == 8 &&
        rejected.first.glUploadBytes == 9 * layerBytes && uploadRejected.first.glUploadBytes == 17 * layerBytes &&
        rejected.image == ordered12.image && uploadRejected.image == ordered12.image &&
        vertexRejected.image == ordered12.image;

    Cohort sparse;
    sparse.seedUploads.push_back(whiteSprite(1, {32, 32}, {32, 32}));
    sparse.seed->instances.push_back(makeInstance(1, 1, {8, 8}));
    sparse.frame = sparse.seed;
    const auto sparseArray = replay(sparse, Mode::Array12, Backend::Atlas, false, frames);
    const auto sparseGrouped = replay(sparse, Mode::Cap12, Backend::Atlas, false, frames);
    const bool sparsePassed =
        arrayUsed(sparseArray) && sparseGrouped.complete && sparseArray.image == sparseGrouped.image &&
        sparseArray.seed.atlasArrayLayers == 1 && sparseArray.seed.atlasArrayUploadedLayers == 1 &&
        sparseArray.seed.atlasArrayStorageBytes == layerBytes && sparseArray.measured.atlasArrayLayers == 1 &&
        !sparseArray.measured.atlasArrayUploadedLayers;

    const auto runsA = replay(alternating, Mode::Ordered8, Backend::Atlas, false, frames);
    const auto arrayB = replay(alternating, Mode::Array8, Backend::Atlas, false, frames);
    const auto arrayB2 = replay(alternating, Mode::Array8, Backend::Atlas, false, frames);
    const auto runsA2 = replay(alternating, Mode::Ordered8, Backend::Atlas, false, frames);
    const bool arrayCostPassed = runsA.complete && runsA2.complete && arrayUsed(arrayB) && arrayUsed(arrayB2) &&
                                 runsA.image == arrayB.image && runsA2.image == arrayB2.image &&
                                 runsA.measured.drawCalls == 256 && runsA2.measured.drawCalls == 256 &&
                                 arrayB.measured.drawCalls == 1 && arrayB2.measured.drawCalls == 1 &&
                                 arrayB.measured.geometryUploadBytes == runsA.measured.geometryUploadBytes + 256 * 4 &&
                                 arrayB2.measured.geometryUploadBytes == runsA2.measured.geometryUploadBytes + 256 * 4;
    const auto reserved = replay(cohort, Mode::Preallocated12, Backend::Atlas, false, 0);
    const auto named = replay(cohort, Mode::Samplers12, Backend::Atlas, false, 0);
    const auto named8 = replay(cohort, Mode::Samplers8, Backend::Atlas, false, 0);
    const auto namedWide = replay(wide, Mode::Samplers8, Backend::Atlas, false, 0);
    const auto namedReverse = replay(makeCohort(false, true), Mode::Samplers12, Backend::Atlas, false, 0);
    const auto unitRejected = replay(cohort, Mode::Samplers12, Backend::Atlas, false, 0, 0, -1, 8, true);
    const auto pageRejected = replay(cohort, Mode::Samplers12, Backend::Atlas, false, 0, 0, 8, 0, true);
    const auto frameFallback = replay(cohort, Mode::Samplers12, Backend::Atlas, false, 0, 0, -1, 0, true, true);
    const bool samplerParity =
        frameFallback.complete && frameFallback.image == reference.image && named.complete && named8.complete &&
        namedWide.complete && namedReverse.complete && named.image == ordered12.image &&
        named8.image == ordered8.image && namedReverse.image == reverse.image && namedWide.image == wide8.image &&
        namedWide.first.submittedQuads == 5 && namedWide.page99 == 3 && named8.first.repackSuccesses &&
        named8.first.atlasSamplerUploads == 1 && named8.first.glUploadBytes == layerBytes &&
        named.first.atlasSamplerUploads == 1 && named.first.glUploadBytes == layerBytes &&
        named.first.glAllocationBytes == layerBytes && named.first.atlasSamplerUnits == 9 &&
        !named.first.atlasArrayLayers && unitRejected.complete && pageRejected.complete &&
        unitRejected.first.atlasArrayFailure == 7 && pageRejected.first.atlasArrayFailure == 5 &&
        !unitRejected.first.atlasSamplerDrawCalls && !pageRejected.first.atlasSamplerDrawCalls &&
        unitRejected.image == ordered12.image && pageRejected.image == ordered12.image;
    const auto namedSparse = replay(sparse, Mode::Samplers12, Backend::Atlas, false, frames);
    const auto reservedSparse = replay(sparse, Mode::Preallocated12, Backend::Atlas, false, frames);
    const bool sparseContrast =
        reservedSparse.complete && namedSparse.complete && reservedSparse.image == sparseArray.image &&
        namedSparse.image == sparseArray.image && reservedSparse.seed.glAllocationBytes == 12 * layerBytes &&
        namedSparse.seed.glAllocationBytes == layerBytes && reservedSparse.seed.glUploadBytes == layerBytes &&
        namedSparse.seed.glUploadBytes == layerBytes && namedSparse.seed.atlasSamplerUnits == 1 &&
        !namedSparse.first.glUploadBytes && !reservedSparse.first.glUploadBytes;
    const auto perfSamplerA = replay(alternating, Mode::Samplers12, Backend::Atlas, false, frames);
    const auto perfArrayB = replay(alternating, Mode::Array12, Backend::Atlas, false, frames);
    const auto perfArrayB2 = replay(alternating, Mode::Array12, Backend::Atlas, false, frames);
    const auto perfSamplerA2 = replay(alternating, Mode::Samplers12, Backend::Atlas, false, frames);
    const bool samplerTiming = perfSamplerA.complete && perfArrayB.complete && perfArrayB2.complete &&
                               perfSamplerA2.complete && perfSamplerA.image == runsA.image &&
                               perfSamplerA2.image == runsA.image && perfArrayB.image == runsA.image &&
                               perfArrayB2.image == runsA.image && perfSamplerA.measured.submittedQuads == 256 &&
                               perfSamplerA.measured.geometryUploadBytes == perfArrayB.measured.geometryUploadBytes;
    bool transition = reserved.complete && reserved.image == ordered12.image && !reserved.first.glAllocationBytes &&
                      reserved.seed.glAllocationBytes == 12 * layerBytes && reserved.first.glUploadBytes == layerBytes;
    QJsonArray growth;
    for (const auto &[start, finish] : {std::pair{8, 9}, std::pair{9, 12}}) {
        const auto pages = coloredPages(start, finish);
        const auto runs = replay(pages, Mode::Ordered12, Backend::Atlas, false, 0);
        const auto growing = replay(pages, Mode::Array12, Backend::Atlas, false, 0);
        const auto fixed = replay(pages, Mode::Preallocated12, Backend::Atlas, false, 0);
        const auto units = replay(pages, Mode::Samplers12, Backend::Atlas, false, 0);
        const auto state = replay(pages, Mode::Samplers12, Backend::Atlas, false, 0, 0, -1, 0, true);
        bool exact = runs.complete && growing.complete && fixed.complete && units.complete && state.complete &&
                     runs.image == growing.image && runs.image == fixed.image && runs.image == units.image &&
                     runs.image == state.image;
        for (int id = 1; id <= finish && exact; ++id) {
            const auto point = QPoint{20 + (id - 1) % 6 * 40, 20 + (id - 1) / 6 * 60};
            exact &= runs.image.pixelColor(point) == QColor(10 + id * 17, 245 - id * 15, id * 11);
        }
        const auto delta = quint64(finish - start) * layerBytes;
        for (const auto *arm : {&runs, &growing, &fixed, &units})
            exact &= arm->seed.atlasPageCount == start && arm->first.atlasPageCount == finish &&
                     arm->first.submittedQuads == finish && !arm->first.repackSuccesses;
        exact &= units.first.glUploadBytes == delta && units.first.glAllocationBytes == delta &&
                 units.first.atlasSamplerUnits == finish && fixed.first.glUploadBytes == delta &&
                 !fixed.first.glAllocationBytes && fixed.seed.glAllocationBytes == 12 * layerBytes &&
                 growing.first.glUploadBytes == (start == 8 ? 9 * layerBytes : delta) &&
                 growing.first.glAllocationBytes == (start == 8 ? 12 * layerBytes : 0);
        transition &= exact;
        growth.append(QJsonObject{{"from", start},
                                  {"to", finish},
                                  {"exact", exact},
                                  {"runs", runs.report},
                                  {"growable", growing.report},
                                  {"preallocated", fixed.report},
                                  {"samplers", units.report},
                                  {"state_probe", state.report}});
    }
    const bool success = orderPassed && widePassed && timingPassed && arrayPixelsPassed && fallbackPassed &&
                         sparsePassed && arrayCostPassed && samplerParity && sparseContrast && samplerTiming &&
                         transition;

    const QJsonObject report{
        {"success", success},
        {"named_pixels_and_fallback", samplerParity},
        {"named_sparse_and_reserved", sparseContrast},
        {"named_timing_abba", samplerTiming},
        {"capacity_transitions", transition},
        {"colored_page_growth", growth},
        {"frame_fallback_state", frameFallback.report},
        {"samplers12", named.report},
        {"samplers8", named8.report},
        {"preallocated12", reserved.report},
        {"samplers_reverse", namedReverse.report},
        {"samplers_wide", namedWide.report},
        {"unit_limit_rejected", unitRejected.report},
        {"named_upload_rejected", pageRejected.report},
        {"named_sparse", namedSparse.report},
        {"preallocated_sparse", reservedSparse.report},
        {"samplers_array_abba",
         QJsonArray{perfSamplerA.report, perfArrayB.report, perfArrayB2.report, perfSamplerA2.report}},
        {"same_cohort_cross_page", orderPassed},
        {"same_cohort_multitile", widePassed},
        {"same_cohort_cost_abba", timingPassed},
        {"array_same_cohort_pixels", arrayPixelsPassed},
        {"array_fallback_capacity_upload_vertex", fallbackPassed},
        {"array_sparse_no_eager_allocation", sparsePassed},
        {"array_same_cohort_cost_abba", arrayCostPassed},
        {"array8", array8.report},
        {"array12", array12.report},
        {"array_reverse", arrayReverse.report},
        {"array_wide", arrayWide.report},
        {"array_budget_rejected", rejected.report},
        {"array_upload_rejected", uploadRejected.report},
        {"array_vertex_rejected", vertexRejected.report},
        {"array_sparse", sparseArray.report},
        {"grouped_sparse", sparseGrouped.report},
        {"array_abba", QJsonArray{runsA.report, arrayB.report, arrayB2.report, runsA2.report}},
        {"grouped8", grouped8.report},
        {"grouped12", grouped12.report},
        {"ordered8", ordered8.report},
        {"ordered12", ordered12.report},
        {"vertices8", vertices8.report},
        {"vertices12", vertices12.report},
        {"frame_image", reference.report},
        {"reverse_order", reverse.report},
        {"reverse_frame_image", reverseReference.report},
        {"wide_ordered8", wide8.report},
        {"wide_ordered12", wide12.report},
        {"wide_vertices8", wideVertices.report},
        {"wide_frame_image", wideReference.report},
        {"alternating_abba", QJsonArray{costA.report, costB.report, costB2.report, costA2.report}}};
    QSaveFile output(app.arguments().at(1));
    const auto bytes = QJsonDocument(report).toJson();
    return output.open(QIODevice::WriteOnly) && output.write(bytes) == bytes.size() && output.commit() && success ? 0
                                                                                                                  : 3;
}
