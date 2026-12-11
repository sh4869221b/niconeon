#pragma once

#include "app/ApplicationController.hpp"
#include "app/MailboxLiveAtlasProbe.hpp"
#include "danmaku/DanmakuRenderNodeItem.hpp"
#include "danmaku/MailboxPhaseTimings.hpp"
#include "domain/Domain.hpp"

#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QSaveFile>
#include <QSettings>
#include <QTemporaryDir>
#include <QTimer>
#ifdef Q_OS_WIN
#include "app/MailboxAudioClock.hpp"
#endif
#include <algorithm>
#include <atomic>
#include <span>

namespace niconeon::qa {
class MailboxPlaybackProbe {
  public:
    bool configure(ServiceOptions &options) {
        if (m_mode.isEmpty())
            return true;
        const QFileInfo video(qEnvironmentVariable("NICONEON_AUTO_VIDEO_PATH"));
        const bool sentinel = m_mode == "sentinel";
        const bool workload = isWorkload() || isLiveAtlas();
        if ((!sentinel && !workload && !isSustained() && m_mode != "g1") || !video.isAbsolute() || !video.isFile() ||
            !QFileInfo(m_output).isAbsolute() ||
            ((sentinel || isSustained()) == bool(extractVideoId(video.fileName()))) ||
            (sentinel && qEnvironmentVariable("NICONEON_DANMAKU_WORKER") != "bounded")) {
            qCritical("Mailbox QA requires an absolute video/output, and a suitable filename and worker mode");
            return false;
        }
        m_profile =
            std::make_unique<QTemporaryDir>(QDir::temp().filePath(QStringLiteral("niconeon-mailbox-qa-XXXXXX")));
        if (!m_profile->isValid())
            return false;
        const auto path = m_profile->path();
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, path);
        QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, path);
        QSettings settings;
        settings.setValue("qa/mailbox", true);
        if (isHighWorkload() || isLiveAtlas()) {
            settings.setValue("ui/perfProfile", QStringLiteral("high"));
        }
        if (qEnvironmentVariableIntValue("NICONEON_MAILBOX_QA_RENDER_PHASES") == 1) {
            if (!isFixedWorkload() && !isLiveAtlas())
                return false;
            m_phaseTimings = QSharedPointer<MailboxPhaseTimings>::create();
        }
        if (qEnvironmentVariableIsSet("NICONEON_MAILBOX_QA_COALESCE_ATLAS_REBUILDS")) {
            if (!m_phaseTimings || (m_mode != "mixed400-fixed" && !isLiveAtlas()) ||
                qEnvironmentVariable("NICONEON_MAILBOX_QA_COALESCE_ATLAS_REBUILDS") != "1")
                return false;
            m_phaseTimings->coalesceAtlasRebuilds = true;
        }
#ifdef Q_OS_WIN
        m_audioClockReadyPath = qEnvironmentVariable("NICONEON_MAILBOX_QA_AUDIO_READY");
        if (!m_audioClockReadyPath.isEmpty() && (!isFixedWorkload() || m_phaseTimings ||
            !QFileInfo(m_audioClockReadyPath).isAbsolute() || QFileInfo::exists(m_audioClockReadyPath)))
            return false;
#endif
        if (isSustained()) {
            settings.setValue("playback/ratePresetsJson", QStringLiteral("[0.5,1.0,1.5,2.0]"));
        }
        if (isLiveAtlas()) {
            const QFileInfo other(qEnvironmentVariable("NICONEON_MAILBOX_QA_VIDEO_B"));
            if (!m_phaseTimings || qEnvironmentVariable("NICONEON_DANMAKU_WORKER") != "bounded-4608" ||
                extractVideoId(video.fileName()) != QStringLiteral("sm90001") || !other.isAbsolute() ||
                !other.isFile() || extractVideoId(other.fileName()) != QStringLiteral("sm90002"))
                return false;
            m_liveAtlas = std::make_unique<MailboxLiveAtlasProbe>(video.absoluteFilePath(), other.absoluteFilePath(),
                                                                 m_phaseTimings->coalesceAtlasRebuilds);
            qunsetenv("NICONEON_AUTO_VIDEO_PATH");
        }
        if (isHighWorkload() || isSustained()) {
            m_highVideo = video.absoluteFilePath();
            qunsetenv("NICONEON_AUTO_VIDEO_PATH");
        }
        settings.sync();
        if (settings.status() != QSettings::NoError)
            return false;
        options.storePaths = StorePaths{m_profile->filePath("data.db"), m_profile->filePath("comment-cache.db")};
        options.fetch.cookie.clear();
        if (sentinel || isSustained())
            qunsetenv("NICONEON_SYNTHETIC_COMMENTS");
        else {
            qputenv("NICONEON_SYNTHETIC_COMMENTS", "ramp");
            qputenv("NICONEON_SYNTHETIC_DURATION_SEC", workload ? "30" : "24");
            qputenv("NICONEON_SYNTHETIC_BASE_PER_SEC", workload ? "400" : "3");
            qputenv("NICONEON_SYNTHETIC_RAMP_PER_SEC", "0");
            qputenv("NICONEON_SYNTHETIC_MAX_PER_SEC", workload ? "400" : "3");
        }
        return true;
    }

    void armHighWorkload(ApplicationController &controller) {
        if (m_liveAtlas) {
            controller.enableMailboxRestoreProbe();
            controller.enableWorkloadProbe(true);
            return;
        }
        if (!isHighWorkload())
            return;
        controller.enableWorkloadProbe(isFixedWorkload(), isSerialWorkload());
        controller.danmaku()->enableWorkloadRows(*extractVideoId(m_highVideo));
    }

    void start(ApplicationController &controller, const QList<QObject *> &roots) {
        if (m_mode.isEmpty())
            return;
        m_app = &controller;
        m_overlay = controller.danmaku();
        m_overlay->enablePlaybackProbe();
        if (isSustained())
            m_overlay->enableSustainedProbe();
        for (auto *root : roots) {
            auto *window = qobject_cast<QQuickWindow *>(root);
            if (!window)
                continue;
            m_window = window;
            m_player = window->findChild<MpvItem *>();
            if (m_phaseTimings)
                attachRenderPhases(window);
            m_swapped = QObject::connect(
                window, &QQuickWindow::frameSwapped, window,
                [this] {
                    const auto stamp = m_clock.nsecsElapsed();
                    const auto previous = m_lastSwap.exchange(stamp);
                    if (previous >= 0 && stamp >= previous) {
                        auto worst = m_worstSwap.load();
                        const auto interval = stamp - previous;
                        while (interval > worst && !m_worstSwap.compare_exchange_weak(worst, interval)) {
                        }
                    }
                    if (isHighWorkload() || isSustained()) {
                        const int phase = m_phase.load();
                        const int previousPhase = m_lastPhase.exchange(phase);
                        if (previous >= 0 && stamp >= previous && phase == previousPhase) {
                            const auto bucket = std::min<qint64>(256, (stamp - previous + 999999) / 1000000);
                            m_intervals.at(phase).at(bucket).fetch_add(1, std::memory_order_relaxed);
                        }
                    }
                    ++m_swaps;
                },
                Qt::DirectConnection);
            break;
        }
        if (!m_player) {
            QTimer::singleShot(0, m_app, &ApplicationController::shutdown);
            return;
        }
#ifdef Q_OS_WIN
        if (!m_audioClockReadyPath.isEmpty() && !m_audioClock.start(m_player->createMailboxClockClient())) {
            QTimer::singleShot(0, m_app, &ApplicationController::shutdown);
            return;
        }
#endif
        QObject::connect(m_player, &MpvItem::errorOccurred, &m_timer, [this] { ++m_mediaErrors; });
        QObject::connect(m_player, &MpvItem::pausedChanged, &m_timer,
                         [this] { m_player->paused() ? ++m_pauses : ++m_resumes; });
        QObject::connect(m_player, &MpvItem::seekLanded, &m_timer, [this] { ++m_landings; });
        QObject::connect(m_player, &MpvItem::seekFailed, &m_timer, [this] { ++m_seekFailures; });
        QObject::connect(m_app, &ApplicationController::changed, &m_timer, [this] {
            if (m_app->selectedVideoPath() != m_path) {
                m_path = m_app->selectedVideoPath();
                ++m_sourceChanges;
            }
            if (m_app->commentsVisible() != m_visible) {
                m_visible = m_app->commentsVisible();
                ++m_visibilityChanges;
            }
        });
        m_path = m_app->selectedVideoPath();
        m_visible = m_app->commentsVisible();
        if (m_liveAtlas)
            m_liveAtlas->start(*m_app, *m_player, *m_window, m_timer);
        m_timer.setInterval(25);
        m_timer.setTimerType(Qt::PreciseTimer);
        QObject::connect(&m_timer, &QTimer::timeout, &m_timer, [this] {
            const auto start = m_clock.nsecsElapsed();
            const bool preparingSustained = isSustained() && m_phase.load() == 0;
            if (isHighWorkload())
                sampleHighWorkload();
            if (isSustained())
                advanceSustained();
            m_mediaPosition = std::max(m_mediaPosition, m_player->positionMs());
            m_offered = std::max(m_offered, m_app->totalComments());
            if (m_mode == "sentinel")
                advanceSentinel();
            if (m_liveAtlas)
                m_liveAtlas->advance(m_swaps.load());
            const auto elapsed = m_clock.nsecsElapsed() - start;
            if (preparingSustained)
                m_worstSustainedSetup = std::max(m_worstSustainedSetup, elapsed);
            else
                m_worstObserver = std::max(m_worstObserver, elapsed);
        });
        m_timer.start();
        if (m_mode == "sentinel")
            QTimer::singleShot(20000, m_app, &ApplicationController::shutdown);
        if (isSustained())
            QTimer::singleShot(42000, m_app, &ApplicationController::shutdown);
    }

    bool finish() {
        if (m_mode.isEmpty())
            return true;
        QObject::disconnect(m_swapped);
        m_timer.stop();
        const auto all = m_overlay->playbackProbeFrames();
        const auto stats = m_overlay->boundedWorkerStats();
        const bool observerWithinCadence = m_worstObserver < 25'000'000;
        const bool openGl = m_window && m_window->rendererInterface()->graphicsApi() == QSGRendererInterface::OpenGL;
        const bool g1Controls = m_pauses >= 1 && m_resumes >= 1 && m_landings >= 2 && m_seekFailures == 0 &&
                                m_visibilityChanges >= 2 && m_sourceChanges >= 2 && all.peakRows > 0;
        const bool liveAtlasComplete = !m_liveAtlas || (m_liveAtlas->success() && m_pauses >= 1 && m_resumes >= 1 &&
                                                                     m_landings == 4 && m_seekFailures == 0 &&
                                                                     m_visibilityChanges == 2 && m_sourceChanges == 3);
        const bool success = openGl && m_player && m_swaps.load() > 5 && m_mediaPosition > 500 && !m_mediaErrors &&
                             (observerWithinCadence || isLiveAtlas()) && liveAtlasComplete && (m_mode != "sentinel" || (m_reentered && all.peakRows == 4097)) &&
                             (m_mode != "g1" || g1Controls) &&
                             (!isWorkload() || (m_mediaPosition >= 30000 && m_offered == 12000)) &&
                             m_overlay->boundedWorkerStopped() && (!isHighWorkload() || highWorkloadComplete()) &&
                             (!isFixedWorkload() || fixedWorkloadComplete()) &&
                             (!m_phaseTimings || isLiveAtlas() || phaseTimingsComplete()) &&
                             (!isSustained() || sustainedComplete());
        QSaveFile output(m_output);
        QJsonObject json{
            {"schema", 1},
            {"success", success},
            {"mode", m_mode},
            {"bounded", m_overlay->boundedWorkerEnabled()},
            {"bounded_worker_row_limit", m_overlay->boundedWorkerEnabled() ? m_overlay->boundedRowLimit() : 0},
            {"media_max_ms", m_mediaPosition},
            {"wall_ns", m_clock.nsecsElapsed()},
            {"dataset_probe_completed", !isWorkload() || m_mediaPosition >= 30000},
            {"workload_no_row_fallback", isWorkload() && all.fallbackFrames == 0},
            {"dataset_comments", m_offered},
            {"media_errors", m_mediaErrors},
            {"pause_events", m_pauses},
            {"resume_events", m_resumes},
            {"seek_landings", m_landings},
            {"seek_failures", m_seekFailures},
            {"visibility_changes", m_visibilityChanges},
            {"source_changes_after_initial", m_sourceChanges},
            {"g1_observed_control_activity", m_mode == "g1" && g1Controls},
            {"opengl_scenegraph", openGl},
            {"viewport_width", m_window ? m_window->width() : 0},
            {"viewport_height", m_window ? m_window->height() : 0},
            {"viewport_dpr", m_window ? m_window->effectiveDevicePixelRatio() : 0.0},
            {"frame_swaps", m_swaps.load()},
            {"worst_swap_interval_ns", m_worstSwap.load()},
            {"worst_probe_callback_ns", m_worstObserver},
            {"probe_within_25ms_cadence", observerWithinCadence},
            {"sentinel_exact_counts_and_ids", m_verified},
            {"sentinel_returned_to_worker", m_reentered},
            {"fallback_episodes", qint64(stats.guiFallbacks)},
            {"stale_replies", qint64(stats.stale)},
            {"pending_rows_high_water", stats.pendingRowsHighWater},
            {"request_bytes_high_water", stats.requestBytesHighWater},
            {"reply_bytes_high_water", stats.replyBytesHighWater},
            {"request_capacity_bytes_high_water", stats.requestCapacityBytesHighWater},
            {"reply_capacity_bytes_high_water", stats.replyCapacityBytesHighWater},
            {"worker_row_state_bytes", qint64(sizeof(DanmakuWorkerRowState))},
            {"bounded_worker_finished", m_overlay->boundedWorkerStopped()},
            {"all_frames", frameJson(all)},
            {"at_4095", frameJson(m_overlay->playbackProbeFrames(4095))},
            {"at_4096", frameJson(m_overlay->playbackProbeFrames(4096))},
            {"at_4097", frameJson(m_overlay->playbackProbeFrames(4097))}};
        if (isHighWorkload())
            json.insert("high_workload", highWorkloadJson());
        if (m_phaseTimings)
            json.insert("phase_timings", renderPhasesJson());
#ifdef Q_OS_WIN
        if (!m_audioClockReadyPath.isEmpty())
            json.insert("audio_clock", m_audioClock.finish());
#endif
        if (isSustained())
            json.insert("sustained", sustainedJson());
        if (m_liveAtlas)
            json.insert("live_atlas", m_liveAtlas->result());
        const auto bytes = QJsonDocument(json).toJson();
        return output.open(QIODevice::WriteOnly) && output.write(bytes) == bytes.size() && output.commit() && success;
    }

  private:
    bool isLiveAtlas() const {
        return m_mode == "atlas-live";
    }

    bool isSustained() const {
        return m_mode == "sustained-envelope";
    }
    bool isHighWorkload() const {
        return m_mode == "mixed400-high" || isFixedWorkload();
    }
    bool isFixedWorkload() const {
        return m_mode == "mixed400-fixed" || isSerialWorkload();
    }
    bool isSerialWorkload() const {
        return m_mode == "mixed400-serial";
    }

    bool isWorkload() const {
        return m_mode == "unique400" || m_mode == "mixed400" || isHighWorkload();
    }

    bool expectedViewport() const {
        return qRound(m_player->width()) == 1280 && qRound(m_player->height()) == 720 &&
               qFuzzyCompare(m_window->effectiveDevicePixelRatio(), 1.0);
    }

    void attachRenderPhases(QQuickWindow *window) {
        auto *overlay = window->findChild<DanmakuRenderNodeItem *>();
        if (!overlay)
            return;
        m_overlay->setMailboxPhaseTimings(m_phaseTimings);
        overlay->setMailboxPhaseTimings(m_phaseTimings);
        const auto attach = [&](auto before, auto after, MailboxPhaseTimings::Metric metric) {
            struct Span {
                MailboxPhaseTimings::Phase phase = MailboxPhaseTimings::Startup;
                MailboxPhaseTimings::Clock::time_point start;
            };
            const auto state = QSharedPointer<Span>::create();
            const auto timings = m_phaseTimings;
            QObject::connect(window, before, window, [state, timings] {
                state->phase = timings->phase.load(std::memory_order_relaxed);
                state->start = MailboxPhaseTimings::Clock::now();
            }, Qt::DirectConnection);
            QObject::connect(window, after, window, [state, timings, metric] {
                if (state->start != MailboxPhaseTimings::Clock::time_point{})
                    timings->add(metric, state->phase, std::exchange(state->start, {}));
            }, Qt::DirectConnection);
        };
        attach(&QQuickWindow::beforeSynchronizing, &QQuickWindow::afterSynchronizing, MailboxPhaseTimings::QtSync);
        attach(&QQuickWindow::beforeRendering, &QQuickWindow::afterRendering, MailboxPhaseTimings::QtRender);
    }

    bool phaseTimingsComplete() const {
        using T = MailboxPhaseTimings;
        for (const auto &invalid : m_phaseTimings->invalidSyncParts)
            if (invalid.load(std::memory_order_relaxed))
                return false;
        for (const auto metric : {T::GuiAppend, T::GuiFrame, T::QtSync, T::OverlaySync, T::QtRender, T::OverlayRender})
            if (!m_phaseTimings->stats[T::Feed][metric].maxNs.load(std::memory_order_relaxed))
                return false;
        const auto logical = m_phaseTimings->atlasSyncRepackSuccesses[T::Feed].load(std::memory_order_relaxed);
        const auto physical = m_phaseTimings->atlasSyncRepackCommits[T::Feed].load(std::memory_order_relaxed);
        if (m_phaseTimings->coalesceAtlasRebuilds ? physical >= logical : physical != logical)
            return false;
        return true;
    }

    QJsonObject renderPhasesJson() const {
        using T = MailboxPhaseTimings;
        constexpr std::array names{"gui_append", "gui_frame", "gui_fallback", "gui_reply_apply", "qt_sync", "overlay_sync",
                                   "qt_render", "overlay_render", "atlas_upload_cpu", "overlay_other_cpu",
                                   "snapshot_take", "atlas_placement", "atlas_repack", "atlas_clear", "atlas_copy",
                                   "overlay_sync_other"};
        constexpr std::array phases{"startup", "feed_after_1s", "drain"};
        static_assert(names.size() == T::Count && phases.size() == T::PhaseCount);
        QJsonObject result;
        for (qsizetype phase = 0; phase < T::PhaseCount; ++phase) {
            QJsonObject series;
            for (qsizetype metric = 0; metric < T::Count; ++metric) {
                const auto &data = m_phaseTimings->stats[phase][metric];
                std::array<quint64, T::LastBin + 1> counts;
                quint64 total = 0;
                for (qsizetype bin = 0; bin <= T::LastBin; ++bin) {
                    counts[bin] = data.histogram[bin].load(std::memory_order_relaxed);
                    total += counts[bin];
                }
                const auto percentile = [&](quint64 percent) -> QJsonValue {
                    const auto target = (total * percent + 99) / 100;
                    quint64 cumulative = 0;
                    for (int bin = 0; target && bin < T::LastBin; ++bin) {
                        cumulative += counts[bin];
                        if (cumulative >= target)
                            return qint64(bin) * T::BinNs;
                    }
                    return {};
                };
                series.insert(QString::fromLatin1(names[metric]), QJsonObject{
                    {"samples", qint64(total)}, {"p95_ceil_ns", percentile(95)}, {"p99_ceil_ns", percentile(99)},
                    {"max_ns", data.maxNs.load(std::memory_order_relaxed)},
                    {"sum_ns", qint64(data.sumNs.load(std::memory_order_relaxed))}, {"overflow", qint64(counts.back())}});
            }
            series.insert("atlas_upload_bytes", qint64(m_phaseTimings->atlasUploadBytes[phase].load(std::memory_order_relaxed)));
            series.insert("atlas_sync_clear_bytes", qint64(m_phaseTimings->atlasSyncClearBytes[phase].load(std::memory_order_relaxed)));
            series.insert("atlas_sync_copy_bytes", qint64(m_phaseTimings->atlasSyncCopyBytes[phase].load(std::memory_order_relaxed)));
            series.insert("atlas_sync_repack_attempts", qint64(m_phaseTimings->atlasSyncRepackAttempts[phase].load(std::memory_order_relaxed)));
            series.insert("atlas_sync_repack_successes", qint64(m_phaseTimings->atlasSyncRepackSuccesses[phase].load(std::memory_order_relaxed)));
            series.insert("atlas_sync_repack_commits", qint64(m_phaseTimings->atlasSyncRepackCommits[phase].load(std::memory_order_relaxed)));
            series.insert("invalid_sync_parts", qint64(m_phaseTimings->invalidSyncParts[phase].load(std::memory_order_relaxed)));
            result.insert(QString::fromLatin1(phases[phase]), series);
        }
        QJsonArray slow;
        const auto count = m_phaseTimings->slowSyncCount.load(std::memory_order_acquire);
        for (qsizetype index = 0; index < count; ++index) {
            const auto &point = m_phaseTimings->slowSyncs[index];
            slow.append(QJsonObject{{"total_ns", point.totalNs}, {"snapshot_ns", point.snapshotNs},
                                    {"placement_ns", point.placementNs}, {"repack_ns", point.repackNs},
                                    {"clear_ns", point.clearNs}, {"copy_ns", point.copyNs}, {"other_ns", point.otherNs},
                                    {"repack_attempts", qint64(point.repackAttempts)},
                                    {"repack_successes", qint64(point.repackSuccesses)},
                                    {"repack_commits", qint64(point.repackCommits)}});
        }
        result.insert("slow_feed_sync_samples", slow);
        result.insert("coalesced_atlas_rebuilds", m_phaseTimings->coalesceAtlasRebuilds);
        result.insert("slow_feed_sync_overflow", qint64(m_phaseTimings->slowSyncOverflow.load(std::memory_order_relaxed)));
        return result;
    }

    void sampleHighWorkload() {
        if (!openAtExpectedViewport())
            return;
        const auto position = m_player->positionMs();
        if (position >= 1000)
            m_phase.store(position < 30000 ? 1 : 2);
        if (m_phaseTimings && position >= 1000)
            m_phaseTimings->phase.store(position < 30000 ? MailboxPhaseTimings::Feed : MailboxPhaseTimings::Drain,
                                        std::memory_order_relaxed);
        if (!isFixedWorkload())
            return;
        if (position >= 30000 && m_app->workloadProbe().lastSourcePositionMs >= 30000 &&
            m_overlay->workloadRows().activations && m_app->workloadQueueEmpty() && !m_player->paused()) {
            const auto snapshot = m_overlay->renderSnapshot();
            if (snapshot && snapshot->instances.isEmpty() && m_fixedDrainedAtMs < 0)
                m_fixedDrainedAtMs = position;
        }
    }

    bool openAtExpectedViewport() {
        if (!m_highOpened) {
#ifdef Q_OS_WIN
            if (!m_audioClockReadyPath.isEmpty() && !QFileInfo::exists(m_audioClockReadyPath))
                return false;
#endif
            if (expectedViewport()) {
                m_highOpened = true;
                m_app->openVideo(m_highVideo);
                return false;
            }
            if (++m_viewportAttempts <= 12) {
                m_window->resize(m_window->width() + 1280 - qRound(m_player->width()),
                                 m_window->height() + 720 - qRound(m_player->height()));
            } else {
                m_viewportMismatch = true;
                m_timer.stop();
                m_app->shutdown();
            }
            return false;
        }
        m_viewportMismatch |= !expectedViewport();
        return true;
    }

    bool highWorkloadComplete() const {
        const auto &source = m_app->workloadProbe();
        const auto &rows = m_overlay->workloadRows();
        const auto high = makeRuntimeProfile(RuntimeProfile::High);
        return m_highOpened && !m_viewportMismatch && m_sourceChanges == 1 && !m_landings && !m_seekFailures &&
               !m_visibilityChanges && source.initial == high && source.sourcePhaseCount > 0 &&
               source.sourcePhases.front().profile == high && !source.sourcePhaseOverflow && !rows.crossingOverflow &&
               !rows.invalidIds && rows.activations > 0 && rows.activations <= source.rowsOffered &&
               rows.activations == qsizetype(rows.admitted.count()) && source.lastSourcePositionMs >= 30000 &&
               source.sourceEmitted + source.sourceDropped + source.sourceCoalesced + source.sourceFiltered ==
                   m_offered &&
               source.sourceEmitted == source.rowsOffered + source.guiDiscarded + source.guiQueueDropped;
    }

    bool fixedWorkloadComplete() const {
        const auto &source = m_app->workloadProbe();
        const auto &rows = m_overlay->workloadRows();
        const auto crossings = std::span(rows.crossings).first(rows.crossingCount);
        const auto entered = std::ranges::find_if(crossings, [](const auto &event) {
            return event.moving && event.rows > DanmakuController::BoundedRowLimit;
        });
        const bool returned = entered != crossings.end() && std::ranges::any_of(entered + 1, crossings.end(),
            [](const auto &event) { return event.moving && event.rows <= DanmakuController::BoundedRowLimit; });
        const bool serialComplete = !isSerialWorkload() ||
            (!source.serialBoundFailed && source.peakGuiPendingBatches == 1 &&
             source.peakGuiPendingRows <= ApplicationController::WorkloadProbe::SerialRowLimit &&
             source.serialRequestedPositionMs == 30000 && !source.serviceCoalescedTicks && !rows.outOfOrderIds);
        return serialComplete && source.fixedProfile && source.sourcePhaseCount == 1 && !source.sourceDropped &&
               !source.sourceCoalesced && !source.sourceFiltered && !source.guiDiscarded && !source.guiQueueDropped &&
               rows.admitted.all() && returned && m_fixedDrainedAtMs >= 30000;
    }

    static QJsonObject configJson(const RuntimeProfileConfig &config) {
        return {{"name", profileName(config.profile)},
                {"target_fps", config.targetFps},
                {"max_emit_per_tick", config.maxEmitPerTick},
                {"coalesce_same_content", config.coalesceSameContent}};
    }

    QJsonObject phaseJson(int phase) const {
        const auto &bins = m_intervals.at(phase);
        qint64 count = 0;
        for (const auto &bin : bins)
            count += bin.load(std::memory_order_relaxed);
        const auto percentile = [&](qint64 rank) -> QJsonValue {
            if (!count)
                return {};
            const auto target = (count * rank + 99) / 100;
            qint64 total = 0;
            for (int ms = 0; ms < 256; ++ms) {
                total += bins.at(ms).load(std::memory_order_relaxed);
                if (total >= target)
                    return ms;
            }
            return {};
        };
        return {{"samples", count},
                {"p95_ceil_ms", percentile(95)},
                {"p99_ceil_ms", percentile(99)},
                {"over_255_ms", bins.back().load(std::memory_order_relaxed)}};
    }

    QJsonObject highWorkloadJson() const {
        const auto &source = m_app->workloadProbe();
        const auto &rows = m_overlay->workloadRows();
        QByteArray bitmap((DanmakuController::WorkloadRows::Count + 7) / 8, '\0');
        for (int i = 0; i < DanmakuController::WorkloadRows::Count; ++i)
            if (rows.admitted.test(i))
                bitmap[i / 8] |= char(1 << (i % 8));
        QJsonArray phases;
        for (qsizetype i = 0; i < source.sourcePhaseCount; ++i) {
            const auto &phase = source.sourcePhases.at(i);
            phases.append(QJsonObject{{"config", configJson(phase.profile)},
                                      {"source_position_ms", phase.positionMs},
                                      {"elapsed_ns", phase.elapsedNs},
                                      {"emitted_before", phase.emittedBefore}});
        }
        QJsonArray crossings;
        for (qsizetype i = 0; i < rows.crossingCount; ++i) {
            const auto &event = rows.crossings.at(i);
            crossings.append(QJsonObject{{"elapsed_ns", event.elapsedNs},
                                         {"previous_rows", event.previousRows},
                                         {"rows", event.rows},
                                         {"moving", event.moving}});
        }
        return {{"expected_initial_profile", configJson(makeRuntimeProfile(RuntimeProfile::High))},
                {"controller_initial_profile", configJson(source.initial)},
                {"fixed_qa_profile", source.fixedProfile},
                {"natural_drain_media_ms", m_fixedDrainedAtMs},
                {"serial_handoff", source.serialHandoff},
                {"serial_row_bound_failed", source.serialBoundFailed},
                {"serial_requests_through_media_ms", source.serialRequestedPositionMs},
                {"serial_deferred_for_gui", source.serialDeferredForGui},
                {"serial_deferred_for_service", source.serialDeferredForService},
                {"max_serial_ahead_of_request_media_ms", source.maxSerialLagMs},
                {"peak_incoming_rows", source.peakIncomingRows},
                {"peak_gui_pending_rows", source.peakGuiPendingRows},
                {"peak_gui_pending_batches", source.peakGuiPendingBatches},
                {"max_first_unanswered_source_request_to_gui_ns", source.maxSourceRoundTripNs},
                {"max_playback_poll_callback_interval_ns", source.maxPlaybackCallbackIntervalNs},
                {"max_gui_drain_callback_interval_ns", source.maxDrainCallbackIntervalNs},
                {"max_gui_batch_enqueue_to_last_append_ns", source.maxGuiBatchWaitNs},
                {"out_of_order_activation_ids", rows.outOfOrderIds},
                {"actual_source_profile_phases", phases},
                {"source_profile_overflow", source.sourcePhaseOverflow},
                {"source_ticks", source.sourceTicks},
                {"source_last_position_ms", source.lastSourcePositionMs},
                {"source_emitted", source.sourceEmitted},
                {"source_qos_dropped", source.sourceDropped},
                {"source_coalesced", source.sourceCoalesced},
                {"source_filtered", source.sourceFiltered},
                {"service_tick_requests_coalesced", source.serviceCoalescedTicks},
                {"service_stale_results", source.serviceStaleResults},
                {"gui_queue_dropped", source.guiQueueDropped},
                {"gui_discarded", source.guiDiscarded},
                {"controller_offered", source.rowsOffered},
                {"controller_activations", rows.activations},
                {"controller_rejected_before_activation", source.rowsOffered - rows.activations},
                {"admitted_unique_ids", qint64(rows.admitted.count())},
                {"invalid_fixture_ids", rows.invalidIds},
                {"admitted_bitmap_sha256",
                 QString::fromLatin1(QCryptographicHash::hash(bitmap, QCryptographicHash::Sha256).toHex())},
                {"overlay_width", m_player ? m_player->width() : 0},
                {"overlay_height", m_player ? m_player->height() : 0},
                {"viewport_mismatch", m_viewportMismatch},
                {"boundary_crossings", crossings},
                {"boundary_crossings_overflow", rows.crossingOverflow},
                {"rows_at_or_below_limit", frameJson(m_overlay->workloadBandFrames(false))},
                {"rows_above_limit", frameJson(m_overlay->workloadBandFrames(true))},
                {"frame_swaps_by_phase",
                 QJsonObject{{"warmup", phaseJson(0)}, {"feed_after_1s", phaseJson(1)}, {"drain", phaseJson(2)}}}};
    }

    static QJsonObject frameJson(const DanmakuController::PlaybackProbeFrames &frames) {
        return {{"frames", qint64(frames.frames)},
                {"moving_frames", qint64(frames.movingFrames)},
                {"fallback_frames", qint64(frames.fallbackFrames)},
                {"moving_fallback_frames", qint64(frames.movingFallbackFrames)},
                {"accepted_acks", qint64(frames.acceptedAcks)},
                {"accepted_full_acks", qint64(frames.acceptedFullAcks)},
                {"fallback_callback_total_ns", frames.fallbackTotalNs},
                {"worst_fallback_callback_ns", frames.worstFallbackNs},
                {"worst_callback_ns", frames.worstCallbackNs},
                {"worst_interval_ns", frames.worstIntervalNs},
                {"longest_fallback_span_ns", frames.longestFallbackSpanNs},
                {"peak_rows", frames.peakRows}};
    }

    bool exactRows(const DanmakuRenderFrameConstPtr &snapshot, int size) const {
        if (!snapshot || snapshot->instances.size() != size)
            return false;
        std::array<bool, DanmakuController::SustainedFixtureRows> seen{};
        for (const auto &instance : snapshot->instances) {
            const auto id = QStringView(instance.commentId);
            bool valid = false;
            if (!id.startsWith(u"qa-mail-"))
                return false;
            const auto ordinal = id.sliced(8).toInt(&valid);
            if (!valid || ordinal < 0 || ordinal >= size || seen.at(ordinal))
                return false;
            seen.at(ordinal) = true;
        }
        return true;
    }

    QByteArray initialSustainedLayout() {
        const auto snapshot = m_overlay->renderSnapshot();
        if (!exactRows(snapshot, DanmakuController::SustainedFixtureRows))
            return {};
        std::array<std::array<qint32, 3>, DanmakuController::SustainedFixtureRows> layout{};
        for (const auto &item : snapshot->instances) {
            if (item.widthEstimate < 1000)
                return {};
            const auto index = QStringView(item.commentId).sliced(8).toInt();
            layout.at(index) = {qRound(item.x * 16.0), qRound(item.y * 16.0), item.widthEstimate};
            if (index == 0)
                m_initialAnchorX = item.x;
        }
        const QByteArrayView view(reinterpret_cast<const char *>(layout.data()), sizeof(layout));
        return QCryptographicHash::hash(view, QCryptographicHash::Sha256).toHex();
    }

    void advanceSustained() {
        if (!openAtExpectedViewport() || m_player->positionMs() < 500 || m_app->seekPending())
            return;
        if (m_sustainedLayout.isEmpty()) {
            if (!m_player->paused() || !m_overlay->playbackPaused()) {
                m_player->setPaused(true);
                return;
            }
            if (!qFuzzyCompare(m_player->speed(), 0.5)) {
                m_app->setPlaybackRate(0.5);
                return;
            }
            if (m_seeded < DanmakuController::SustainedFixtureRows) {
                const auto start = m_clock.nsecsElapsed();
                QVariantList batch;
                const int end = std::min(m_seeded + 32, DanmakuController::SustainedFixtureRows);
                const auto position = m_player->positionMs();
                for (; m_seeded < end; ++m_seeded)
                    batch.append(QVariantMap{{"comment_id", QStringLiteral("qa-mail-%1").arg(m_seeded)},
                                             {"user_id", QStringLiteral("qa-sustained")},
                                             {"at_ms", position},
                                             {"text", QString(96, u'W')}});
                m_overlay->appendComments(batch, position);
                m_worstSustainedSeed = std::max(m_worstSustainedSeed, m_clock.nsecsElapsed() - start);
                return;
            }
            const auto start = m_clock.nsecsElapsed();
            m_sustainedLayout = initialSustainedLayout();
            m_sustainedLayoutNs = m_clock.nsecsElapsed() - start;
            if (m_sustainedLayout.isEmpty()) {
                m_app->shutdown();
                return;
            }
            m_sustainedStartMedia = m_player->positionMs();
            m_overlay->setSustainedMeasurement(true);
            m_player->setPaused(false);
            return;
        }
        if (m_player->paused())
            return;
        if (m_sustainedStartWall < 0) {
            m_sustainedStartWall = m_clock.nsecsElapsed();
            m_phase.store(1);
        }
        m_sustainedWallNs = m_clock.nsecsElapsed() - m_sustainedStartWall;
        m_sustainedMediaMs = m_player->positionMs() - m_sustainedStartMedia;
        if (m_sustainedMediaMs < 10000 || m_sustainedWallNs < 19684000000LL)
            return;
        const auto snapshot = m_overlay->renderSnapshot();
        m_phase.store(2);
        m_overlay->setSustainedMeasurement(false);
        m_timer.stop();
        QTimer::singleShot(0, &m_timer, [this, snapshot] {
            const auto start = m_clock.nsecsElapsed();
            m_sustainedIdsStable = exactRows(snapshot, DanmakuController::SustainedFixtureRows);
            if (m_sustainedIdsStable)
                for (const auto &item : snapshot->instances)
                    if (item.commentId == QStringLiteral("qa-mail-0")) {
                        m_anchorAdvance = m_initialAnchorX - item.x;
                        break;
                    }
            m_sustainedValidationNs = m_clock.nsecsElapsed() - start;
            m_app->shutdown();
        });
    }

    bool sustainedComplete() const {
        const auto &commit = m_overlay->sustainedCommits();
        const auto all = m_overlay->playbackProbeFrames();
        const bool candidate =
            m_overlay->boundedWorkerEnabled() && m_overlay->boundedRowLimit() == DanmakuController::EnvelopeRowLimit;
        const bool originalBounded = m_overlay->boundedWorkerEnabled() && !candidate;
        const bool routeVerified = originalBounded ? all.movingFallbackFrames > 0 && commit.samples == 0
                                                   : all.fallbackFrames == 0 && commit.samples >= 10;
        return !m_viewportMismatch && m_sourceChanges == 1 && m_offered == 0 && !m_landings && !m_visibilityChanges &&
               m_sustainedIdsStable && m_sustainedMediaMs >= 10000 && m_sustainedWallNs >= 19684000000LL &&
               m_anchorAdvance >= 512 && qFuzzyCompare(m_player->speed(), 0.5) && commit.movingFixtureFrames >= 10 &&
               commit.movingFramesOutsideFixture == 0 && routeVerified;
    }

    QJsonObject sustainedJson() const {
        const auto &commit = m_overlay->sustainedCommits();
        const auto percentile = [&](quint64 rank) -> QJsonValue {
            if (!commit.samples)
                return {};
            const auto target = (commit.samples * rank + 99) / 100;
            quint64 total = 0;
            for (qsizetype i = 0; i < qsizetype(commit.histogram.size()) - 1; ++i) {
                total += commit.histogram.at(i);
                if (total >= target)
                    return qint64(i) * DanmakuController::CommitProbe::BucketNs;
            }
            return {};
        };
        return {{"expected_rows", DanmakuController::SustainedFixtureRows},
                {"seeded_rows", m_seeded},
                {"exact_ids_at_end", m_sustainedIdsStable},
                {"initial_layout_sha256", QString::fromLatin1(m_sustainedLayout)},
                {"moving_media_ms", m_sustainedMediaMs},
                {"moving_wall_ns", m_sustainedWallNs},
                {"moving_fixture_frames", qint64(commit.movingFixtureFrames)},
                {"moving_frames_outside_fixture", qint64(commit.movingFramesOutsideFixture)},
                {"worst_setup_callback_ns", m_worstSustainedSetup},
                {"worst_seed_batch_ns", m_worstSustainedSeed},
                {"initial_layout_validation_ns", m_sustainedLayoutNs},
                {"final_snapshot_validation_ns", m_sustainedValidationNs},
                {"anchor_advance_px", m_anchorAdvance},
                {"worker_commits", qint64(commit.samples)},
                {"worker_commit_total_ns", commit.totalNs},
                {"worker_commit_max_ns", commit.worstNs},
                {"worker_commit_p95_ceil_ns", percentile(95)},
                {"worker_commit_p99_ceil_ns", percentile(99)},
                {"worker_commit_max_rows_applied", commit.maxRowsApplied},
                {"worker_commits_over_127_75ms", qint64(commit.histogram.back())},
                {"overlay_width", m_player ? m_player->width() : 0},
                {"overlay_height", m_player ? m_player->height() : 0},
                {"moving_swaps", phaseJson(1)}};
    }

    void advanceSentinel() {
        if (m_player->positionMs() < 500 || m_app->seekPending())
            return;
        if (m_verified == 3) {
            const auto phase = m_overlay->playbackProbeFrames(4097);
            if (phase.movingFallbackFrames < 5)
                return;
            if (!m_player->paused()) {
                m_player->setPaused(true);
                return;
            }
            if (!m_removing) {
                m_returnFullAcks = m_overlay->playbackProbeFrames(4096).acceptedFullAcks;
                m_overlay->applyNgUserFade(QStringLiteral("qa-excess"));
                m_removing = true;
                return;
            }
            if (m_overlay->playbackProbeFrames(4096).acceptedFullAcks > m_returnFullAcks &&
                exactRows(m_overlay->renderSnapshot(), 4096)) {
                m_reentered = true;
                m_timer.stop();
                m_app->shutdown();
            }
            return;
        }
        if (!m_player->paused() || !m_overlay->playbackPaused()) {
            m_player->setPaused(true);
            return;
        }
        const int target = 4095 + m_verified;
        if (m_seeded < target) {
            QVariantList batch;
            const int end = std::min(m_seeded + 32, target);
            for (; m_seeded < end; ++m_seeded)
                batch.append(
                    QVariantMap{{"comment_id", QStringLiteral("qa-mail-%1").arg(m_seeded)},
                                {"user_id", m_seeded == 4096 ? QStringLiteral("qa-excess") : QStringLiteral("qa-kept")},
                                {"at_ms", m_player->positionMs()},
                                {"text", QStringLiteral("mailbox sentinel")}});
            m_overlay->appendComments(batch, m_player->positionMs());
            return;
        }
        const auto phase = m_overlay->playbackProbeFrames(target);
        if (phase.frames < 4 ||
            (target <= 4096 ? phase.acceptedAcks == 0 || phase.fallbackFrames != 0
                            : phase.fallbackFrames < 4 || phase.acceptedAcks != 0) ||
            !exactRows(m_overlay->renderSnapshot(), target))
            return;
        ++m_verified;
        if (m_verified == 3)
            m_player->setPaused(false);
    }

    const QString m_mode = qEnvironmentVariable("NICONEON_MAILBOX_QA_MODE");
    const QString m_output = qEnvironmentVariable("NICONEON_MAILBOX_QA_OUTPUT");
    std::unique_ptr<QTemporaryDir> m_profile;
    std::unique_ptr<MailboxLiveAtlasProbe> m_liveAtlas;
    ApplicationController *m_app = nullptr;
    DanmakuController *m_overlay = nullptr;
    MpvItem *m_player = nullptr;
    QQuickWindow *m_window = nullptr;
    QTimer m_timer;
    QElapsedTimer m_clock = [] {
        QElapsedTimer timer;
        timer.start();
        return timer;
    }();
    QMetaObject::Connection m_swapped;
    std::atomic<qint64> m_swaps{0}, m_lastSwap{-1}, m_worstSwap{0};
    std::array<std::array<std::atomic<qint64>, 257>, 3> m_intervals{};
    std::atomic<int> m_phase{0}, m_lastPhase{-1};
    QString m_highVideo;
    int m_viewportAttempts = 0;
    bool m_highOpened = false, m_viewportMismatch = false;
    qint64 m_fixedDrainedAtMs = -1;
    QSharedPointer<MailboxPhaseTimings> m_phaseTimings;
#ifdef Q_OS_WIN
    MailboxAudioClock m_audioClock;
    QString m_audioClockReadyPath;
#endif
    qint64 m_mediaPosition = 0, m_worstObserver = 0;
    qsizetype m_offered = 0;
    int m_mediaErrors = 0, m_pauses = 0, m_resumes = 0, m_landings = 0, m_seekFailures = 0;
    int m_sourceChanges = 0, m_visibilityChanges = 0, m_seeded = 0, m_verified = 0;
    quint64 m_returnFullAcks = 0;
    bool m_visible = true, m_removing = false, m_reentered = false;
    QByteArray m_sustainedLayout;
    qint64 m_sustainedStartMedia = 0, m_sustainedStartWall = -1, m_sustainedWallNs = 0, m_sustainedMediaMs = 0;
    qint64 m_worstSustainedSetup = 0, m_worstSustainedSeed = 0, m_sustainedLayoutNs = 0, m_sustainedValidationNs = 0;
    qreal m_initialAnchorX = 0, m_anchorAdvance = 0;
    bool m_sustainedIdsStable = false;
    QString m_path;
};
} // namespace niconeon::qa
