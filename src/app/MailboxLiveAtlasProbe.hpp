#pragma once

#include "app/ApplicationController.hpp"
#include "danmaku/DanmakuRenderNodeItem.hpp"
#include "danmaku/MailboxLiveAtlasAudit.hpp"

#include <QElapsedTimer>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonObject>
#include <QQuickWindow>
#include <QSet>
#include <QTimer>
#include <algorithm>
#include <array>

namespace niconeon::qa {

class MailboxLiveAtlasProbe {
  public:
    MailboxLiveAtlasProbe(QString videoA, QString videoB, bool coalesced)
        : m_videoA(std::move(videoA)), m_videoB(std::move(videoB)), m_coalesced(coalesced) {}

    void start(ApplicationController &app, MpvItem &player, QQuickWindow &window, QObject &connectionOwner) {
        m_app = &app;
        m_player = &player;
        m_window = &window;
        m_item = window.findChild<DanmakuRenderNodeItem *>();
        if (!m_item || QGuiApplication::screens().size() != 1 ||
            !qFuzzyCompare(window.effectiveDevicePixelRatio(), 1.0)) {
            fail(QStringLiteral("single DPR-1 monitor and atlas item required"));
            return;
        }
        m_item->setMailboxLiveAtlasAudit(m_audit);
        QObject::connect(app.danmaku(), &DanmakuController::renderSnapshotChanged, &connectionOwner, [this] {
            ++m_publications;
            if (m_stage != SourceA && m_stage != SourceB)
                return;
            const auto snapshot = m_app->danmaku()->renderSnapshot();
            if (!snapshot || snapshot->instances.isEmpty())
                return;
            ++m_switchSnapshots;
            if (std::ranges::any_of(snapshot->instances,
                                    [this](const auto &item) { return !item.commentId.startsWith(sourcePrefix()); }))
                fail(QStringLiteral("foreign comment during source switch"));
        });
        QObject::connect(&player, &MpvItem::seekLanded, &connectionOwner, [this](quint64 request, qint64 position) {
            if (m_seekRequest && m_seekRequest == request) {
                m_landed = position;
                m_publicationsAtLanding = m_publications;
            }
        });
        QObject::connect(&player, &MpvItem::seekFailed, &connectionOwner,
                         [this](quint64) { fail(QStringLiteral("libmpv seek failed")); });
        m_deadline.start();
    }

    void advance(qint64 swaps) {
        if (!m_error.isEmpty() || m_stage == Done)
            return;
        if (m_deadline.elapsed() > (m_stage == Pressure ? 70000 : 18000)) {
            fail(QStringLiteral("stage timed out"));
            return;
        }
        if (m_stage != Startup &&
            (!qFuzzyCompare(m_window->effectiveDevicePixelRatio(), 1.0) || QGuiApplication::screens().size() != 1)) {
            fail(QStringLiteral("monitor or DPR changed"));
            return;
        }

        if (m_stage == Startup) {
            if (!viewportIs({1280, 720})) {
                if (m_resizeAttempts++ == 12)
                    fail(QStringLiteral("initial viewport unavailable"));
                else
                    resizeTo({1280, 720});
                return;
            }
            m_audit->requested.store(++m_ticket, std::memory_order_release);
            m_app->openVideo(m_videoA);
            enter(Pressure);
            return;
        }
        if (m_stage == Pressure) {
            const auto draw = sample();
            if (!draw.ticket)
                return;
            if (!validDraw(draw, false) || !draw.repeatedPages || !draw.repeatedPageWitnesses ||
                draw.physicalCommits != (m_coalesced ? draw.pagesRebuilt : draw.logicalRebuilds)) {
                m_failedDraw = drawJson(draw);
                fail(QStringLiteral("repeated-page evidence failed"));
                return;
            }
            m_pressureMs = m_player->positionMs();
            // GUI control resumes after the pressure sync. Pause immediately and
            // issue the first short seek from the resulting stable clock.
            record(draw);
            m_app->togglePause();
            enter(Paused);
            return;
        }
        if (m_stage == Paused) {
            if (!m_player->paused())
                return;
            m_anchorMs = m_player->positionMs();
            if (m_anchorMs < 500 || m_anchorMs > 29800) {
                fail(QStringLiteral("pressure pause outside synthetic comment feed"));
                return;
            }
            startSeek(Forward, m_anchorMs + 150);
            return;
        }
        if (m_stage == Hidden) {
            m_window->update();
            if (!m_item->isVisible() && m_app->danmaku()->renderSnapshot() &&
                m_app->danmaku()->renderSnapshot()->instances.isEmpty() && swaps >= m_hideSwap + 2) {
                // Ignore a pass in flight when hide was issued. The subsequent
                // two swaps must occur with the item removed from the scene.
                const auto passes = m_audit->renderedPasses.load(std::memory_order_acquire);
                if (m_hiddenPasses < 0) {
                    m_hiddenPasses = qint64(passes);
                    m_hideSwap = swaps;
                } else if (qint64(passes) != m_hiddenPasses) {
                    fail(QStringLiteral("hidden atlas node still drew"));
                } else {
                    m_events.append(QJsonObject{{"case", name(Hidden)},
                                                {"swaps", swaps},
                                                {"actual_ms", m_player->positionMs()},
                                                {"drawn_ids", 0}});
                    m_app->setCommentsVisible(true);
                    enter(Shown);
                }
            }
            return;
        }

        const bool seekStage = m_stage == Forward || m_stage == Backward || m_stage == Same || m_stage == Zero;
        if (seekStage && (!m_player->paused() || m_app->seekPending() || m_landed < 0 ||
                          qAbs(m_player->positionMs() - m_landed) > 1))
            return;
        if (seekStage && (m_targetMs == 0 ? m_landed != 0 : qAbs(m_landed - m_targetMs) > 34)) {
            fail(QStringLiteral("libmpv landed outside two 60 fps frames"));
            return;
        }
        const bool restoreStage = seekStage || m_stage == Shown;
        if (restoreStage && (m_app->mailboxRestoreCount() <= m_stageRestores ||
                             m_app->mailboxRestorePosition() != m_landed || !m_app->workloadQueueEmpty()))
            return;
        if (m_stage == Resized && !viewportIs({1100, 600}))
            return;
        if (m_stage == Resumed && (m_player->paused() || m_player->positionMs() < 700))
            return;
        if ((m_stage == SourceB || m_stage == SourceA) &&
            (m_player->paused() || m_player->positionMs() < 700 ||
             qAbs(m_player->durationMs() - (m_stage == SourceB ? 24000 : 52000)) > 250 ||
             m_app->selectedVideoPath() != (m_stage == SourceB ? m_videoB : m_videoA)))
            return;

        const bool empty = m_stage == Zero;
        const auto snapshot = m_app->danmaku()->renderSnapshot();
        const auto witness = seekWitness();
        if (!m_waitingDraw) {
            if (!snapshot || snapshot->instances.isEmpty() != empty ||
                (seekStage && !empty && m_publications <= m_publicationsAtLanding) ||
                (m_stage != Resized && m_publications <= m_stagePublications))
                return;
            if (!witness.isEmpty() && snapshotHas(*snapshot, witness) != (m_stage == Forward))
                return;
            requestDraw();
            return;
        }
        const auto draw = sample();
        if (!draw.ticket)
            return;
        if (!validDraw(draw, empty) || (!witness.isEmpty() && draw.ids.contains(witness) != (m_stage == Forward)) ||
            ((m_stage == Same || m_stage == Shown) && !samePausedRestore(draw))) {
            m_failedDraw = drawJson(draw, witness);
            fail(QStringLiteral("settled GL draw or seek witness did not match"));
            return;
        }
        record(draw, witness);
        switch (m_stage) {
        case Forward:
            startSeek(Backward, m_anchorMs);
            break;
        case Backward:
            m_backwardLanded = m_landed;
            for (const auto &instance : draw.snapshot->instances)
                m_backwardIds.insert(instance.commentId);
            startSeek(Same, m_landed);
            break;
        case Same:
            m_app->setCommentsVisible(false);
            m_hideSwap = swaps;
            m_hiddenPasses = -1;
            enter(Hidden);
            break;
        case Shown:
            resizeTo({1100, 600});
            enter(Resized);
            break;
        case Resized:
            startSeek(Zero, 0);
            break;
        case Zero:
            m_app->togglePause();
            enter(Resumed);
            break;
        case Resumed:
            enter(SourceB);
            m_app->openVideo(m_videoB);
            break;
        case SourceB:
            enter(SourceA);
            m_app->openVideo(m_videoA);
            break;
        case SourceA:
            enter(Done);
            m_app->shutdown();
            break;
        default:
            break;
        }
    }

    bool success() const {
        return m_stage == Done && m_error.isEmpty();
    }
    QJsonObject result() const {
        return {{"success", success()},
                {"current_case", name(m_stage)},
                {"error", m_error},
                {"coalesced", m_coalesced},
                {"pressure_observed_ms", m_pressureMs},
                {"paused_anchor_ms", m_anchorMs},
                {"seek_target_ms", m_targetMs},
                {"seek_landed_ms", m_landed},
                {"actual_ms", m_player ? m_player->positionMs() : -1},
                {"waited_for_draw", m_waitingDraw},
                {"publications", qint64(m_publications)},
                {"switch_snapshots_checked", m_switchSnapshots},
                {"failed_draw", m_failedDraw},
                {"events", m_events}};
    }

  private:
    enum Stage {
        Startup,
        Pressure,
        Paused,
        Forward,
        Backward,
        Same,
        Hidden,
        Shown,
        Resized,
        Zero,
        Resumed,
        SourceB,
        SourceA,
        Done
    };

    static QString name(Stage stage) {
        static const std::array<const char *, 14> names{
            "startup", "pressure", "pause", "forward_150ms", "backward_150ms", "same_timestamp", "hidden",
            "shown",   "resized",  "zero",  "resumed",       "source_b",       "source_a",       "done"};
        return QString::fromLatin1(names.at(stage));
    }

    void enter(Stage stage) {
        m_stage = stage;
        m_stagePublications = m_publications;
        m_stageRestores = m_app->mailboxRestoreCount();
        m_waitingDraw = false;
        m_deadline.restart();
    }

    void fail(QString error) {
        if (!m_error.isEmpty())
            return;
        m_error = std::move(error);
        QTimer::singleShot(0, m_app, &ApplicationController::shutdown);
    }

    bool viewportIs(const QSize &size) const {
        return QSize(qRound(m_player->width()), qRound(m_player->height())) == size;
    }

    void resizeTo(const QSize &size) {
        m_window->resize(m_window->width() + size.width() - qRound(m_player->width()),
                         m_window->height() + size.height() - qRound(m_player->height()));
    }

    void startSeek(Stage stage, qint64 target) {
        enter(stage);
        m_targetMs = target;
        m_landed = -1;
        m_app->seek(target);
        m_seekRequest = m_app->mailboxPendingSeekRequest();
        if (!m_seekRequest)
            fail(QStringLiteral("seek has no tracked request"));
    }

    void requestDraw() {
        m_waitingDraw = true;
        m_audit->requested.store(++m_ticket, std::memory_order_release);
        m_item->update();
    }

    MailboxLiveAtlasAudit::Draw sample() const {
        if (m_audit->completed.load(std::memory_order_acquire) != m_ticket)
            return {};
        return m_audit->result();
    }

    static bool snapshotHas(const DanmakuRenderFrame &frame, const QString &id) {
        return std::ranges::any_of(frame.instances, [&](const auto &instance) { return instance.commentId == id; });
    }

    // 400 rows/s, with a shared witness image every eight rows. Select
    // the first such ID strictly after the midpoint (at most 20 ms later).
    // Its image is used continuously from 0 ms, across both landing windows.
    QString seekWitness() const {
        if (m_stage != Forward && m_stage != Backward)
            return {};
        constexpr qint64 witnessEveryMs = 20;
        const auto midpoint = m_anchorMs + 75;
        const auto witnessMs = (midpoint / witnessEveryMs + 1) * witnessEveryMs;
        return QStringLiteral("sm90001-dummy-%1-%2").arg(witnessMs / 1000).arg(witnessMs % 1000 * 400 / 1000);
    }

    bool samePausedRestore(const MailboxLiveAtlasAudit::Draw &draw) const {
        return m_landed == m_backwardLanded && draw.snapshot->instances.size() == m_backwardIds.size() &&
               std::ranges::all_of(draw.snapshot->instances,
                                   [&](const auto &item) { return m_backwardIds.contains(item.commentId); });
    }

    QLatin1StringView sourcePrefix() const {
        return m_stage == SourceB ? QLatin1StringView("sm90002-dummy-") : QLatin1StringView("sm90001-dummy-");
    }

    bool validDraw(const MailboxLiveAtlasAudit::Draw &draw, bool empty) const {
        if (!draw.usedAtlas || !draw.snapshot || draw.renderer.isEmpty() || draw.overflow || draw.uvErrors ||
            draw.pixelErrors || draw.viewport != QSize(qRound(m_player->width()), qRound(m_player->height())) ||
            !qFuzzyCompare(draw.dpr, 1.0) || draw.ids.isEmpty() != empty ||
            draw.snapshot->instances.isEmpty() != empty || (!empty && draw.pixelWitnesses == 0))
            return false;

        const auto prefix = sourcePrefix();
        QSet<QString> snapshotIds;
        snapshotIds.reserve(draw.snapshot->instances.size());
        for (const auto &item : draw.snapshot->instances) {
            const auto &id = item.commentId;
            if (!id.startsWith(prefix) || snapshotIds.contains(id))
                return false;
            snapshotIds.insert(id);
            const auto tail = QStringView(id).sliced(prefix.size());
            const auto dash = tail.indexOf(u'-');
            if (dash < 1)
                return false;
            const auto rest = tail.sliced(dash + 1);
            auto suffix = rest.indexOf(u'-');
            if (suffix < 0)
                suffix = rest.size();
            bool secOk = false, indexOk = false;
            const auto second = tail.first(dash).toLongLong(&secOk);
            const auto index = rest.first(suffix).toLongLong(&indexOk);
            const bool pausedRestored =
                m_stage == Forward || m_stage == Backward || m_stage == Same || m_stage == Shown || m_stage == Resized;
            const auto atMs = second * 1000 + index * 1000 / 400;
            if (!secOk || !indexOk || second < 0 || second >= 30 || index < 0 || index >= 400 ||
                (pausedRestored && atMs >= m_landed) || atMs > m_player->positionMs())
                return false;
        }
        const QSet<QString> actual(draw.ids.cbegin(), draw.ids.cend());
        const QSet<QString> expected(draw.expectedResidentIds.cbegin(), draw.expectedResidentIds.cend());
        return actual.size() == draw.ids.size() && expected.size() == draw.expectedResidentIds.size() &&
               actual == expected &&
               std::ranges::all_of(actual, [&](const auto &id) { return snapshotIds.contains(id); });
    }

    void record(const MailboxLiveAtlasAudit::Draw &draw, const QString &witness = {}) {
        m_events.append(drawJson(draw, witness));
    }

    QJsonObject drawJson(const MailboxLiveAtlasAudit::Draw &draw, const QString &witness = {}) const {
        return {{"case", name(m_stage)},
                {"request", qint64(m_seekRequest)},
                {"target_ms", m_targetMs},
                {"landed_ms", m_landed},
                {"actual_ms", m_player->positionMs()},
                {"sync_sequence", qint64(draw.sync)},
                {"snapshot_ids", draw.snapshot ? draw.snapshot->instances.size() : 0},
                {"drawn_ids", draw.ids.size()},
                {"expected_resident_ids", draw.expectedResidentIds.size()},
                {"renderer", draw.renderer},
                {"used_atlas", draw.usedAtlas},
                {"uv_errors", draw.uvErrors},
                {"pixel_errors", draw.pixelErrors},
                {"overflow", draw.overflow},
                {"witness", witness},
                {"witness_in_snapshot", !witness.isEmpty() && draw.snapshot && snapshotHas(*draw.snapshot, witness)},
                {"witness_drawn", !witness.isEmpty() && draw.ids.contains(witness)},
                {"width", draw.viewport.width()},
                {"height", draw.viewport.height()},
                {"dpr", draw.dpr},
                {"logical_rebuilds", draw.logicalRebuilds},
                {"physical_commits", draw.physicalCommits},
                {"repeated_pages", draw.repeatedPages},
                {"pixel_witnesses", draw.pixelWitnesses},
                {"restore_receipts", qint64(m_app->mailboxRestoreCount())},
                {"repeated_page_pixel_witnesses", draw.repeatedPageWitnesses}};
    }

    QString m_videoA, m_videoB;
    const bool m_coalesced;
    ApplicationController *m_app = nullptr;
    MpvItem *m_player = nullptr;
    QQuickWindow *m_window = nullptr;
    DanmakuRenderNodeItem *m_item = nullptr;
    QSharedPointer<MailboxLiveAtlasAudit> m_audit = QSharedPointer<MailboxLiveAtlasAudit>::create();
    QElapsedTimer m_deadline;
    Stage m_stage = Startup;
    QString m_error;
    QJsonArray m_events;
    QJsonObject m_failedDraw;
    bool m_waitingDraw = false;
    int m_resizeAttempts = 0, m_switchSnapshots = 0;
    qint64 m_backwardLanded = -1;
    QSet<QString> m_backwardIds;
    quint64 m_ticket = 0, m_seekRequest = 0;
    qint64 m_pressureMs = -1, m_anchorMs = -1, m_targetMs = -1, m_landed = -1;
    qint64 m_hideSwap = 0, m_hiddenPasses = -1;
    quint64 m_publications = 0, m_stagePublications = 0, m_publicationsAtLanding = 0, m_stageRestores = 0;
};
} // namespace niconeon::qa
