// Windows component checks only. The barriers below are never part of playback.
#include "danmaku/DanmakuController.hpp"
#include "danmaku/DanmakuRenderNodeItem.hpp"
#include "danmaku/DanmakuUpdateWorker.hpp"
#include <QDateTime>
#include <QScopeGuard>
#include <QSemaphore>
#include <QTest>
#include <cmath>
namespace cadence {
thread_local Row row;
thread_local QSet<QString> cohort;
thread_local QString gpu;
} // namespace cadence
class PhaseWorkerTest : public QObject {
    Q_OBJECT
    static QVariantMap input(QString id) {
        return {{"comment_id", id}, {"user_id", id}, {"text", "shared motion"}, {"at_ms", 0}};
    }
    static void setup(DanmakuController &c, QSemaphore &done) {
        c.m_frameTimer.stop();
        c.setViewportSize(1264, 661);
        c.setPlaybackPaused(false);
        QObject::connect(
            c.m_updateWorker, &DanmakuUpdateWorker::frameProcessed, c.m_updateWorker, [&done] { done.release(); },
            Qt::DirectConnection);
        c.appendComments({input("a"), input("b")}, 1000);
    }
    static void drain(DanmakuController &c) {
        QCoreApplication::sendPostedEvents(&c.m_qaInbox, QEvent::MetaCall);
        QCoreApplication::sendPostedEvents(&c, QEvent::MetaCall);
    }
    static void block(DanmakuController &c, QSemaphore &started, QSemaphore &resume) {
        QMetaObject::invokeMethod(
            c.m_updateWorker,
            [&started, &resume] {
                started.release();
                if (!resume.tryAcquire(1, 5000))
                    qFatal("Test barrier timed out");
            },
            Qt::QueuedConnection);
    }
  private slots:
    void init() {
        cadence::selectArm("ready");
        cadence::admitted.clear();
        cadence::lastPub = cadence::notices = cadence::handled = cadence::motionSource = 0;
        cadence::fence.store(0);
        qputenv("NICONEON_DANMAKU_WORKER", "on");
    }
    void clock() {
        for (int hz : {60, 120, 240}) {
            cadence::PhaseClock clock;
            const qint64 start = 100000;
            clock.reset(start);
            int updates = 0, total = 0;
            for (int i = 1; i <= hz * 10; ++i) {
                const auto now = start + qint64(i) * 1000000 / hz;
                const int elapsed = clock.sample(now, 60, false);
                if (elapsed) {
                    ++updates;
                    total += elapsed;
                }
                QCOMPARE(clock.sample(now, 60, false), 0);
                QCOMPARE(clock.sample(now, 60, true), 0);
            }
            QVERIFY(updates >= 599 && updates <= 601);
            QVERIFY(total >= 9982 && total <= 10000);
        }
        cadence::PhaseClock clock;
        clock.reset(100000);
        QCOMPARE(clock.sample(117000, 60, true), 0);
        QCOMPARE(clock.sample(134000, 60, true), 34);
        QCOMPARE(clock.sample(134001, 60, false), 0);
        QCOMPARE(clock.sample(151000, 60, false), 17);
    }
    void heldCompletion_data() {
        QTest::addColumn<QByteArray>("arm");
        for (auto name : {"control", "phase", "direct", "ready"})
            QTest::newRow(name) << QByteArray(name);
    }
    void heldCompletion() {
        QFETCH(QByteArray, arm);
        cadence::selectArm(arm);
        QSemaphore done;
        DanmakuController c;
        DanmakuRenderNodeItem item;
        item.setController(&c);
        setup(c, done);
        QCoreApplication::sendPostedEvents(&item, QEvent::MetaCall);
        QCOMPARE(cadence::handled, cadence::notices);
        const auto first = c.renderSnapshot();
        QCOMPARE(first->instances.size(), 2);
        QCOMPARE(first->instances[0].spriteId, first->instances[1].spriteId);
        const auto x = first->instances[0].x;
        const auto speed = c.m_items[0].speedPxPerSec;
        c.scheduleWorkerFrame(17, 0);
        QVERIFY(done.tryAcquire(1, 3000));
        QVERIFY(c.m_workerBusy);
        c.m_qaClock.reset(cadence::now() + 1000000);
        c.qaBeforeSync();
        QCOMPARE(!c.m_workerBusy, arm == "ready");
        QCOMPARE(c.renderSnapshot()->instances[0].x != x, arm == "ready");
        drain(c);
        QVERIFY(!c.m_workerBusy);
        QCOMPARE(cadence::handled == cadence::notices, arm == "ready" || arm == "direct");
        QCoreApplication::sendPostedEvents(&item, QEvent::MetaCall);
        QCOMPARE(cadence::handled, cadence::notices);
        const auto next = c.renderSnapshot();
        QVERIFY(std::abs(next->instances[0].x - (x - speed * 0.017)) < 1e-6);
        QCOMPARE(first->instances[0].x, x);
        QCOMPARE(next->instances[0].commentId, QString("a"));
        QCOMPARE(next->instances[1].commentId, QString("b"));
        QCOMPARE(next->instances[0].spriteId, first->instances[0].spriteId);
        QCOMPARE(c.m_items[0].text, QString("shared motion"));
    }
    void oldWake_data() {
        QTest::addColumn<bool>("before");
        QTest::newRow("before-next-publication") << true;
        QTest::newRow("after-next-publication") << false;
    }
    void oldWake() {
        QFETCH(bool, before);
        QSemaphore done, started, resume;
        DanmakuController c;
        setup(c, done);
        auto unblock = qScopeGuard([&] { resume.release(); });
        const auto x = c.m_items[0].x;
        const auto speed = c.m_items[0].speedPxPerSec;
        c.scheduleWorkerFrame(17, 0);
        QVERIFY(done.tryAcquire(1, 3000));
        c.qaConsume(true);
        QVERIFY(!c.m_workerBusy && c.m_qaInbox.pendingWake());
        block(c, started, resume);
        QVERIFY(started.tryAcquire(1, 3000));
        c.scheduleWorkerFrame(16, 0);
        if (before) {
            drain(c);
            QVERIFY(c.m_workerBusy && !c.m_qaInbox.pendingWake());
            c.qaConsume(true);
            QVERIFY(c.m_workerBusy);
        }
        resume.release();
        QVERIFY(done.tryAcquire(1, 3000));
        QVERIFY(c.m_qaInbox.pendingWake());
        drain(c);
        QVERIFY(!c.m_workerBusy && !c.m_qaInbox.pendingWake());
        int wakes = 0;
        for (int i = 0; i < cadence::fence.load(); ++i) {
            const auto &e = cadence::events[i];
            if (QByteArray(e.kind) == "wake_empty" || (QByteArray(e.kind) == "receipt" && !e.b))
                ++wakes;
        }
        QCOMPARE(wakes, before ? 2 : 1);
        QVERIFY(std::abs(c.m_items[0].x - (x - speed * 0.033)) < 1e-6);
    }
    void resetPauseRateAndExit() {
        QSemaphore done;
        DanmakuController c;
        setup(c, done);
        c.scheduleWorkerFrame(20, 0);
        QVERIFY(done.tryAcquire(1, 3000));
        c.resetForSeek(); // same invalidation used by visibility toggle
        QCOMPARE(c.activeItemCount(), 0);
        c.appendComments({input("new")}, 0);
        const auto x = c.renderSnapshot()->instances[0].x;
        c.qaConsume(true);
        drain(c);
        QCOMPARE(c.renderSnapshot()->instances.size(), 1);
        QCOMPARE(c.renderSnapshot()->instances[0].commentId, QString("new"));
        QCOMPARE(c.renderSnapshot()->instances[0].x, x);
        c.scheduleWorkerFrame(24, 0);
        QVERIFY(done.tryAcquire(1, 3000));
        c.setPlaybackPaused(true);
        c.qaConsume(true);
        drain(c);
        const auto seq = c.m_workerSeq;
        for (int i = 0; i < 120; ++i)
            c.qaMotion(cadence::now() + i * 17000, false);
        QCOMPARE(c.m_workerSeq, seq);
        QCOMPARE(c.renderSnapshot()->instances[0].x, x);
        c.setPlaybackRate(2.0);
        c.setPlaybackPaused(false);
        const auto t = c.m_qaClock.last;
        const auto speed = 120 + qHash(QString("new")) % 70;
        c.qaMotion(t + 17000, false);
        QVERIFY(done.tryAcquire(1, 3000));
        c.qaConsume(true);
        QVERIFY(std::abs(c.renderSnapshot()->instances[0].x - (x - speed * 0.034)) < 1e-6);
        c.qaMotion(t + 3000000, false);
        QVERIFY(done.tryAcquire(1, 3000));
        drain(c);
        QVERIFY(std::abs(c.renderSnapshot()->instances[0].x - (x - speed * 0.434)) < 1e-6);
        for (int i = 1; i < 34 && c.activeItemCount(); ++i) {
            c.qaMotion(t + 3000000 + i * 200000, false);
            QVERIFY(done.tryAcquire(1, 3000));
            drain(c);
        }
        QCOMPARE(c.activeItemCount(), 0);
        const auto stopped = c.m_workerSeq;
        c.qaMotion(t + 12000000, true);
        QCOMPARE(c.m_workerSeq, stopped);
        QVERIFY(!c.m_qaInbox.pendingWake());
    }
    void staleWhileRunningAndRowEdit() {
        QSemaphore done, started, resume;
        DanmakuController c;
        setup(c, done);
        auto unblock = qScopeGuard([&] { resume.release(); });
        block(c, started, resume);
        QVERIFY(started.tryAcquire(1, 3000));
        c.scheduleWorkerFrame(40, 0);
        c.resetForSeek();
        c.appendComments({input("new")}, 1000);
        const auto x = c.renderSnapshot()->instances[0].x;
        resume.release();
        QVERIFY(done.tryAcquire(1, 3000));
        drain(c);
        QCOMPARE(c.renderSnapshot()->instances[0].x, x);
        c.scheduleWorkerFrame(17, 0);
        QVERIFY(done.tryAcquire(1, 3000));
        const auto y = c.renderSnapshot()->instances[0].y;
        QVERIFY(c.beginDragAt(x + 3, y + 3));
        c.moveActiveDrag(310, 90);
        const auto dragged = c.renderSnapshot()->instances[0].x;
        c.qaConsume(true);
        QCOMPARE(c.renderSnapshot()->instances[0].x, dragged);
        c.cancelActiveDrag();
        drain(c);
        QCOMPARE(c.renderSnapshot()->instances[0].commentId, QString("new"));
    }
    void busyFallbackDoesNotAdvancePhase() {
        QSemaphore done;
        DanmakuController c;
        setup(c, done);
        const auto t = c.m_qaClock.last;
        c.qaMotion(t + 17000, false);
        QVERIFY(done.tryAcquire(1, 3000));
        const auto seq = c.m_workerSeq;
        c.qaMotion(t + 51000, true);
        QCOMPARE(c.m_qaClock.last, t + 17000);
        c.qaConsume(true);
        c.qaMotion(t + 52000, false);
        QCOMPARE(c.m_workerSeq, seq + 1);
        QVERIFY(done.tryAcquire(1, 3000));
        drain(c);
        QCOMPARE(c.m_workerReusableFrame->elapsedMs, 35);
        c.qaMotion(t + 90000, true);
        QVERIFY(done.tryAcquire(1, 3000));
        drain(c);
        QCOMPARE(c.m_workerReusableFrame->elapsedMs, 38);
    }
    void pausedFadeUsesTimer() {
        QSemaphore done;
        DanmakuController c;
        setup(c, done);
        c.setPlaybackPaused(true);
        c.m_qaClock.reset(cadence::now() - 500000);
        c.applyNgUserFade("a");
        c.qaBeforeSync();
        QVERIFY(!c.m_workerBusy);
        c.m_lastTickMs = QDateTime::currentMSecsSinceEpoch() - 17;
        c.onFrame();
        QVERIFY(done.tryAcquire(1, 3000));
        drain(c);
        const auto step = c.m_workerReusableFrame->elapsedMs;
        QVERIFY(step > 0 && step < 200);
        QCOMPARE(c.m_items[0].fadeRemainingMs, 300 - step);
        QCOMPARE(c.m_items[1].alpha, 1.0);
    }
    void closingWithQueuedWake() {
        QSemaphore done;
        {
            DanmakuController c;
            setup(c, done);
            c.scheduleWorkerFrame(17, 0);
            QVERIFY(done.tryAcquire(1, 3000));
            QVERIFY(c.m_qaInbox.pendingWake());
        }
        QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
    }
};
QTEST_MAIN(PhaseWorkerTest)
#include "phase_worker_test.moc"
