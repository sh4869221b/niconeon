#include "comments/CommentTimeline.hpp"
#include "danmaku/DanmakuController.hpp"
#include "danmaku/DanmakuRenderStyle.hpp"

#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSemaphore>
#include <QSet>
#include <QVariantMap>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <memory>

namespace {
using namespace niconeon;
constexpr int kInitialWindowMs = 100;
constexpr qsizetype kInitialCount = 8;
constexpr qsizetype kInitialBytes = 512 * 1024;
constexpr int kStartLimitMs = 1000;

enum class Arm { Control, Prepare, PrepareAndGate };

struct Scenario {
    QString name;
    int count;
    int styles;
    int dataAtMs;
    int mediaReadyAtMs;
    bool hidden = false;
    bool filtered = false;
    bool replaceDuringPaint = false;
    int workerDelayMs = 0;
    qreal speed = 1;
    bool oversized = false;
    bool invalidateFilterQuery = false;
};

CommentList eventsFor(const Scenario &scenario) {
    CommentList events;
    for (int i = 0; i < scenario.count; ++i) {
        const auto key = QString::number(i % scenario.styles);
        QString text = QStringLiteral("始め %1 WELCOME العربية é").arg(key);
        if (scenario.oversized)
            text = QString(224, QLatin1Char('W')) + key;
        events.append({QString::number(i), i < 24 ? 0 : 42, QStringLiteral("source-fixture"), text});
    }
    return events;
}

struct Window {
    QStringList keys;
    qsizetype density = 0;
    qsizetype metadataBytes = 0;
};

Window selectWindow(const CommentList &events, const FilterEngine &filters) {
    constexpr qsizetype maxRows = 64;
    constexpr qsizetype maxTextUnits = 256;
    constexpr qsizetype maxMetadataBytes = 4096;
    constexpr qsizetype maxOptionalRegex = 64;
    Window window;
    qsizetype regex = 0;
    for (qsizetype i = 0; i < std::min(events.size(), maxRows); ++i) {
        const auto &event = events[i];
        if (event.atMs > kInitialWindowMs)
            break;
        const auto hidden = filters.shouldHide(event, [&] { return ++regex > maxOptionalRegex; });
        if (!hidden)
            break;
        if (*hidden || event.text.isEmpty())
            continue;
        ++window.density;
        const auto bytes = qsizetype(sizeof(QChar)) * event.text.size();
        if (window.keys.size() >= kInitialCount || event.text.size() > maxTextUnits ||
            bytes > maxMetadataBytes - window.metadataBytes || window.keys.contains(event.text))
            continue;
        window.metadataBytes += bytes;
        window.keys.append(event.text);
    }
    return window;
}

qint64 percentile(QVector<qint64> values, int percent) {
    if (values.isEmpty())
        return -1;
    std::sort(values.begin(), values.end());
    return values.at((values.size() * percent + 99) / 100 - 1);
}

void pumpUntil(const QElapsedTimer &clock, qint64 untilUs) {
    while (clock.nsecsElapsed() / 1000 < untilUs) {
        QCoreApplication::processEvents();
        QThread::msleep(1);
    }
    QCoreApplication::processEvents();
}

QString armName(Arm arm) {
    switch (arm) {
    case Arm::Control:
        return QStringLiteral("control");
    case Arm::Prepare:
        return QStringLiteral("prepare");
    case Arm::PrepareAndGate:
        return QStringLiteral("prepare-gate");
    }
    return {};
}
} // namespace

class StartupRasterProof {
  public:
    explicit StartupRasterProof(const Scenario &scenario)
#ifdef NICONEON_STARTUP_PROOF
        : controller(nullptr,
                     [delay = scenario.workerDelayMs, calls = 0]() mutable {
                         if (calls++ == 0 && delay > 0)
                             QThread::msleep(static_cast<unsigned long>(delay));
                     })
#endif
    {
        controller.setGlyphWarmupEnabled(false);
        controller.setViewportSize(640, 1600);
        controller.setPlaybackRate(scenario.speed);
        controller.setRenderDevicePixelRatio(1.25);
        // Geometry continues at the unmodified simulated media clock.
        controller.setPlaybackPaused(false);
    }

    ~StartupRasterProof() {
        QObject::disconnect(initialWake);
#ifdef NICONEON_STARTUP_PROOF
        QObject::disconnect(initialObserved);
        QObject::disconnect(initialPosted);
#endif
    }

    void prepare(const QStringList &keys, const QElapsedTimer &clock) {
#ifdef NICONEON_STARTUP_PROOF
        if (keys.isEmpty())
            return;
        keysForResult = keys;
        QFont font;
        font.setPixelSize(DanmakuRenderStyle::kTextPixelSize);
        capturedFont = font;
        recipeDpr = std::round(controller.m_renderDevicePixelRatio * 1000) / 1000;
        QVector<DanmakuTextSpriteCache::PaintRecipe> work;
        work.reserve(keys.size());
        for (qsizetype i = 0; i < keys.size(); ++i)
            work.append({static_cast<DanmakuSpriteId>(i + 1), keys[i], font, {}, {}, recipeDpr});

        generation = controller.m_rasterGeneration;
        controller.m_paintingSpriteIds.fill(0, keys.size());
        QObject::disconnect(&controller.m_rasterWorker, &DanmakuRasterWorker::resultReady, &controller,
                            &DanmakuController::finishSpriteRaster);
        initialRequestUs = clock.nsecsElapsed() / 1000;
        initialObserved = QObject::connect(
            &controller.m_rasterWorker, &DanmakuRasterWorker::resultReady, &controller,
            [timestamp = actualPostedUs, clock] { timestamp->store(clock.nsecsElapsed() / 1000); },
            Qt::DirectConnection);
        initialWake = QObject::connect(
            &controller.m_rasterWorker, &DanmakuRasterWorker::resultReady, &controller,
            [&] {
                auto result = controller.m_rasterWorker.takeResult(true);
                if (!result)
                    return;
                initialDone = true;
                workerReadyUs = clock.nsecsElapsed() / 1000;
                if (generation == controller.m_rasterGeneration) {
                    prepared = std::move(result->uploads);
                    images = prepared.size();
                    for (const auto &upload : prepared)
                        bytes += upload.image.sizeInBytes();
                } else {
                    staleRejected = true;
                    releaseReservation();
                }
            },
            Qt::QueuedConnection);
        initialPosted = QObject::connect(
            &controller.m_rasterWorker, &DanmakuRasterWorker::resultReady, &controller,
            [posted = postedBarrier] { posted->release(); }, Qt::DirectConnection);
        if (!controller.m_rasterWorker.isRunning())
            controller.m_rasterWorker.start();
        controller.m_rasterWorker.submit(generation, std::move(work), kInitialBytes);
#else
        Q_UNUSED(keys)
        Q_UNUSED(clock)
#endif
    }

    void finishIfUseful() {
#ifdef NICONEON_STARTUP_PROOF
        if (!initialDone || !initialWake || !admissionAttempted)
            return;
        // Only the first live admission can claim the startup proof images.
        // Actual cache registration supplies all sprite IDs.
        if (generation == controller.m_rasterGeneration) {
            QFont font;
            font.setPixelSize(DanmakuRenderStyle::kTextPixelSize);
            const auto liveDpr = std::round(controller.m_renderDevicePixelRatio * 1000) / 1000;
            if (font == capturedFont && liveDpr == recipeDpr) {
                for (auto &upload : prepared) {
                    const auto text = keysForResult.value(upload.spriteId - 1);
                    const auto rasterId = controller.m_textSpriteCache.m_spriteIds.value(
                        {text, font.pixelSize(), qRound(recipeDpr * 1000)});
                    auto raster = controller.m_textSpriteCache.m_rasters.find(rasterId);
                    if (!controller.m_activeSpriteReferences.contains(rasterId) ||
                        raster == controller.m_textSpriteCache.m_rasters.end() ||
                        raster->state != DanmakuTextSpriteCache::RasterState::Pending ||
                        raster->widthEstimate != upload.logicalSize.width()) {
                        continue;
                    }
                    controller.m_textSpriteCache.m_pendingRasters.erase(raster->requestOrder);
                    raster->state = DanmakuTextSpriteCache::RasterState::Baked;
                    upload.spriteId = rasterId;
                    QMutexLocker lock(&controller.m_pendingSpriteUploadsMutex);
                    controller.m_pendingSpriteUploads.append(std::move(upload));
                    ++reused;
                }
            }
        } else {
            staleRejected = true;
        }
        prepared.clear();
        releaseReservation();
        controller.schedulePendingSpriteRaster();
#endif
    }

    void collectOrdinaryReady() {
#ifdef NICONEON_STARTUP_ASYNC
        // The startup callback is the sole consumer of its reservation,
        // including the interval after worker publication and before its wake.
        if (!initialWake)
            controller.collectReadySpriteRaster();
#endif
    }

#ifdef NICONEON_STARTUP_PROOF
    bool proveExclusiveClaim() {
        if (!initialWake)
            return false;
        if (!postedBarrier->tryAcquire(1, 3000))
            return false;
        if (!controller.m_rasterWorker.hasReadyResult())
            return false;
        collectOrdinaryReady();
        if (!controller.m_rasterWorker.hasReadyResult())
            return false;
        QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);
        return initialDone && images > 0 && controller.takePendingSpriteUploads().isEmpty();
    }
#endif

    void expirePreparation() {
#ifdef NICONEON_STARTUP_PROOF
        if (initialWake && !initialDone)
            controller.cancelSpriteRaster();
#endif
    }

    void replaceSource() {
        controller.resetForSeek();
        controller.resetGlyphSession();
        controller.setRenderDevicePixelRatio(1.5);
    }

    qint64 workerPostedTime() const {
#ifdef NICONEON_STARTUP_PROOF
        return actualPostedUs->load();
#else
        return -1;
#endif
    }

    DanmakuController controller;
    qint64 initialRequestUs = -1;
    bool admissionAttempted = false;
    bool initialDone = false;
    bool staleRejected = false;
    qsizetype reused = 0;
    qsizetype images = 0;
    qsizetype bytes = 0;
    qint64 workerReadyUs = -1;

  private:
#ifdef NICONEON_STARTUP_PROOF
    void releaseReservation() {
        QObject::disconnect(initialWake);
        QObject::disconnect(initialObserved);
        QObject::disconnect(initialPosted);
        initialWake = {};
        controller.m_paintingSpriteIds.clear();
        QObject::connect(&controller.m_rasterWorker, &DanmakuRasterWorker::resultReady, &controller,
                         &DanmakuController::finishSpriteRaster, Qt::QueuedConnection);
    }

    const std::shared_ptr<std::atomic<qint64>> actualPostedUs = std::make_shared<std::atomic<qint64>>(-1);
    const std::shared_ptr<QSemaphore> postedBarrier = std::make_shared<QSemaphore>();
    QMetaObject::Connection initialObserved;
    QMetaObject::Connection initialPosted;
    QVector<DanmakuSpriteUpload> prepared;
    QStringList keysForResult;
    QFont capturedFont;
    qreal recipeDpr = 0;
    quint64 generation = 0;
#endif
    QMetaObject::Connection initialWake;
};

static bool run(const Scenario &scenario, Arm arm, int trial) {
    using namespace niconeon;
    QElapsedTimer clock;
    clock.start();
    StartupRasterProof proof(scenario);
    const auto events = eventsFor(scenario);
    FilterEngine filters;
    if (scenario.filtered && !filters.addRegexFilter({1, QStringLiteral(".+"), {}}))
        return false;

    Window window;
    std::unique_ptr<CommentTimeline> timeline;
    if (!scenario.hidden && scenario.dataAtMs == 0) {
        timeline = std::make_unique<CommentTimeline>(QStringLiteral("known"), events);
        if (arm != Arm::Control) {
            window = selectWindow(events, filters);
            proof.prepare(window.keys, clock);
        }
    }
    if (scenario.replaceDuringPaint)
        proof.replaceSource();
    if (scenario.invalidateFilterQuery) {
        if (!filters.addRegexFilter({2, QStringLiteral(".+"), {}}))
            return false;
        proof.controller.resetForSeek();
        window = {};
    }

    // Model clock and eligibility only. This nested event processing occurs in
    // the standalone diagnostic and never in the real application's open path.
    pumpUntil(clock, 1000 * scenario.mediaReadyAtMs);
    const auto openEarliestUs = clock.nsecsElapsed() / 1000;
    const bool gateEligible = arm == Arm::PrepareAndGate && timeline && !window.keys.isEmpty() &&
                              window.density >= kInitialCount && !scenario.replaceDuringPaint;
    const char *gateReason = gateEligible ? "ready" : "bypass";
    if (gateEligible) {
        while (!proof.initialDone && clock.elapsed() < kStartLimitMs)
            pumpUntil(clock, clock.nsecsElapsed() / 1000 + 1000);
        if (!proof.initialDone) {
            gateReason = "deadline";
            proof.expirePreparation();
        }
    }
    const auto startUs = clock.nsecsElapsed() / 1000;
    QMap<QString, qint64> admission;
    QMap<QString, qint64> admissionMedia;
    QMap<QString, qint64> visibleStart;
    QMap<QString, bool> readyAtVisibleStart;
    QMap<QString, qint64> receipt;
    QHash<DanmakuSpriteId, qint64> spriteReceipt;
    QHash<DanmakuSpriteId, QByteArray> spritePixels;
    QHash<QString, DanmakuSpriteId> actualSprites;
    QVector<qint64> frameWork;
    QVector<qint64> delivery;
    QJsonObject notice;
    qsizetype firstReceived = 0;
    qsizetype peakBytes = 0;
    qsizetype peakImages = 0;
    bool exact = true;
    for (int phase = 0; phase <= 384; phase += 16) {
        pumpUntil(clock, startUs + phase * 1000);
        const auto t0 = clock.nsecsElapsed() / 1000;
        if (!timeline && !scenario.hidden && scenario.dataAtMs >= 0 && phase >= scenario.dataAtMs)
            timeline = std::make_unique<CommentTimeline>(QStringLiteral("late-arrival"), events);
        const auto mediaMs = static_cast<qint64>(phase * scenario.speed);
        if (timeline) {
            const auto tick =
                timeline->process({{mediaMs, false, false}}, filters, makeRuntimeProfile(RuntimeProfile::High));
            if (!tick)
                return false;
            QVariantList variants;
            for (const auto &event : tick->emitComments) {
                exact &= !admission.contains(event.commentId);
                admission.insert(event.commentId, t0);
                admissionMedia.insert(event.commentId, mediaMs);
                variants.append(QVariantMap{{"comment_id", event.commentId},
                                            {"at_ms", event.atMs},
                                            {"user_id", event.userId},
                                            {"text", event.text}});
            }
            if (!variants.isEmpty()) {
                proof.controller.appendComments(variants, mediaMs);
                proof.admissionAttempted = true;
            }
        }
        proof.finishIfUseful();
        proof.collectOrdinaryReady();
        const auto uploads = proof.controller.takePendingSpriteUploads();
        qsizetype batchBytes = 0;
        const auto t1 = clock.nsecsElapsed() / 1000;
        for (const auto &upload : uploads) {
            exact &= !spriteReceipt.contains(upload.spriteId);
            spriteReceipt.insert(upload.spriteId, t1);
            spritePixels.insert(
                upload.spriteId,
                QCryptographicHash::hash(QByteArrayView(reinterpret_cast<const char *>(upload.image.constBits()),
                                                        upload.image.sizeInBytes()),
                                         QCryptographicHash::Sha256));
            batchBytes += upload.image.sizeInBytes();
        }
        exact &= uploads.size() <= kInitialCount && (uploads.size() <= 1 || batchBytes <= kInitialBytes);
        peakBytes = std::max(peakBytes, batchBytes);
        peakImages = std::max(peakImages, uploads.size());
        for (const auto &row : proof.controller.renderSnapshot()->instances) {
            actualSprites.insert(row.commentId, row.spriteId);
            if (!visibleStart.contains(row.commentId) && row.x < 640 && row.x + row.widthEstimate > 0 && row.y < 1600) {
                visibleStart.insert(row.commentId, mediaMs);
                readyAtVisibleStart.insert(row.commentId, spriteReceipt.contains(row.spriteId));
            }
            if (!receipt.contains(row.commentId) && spriteReceipt.contains(row.spriteId))
                receipt.insert(row.commentId,
                               std::max(spriteReceipt.value(row.spriteId), admission.value(row.commentId)));
        }
        if (phase == 0)
            firstReceived = receipt.size();
        for (const int sample : {0, 16, 64, 128, 384}) {
            if (phase == sample)
                notice.insert(QString::number(sample), receipt.size());
        }
        frameWork.append(t1 - t0);
    }
    for (auto it = receipt.cbegin(); it != receipt.cend(); ++it)
        delivery.append(it.value() - admission.value(it.key()));

    const qsizetype expected =
        (scenario.hidden || scenario.filtered || scenario.invalidateFilterQuery || scenario.dataAtMs < 0)
            ? 0
            : events.size();
    exact &= admission.size() == expected && actualSprites.size() == expected && receipt.size() <= expected;
    exact &= proof.images <= kInitialCount && (proof.images <= 1 || proof.bytes <= kInitialBytes);
    QJsonArray idData;
    QJsonArray missing;
    QCryptographicHash pixels(QCryptographicHash::Sha256);
    qsizetype readyAtEntry = 0;
    for (const auto &event : events) {
        if (!admission.contains(event.commentId))
            continue;
        if (!receipt.contains(event.commentId))
            missing.append(event.commentId);
        pixels.addData(event.commentId.toUtf8());
        pixels.addData(spritePixels.value(actualSprites.value(event.commentId)));
        readyAtEntry += readyAtVisibleStart.value(event.commentId);
        idData.append(
            QJsonObject{{"id", event.commentId},
                        {"at_ms", event.atMs},
                        {"admit_media_ms", admissionMedia.value(event.commentId)},
                        {"admit_wall_us", admission.value(event.commentId)},
                        {"first_viewport_intersection_media_ms", visibleStart.value(event.commentId, -1)},
                        {"cpu_ready_at_first_viewport_intersection", readyAtVisibleStart.value(event.commentId)},
                        {"first_cpu_wall_us", receipt.value(event.commentId, -1)}});
    }
    const QJsonObject row{{"fixture", scenario.name},
                          {"arm", armName(arm)},
                          {"trial", trial},
                          {"media_first_ms", 0},
                          {"speed", scenario.speed},
                          {"gate", QString::fromLatin1(gateReason)},
                          {"admit_ids", admission.size()},
                          {"prepared_metadata_keys", window.keys.size()},
                          {"metadata_utf16_bytes", window.metadataBytes},
                          {"worker_request_wall_us", proof.initialRequestUs},
                          {"worker_image_complete_wall_us", proof.workerPostedTime()},
                          {"gui_prepared_wall_us", proof.workerReadyUs},
                          {"images_painted_before_admission_or_late", proof.images},
                          {"worker_image_bytes", proof.bytes},
                          {"reused_images", proof.reused},
                          {"first_cpu_ids", firstReceived},
                          {"viewport_intersection_ids", visibleStart.size()},
                          {"cpu_ready_at_first_viewport_intersection_ids", readyAtEntry},
                          {"image_bytes_by_id_sha256", QString::fromLatin1(pixels.result().toHex())},
                          {"relative_cpu_ids", notice},
                          {"start_wall_us", startUs},
                          {"extra_start_delay_us", startUs - openEarliestUs},
                          {"max_cpu_image_bytes", peakBytes},
                          {"max_cpu_images", peakImages},
                          {"tick_work_p95_us", percentile(frameWork, 95)},
                          {"tick_work_p99_us", percentile(frameWork, 99)},
                          {"cpu_delay_p95_us", percentile(delivery, 95)},
                          {"cpu_delay_p99_us", percentile(delivery, 99)},
                          {"stale_worker_result_rejected", proof.staleRejected},
                          {"still_missing_ids", missing},
                          {"exact", exact},
                          {"id_times", idData}};
    qInfo().noquote() << QString::fromUtf8(QJsonDocument(row).toJson(QJsonDocument::Compact));
    return exact;
}

int main(int argc, char **argv) {
    qputenv("NICONEON_DANMAKU_WORKER", "off");
    QGuiApplication app(argc, argv);
    const auto args = app.arguments();
    const auto selected = args.size() > 1 ? args.at(1) : QStringLiteral("dense");
    const int repeats = args.size() > 2 ? std::clamp(args.at(2).toInt(), 1, 10) : 1;
#ifdef NICONEON_STARTUP_PROOF
    if (selected == QStringLiteral("exclusive-claim")) {
        QElapsedTimer clock;
        clock.start();
        StartupRasterProof proof({QStringLiteral("barrier"), 1, 1, 0, 0});
        proof.prepare({QStringLiteral("first exact key")}, clock);
        const bool ok = proof.proveExclusiveClaim();
        qInfo() << "startup_exclusive_claim" << ok;
        return ok ? EXIT_SUCCESS : EXIT_FAILURE;
    }
#endif
    const QVector<Scenario> scenarios{
        {QStringLiteral("dense-zero"), 32, 32, 0, 0},
        {QStringLiteral("dense-lead"), 32, 32, 0, 35},
        {QStringLiteral("shared-zero"), 32, 4, 0, 0},
        {QStringLiteral("sparse"), 2, 2, 0, 0},
        {QStringLiteral("late-data"), 24, 24, 100, 0},
        {QStringLiteral("absent-data"), 24, 24, -1, 0},
        {QStringLiteral("filtered"), 24, 24, 0, 0, false, true},
        {QStringLiteral("hidden"), 24, 24, 0, 0, true},
        {QStringLiteral("reset-dpr-half-speed"), 24, 24, 0, 0, false, false, true, 24, .5},
        {QStringLiteral("oversized-leading"), 24, 24, 0, 0, false, false, false, 0, 1., true},
        {QStringLiteral("filter-query-invalidates"), 24, 24, 0, 0, false, false, false, 24, 1., false, true},
        {QStringLiteral("deadline"), 24, 24, 0, 0, false, false, false, 1020},
    };
    if (args.contains(QStringLiteral("warm")) && !run(scenarios.at(3), Arm::Control, -1))
        return EXIT_FAILURE;
    int rows = 0;
    for (int trial = 0; trial < repeats; ++trial) {
        for (const auto &scenario : scenarios) {
            if (selected != QStringLiteral("all") && selected != scenario.name &&
                !(selected == QStringLiteral("dense") && scenario.name.contains(QStringLiteral("dense"))))
                continue;
            for (const auto arm : {Arm::Control, Arm::Prepare, Arm::PrepareAndGate}) {
#ifndef NICONEON_STARTUP_PROOF
                if (arm != Arm::Control)
                    continue;
#endif
                if (!run(scenario, arm, trial))
                    return EXIT_FAILURE;
                ++rows;
            }
        }
    }
    return rows > 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
