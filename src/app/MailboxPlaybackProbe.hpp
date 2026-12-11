#pragma once

#include "app/ApplicationController.hpp"
#include "domain/Domain.hpp"

#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QSaveFile>
#include <QSettings>
#include <QTemporaryDir>
#include <QTimer>
#include <atomic>

namespace niconeon::qa {
class MailboxPlaybackProbe {
  public:
    bool configure(ServiceOptions &options) {
        if (m_mode.isEmpty())
            return true;
        const QFileInfo video(qEnvironmentVariable("NICONEON_AUTO_VIDEO_PATH"));
        const bool sentinel = m_mode == "sentinel";
        const bool workload = isWorkload();
        if ((!sentinel && !workload && m_mode != "g1") || !video.isAbsolute() || !video.isFile() ||
            !QFileInfo(m_output).isAbsolute() || (sentinel == bool(extractVideoId(video.fileName()))) ||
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
        settings.sync();
        if (settings.status() != QSettings::NoError)
            return false;
        options.storePaths = StorePaths{m_profile->filePath("data.db"), m_profile->filePath("comment-cache.db")};
        options.fetch.cookie.clear();
        if (sentinel)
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

    void start(ApplicationController &controller, const QList<QObject *> &roots) {
        if (m_mode.isEmpty())
            return;
        m_app = &controller;
        m_overlay = controller.danmaku();
        m_overlay->enablePlaybackProbe();
        for (auto *root : roots) {
            auto *window = qobject_cast<QQuickWindow *>(root);
            if (!window)
                continue;
            m_window = window;
            m_player = window->findChild<MpvItem *>();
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
                    ++m_swaps;
                },
                Qt::DirectConnection);
            break;
        }
        if (!m_player) {
            QTimer::singleShot(0, m_app, &ApplicationController::shutdown);
            return;
        }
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
        m_timer.setInterval(25);
        m_timer.setTimerType(Qt::PreciseTimer);
        QObject::connect(&m_timer, &QTimer::timeout, &m_timer, [this] {
            const auto start = m_clock.nsecsElapsed();
            m_mediaPosition = std::max(m_mediaPosition, m_player->positionMs());
            m_offered = std::max(m_offered, m_app->totalComments());
            if (m_mode == "sentinel")
                advanceSentinel();
            m_worstObserver = std::max(m_worstObserver, m_clock.nsecsElapsed() - start);
        });
        m_timer.start();
        if (m_mode == "sentinel")
            QTimer::singleShot(20000, m_app, &ApplicationController::shutdown);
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
        const bool success = openGl && m_player && m_swaps.load() > 5 && m_mediaPosition > 500 && !m_mediaErrors &&
                             observerWithinCadence && (m_mode != "sentinel" || (m_reentered && all.peakRows == 4097)) &&
                             (m_mode != "g1" || g1Controls) &&
                             (!isWorkload() || (m_mediaPosition >= 30000 && m_offered == 12000)) &&
                             m_overlay->boundedWorkerStopped();
        QSaveFile output(m_output);
        const QJsonObject json{{"schema", 1},
                               {"success", success},
                               {"mode", m_mode},
                               {"bounded", m_overlay->boundedWorkerEnabled()},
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
                               {"bounded_worker_finished", m_overlay->boundedWorkerStopped()},
                               {"all_frames", frameJson(all)},
                               {"at_4095", frameJson(m_overlay->playbackProbeFrames(4095))},
                               {"at_4096", frameJson(m_overlay->playbackProbeFrames(4096))},
                               {"at_4097", frameJson(m_overlay->playbackProbeFrames(4097))}};
        const auto bytes = QJsonDocument(json).toJson();
        return output.open(QIODevice::WriteOnly) && output.write(bytes) == bytes.size() && output.commit() && success;
    }

  private:
    bool isWorkload() const {
        return m_mode == "unique400" || m_mode == "mixed400";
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

    bool exactRows(int size) const {
        const auto snapshot = m_overlay->renderSnapshot();
        if (!snapshot || snapshot->instances.size() != size)
            return false;
        std::array<bool, 4097> seen{};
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
            if (m_overlay->playbackProbeFrames(4096).acceptedFullAcks > m_returnFullAcks && exactRows(4096)) {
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
            !exactRows(target))
            return;
        ++m_verified;
        if (m_verified == 3)
            m_player->setPaused(false);
    }

    const QString m_mode = qEnvironmentVariable("NICONEON_MAILBOX_QA_MODE");
    const QString m_output = qEnvironmentVariable("NICONEON_MAILBOX_QA_OUTPUT");
    std::unique_ptr<QTemporaryDir> m_profile;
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
    qint64 m_mediaPosition = 0, m_worstObserver = 0;
    qsizetype m_offered = 0;
    int m_mediaErrors = 0, m_pauses = 0, m_resumes = 0, m_landings = 0, m_seekFailures = 0;
    int m_sourceChanges = 0, m_visibilityChanges = 0, m_seeded = 0, m_verified = 0;
    quint64 m_returnFullAcks = 0;
    bool m_visible = true, m_removing = false, m_reentered = false;
    QString m_path;
};
} // namespace niconeon::qa
