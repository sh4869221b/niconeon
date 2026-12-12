#include "danmaku/DanmakuController.hpp"
#include "danmaku/DanmakuUpdateWorker.hpp"

#include <QDateTime>
#include <QSignalSpy>
#include <QTest>

namespace {
QVariantMap row(int id) {
    return {{"comment_id", QString::number(id)}, {"user_id", "one"}, {"text", "motion"}, {"at_ms", 0}};
}
} // namespace

class DanmakuMotionTest final : public QObject {
    Q_OBJECT

    static void configure(DanmakuController &controller) {
        controller.m_frameTimer.stop();
        controller.setViewportSize(640, 480);
        controller.setPlaybackPaused(false);
        controller.setGlyphWarmupEnabled(false);
    }

  private slots:
    void initTestCase() {
        qputenv("NICONEON_DANMAKU_WORKER", "on");
    }

    void stickyRemovalAndOverflow() {
        DanmakuMotionMailbox box;
        auto read = [](int key) { return DanmakuWorkerRowState{.row = key, .x = qreal(key + 10)}; };
        for (int key = 0; key < 512; ++key) {
            box.record(key, true);
            box.record(key, false);
        }
        QCOMPARE(box.edits.size(), 512);
        QCOMPARE(box.coalesced, 512u);
        const auto delta = box.snapshot(512, 512, read);
        QVERIFY(!delta.fullReset);
        QCOMPARE(delta.removeRows.size(), 512);
        QCOMPARE(delta.upsertRows.size(), 512);
        QCOMPARE(delta.removeRows.last(), 511);
        QCOMPARE(delta.upsertRows.last().x, 521.0);
        box.record(512, false);
        QVERIFY(box.edits.isEmpty());
        QCOMPARE(box.overflows, 1u);
        const auto full = box.snapshot(513, 513, read);
        QVERIFY(full.fullReset);
        QCOMPARE(full.upsertRows.size(), 513);
        QVERIFY(full.removeRows.isEmpty());
        box.elapsedMs = 200;
        box.invalidate();
        QCOMPARE(box.elapsedMs, 0);
        QVERIFY(box.snapshot(0, 0, read).fullReset);
    }

    void duplicateAckDoesNotReleaseSlotOrOverwriteReusedRow() {
        DanmakuController controller;
        configure(controller);
        controller.appendComments({row(1)}, 1000);
        controller.scheduleWorkerFrame(16, 0);
        QVERIFY(controller.m_workerBusy);
        auto duplicate = DanmakuWorkerFramePtr::create();
        duplicate->seq = controller.m_workerSeq - 1;
        duplicate->generation = controller.m_motion.epoch->load();
        controller.handleWorkerFrame(duplicate);
        QVERIFY(controller.m_workerBusy);
        controller.releaseRowsDescending({0});
        controller.appendComments({row(2)}, 0);
        QVERIFY(controller.m_motion.edits.value(0));
        const auto x = controller.m_items[0].x;
        for (int i = 0; i < 1000; ++i)
            controller.scheduleWorkerFrame(16, 0);
        QCOMPARE(controller.m_workerSeq, 1u);
        QCOMPARE(controller.m_motion.elapsedMs, 200);
        QTRY_VERIFY(!controller.m_workerBusy);
        QCOMPARE(controller.m_items[0].x, x);
        controller.scheduleWorkerFrame(16, 0);
        QTRY_VERIFY(!controller.m_workerBusy);
        QCOMPARE(controller.m_items[0].commentId, QString("2"));
        QVERIFY(controller.m_items[0].x < x);
    }

    void cancelAfterFirstChunkAndReseed() {
        DanmakuUpdateWorker worker;
        QSignalSpy results(&worker, &DanmakuUpdateWorker::frameProcessed);
        DanmakuWorkerSyncBatch batch;
        batch.fullReset = true;
        for (int i = 0; i < 384; ++i)
            batch.upsertRows.append({.row = i, .x = qreal(300 + i), .speed = 120});
        auto frame = DanmakuWorkerFramePtr::create();
        frame->elapsedMs = 100;
        frame->viewportHeight = 480;
        int checks = 0;
        worker.processFrame(batch, frame, [&] { return ++checks == 3; });
        QCOMPARE(checks, 3);
        QCOMPARE(results.size(), 1);
        QVERIFY(frame->changedRows.isEmpty());
        QVERIFY(frame->removeRows.isEmpty());
        auto live = DanmakuWorkerFramePtr::create();
        live->elapsedMs = 100;
        live->viewportHeight = 480;
        worker.setSimdMode(DanmakuSimdMode::Auto);
        worker.processFrame(batch, live, [] { return false; });
        QCOMPARE(results.size(), 2);
        QCOMPARE(live->changedRows.size(), 384);
        for (int i = 0; i < 384; ++i)
            QCOMPARE(live->changedRows[i].x, qreal(288 + i));
    }

    void overflowDoesNotTruncateOrReplayOldMotion() {
        DanmakuController controller;
        configure(controller);
        QVariantList rows;
        for (int i = 0; i < 4608; ++i)
            rows.append(row(i));
        controller.appendComments(rows, 0);
        controller.scheduleWorkerFrame(16, 0);
        QVERIFY(controller.m_workerBusy);
        QCOMPARE(controller.m_motion.requestPeakBytes, 4608 * qsizetype(sizeof(DanmakuWorkerRowState)));
        controller.appendComments({row(4608)}, 0);
        controller.m_lastTickMs = QDateTime::currentMSecsSinceEpoch() - 16;
        controller.onFrame();
        QCOMPARE(controller.renderSnapshot()->instances.size(), 4609);
        QVERIFY(controller.m_motion.fallback);
        QCOMPARE(controller.m_motion.fallbackFrames, 1u);
        const auto x = controller.m_items.first().x;
        controller.releaseRowsDescending({4608});
        QTRY_VERIFY(!controller.m_workerBusy);
        QCOMPARE(controller.m_motion.stale, 1u);
        QCOMPARE(controller.m_items.first().x, x);
        controller.m_lastTickMs = QDateTime::currentMSecsSinceEpoch() - 16;
        controller.onFrame();
        QVERIFY(!controller.m_motion.fallback);
        QTRY_VERIFY(!controller.m_workerBusy);
        QCOMPARE(controller.m_motion.replyPeakBytes, controller.m_motion.requestPeakBytes);
        QCOMPARE(controller.renderSnapshot()->instances.size(), 4608);
        QVERIFY(controller.m_items.first().x < x);
        for (int i = 0; i < 4608; ++i)
            QCOMPARE(controller.m_items[i].commentId, QString::number(i));
    }
};

QTEST_MAIN(DanmakuMotionTest)
#include "danmaku_motion_queue_test.moc"
