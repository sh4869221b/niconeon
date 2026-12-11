#include "danmaku/DanmakuController.hpp"
#include "danmaku/DanmakuUpdateWorker.hpp"

#include <QDateTime>
#include <QScopeGuard>
#include <QSemaphore>
#include <QSignalSpy>
#include <QTest>
#include <QVariantMap>

namespace {
QVariantList comments(const QString &prefix, qsizetype count) {
    QVariantList result;
    result.reserve(count);
    for (qsizetype i = 0; i < count; ++i) {
        result.push_back(QVariantMap{{"comment_id", prefix + QString::number(i)},
                                     {"user_id", "local-test"},
                                     {"text", "overlay mailbox"},
                                     {"at_ms", 0}});
    }
    return result;
}
} // namespace

class UpdateMailboxControllerTest : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase() {
        qputenv("NICONEON_DANMAKU_WORKER", "bounded");
    }

    void coalescesBurstIntoOneBoundedWorkItemAndClearsAnEmptyReset() {
        DanmakuController controller;
        QVERIFY(controller.boundedWorkerEnabled());
        controller.m_frameTimer.stop();
        controller.setViewportSize(1280, 720);
        const auto size = controller.BoundedEditLimit + 9;
        controller.appendComments(comments("old-", size), 0);
        QCOMPARE(controller.boundedWorkerStats().pendingRowsHighWater, controller.BoundedEditLimit);
        QCOMPARE(controller.boundedWorkerStats().pendingOverflows, quint64(1));
        QCOMPARE(controller.boundedWorkerStats().dispatched, quint64(0));
        controller.scheduleWorkerFrame(100, 0);
        for (int i = 0; i < 20000; ++i)
            controller.scheduleWorkerFrame(100, 0);
        QCOMPARE(controller.boundedWorkerStats().dispatched, quint64(1));
        QCOMPARE(controller.boundedWorkerStats().fullSyncs, quint64(1));
        QVERIFY(controller.boundedWorkerStats().requestBytesHighWater <=
                qsizetype(sizeof(DanmakuWorkerSyncBatch) + sizeof(DanmakuWorkerFrame)) +
                    controller.BoundedRowLimit * qsizetype(sizeof(DanmakuWorkerRowState)));

        controller.resetForSeek();
        QVERIFY(controller.renderSnapshot()->instances.isEmpty());
        QTRY_COMPARE(controller.boundedWorkerStats().acknowledged, quint64(1));
        QCOMPARE(controller.boundedWorkerStats().stale, quint64(1));
        QVERIFY(controller.renderSnapshot()->instances.isEmpty());

        // The real timer body must flush a reset even without active rows.
        controller.m_lastTickMs = QDateTime::currentMSecsSinceEpoch() - 16;
        controller.onFrame();
        QTRY_COMPARE(controller.boundedWorkerStats().acknowledged, quint64(2));
        QCOMPARE(controller.boundedWorkerStats().fullSyncs, quint64(2));
        QVERIFY(controller.renderSnapshot()->instances.isEmpty());
    }

    void inFlightExpiryDoesNotDeleteAReusedRow() {
        DanmakuController controller;
        controller.m_frameTimer.stop();
        controller.setViewportSize(1280, 720);
        controller.setPlaybackPaused(false);
        controller.appendComments(comments("old-", 1), 0);
        QVERIFY(controller.m_items.size() == 1);
        controller.m_items[0].x = -2000;
        controller.scheduleWorkerFrame(100, 0);
        // The old packet can publish an expiry, but the GUI has not processed
        // its acknowledgement while these two edits reuse the same row.
        controller.releaseRowsDescending({0});
        controller.appendComments(comments("new-", 1), 0);
        QCOMPARE(controller.m_items.size(), qsizetype(1));
        QVERIFY(controller.m_boundedWorkerEdits.value(0));
        const auto origin = controller.renderSnapshot()->instances.first().x;
        const auto speed = controller.m_items[0].speedPxPerSec;
        QTRY_COMPARE(controller.boundedWorkerStats().acknowledged, quint64(1));
        QCOMPARE(controller.renderSnapshot()->instances.first().commentId, QStringLiteral("new-0"));
        QCOMPARE(controller.renderSnapshot()->instances.first().x, origin);
        controller.scheduleWorkerFrame(100, 0);
        QTRY_COMPARE(controller.boundedWorkerStats().acknowledged, quint64(2));
        QCOMPARE(controller.renderSnapshot()->instances.size(), qsizetype(1));
        QCOMPARE(controller.renderSnapshot()->instances.first().commentId, QStringLiteral("new-0"));
        QCOMPARE(controller.renderSnapshot()->instances.first().x, origin - speed * 0.1);
    }

    void oversizedStateFallsBackWithoutPostingAnOversizeSnapshot() {
        DanmakuController controller;
        controller.m_frameTimer.stop();
        controller.setViewportSize(1280, 720);
        controller.setPlaybackPaused(true);
        const auto total = controller.BoundedRowLimit + 1;
        controller.appendComments(comments("burst-", total), 0);
        controller.m_lastTickMs = QDateTime::currentMSecsSinceEpoch() - 16;
        controller.onFrame();
        QCOMPARE(controller.renderSnapshot()->instances.size(), total);
        QCOMPARE(controller.boundedWorkerStats().dispatched, quint64(0));
        QCOMPARE(controller.boundedWorkerStats().guiFallbacks, quint64(1));
        controller.resetForSeek();
        controller.appendComments(comments("after-", 1), 0);
        controller.m_lastTickMs = QDateTime::currentMSecsSinceEpoch() - 16;
        controller.onFrame();
        QTRY_COMPARE(controller.boundedWorkerStats().acknowledged, quint64(1));
        QCOMPARE(controller.renderSnapshot()->instances.size(), qsizetype(1));
        QCOMPARE(controller.renderSnapshot()->instances.first().commentId, QStringLiteral("after-0"));
        QCOMPARE(controller.boundedWorkerStats().fullSyncs, quint64(1));
    }

#ifdef NICONEON_UPDATE_MAILBOX_PACKAGE_QA
    void widerEnvelopeStaysBoundedAndResyncsAfterNaturalExpiry() {
        const auto oldMode = qgetenv("NICONEON_DANMAKU_WORKER");
        qputenv("NICONEON_DANMAKU_WORKER", "bounded-4608");
        const auto restore = qScopeGuard([&] { qputenv("NICONEON_DANMAKU_WORKER", oldMode); });
        DanmakuController controller;
        controller.m_frameTimer.stop();
        controller.setViewportSize(1280, 720);
        controller.setPlaybackPaused(false);
        const auto limit = controller.boundedRowLimit();
        QCOMPARE(limit, qsizetype(4608));
        const auto tick = [&] {
            controller.m_lastTickMs = QDateTime::currentMSecsSinceEpoch() - 16;
            controller.onFrame();
        };
        controller.appendComments(comments("under-", limit - 1), 0);
        tick();
        QTRY_COMPARE(controller.boundedWorkerStats().acknowledged, quint64(1));
        QCOMPARE(controller.renderSnapshot()->instances.size(), limit - 1);
        controller.appendComments(comments("edge-", 1), 0);
        // The old reply can already be queued, but the GUI has not delivered it.
        tick();
        QVERIFY(controller.m_workerBusy);
        QCOMPARE(controller.renderSnapshot()->instances.size(), limit);
        controller.appendComments(comments("extra-", 1), 0);
        QCOMPARE(controller.renderSnapshot()->instances.size(), limit + 1);
        controller.m_items.last().x = -2000;
        tick();
        QCOMPARE(controller.boundedWorkerStats().guiFallbacks, quint64(1));
        QCOMPARE(controller.renderSnapshot()->instances.size(), limit);
        QTRY_COMPARE(controller.boundedWorkerStats().stale, quint64(1));
        const auto before = controller.renderSnapshot()->instances;
        tick();
        QTRY_COMPARE(controller.boundedWorkerStats().acknowledged, quint64(3));
        QCOMPARE(controller.boundedWorkerStats().fullSyncs, quint64(2));
        tick();
        QTRY_COMPARE(controller.boundedWorkerStats().acknowledged, quint64(4));
        QCOMPARE(controller.boundedWorkerStats().fullSyncs, quint64(2));
        const auto after = controller.renderSnapshot()->instances;
        QCOMPARE(after.size(), before.size());
        for (qsizetype i = 0; i < before.size(); ++i) {
            QCOMPARE(after.at(i).commentId, before.at(i).commentId);
            QVERIFY(after.at(i).x < before.at(i).x);
        }
        const auto stats = controller.boundedWorkerStats();
        QCOMPARE(stats.requestBytesHighWater, qsizetype(sizeof(DanmakuWorkerSyncBatch) + sizeof(DanmakuWorkerFrame)) +
                                                  limit * qsizetype(sizeof(DanmakuWorkerRowState)));
        QCOMPARE(stats.replyBytesHighWater,
                 qsizetype(sizeof(DanmakuWorkerFrame)) + limit * qsizetype(sizeof(DanmakuWorkerRowState)));
        QVERIFY(stats.requestCapacityBytesHighWater >= stats.requestBytesHighWater);
        QVERIFY(stats.replyCapacityBytesHighWater >= stats.replyBytesHighWater);
    }
#endif

    void viewportExpansionIgnoresACompletedCullFromTheOldHeight() {
        QSemaphore replyReady;
        DanmakuWorkerFramePtr oldReply;
        DanmakuController controller;
        controller.m_frameTimer.stop();
        controller.setViewportSize(1280, 720);
        controller.setPlaybackPaused(false);
        controller.appendComments(comments("visible-", 1), 0);
        controller.m_items[0].y = 200;
        controller.setViewportSize(1280, 100);
        const auto origin = controller.renderSnapshot()->instances.first().x;
        const auto speed = controller.m_items[0].speedPxPerSec;
        const auto capture = connect(
            controller.m_updateWorker, &DanmakuUpdateWorker::frameProcessed, &controller,
            [&](const DanmakuWorkerFramePtr &reply) {
                oldReply = reply;
                replyReady.release();
            },
            Qt::DirectConnection);
        controller.scheduleWorkerFrame(100, 0);
        QVERIFY(replyReady.tryAcquire(1, 5000));
        disconnect(capture);
        QCOMPARE(oldReply->removeRows, QVector<int>{0});
        QCOMPARE(controller.boundedWorkerStats().acknowledged, quint64(0));

        controller.setViewportSize(1280, 720);
        QTRY_COMPARE(controller.boundedWorkerStats().acknowledged, quint64(1));
        QCOMPARE(controller.boundedWorkerStats().stale, quint64(1));
        QCOMPARE(controller.renderSnapshot()->instances.size(), qsizetype(1));
        QCOMPARE(controller.renderSnapshot()->instances.first().x, origin);
        controller.scheduleWorkerFrame(100, 0);
        QTRY_COMPARE(controller.boundedWorkerStats().acknowledged, quint64(2));
        QCOMPARE(controller.boundedWorkerStats().fullSyncs, quint64(2));
        QCOMPARE(controller.renderSnapshot()->instances.first().commentId, QStringLiteral("visible-0"));
        QCOMPARE(controller.renderSnapshot()->instances.first().x, origin - speed * 0.1);
    }

    void playingExpiryCrossesBackIntoWorkerOnceAndKeepsAllLiveIds() {
        DanmakuController controller;
        controller.m_frameTimer.stop();
        controller.setViewportSize(1280, 720);
        controller.setPlaybackPaused(false);
        controller.appendComments(comments("live-", controller.BoundedRowLimit), 0);
        controller.scheduleWorkerFrame(16, 0);
        controller.appendComments(comments("expire-", 1), 0);
        const auto excess = controller.m_items.size() - 1;
        controller.m_items[excess].x = -2000;
        const auto tick = [&] {
            controller.m_lastTickMs = QDateTime::currentMSecsSinceEpoch() - 16;
            controller.onFrame();
        };
        tick();
        QCOMPARE(controller.boundedWorkerStats().guiFallbacks, quint64(1));
        QCOMPARE(controller.renderSnapshot()->instances.size(), controller.BoundedRowLimit);
        QTRY_COMPARE(controller.boundedWorkerStats().stale, quint64(1));
        const auto before = controller.renderSnapshot()->instances;
        tick();
        QTRY_COMPARE(controller.boundedWorkerStats().acknowledged, quint64(2));
        QCOMPARE(controller.boundedWorkerStats().fullSyncs, quint64(2));
        for (int i = 0; i < 3; ++i) {
            tick();
            QTRY_COMPARE(controller.boundedWorkerStats().acknowledged, quint64(3 + i));
        }
        QCOMPARE(controller.boundedWorkerStats().guiFallbacks, quint64(1));
        QCOMPARE(controller.boundedWorkerStats().fullSyncs, quint64(2));
        const auto after = controller.renderSnapshot()->instances;
        QCOMPARE(after.size(), before.size());
        for (qsizetype i = 0; i < after.size(); ++i) {
            QCOMPARE(after.at(i).commentId, before.at(i).commentId);
            QVERIFY(after.at(i).commentId.startsWith(QStringLiteral("live-")));
            QVERIFY(after.at(i).x < before.at(i).x);
        }
    }

    void pauseRateAndFadeUseTheLatestEpoch() {
        DanmakuController controller;
        controller.m_frameTimer.stop();
        controller.setViewportSize(1280, 720);
        controller.setPlaybackPaused(false);
        controller.appendComments(comments("moving-", 1), 0);
        const auto origin = controller.renderSnapshot()->instances.first().x;
        const auto speed = controller.m_items[0].speedPxPerSec;
        controller.scheduleWorkerFrame(100, 0);
        controller.setPlaybackPaused(true);
        controller.setPlaybackRate(2.0);
        QTRY_COMPARE(controller.boundedWorkerStats().acknowledged, quint64(1));
        QCOMPARE(controller.boundedWorkerStats().stale, quint64(1));
        QCOMPARE(controller.renderSnapshot()->instances.first().x, origin);

        controller.applyNgUserFade("local-test");
        controller.scheduleWorkerFrame(100, 0);
        QTRY_COMPARE(controller.boundedWorkerStats().acknowledged, quint64(2));
        QCOMPARE(controller.renderSnapshot()->instances.first().x, origin);
        QCOMPARE(controller.renderSnapshot()->instances.first().alpha, qreal(2.0 / 3.0));
        controller.setPlaybackPaused(false);
        controller.scheduleWorkerFrame(100, 0);
        QTRY_COMPARE(controller.boundedWorkerStats().acknowledged, quint64(3));
        QCOMPARE(controller.renderSnapshot()->instances.first().x, origin - speed * 0.2);
        QCOMPARE(controller.renderSnapshot()->instances.first().alpha, qreal(1.0 / 3.0));
    }

    void stopClosesAdmissionAndPreservesOwnerLifetime() {
        DanmakuController controller;
        controller.m_frameTimer.stop();
        controller.setViewportSize(1280, 720);
        QSignalSpy finished(&controller, &DanmakuController::boundedWorkerFinished);
        controller.appendComments(comments("shown-", 1), 0);
        controller.scheduleWorkerFrame(100, 0);
        controller.stopBoundedWorker();
        controller.stopBoundedWorker();
        controller.appendComments(comments("late-", 5), 0);
        QTRY_COMPARE(finished.size(), 1);
        QVERIFY(controller.boundedWorkerStopped());
        QCOMPARE(controller.renderSnapshot()->instances.size(), qsizetype(1));
        QCOMPARE(controller.renderSnapshot()->instances.first().commentId, QStringLiteral("shown-0"));
        QCOMPARE(controller.boundedWorkerStats().dispatched, quint64(1));
    }
};

QTEST_MAIN(UpdateMailboxControllerTest)
#include "danmaku_update_mailbox_controller_test.moc"
