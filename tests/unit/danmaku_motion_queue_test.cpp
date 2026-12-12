#include "danmaku/DanmakuController.hpp"
#include "danmaku/DanmakuUpdateWorker.hpp"

#include <QDateTime>
#include <QPointer>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTest>
#include <QThreadPool>
#include <atomic>
#include <chrono>
#include <future>
#include <memory>

namespace {
using namespace std::chrono_literals;
struct Gate {
    std::promise<void> entered;
    std::promise<void> resume;
    std::atomic<bool> expired{false};

    void hold() {
        entered.set_value();
        expired = resume.get_future().wait_for(8s) != std::future_status::ready;
    }
};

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

    void emptyTickLeavesSlotForFirstLiveFrame_data() {
        QTest::addColumn<bool>("seek");
        QTest::newRow("full-reset") << true;
        QTest::newRow("remove-then-reuse") << false;
    }

    void emptyTickLeavesSlotForFirstLiveFrame() {
        QFETCH(bool, seek);
        DanmakuController controller;
        configure(controller);
        controller.appendComments({row(1), row(2)}, 0);
        controller.scheduleWorkerFrame(16, 0);
        QTRY_VERIFY(!controller.m_workerBusy);
        if (seek)
            controller.resetForSeek();
        else
            controller.releaseRowsDescending({1, 0});

        const auto sequence = controller.m_workerSeq;
        // No event loop turn between the empty update and the next admission.
        controller.scheduleWorkerFrame(200, 0);
        controller.appendComments({row(3)}, 0);
        const auto initial = controller.renderSnapshot()->instances.first().x;
        controller.scheduleWorkerFrame(120, 0);
        QCOMPARE(controller.m_workerSeq, sequence + 1);
        QTRY_VERIFY(!controller.m_workerBusy);
        const auto result = controller.renderSnapshot();
        QCOMPARE(result->instances.size(), 1);
        QCOMPARE(result->instances.first().commentId, QStringLiteral("3"));
        const auto speed = 120 + qHash(QStringLiteral("3")) % 70;
        QCOMPARE(result->instances.first().x, initial - 0.12 * speed);
        QVERIFY(result->instances.first().x < 640);
        controller.stopMotionWorker();
        QTRY_VERIFY(controller.isMotionWorkerStopped());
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
        controller.stopMotionWorker();
        QTRY_VERIFY(controller.isMotionWorkerStopped());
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

    void closeWithUnfinishedWork_data() {
        QTest::addColumn<bool>("destroy");
        QTest::newRow("held-beyond-warning") << false;
        QTest::newRow("owner-destroyed") << true;
    }

    void closeWithUnfinishedWork() {
        QFETCH(bool, destroy);
        auto controller = std::make_unique<DanmakuController>();
        configure(*controller);
        QPointer<QThread> owner = controller->m_updateThread;
        QPointer<DanmakuController> gui = controller.get();
        QPointer<DanmakuUpdateWorker> worker = controller->m_updateWorker;
        QSignalSpy stopped(gui.data(), &DanmakuController::motionWorkerStopped);
        auto gate = std::make_shared<Gate>();
        auto replies = std::make_shared<std::atomic<int>>(0);
        connect(
            worker.data(), &DanmakuUpdateWorker::frameProcessed, this, [replies] { ++*replies; }, Qt::DirectConnection);
        auto release = qScopeGuard([gate] { gate->resume.set_value(); });
        QVERIFY(QMetaObject::invokeMethod(worker.data(), [gate] { gate->hold(); }, Qt::QueuedConnection));
        QVERIFY(gate->entered.get_future().wait_for(3s) == std::future_status::ready);
        controller->appendComments({row(1)}, 0);
        controller->scheduleWorkerFrame(16, 0);
        QVERIFY(controller->m_workerBusy);
        if (destroy) {
            controller.reset();
            QVERIFY(gui.isNull());
        } else {
            QTest::ignoreMessage(QtWarningMsg, QRegularExpression("Still awaiting worker cleanup.*danmaku-motion"));
            controller->stopMotionWorker();
            controller->stopMotionWorker();
            const auto last = controller->m_workerSeq;
            controller->scheduleWorkerFrame(16, 0);
            QCOMPARE(controller->m_workerSeq, last);
            QVERIFY(!controller->m_frameTimer.isActive());
            QTest::qWait(2300);
            QVERIFY(!controller->isMotionWorkerStopped());
        }
        QObject receiver;
        bool awake = false;
        QVERIFY(QMetaObject::invokeMethod(&receiver, [&] { awake = true; }, Qt::QueuedConnection));
        QTRY_VERIFY_WITH_TIMEOUT(awake, 500);
        QVERIFY(owner);
        QCOMPARE(stopped.size(), 0);
        QVERIFY(!gate->expired);
        gate->resume.set_value();
        release.dismiss();
        QTRY_VERIFY_WITH_TIMEOUT(owner.isNull(), 3000);
        QVERIFY(worker.isNull());
        QCOMPARE(replies->load(), 0);
        QCOMPARE(stopped.size(), destroy ? 0 : 1);
    }

    void interruptInsideWorkerUpdate() {
        DanmakuController controller;
        configure(controller);
        auto *worker = controller.m_updateWorker;
        auto gate = std::make_shared<Gate>();
        auto release = qScopeGuard([gate] { gate->resume.set_value(); });
        auto replies = std::make_shared<std::atomic<int>>(0);
        auto checks = std::make_shared<std::atomic<int>>(0);
        connect(worker, &DanmakuUpdateWorker::frameProcessed, this, [replies] { ++*replies; }, Qt::DirectConnection);
        QVERIFY(QMetaObject::invokeMethod(
            worker,
            [worker, gate, checks] {
                DanmakuWorkerSyncBatch batch;
                batch.fullReset = true;
                for (int i = 0; i < 384; ++i)
                    batch.upsertRows.append({.row = i, .x = qreal(300 + i), .speed = 120});
                auto frame = DanmakuWorkerFramePtr::create();
                frame->elapsedMs = 100;
                frame->viewportHeight = 480;
                worker->processFrame(batch, frame, [checks, gate] {
                    // Before sync, before the first chunk, then between chunks.
                    if (++*checks == 3)
                        gate->hold();
                    return false;
                });
            },
            Qt::QueuedConnection));
        QVERIFY(gate->entered.get_future().wait_for(3s) == std::future_status::ready);
        controller.stopMotionWorker();
        QVERIFY(!controller.isMotionWorkerStopped());
        gate->resume.set_value();
        release.dismiss();
        QTRY_VERIFY_WITH_TIMEOUT(controller.isMotionWorkerStopped(), 3000);
        QVERIFY(!gate->expired);
        QCOMPARE(checks->load(), 3);
        QCOMPARE(replies->load(), 0);
    }

    void quitDoesNotDependOnUnrelatedPoolWork() {
        DanmakuController controller;
        configure(controller);
        QSignalSpy stopped(&controller, &DanmakuController::motionWorkerStopped);
        auto *pool = QThreadPool::globalInstance();
        const int limit = pool->maxThreadCount();
        auto gate = std::make_shared<Gate>();
        auto release = qScopeGuard([&] {
            gate->resume.set_value();
            pool->setMaxThreadCount(limit);
        });
        pool->setMaxThreadCount(1);
        pool->start([gate] { gate->hold(); });
        QVERIFY(gate->entered.get_future().wait_for(3s) == std::future_status::ready);
        controller.stopMotionWorker();
        QTRY_VERIFY_WITH_TIMEOUT(controller.isMotionWorkerStopped(), 1500);
        QCOMPARE(stopped.size(), 1);
        QVERIFY(!gate->expired);
    }

    void joinWaitsForWorkerCleanupOffGui() {
        struct HeldChild final : QObject {
            HeldChild(QObject *parent, std::shared_ptr<Gate> gate) : QObject(parent), gate(std::move(gate)) {}
            ~HeldChild() override {
                gate->hold();
            }
            const std::shared_ptr<Gate> gate;
        };
        auto holdCleanup = [](DanmakuController &controller, const std::shared_ptr<Gate> &gate) {
            configure(controller);
            auto *worker = controller.m_updateWorker;
            auto installed = std::make_shared<std::promise<void>>();
            if (!QMetaObject::invokeMethod(
                    worker,
                    [worker, gate, installed] {
                        new HeldChild(worker, gate);
                        installed->set_value();
                    },
                    Qt::QueuedConnection) ||
                installed->get_future().wait_for(3s) != std::future_status::ready)
                return false;
            controller.stopMotionWorker();
            if (gate->entered.get_future().wait_for(3s) != std::future_status::ready)
                return false;
            // finished() has fired but a worker-owned child is still being destroyed.
            QPointer<QThread> owner = controller.m_updateThread;
            QCoreApplication::sendPostedEvents(owner.data(), QEvent::MetaCall);
            QCoreApplication::sendPostedEvents(owner.data(), QEvent::DeferredDelete);
            return owner && !controller.isMotionWorkerStopped();
        };

        DanmakuController controller, other;
        auto gate = std::make_shared<Gate>(), second = std::make_shared<Gate>();
        auto release = qScopeGuard([gate] { gate->resume.set_value(); });
        auto releaseSecond = qScopeGuard([second] { second->resume.set_value(); });
        QVERIFY(holdCleanup(controller, gate));
        QVERIFY(holdCleanup(other, second));
        // Even with both join lanes occupied, a later healthy owner must make progress.
        DanmakuController healthy;
        configure(healthy);
        healthy.stopMotionWorker();
        QTRY_VERIFY_WITH_TIMEOUT(healthy.isMotionWorkerStopped(), 1500);
        QVERIFY(!controller.isMotionWorkerStopped());
        QVERIFY(!other.isMotionWorkerStopped());
        QVERIFY(!second->expired);
        second->resume.set_value();
        releaseSecond.dismiss();
        QTRY_VERIFY_WITH_TIMEOUT(other.isMotionWorkerStopped(), 3000);
        QVERIFY(!gate->expired);
        gate->resume.set_value();
        release.dismiss();
        QTRY_VERIFY_WITH_TIMEOUT(controller.isMotionWorkerStopped(), 3000);
    }

    void lateCompletionCannotPublishDuringClose() {
        DanmakuController controller;
        configure(controller);
        controller.appendComments({row(1)}, 1000);
        const auto initial = controller.renderSnapshot()->instances.first().x;
        controller.scheduleWorkerFrame(100, 0);
        auto sent = std::make_shared<std::promise<void>>();
        QVERIFY(
            QMetaObject::invokeMethod(controller.m_updateWorker, [sent] { sent->set_value(); }, Qt::QueuedConnection));
        QVERIFY(sent->get_future().wait_for(3s) == std::future_status::ready);
        QVERIFY(controller.m_workerBusy);
        controller.stopMotionWorker();
        QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);
        QCOMPARE(controller.renderSnapshot()->instances.first().x, initial);
        QTRY_VERIFY(controller.isMotionWorkerStopped());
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
        controller.stopMotionWorker();
        QTRY_VERIFY(controller.isMotionWorkerStopped());
    }
};

QTEST_MAIN(DanmakuMotionTest)
#include "danmaku_motion_queue_test.moc"
