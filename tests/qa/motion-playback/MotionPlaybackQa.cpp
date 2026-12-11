#include "app/MotionPlaybackQa.hpp"
#include "danmaku/DanmakuRenderFrame.hpp"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QOpenGLContext>
#include <QOpenGLFunctions>
#include <QQuickWindow>
#include <QSaveFile>
#include <QSettings>
#include <QSize>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <utility>

namespace {
constexpr auto fixtureSha = "6515210c9021160ae19f65e3237d092bee684a9a9247b68f55a5a61965227af4";
constexpr int sampleLimit = 10000;
struct Samples {
    QVector<qint64> us;
    int overflow = 0;

    void append(qint64 v) {
        if (us.size() < sampleLimit)
            us.append(v);
        else
            ++overflow;
    }
};
struct Census {
    std::array<int, motionqa::maxIds> counts{};
    int foreign = 0;

    void add(int id) {
        if (id < 0 || id >= motionqa::maxIds)
            ++foreign;
        else
            ++counts[id];
    }
};
struct Gui {
    Census attempts, activations;
    Samples frames;
    Samples overlayDispatch;
    Samples overlayLatestDispatch;
    int overlayReceivedTotal = 0;
    int overlayCoalescedTotal = 0;
    int overlayDispatchedTotal = 0;
    int overlayCoalesced = 0;
    int offered = 0;
    int targetFps = 0;
    qsizetype emitCap = -1;
    bool sourceTextCoalescing = true;
    int peak = 0;
    int active = 0;
    int fallbackTicks = 0;
    int reentriesAtCap = 0;
    int motionRequests = 0;
    int syncRequests = 0;
    qint64 latestPosition = 0;
    qint64 requestRows = 0;
    qint64 requestedUpserts = 0;
    qint64 requestedRemoves = 0;
    qint64 resetIntents = 0;
    qint64 resetRequests = 0;
    qint64 editsCombined = 0;
    qint64 editsCoveredByReset = 0;
    qint64 acks = 0;
    qint64 rejectedAcks = 0;
    qint64 sourceDrops = 0;
    qint64 sourceCoalesces = 0;
    qint64 sourceEmitted = 0;
    qint64 guiDrops = 0;
    int playerErrors = 0;
    qint64 shutdown = 0;
    qint64 appExit = 0;
    int finalMedia = 0;
    bool mediaGateReached = false;
    bool wasFallback = false;
    bool thisFallback = false;
    bool sourceReady = false;
    bool capInjected = false;
    bool capWitnessFaded = false;
} gui;
struct CadenceFrame {
    qint64 frame = 0;
    qint64 begin = 0;
    qint64 syncBegin = 0;
    qint64 syncEnd = 0;
    qint64 renderEnd = 0;
    qint64 swap = 0;
    qint64 mediaBegin = 0;
    qint64 mediaEnd = 0;
    quint64 snapshot = 0;
    qint64 snapshotPublished = 0;
    bool overlaySynchronized = false;
    quint64 overlayRequests = 0;
    quint64 videoRequests = 0;
    qint64 workerRequest = 0;
    qint64 workerAck = 0;
    bool newVideo = false;
};
struct Render {
    Census gl, geometry;
    Samples swaps, sync;
    QSize viewport;
    qreal dpr = 0;
    qint64 lastSwap = 0;
    int videoSwaps = 0;
    int submittedQuads = 0;
    int duplicateDraws = 0;
    int duplicateGeometry = 0;
    int invalidGeometry = 0;
    int traceMismatch = 0;
    int rasterFallback = 0;
    int samples = 0;
    int backwards = 0;
    QString renderer;
    QJsonArray witnesses;
    std::array<quint32, motionqa::maxIds> lastDraw{};
    std::array<quint32, motionqa::maxIds> lastGeometry{};
    std::array<qreal, motionqa::maxIds> lastX{};
    quint32 frame = 0;
    quint32 syncSequence = 0;
    qint64 syncBegin = 0;
    bool newVideo = false;
    bool capturing = true;
    CadenceFrame cadence;
    QVector<CadenceFrame> cadenceFrames;
    int cadenceOverflow = 0;
} render;
QMutex renderMutex;
std::atomic<qint64> mediaPosition{0};
QString resultPath;
int inputRate = 0;
int inputSeconds = 0;
bool smoke = false;
bool capReplay = false;
bool hostWindow = false;
bool positiveMediaObserved = false;
bool cadenceEnabled = false; // Set before creating the app window, then immutable.
int pacingDelayMs = -1;
bool nextEventPacing = false;
qint64 firstFeedClock = 0;
quint64 publicationSequence = 0;
std::atomic<quint64> overlayRequests{0}, videoRequests{0};
std::atomic<qint64> workerRequestedAt{0}, workerAcknowledgedAt{0};

int idOf(QStringView text) {
    bool valid = false;
    const int n = text.toInt(&valid);
    return valid ? n : -1;
}

QJsonObject census(const Census &seen, bool repeatedAllowed) {
    QJsonArray ids, duplicates;
    qint64 visits = 0;
    for (int i = 0; i < motionqa::maxIds; ++i) {
        const auto n = seen.counts[i];
        if (n) {
            ids.append(i);
            visits += n;
        }
        if (!repeatedAllowed && n > 1)
            duplicates.append(i);
    }
    return {{"ids", ids}, {"visits", visits}, {"duplicate_ids", duplicates}, {"foreign", seen.foreign}};
}
QJsonObject samples(const Samples &s) {
    QJsonArray values;
    for (auto t : s.us)
        values.append(t);
    return {{"us", values}, {"overflow", s.overflow}};
}
bool timingWindow(qint64 pos) {
    if (capReplay)
        return pos >= 2000 && pos < 10000;
    return smoke ? pos >= motionqa::feedStartMs + 200 && pos < motionqa::feedStartMs + 1400
                 : pos >= motionqa::feedStartMs + 1000 && pos < motionqa::feedStartMs + inputSeconds * 1000;
}
bool timingWindow() {
    return timingWindow(mediaPosition.load(std::memory_order_relaxed));
}
} // namespace

qint64 motionqa::now() {
    return std::chrono::duration_cast<std::chrono::microseconds>(
               std::chrono::steady_clock::now().time_since_epoch()).count();
}

void motionqa::stage(const char *name) {
    QFile file(resultPath + QStringLiteral(".lifecycle.log"));
    if (file.open(QIODevice::WriteOnly | QIODevice::Append)) {
        file.write(QByteArray::number(now()) + ' ' + name + '\n');
        file.flush();
    }
}

bool motionqa::configure() {
    const auto root = qEnvironmentVariable("NICONEON_MOTION_AB_PRIVATE");
    const auto clip = qEnvironmentVariable("NICONEON_AUTO_VIDEO_PATH");
    resultPath = qEnvironmentVariable("NICONEON_MOTION_AB_RESULT");
    const auto mode = qEnvironmentVariable("NICONEON_MOTION_AB_MODE");
    smoke = mode == "hosted" || mode == "cap-replay-hosted";
    capReplay = mode == "cap-replay" || mode == "cap-replay-hosted";
    inputRate = qEnvironmentVariableIntValue("NICONEON_MOTION_AB_RATE");
    inputSeconds = qEnvironmentVariableIntValue("NICONEON_MOTION_AB_SECONDS");
    cadenceEnabled = qEnvironmentVariableIntValue("NICONEON_MOTION_CADENCE") == 1;
    const auto pacing = qEnvironmentVariable("NICONEON_MOTION_OVERLAY_PACING");
    if (!pacing.isEmpty()) {
        if (!cadenceEnabled || capReplay || qEnvironmentVariable("NICONEON_DANMAKU_WORKER") != "on")
            return false;
        if (pacing == "immediate")
            pacingDelayMs = 0;
        else if (pacing == "next-event") {
            pacingDelayMs = 0;
            nextEventPacing = true;
        } else if (pacing == "delay-4ms")
            pacingDelayMs = 4;
        else
            return false;
    }
    if (cadenceEnabled)
        render.cadenceFrames.reserve(sampleLimit);
    if (qEnvironmentVariable("NICONEON_MOTION_AB_GUARD") != "memory-profile-v1" ||
        qEnvironmentVariable("QT_DISABLE_SHADER_DISK_CACHE") != "1" ||
        qEnvironmentVariable("QML_DISK_CACHE") != "aot" ||
        qEnvironmentVariable("NICONEON_MPV_AO") != "null" || root.isEmpty() || !QDir(root).exists() ||
        resultPath.isEmpty() || QFileInfo::exists(resultPath) ||
        QFileInfo(clip).absolutePath() != QDir(root).absolutePath() || QFileInfo(clip).fileName() != "sm90001.mp4" ||
        !((mode == "hosted" && inputRate == 100 && inputSeconds == 1) ||
          (capReplay && inputRate == 0 && inputSeconds == 0) ||
          (mode == "physical" && ((inputSeconds == 30 && (inputRate == 100 || inputRate == 200 || inputRate == 400)) ||
                                 (inputSeconds == 9 && inputRate == 600)))))
        return false;
    QFile file(clip);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!file.open(QIODevice::ReadOnly) || !hash.addData(&file) || hash.result().toHex() != fixtureSha)
        return false;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, root);
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, root);
    QSettings settings;
    settings.setValue("ui/perfProfile", "high");
    settings.setValue("ui/targetFps", 60);
    settings.setValue("ui/maxEmitPerTick", 0);
    settings.setValue("ui/coalesceSameContent", false);
    settings.sync();
    if (settings.status() != QSettings::NoError)
        return false;
    stage("profile-and-fixture-verified");
    return true;
}

void motionqa::attach(QQuickWindow *window) {
    hostWindow = true;
    QObject::connect(window, &QQuickWindow::beforeFrameBegin, window, [] {
        const QMutexLocker lock(&renderMutex);
        ++render.frame;
        render.newVideo = false;
        if (cadenceEnabled) {
            // The retained sequence describes the overlay drawn when an mpv
            // update starts a frame without synchronizing the overlay again.
            render.cadence = {
                .frame = render.frame,
                .begin = now(),
                .mediaBegin = mediaPosition.load(std::memory_order_relaxed),
                .snapshot = render.cadence.snapshot,
                .snapshotPublished = render.cadence.snapshotPublished,
                .overlayRequests = overlayRequests.load(std::memory_order_relaxed),
                .videoRequests = videoRequests.load(std::memory_order_relaxed),
                .workerRequest = workerRequestedAt.load(std::memory_order_relaxed),
                .workerAck = workerAcknowledgedAt.load(std::memory_order_relaxed),
            };
        }
    }, Qt::DirectConnection);
    QObject::connect(window, &QQuickWindow::beforeSynchronizing, window, [] {
        const QMutexLocker lock(&renderMutex);
        render.syncBegin = now();
        if (cadenceEnabled)
            render.cadence.syncBegin = render.syncBegin;
    }, Qt::DirectConnection);
    QObject::connect(window, &QQuickWindow::afterSynchronizing, window, [] {
        const QMutexLocker lock(&renderMutex);
        if (render.capturing && render.syncBegin && timingWindow())
            render.sync.append(now() - render.syncBegin);
        if (cadenceEnabled)
            render.cadence.syncEnd = now();
        render.syncBegin = 0;
    }, Qt::DirectConnection);
    if (cadenceEnabled) {
        QObject::connect(window, &QQuickWindow::afterRendering, window, [] {
            const QMutexLocker lock(&renderMutex);
            render.cadence.renderEnd = now();
        }, Qt::DirectConnection);
    }
    QObject::connect(window, &QQuickWindow::frameSwapped, window, [] {
        const auto t = now();
        const QMutexLocker lock(&renderMutex);
        if (!render.capturing)
            return;
        if (render.newVideo)
            ++render.videoSwaps;
        const auto media = mediaPosition.load(std::memory_order_relaxed);
        if (cadenceEnabled) {
            render.cadence.swap = t;
            render.cadence.mediaEnd = media;
            render.cadence.newVideo = render.newVideo;
            if (render.cadenceFrames.size() == sampleLimit)
                ++render.cadenceOverflow;
            else
                render.cadenceFrames.append(render.cadence);
        }
        if (timingWindow(media)) {
            if (render.lastSwap)
                render.swaps.append(t - render.lastSwap);
            render.lastSwap = t;
        } else {
            render.lastSwap = 0;
        }
    }, Qt::DirectConnection);
}
int motionqa::rate() { return inputRate; }
int motionqa::seconds() { return inputSeconds; }
void motionqa::offered(qsizetype count) {
    gui.offered = static_cast<int>(count);
    gui.sourceReady = true;
}
void motionqa::profile(int fps, qsizetype emitCap, bool coalesce) {
    gui.targetFps = fps;
    gui.emitCap = emitCap;
    gui.sourceTextCoalescing = coalesce;
}
void motionqa::media(qint64 position) {
    gui.latestPosition = position;
    mediaPosition.store(position, std::memory_order_relaxed);
    if (cadenceEnabled && !firstFeedClock && position >= feedStartMs)
        firstFeedClock = now();
    if (!positiveMediaObserved && position > 0) {
        positiveMediaObserved = true;
        stage("positive-media-position");
    }
}
void motionqa::playerError() { ++gui.playerErrors; }
bool motionqa::injectCap(qint64 position) {
    if (!capReplay || !gui.sourceReady || gui.capInjected || position < 1000)
        return false;
    gui.capInjected = true;
    gui.offered = capReplayIds;
    return true;
}
bool motionqa::fadeCapWitness(qint64 position) {
    if (!gui.capInjected || gui.capWitnessFaded || position < 2500)
        return false;
    gui.capWitnessFaded = true;
    return true;
}
void motionqa::source(qsizetype dropped, qsizetype coalesced, qsizetype emitted) {
    gui.sourceDrops += dropped;
    gui.sourceCoalesces += coalesced;
    gui.sourceEmitted += emitted;
}
void motionqa::guiDrop(qsizetype count) { gui.guiDrops += count; }
void motionqa::appendAttempt(QStringView id) { gui.attempts.add(idOf(id)); }
void motionqa::activated(QStringView id) { gui.activations.add(idOf(id)); }
void motionqa::guiFrame(qint64 began) {
    if (timingWindow())
        gui.frames.append(now() - began);
}
void motionqa::motionTick(int active) {
    gui.active = active;
    gui.peak = std::max(active, gui.peak);
    gui.wasFallback = gui.thisFallback;
    gui.thisFallback = false;
}
void motionqa::edit(qsizetype upserts, qsizetype removes, bool reset) {
    gui.requestedUpserts += upserts;
    gui.requestedRemoves += removes;
    gui.resetIntents += static_cast<int>(reset);
}
void motionqa::coalescedEdit(bool coveredByReset) {
    gui.editsCoveredByReset += coveredByReset;
    gui.editsCombined += !coveredByReset;
}
void motionqa::request(qsizetype upserts, qsizetype removes, bool reset, bool motion) {
    if (cadenceEnabled && motion)
        workerRequestedAt.store(now(), std::memory_order_relaxed);
    gui.motionRequests += static_cast<int>(motion);
    gui.syncRequests += static_cast<int>(!motion);
    gui.resetRequests += static_cast<int>(reset);
    gui.requestRows += upserts + removes;
    if (motion && reset && gui.wasFallback && gui.active <= 4608)
        ++gui.reentriesAtCap;
}
void motionqa::acknowledgement(bool accepted) {
    if (cadenceEnabled && accepted)
        workerAcknowledgedAt.store(now(), std::memory_order_relaxed);
    ++gui.acks;
    gui.rejectedAcks += !accepted;
}
void motionqa::guiFallback() {
    ++gui.fallbackTicks;
    gui.thisFallback = true;
}

void motionqa::stampSnapshot(quint64 &sequence, qint64 &timeUs) {
    if (cadenceEnabled) {
        sequence = ++publicationSequence;
        timeUs = now();
    }
}

void motionqa::synchronizedSnapshot(quint64 sequence, qint64 timeUs) {
    if (!cadenceEnabled)
        return;
    const QMutexLocker lock(&renderMutex);
    render.cadence.snapshot = sequence;
    render.cadence.snapshotPublished = timeUs;
    render.cadence.overlaySynchronized = true;
}

void motionqa::overlayUpdate() {
    if (cadenceEnabled)
        overlayRequests.fetch_add(1, std::memory_order_relaxed);
}

int motionqa::overlayDelayMs() { return pacingDelayMs; }
bool motionqa::overlayNextEvent() { return nextEventPacing; }
void motionqa::overlayReceived() { ++gui.overlayReceivedTotal; }
void motionqa::overlayCoalesced() {
    ++gui.overlayCoalescedTotal;
    if (timingWindow())
        ++gui.overlayCoalesced;
}
void motionqa::overlayDispatched(qint64 firstReceivedAtUs, qint64 latestReceivedAtUs) {
    ++gui.overlayDispatchedTotal;
    if (timingWindow()) {
        const auto dispatchedAtUs = now();
        gui.overlayDispatch.append(dispatchedAtUs - firstReceivedAtUs);
        gui.overlayLatestDispatch.append(dispatchedAtUs - latestReceivedAtUs);
    }
}

void motionqa::videoUpdate() {
    if (cadenceEnabled)
        videoRequests.fetch_add(1, std::memory_order_relaxed);
}

void motionqa::geometry(const QVector<DanmakuRenderInstance> &instances, int width, int height, qreal dpr) {
    const QMutexLocker lock(&renderMutex);
    if (!render.capturing)
        return;
    render.viewport = {width, height};
    render.dpr = dpr;
    if (++render.syncSequence % 8 != 0 || instances.isEmpty())
        return;
    ++render.samples;
    const auto media = mediaPosition.load(std::memory_order_relaxed);
    for (const auto &row : instances) {
        const int id = idOf(row.commentId);
        render.geometry.add(id);
        if (id < 0 || id >= maxIds)
            continue;
        const auto visited = render.lastGeometry[id];
        render.duplicateGeometry += visited == render.syncSequence;
        render.invalidGeometry += !std::isfinite(row.x) || !std::isfinite(row.y) || !std::isfinite(row.alpha) ||
                                  row.alpha < 0 || row.alpha > 1 || row.widthEstimate <= 0;
        if (visited && visited != render.syncSequence && row.x > render.lastX[id] + 0.01)
            ++render.backwards;
        render.lastGeometry[id] = render.syncSequence;
        render.lastX[id] = row.x;
        if (render.witnesses.size() < 4096 && id % std::max(100, inputRate) == 0)
            render.witnesses.append(QJsonObject{{"id", id}, {"media_ms", media}, {"x", row.x}, {"y", row.y}});
    }
}
void motionqa::draw(const QStringList &ids, qsizetype submitted) {
    const QMutexLocker lock(&renderMutex);
    if (!render.capturing)
        return;
    if (ids.size() != submitted) {
        ++render.traceMismatch;
        return;
    }
    render.submittedQuads += static_cast<int>(submitted);
    for (const auto &idText : ids) {
        if (idText.isEmpty())
            continue;
        const int id = idOf(idText);
        render.gl.add(id);
        if (id >= 0 && id < maxIds) {
            render.duplicateDraws += render.lastDraw[id] == render.frame;
            render.lastDraw[id] = render.frame;
        }
    }
}
void motionqa::drawFallback() {
    const QMutexLocker lock(&renderMutex);
    ++render.rasterFallback;
}
void motionqa::video(quint64 flags, int status, QOpenGLContext *context) {
    if (status < 0 || !(flags & 1) || (flags & (2 | 4)))
        return;
    const QMutexLocker lock(&renderMutex);
    render.newVideo = true;
    if (render.renderer.isEmpty() && context)
        render.renderer = QString::fromLatin1(reinterpret_cast<const char *>(context->functions()->glGetString(GL_RENDERER)));
}

bool motionqa::finishedMedia(qint64 position, int active) {
    const auto drainPoint = (capReplay ? 0 : feedStartMs) + (inputSeconds + 15) * 1000;
    if (smoke && !capReplay ? position >= feedStartMs + 3600
                            : (position >= drainPoint && active == 0) || position >= 49500) {
        gui.mediaGateReached = true;
        gui.finalMedia = static_cast<int>(position);
        gui.active = active;
        return true;
    }
    return false;
}
void motionqa::shutdownStarted() {
    gui.shutdown = now();
    stage("shutdown-requested");
}
void motionqa::beforeTeardown() {
    gui.appExit = now();
    stage("event-loop-returned");
    const QMutexLocker lock(&renderMutex);
    render.capturing = false;
}

int motionqa::writeReport(int applicationStatus) {
    const qint64 done = now();
    stage("teardown-complete");
    const QMutexLocker lock(&renderMutex);
    QJsonObject report{
#ifdef NICONEON_MOTION_AB_CANDIDATE
        {"arm", "candidate"},
#else
        {"arm", "baseline"},
#endif
        {"fixture_sha256", fixtureSha}, {"rate", inputRate}, {"feed_seconds", inputSeconds}, {"hosted", smoke},
        {"feed_start_ms", feedStartMs},
        {"controlled_cap", capReplay}, {"cap_witness_faded", gui.capWitnessFaded},
        {"viewport", QJsonArray{render.viewport.width(), render.viewport.height(), render.dpr}},
        {"qt_version", QT_VERSION_STR}, {"renderer", render.renderer}, {"audio", "null"},
        {"profile", QJsonArray{gui.targetFps, gui.emitCap, gui.sourceTextCoalescing}},
        {"application_status", applicationStatus}, {"media_gate", gui.mediaGateReached}, {"media_end_ms", gui.finalMedia},
        {"last_position_ms", gui.latestPosition}, {"player_errors", gui.playerErrors}, {"new_video_swaps", render.videoSwaps},
        {"offered", gui.offered}, {"append", census(gui.attempts, false)}, {"activated", census(gui.activations, false)},
        {"gl", census(render.gl, true)}, {"geometry", census(render.geometry, true)}, {"geometry_witnesses", render.witnesses},
        {"geometry_samples", render.samples}, {"geometry_backward", render.backwards},
        {"geometry_invalid", render.invalidGeometry}, {"geometry_duplicate", render.duplicateGeometry},
        {"gl_duplicate", render.duplicateDraws}, {"gl_quads", render.submittedQuads},
        {"gl_trace_mismatch", render.traceMismatch}, {"raster_fallback", render.rasterFallback},
        {"peak_rows", gui.peak}, {"last_rows", gui.active}, {"gui_fallback_ticks", gui.fallbackTicks},
        {"reentries_at_cap", gui.reentriesAtCap}, {"source_drops", gui.sourceDrops}, {"source_coalesces", gui.sourceCoalesces},
        {"source_emitted", gui.sourceEmitted}, {"gui_drops", gui.guiDrops},
        {"motion_requests", gui.motionRequests}, {"sync_requests", gui.syncRequests}, {"request_rows", gui.requestRows},
        {"upsert_intents", gui.requestedUpserts}, {"remove_intents", gui.requestedRemoves}, {"reset_requests", gui.resetRequests},
        {"edits_combined", gui.editsCombined}, {"edits_covered_by_reset", gui.editsCoveredByReset},
        {"reset_intents", gui.resetIntents}, {"acks", gui.acks}, {"rejected_acks", gui.rejectedAcks},
        {"gui_frame", samples(gui.frames)}, {"qt_sync", samples(render.sync)}, {"qt_swap_interval", samples(render.swaps)},
        {"shutdown_to_ready_us", gui.shutdown ? gui.appExit - gui.shutdown : 0},
        {"shutdown_through_teardown_us", gui.shutdown ? done - gui.shutdown : 0},
    };
    if (cadenceEnabled) {
        QJsonArray frames;
        for (const auto &f : std::as_const(render.cadenceFrames)) {
            frames.append(QJsonArray{f.frame, f.begin, f.syncBegin, f.syncEnd, f.renderEnd, f.swap, f.mediaBegin,
                                     f.mediaEnd, static_cast<qint64>(f.snapshot), f.snapshotPublished,
                                     f.overlaySynchronized, static_cast<qint64>(f.overlayRequests),
                                     static_cast<qint64>(f.videoRequests), f.workerRequest, f.workerAck, f.newVideo});
        }
        report.insert("cadence", QJsonObject{
            {"schema", 1}, {"overflow", render.cadenceOverflow}, {"first_feed_clock_us", firstFeedClock},
            {"worker_requested", qEnvironmentVariable("NICONEON_DANMAKU_WORKER")},
            {"columns", QJsonArray{"frame", "begin", "sync_begin", "sync_end", "render_end", "swap", "media_begin",
                                   "media_end", "snapshot", "snapshot_published", "overlay_synchronized",
                                   "overlay_requests", "video_requests", "worker_request", "worker_ack", "new_video"}},
            {"frames", frames},
        });
    }
    if (pacingDelayMs >= 0) {
        report.insert("overlay_pacing", QJsonObject{
            {"delay_ms", pacingDelayMs}, {"next_event", nextEventPacing}, {"delay_observed", samples(gui.overlayDispatch)},
            {"latest_delay_observed", samples(gui.overlayLatestDispatch)},
            {"coalesced_while_pending", gui.overlayCoalesced},
            {"received_total", gui.overlayReceivedTotal}, {"coalesced_total", gui.overlayCoalescedTotal},
            {"dispatched_total", gui.overlayDispatchedTotal},
            {"pending_at_report", gui.overlayReceivedTotal - gui.overlayCoalescedTotal - gui.overlayDispatchedTotal},
        });
    }
    QSaveFile output(resultPath);
    if (!output.open(QIODevice::WriteOnly) || output.write(QJsonDocument(report).toJson(QJsonDocument::Compact)) < 0 ||
        !output.commit())
        return 70;
    return applicationStatus || !hostWindow || !gui.mediaGateReached || !gui.shutdown || gui.playerErrors || !render.videoSwaps
               ? 1 : 0;
}
