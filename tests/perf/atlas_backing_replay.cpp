#include "danmaku/DanmakuRenderNodeItem.hpp"
#include "playback/GraphicsEnvironment.hpp"

#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QOpenGLFramebufferObject>
#include <QOpenGLFunctions>
#include <QPainter>
#include <QQuickGraphicsDevice>
#include <QQuickRenderControl>
#include <QQuickRenderTarget>
#include <QQuickWindow>
#include <QSGSimpleRectNode>
#include <QSaveFile>
#include <QSurfaceFormat>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <thread>

namespace {
constexpr int Pages = 8;
constexpr int Slots = 5;
constexpr int Steps = 128;
constexpr int Warmup = 16;
constexpr auto Period = std::chrono::milliseconds(33);
const QSize Viewport(1280, 720);
const QColor Background(25, 45, 80);
const QColor Stable(230, 18, 24);
const QColor Green(24, 230, 30);
const QColor Violet(168, 24, 230);

class BackgroundItem final : public QQuickItem {
  public:
    explicit BackgroundItem(QQuickItem *parent) : QQuickItem(parent) {
        setFlag(ItemHasContents);
        setSize(Viewport);
    }

  protected:
    QSGNode *updatePaintNode(QSGNode *node, UpdatePaintNodeData *) override {
        return node ? node : new QSGSimpleRectNode(boundingRect(), Background);
    }
};

QImage makeSprite(const QColor &color, int width) {
    QImage image(width, 400, QImage::Format_RGBA8888_Premultiplied);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.fillRect(0, 0, 28, 24, color);
    auto translucent = color;
    translucent.setAlpha(128);
    painter.fillRect(44, 0, 25, 24, translucent);
    painter.fillRect(width - 1, 399, 1, 1, color);
    return image;
}

using KeyGrid = std::array<std::array<DanmakuSpriteId, Slots>, Pages>;

bool nearColor(const QColor &actual, const QColor &expected) {
    return std::abs(actual.red() - expected.red()) <= 2 && std::abs(actual.green() - expected.green()) <= 2 &&
           std::abs(actual.blue() - expected.blue()) <= 2;
}

bool checkPixels(const QImage &pixels, const QColor &newColor, bool seeded) {
    const QColor blend((newColor.red() + Background.red()) / 2, (newColor.green() + Background.green()) / 2,
                       (newColor.blue() + Background.blue()) / 2);
    const QColor fadedEdge((newColor.red() + 7 * Background.red()) / 8, (newColor.green() + 7 * Background.green()) / 8,
                           (newColor.blue() + 7 * Background.blue()) / 8);
    return nearColor(pixels.pixelColor(31, 33), Stable) && nearColor(pixels.pixelColor(58, 33), Background) &&
           (seeded ||
            (nearColor(pixels.pixelColor(90, 99), newColor) && nearColor(pixels.pixelColor(118, 99), Background) &&
             nearColor(pixels.pixelColor(132, 99), blend) && nearColor(pixels.pixelColor(143, 99), blend) &&
             nearColor(pixels.pixelColor(145, 99), fadedEdge) && nearColor(pixels.pixelColor(147, 99), Background)));
}

bool saveJson(const QString &path, const QJsonObject &result) {
    QSaveFile file(path);
    const auto bytes = QJsonDocument(result).toJson();
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit();
}

QString hex64(quint64 value) {
    return QString::number(value, 16);
}

int replay(const QString &mode, bool pixels, const QString &output) {
    QOpenGLContext context;
    QSurfaceFormat format;
    format.setDepthBufferSize(24);
    format.setStencilBufferSize(8);
    context.setFormat(format);
    if (!context.create() || context.isOpenGLES()) {
        qCritical("A desktop OpenGL context is required");
        return 2;
    }
    QOffscreenSurface surface;
    surface.setFormat(context.format());
    surface.create();
    if (!context.makeCurrent(&surface))
        return 2;
    auto *gl = context.functions();
    const auto glString = [gl](GLenum key) {
        return QString::fromLatin1(reinterpret_cast<const char *>(gl->glGetString(key)));
    };
    const auto vendor = glString(GL_VENDOR);
    const auto renderer = glString(GL_RENDERER);
    qInfo().noquote() << "Atlas replay OpenGL:" << vendor << renderer;
    QOpenGLFramebufferObject target(Viewport, QOpenGLFramebufferObject::CombinedDepthStencil);
    if (!target.isValid())
        return 2;

    QQuickRenderControl control;
    QQuickWindow window(&control);
    window.setGeometry(0, 0, Viewport.width(), Viewport.height());
    window.setColor(Background);
    window.setGraphicsDevice(QQuickGraphicsDevice::fromOpenGLContext(&context));
    auto renderTarget = QQuickRenderTarget::fromOpenGLTexture(target.texture(), Viewport);
    renderTarget.setDevicePixelRatio(1);
    window.setRenderTarget(renderTarget);
    if (!control.initialize() || window.effectiveDevicePixelRatio() != 1 ||
        window.rendererInterface()->graphicsApi() != QSGRendererInterface::OpenGL)
        return 2;
    auto *background = new BackgroundItem(window.contentItem());
    auto *item = new DanmakuRenderNodeItem(window.contentItem());
    item->setSize(Viewport);
    item->setZ(background->z() + 1);
    item->configureAtlasDiagnostics(false, false, true, Pages);
    const bool delta = mode != QStringLiteral("full");
    const bool rows = mode == QStringLiteral("delta-rows");
    const bool footprint = mode == QStringLiteral("delta-footprint");
    item->enableAtlasRejectionDiagnostics(false, delta, rows, footprint);
    if (pixels)
        item->enableBackingReplayPageReadback();

    const std::array<QImage, 3> sprites{makeSprite(Stable, 1800), makeSprite(Green, 1860), makeSprite(Violet, 1740)};
    KeyGrid active{};
    DanmakuSpriteId nextId = 0;
    QJsonArray frames;
    QElapsedTimer clock;
    clock.start();
    auto due = std::chrono::steady_clock::now();
    qint64 lastStarted = 0;
    QString error;
    int gpuResults = 0;
    const int stepLimit = pixels ? Warmup : Steps;
    for (int step = 0; step <= stepLimit && error.isEmpty(); ++step) {
        auto frame = DanmakuRenderFramePtr::create();
        QVector<DanmakuSpriteUpload> uploads;
        QVector<QString> expectedNew;
        const auto colorIndex = step ? (step + (step - 1) / Pages) % 2 + 1 : 1;
        const auto churn = step ? (step - 1) % Pages : -1;
        for (int page = 0; page < Pages; ++page) {
            for (int slot = 0; slot < Slots; ++slot) {
                auto &id = active[page][slot];
                if (step == 0 || (page == churn && slot != 0)) {
                    id = ++nextId;
                    const auto &image = sprites.at(slot == 0 ? 0 : colorIndex);
                    uploads.push_back({id, image.size(), image});
                    expectedNew.push_back(QString::number(id));
                }
                const bool stable = page == 0 && slot == 0;
                const bool changing = page == churn && slot == 1;
                frame->instances.push_back({QString::number(id), id,
                                            stable     ? 20.0
                                            : changing ? 76.25
                                                       : 5000.0,
                                            stable     ? 23.0
                                            : changing ? 90.0
                                                       : 5000.0,
                                            1.0, 1800, false, id});
            }
        }

        if (!pixels && step)
            std::this_thread::sleep_until(due);
        due = std::chrono::steady_clock::now() + Period;
        const auto started = clock.nsecsElapsed();
        if (!context.makeCurrent(&surface)) {
            error = QStringLiteral("OpenGL surface is no longer current");
            break;
        }
        item->setAtlasBackingReplayFrame(frame, std::move(uploads));
        control.polishItems();
        control.beginFrame();
        const bool synced = control.sync();
        control.render();
        control.endFrame();
        const auto elapsed = clock.nsecsElapsed() - started;
        const auto batch = item->takeRenderDiagnostics();
        QStringList adopted, seen;
        for (const auto &entry : batch.placements)
            if (entry.outcome == DanmakuRenderDiagnosticsBatch::Placement::Adopted &&
                entry.commentId == QString::number(entry.instance))
                adopted.push_back(entry.commentId);
        for (const auto &entry : batch.submissions)
            seen.push_back(entry.commentId);
        std::sort(expectedNew.begin(), expectedNew.end());
        std::sort(adopted.begin(), adopted.end());
        std::sort(seen.begin(), seen.end());
        if (!synced || batch.frames.size() != 1 || batch.placements.size() != expectedNew.size() ||
            adopted != expectedNew || seen != expectedNew || batch.droppedFrames ||
            batch.droppedSubmissionObservations || batch.placementFailures) {
            error = QStringLiteral("Sync, admission or first draw ID mismatch at step %1").arg(step);
            break;
        }
        const auto &f = batch.frames.first();
        QVector<quint64> expectedActive;
        for (const auto &instance : frame->instances)
            expectedActive.push_back(instance.placementInstance);
        std::sort(expectedActive.begin(), expectedActive.end());
        auto drawn = f.replaySubmittedIds;
        std::sort(drawn.begin(), drawn.end());
        const bool workMatches = f.frameSequence == quint64(step + 1) && f.setFrameNs > 0 && f.replaySubmittedAtlas &&
                                 f.replayShelfDigest && f.replaySubmissionDigest && !f.replaySubmissionInvalid &&
                                 drawn == expectedActive && f.submittedInstances == Pages * Slots &&
                                 f.submittedQuads == Pages * Slots && f.activeInstances == Pages * Slots &&
                                 f.atlasPageCount == Pages && !f.unresidentUnique && !f.missingImageUnique &&
                                 !f.adoptedWithoutResidentImage && f.repackSuccesses == (step != 0) &&
                                 f.backingDeltaFallbacks == 0 && f.backingDeltaRebuilds == (step && delta) &&
                                 (!step || !delta || f.backingTilesPreserved) && !f.backingRowCopyFallbacks &&
                                 f.backingRowCopies == (step && rows ? Slots - 1 : 0) &&
                                 (!(step && rows) || f.backingRowCopyBytes == f.spriteCopyBytes) &&
                                 !f.backingFootprintFallbacks && f.backingFootprintRebuilds == (step && footprint) &&
                                 (!(step && pixels) || !f.replayRebuiltPageSha256.isEmpty());
        if (!workMatches) {
            error = QStringLiteral("Exact shelf, draw or preserved tile work mismatch at step %1").arg(step);
            qWarning() << f.frameSequence << f.atlasPageCount << f.submittedInstances << f.submittedQuads
                       << f.repackSuccesses << f.backingDeltaRebuilds << f.backingTilesPreserved << f.unresidentUnique
                       << f.missingImageUnique;
            break;
        }
        QJsonObject record{{"step", step},
                           {"new_ids", QJsonArray::fromStringList(expectedNew)},
                           {"shelf", hex64(f.replayShelfDigest)},
                           {"submitted", hex64(f.replaySubmissionDigest)},
                           {"draw_calls", f.drawCalls},
                           {"quads", f.submittedQuads},
                           {"rebuilds", f.repackSuccesses},
                           {"preserved", f.backingTilesPreserved},
                           {"start_interval_ns", step ? started - lastStarted : 0},
                           {"render_control_ns", elapsed},
                           {"sync_ns", f.setFrameNs},
                           {"clear_ns", f.pageClearNs},
                           {"clear_bytes", qint64(f.pageClearBytes)},
                           {"copy_ns", f.spriteCopyNs},
                           {"copy_bytes", qint64(f.spriteCopyBytes)},
                           {"row_copy_tiles", f.backingRowCopies},
                           {"row_copy_bytes", qint64(f.backingRowCopyBytes)},
                           {"row_copy_fallbacks", f.backingRowCopyFallbacks},
                           {"footprint_rebuilds", f.backingFootprintRebuilds},
                           {"footprint_fallbacks", f.backingFootprintFallbacks},
                           {"footprint_write_ns", f.backingFootprintWriteNs},
                           {"footprint_clear_bytes", qint64(f.backingFootprintClearBytes)},
                           {"footprint_rects_peak", f.backingFootprintRectsPeak},
                           {"backing_plan_ns", f.backingPlanNs},
                           {"gl_upload_ns", f.glUploadNs},
                           {"gl_upload_bytes", qint64(f.glUploadBytes)},
                           {"render_cpu_ns", f.renderCpuNs},
                           {"gpu_timing_supported", f.gpuTimingSupported},
                           {"gpu_skips", f.gpuSkippedQueries},
                           {"gpu_invalid", f.gpuInvalidResults}};
        QJsonArray drawIds;
        for (const auto id : f.replaySubmittedIds)
            drawIds.append(qint64(id));
        record.insert("draw_ids", drawIds);
        if (f.gpuResultAvailable) {
            record.insert("gpu_for_sequence", qint64(f.gpuMeasuredFrameSequence));
            record.insert("gpu_elapsed_ns", f.gpuElapsedNs);
            ++gpuResults;
        }
        if (pixels) {
            record.insert("rebuilt_page_sha256", f.replayRebuiltPageSha256);
            const auto image = target.toImage().convertToFormat(QImage::Format_RGBA8888);
            if (image.size() != Viewport || !checkPixels(image, colorIndex == 1 ? Green : Violet, step == 0)) {
                error = QStringLiteral("Opaque, transparent or blended pixel witness failed at step %1").arg(step);
                qWarning() << image.pixelColor(31, 33) << image.pixelColor(58, 33) << image.pixelColor(90, 99)
                           << image.pixelColor(118, 99) << image.pixelColor(132, 99) << image.pixelColor(145, 99);
            }
            const QByteArrayView bytes(reinterpret_cast<const char *>(image.constBits()), image.sizeInBytes());
            record.insert("pixels_sha256",
                          QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()));
        }
        frames.append(record);
        lastStarted = started;
    }
    control.invalidate();
    if (!error.isEmpty())
        qCritical().noquote() << error;
    const bool success = error.isEmpty() && frames.size() == stepLimit + 1;
    const QJsonObject result{{"schema", 1},
                             {"success", success},
                             {"error", error},
                             {"mode", mode},
                             {"phase", pixels ? "pixels" : "timing"},
                             {"renderer", renderer},
                             {"vendor", vendor},
                             {"viewport", QJsonArray{Viewport.width(), Viewport.height(), 1}},
                             {"page_limit", Pages},
                             {"warmup_frames", Warmup},
                             {"cadence_ms", int(Period.count())},
                             {"gpu_results", gpuResults},
                             {"frames", frames}};
    return saveJson(output, result) && success ? 0 : 3;
}
} // namespace

int main(int argc, char **argv) {
    niconeon::configureGraphicsEnvironment();
    qputenv("NICONEON_RENDER_DIAGNOSTICS", "1");
    qputenv("NICONEON_DANMAKU_RENDERER", "atlas");
    qputenv("NICONEON_RENDER_GPU_TIMING", "1");
    QGuiApplication app(argc, argv);
    QQuickWindow::setGraphicsApi(QSGRendererInterface::OpenGL);
    const auto args = app.arguments();
    if (args.size() != 4 ||
        (args[1] != "full" && args[1] != "delta" && args[1] != "delta-rows" && args[1] != "delta-footprint") ||
        (args[2] != "pixels" && args[2] != "timing")) {
        qCritical("Usage: atlas_backing_replay full|delta|delta-rows|delta-footprint pixels|timing output.json");
        return 1;
    }
    return replay(args[1], args[2] == "pixels", args[3]);
}
