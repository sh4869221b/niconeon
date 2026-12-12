#include "danmaku/DanmakuController.hpp"
#include "danmaku/DanmakuUpdateWorker.hpp"

#include <QElapsedTimer>
#include <QEventLoop>
#include <QGuiApplication>
#include <QPointer>
#include <QSignalSpy>
#include <QTest>
#include <QTimer>
#include <atomic>
#include <chrono>
#include <future>
#include <memory>

namespace {
using namespace std::chrono_literals;
constexpr auto deadline = 5s;
constexpr int fps = 37;
constexpr int interval = (1000 + fps / 2) / fps;
constexpr bool bounded = BOUNDED_REFERENCE;

struct Gate {
    std::promise<DanmakuUpdateWorker *> entered;
    std::promise<void> resume;
    std::atomic<bool> expired{false};
};

class ProbeApp final : public QGuiApplication {
  public:
    using QGuiApplication::QGuiApplication;
    std::atomic<std::shared_ptr<Gate>> next;
    std::atomic<int> calls{0};
    QPointer<QTimer> frameTimer;
    QEventLoop *loop = nullptr;
    int remaining = 0;

    bool notify(QObject *receiver, QEvent *event) override {
        if (event->type() == QEvent::MetaCall) {
            if (auto *worker = qobject_cast<DanmakuUpdateWorker *>(receiver)) {
                ++calls;
                if (auto gate = next.exchange(nullptr)) {
                    gate->entered.set_value(worker);
                    gate->expired = gate->resume.get_future().wait_for(deadline) != std::future_status::ready;
                }
            }
        }
        if (event->type() == QEvent::Timer && QThread::currentThread() == thread() && loop) {
            auto *timer = qobject_cast<QTimer *>(receiver);
            if (timer && timer->timerType() == Qt::PreciseTimer && timer->interval() == interval) {
                frameTimer = timer;
                const bool delivered = QGuiApplication::notify(receiver, event);
                if (--remaining == 0) {
                    timer->stop();
                    loop->quit();
                }
                return delivered;
            }
        }
        return QGuiApplication::notify(receiver, event);
    }

    bool ticks(int count) {
        QEventLoop wait;
        QTimer watchdog;
        watchdog.setSingleShot(true);
        connect(&watchdog, &QTimer::timeout, &wait, &QEventLoop::quit);
        loop = &wait;
        remaining = count;
        if (frameTimer)
            frameTimer->start();
        watchdog.start(5000);
        wait.exec();
        loop = nullptr;
        return remaining == 0;
    }
};

ProbeApp &probe() {
    return *static_cast<ProbeApp *>(qApp);
}

QVariantMap row(const QString &id) {
    return {{"comment_id", id}, {"user_id", "one"}, {"text", "probe"}, {"at_ms", 0}};
}

// The first real worker event stays inside notify until the GUI has submitted its work.
// All waits here belong to the test fixture and have a failure deadline.
struct HeldFrame {
    std::unique_ptr<DanmakuController> controller = std::make_unique<DanmakuController>();
    std::shared_ptr<Gate> gate = std::make_shared<Gate>();
    std::shared_ptr<QVector<DanmakuWorkerFrame>> replies = std::make_shared<QVector<DanmakuWorkerFrame>>();
    DanmakuUpdateWorker *worker = nullptr;
    bool released = false;

    ~HeldFrame() {
        probe().next.store(nullptr);
        if (!released)
            release();
    }

    bool start(int height, int ticks) {
        auto &app = probe();
        app.calls = 0;
        app.frameTimer.clear();
        app.next.store(gate);
        auto entered = gate->entered.get_future();
        controller->setTargetFps(fps);
        controller->setViewportSize(640, height);
        controller->setGlyphWarmupEnabled(false);
        controller->setPlaybackPaused(false);
        controller->appendComments({row("old")}, 1000);
        if (!app.ticks(ticks) || entered.wait_for(deadline) != std::future_status::ready)
            return false;
        worker = entered.get();
        QObject::connect(
            worker, &DanmakuUpdateWorker::frameProcessed, worker,
            [out = replies](const DanmakuWorkerFramePtr &frame) { out->append(*frame); }, Qt::DirectConnection);
        return app.calls == 1 && !gate->expired;
    }

    void release() {
        released = true;
        gate->resume.set_value();
    }

    // Count preceding calls in the worker FIFO. A marker itself contributes one MetaCall.
    std::future<int> marker() const {
        auto receipt = std::make_shared<std::promise<int>>();
        auto result = receipt->get_future();
        if (!QMetaObject::invokeMethod(worker, [receipt] { receipt->set_value(probe().calls.load()); },
                                       Qt::QueuedConnection))
            return {};
        return result;
    }

    bool drain() const {
        auto done = marker();
        return done.valid() && done.wait_for(deadline) == std::future_status::ready && !gate->expired;
    }

    void deliver() const {
        QCoreApplication::sendPostedEvents(controller.get(), QEvent::MetaCall);
    }
};
} // namespace

class MotionProbe final : public QObject {
    Q_OBJECT
  private slots:
    void burstAndRebind_data() {
        QTest::addColumn<int>("moves");
        QTest::newRow("one") << 1;
        QTest::newRow("64") << 64;
        QTest::newRow("4096") << 4096;
    }

    void burstAndRebind() {
        QFETCH(int, moves);
        HeldFrame held;
        QVERIFY(held.start(480, 10));
        auto &controller = *held.controller;
        QCOMPARE(controller.renderSnapshot()->instances.size(), 1);
        const auto old = controller.renderSnapshot()->instances.front();
        auto before = held.marker();
        QVERIFY(controller.beginDragAt(old.x + 1, old.y + 1));
        for (int i = 0; i < moves; ++i)
            controller.moveActiveDrag(old.x + 2 + (i % 25), old.y + 1);
        auto after = held.marker();
        controller.resetForSeek();
        controller.appendComments({row("replacement")}, 0);
        const auto replacement = controller.renderSnapshot();
        QCOMPARE(replacement->instances.size(), 1);
        QCOMPARE(probe().calls.load(), 1);
        QElapsedTimer drain;
        drain.start();
        held.release();
        QVERIFY(held.drain());
        const auto drainUs = drain.nsecsElapsed() / 1000;
        QVERIFY(before.valid() && after.valid());
        const int initial = before.get() - 1;
        const int updates = after.get() - initial - 2;
        QCOMPARE(updates, bounded ? 0 : moves + 1);
        QCOMPARE(held.replies->size(), 1);
        const auto stale = held.replies->front();
        QCOMPARE(stale.changedRows.size(), bounded ? 0 : 1);
        QVERIFY(stale.removeRows.isEmpty());
        held.deliver();
        QCOMPARE(controller.renderSnapshot()->instances.size(), 1);
        QCOMPARE(controller.renderSnapshot()->instances.front().commentId, QString("replacement"));
        QCOMPARE(controller.renderSnapshot()->instances.front().x, replacement->instances.front().x);

        QVERIFY(probe().ticks(1));
        QVERIFY(held.drain());
        QCOMPARE(held.replies->size(), 2);
        const auto current = held.replies->back();
        QVERIFY(current.seq > stale.seq);
        QCOMPARE(current.changedRows.size(), 1);
        QCOMPARE(current.changedRows.front().row, 0);
        QVERIFY(current.changedRows.front().x < replacement->instances.front().x);
        held.deliver();
        QCOMPARE(controller.renderSnapshot()->instances.size(), 1);
        QCOMPARE(controller.renderSnapshot()->instances.front().commentId, QString("replacement"));
        const auto firstX = controller.renderSnapshot()->instances.front().x;
        const auto expectedX = bounded ? current.changedRows.front().x : replacement->instances.front().x;
        QCOMPARE(firstX, expectedX);
        if (!bounded)
            QCOMPARE(current.elapsedMs, 200);
        QVERIFY(probe().ticks(1));
        QVERIFY(held.drain());
        QCOMPARE(held.replies->size(), 3);
        const auto next = held.replies->back();
        QCOMPARE(next.changedRows.size(), 1);
        QVERIFY(next.changedRows.front().x < current.changedRows.front().x);
        held.deliver();
        QCOMPARE(controller.renderSnapshot()->instances.size(), 1);
        QCOMPARE(controller.renderSnapshot()->instances.front().commentId, QString("replacement"));
        QCOMPARE(controller.renderSnapshot()->instances.front().x, next.changedRows.front().x);
        qInfo().nospace() << "MOTION moves=" << moves << " initial_calls=" << initial << " extra_calls=" << updates
                          << " queued_row_bytes=" << updates * sizeof(DanmakuWorkerRowState)
                          << " drain_us=" << drainUs << " stale_rows=" << stale.changedRows.size()
                          << " first_fresh_applied=" << int(firstX == current.changedRows.front().x)
                          << " post_seek_elapsed_ms=" << current.elapsedMs << " replies=" << held.replies->size();
#if BOUNDED_REFERENCE
        QVERIFY(current.generation > stale.generation);
        QCOMPARE(initial, 1);
        controller.stopMotionWorker();
        QTRY_VERIFY(controller.isMotionWorkerStopped());
#endif
    }

    void seekRebindFirstResultIsRemoval() {
        HeldFrame held;
        QVERIFY(held.start(480, 1));
        auto &controller = *held.controller;
        held.release();
        QVERIFY(held.drain());
        QCOMPARE(held.replies->size(), 1);
        QCOMPARE(held.replies->front().changedRows.size(), 1);
        // The old completion is already queued on the GUI. Use the same text width
        // and the production speed formula to land just inside the -20 px cull line.
        const auto width = held.replies->front().changedRows.front().widthEstimate;
        const auto id = QStringLiteral("edge");
        const int speed = 120 + int(qHash(id) % 70);
        const int age = (640 + 12 + width + 19) * 1000 / speed;
        QVERIFY(age > 0 && age < 15000);
        controller.resetForSeek();
        controller.appendComments({row(id)}, age);
        held.deliver();
        QCOMPARE(controller.renderSnapshot()->instances.size(), 1);
        const auto edge = controller.renderSnapshot()->instances.front();
        QCOMPARE(edge.commentId, id);
        QVERIFY(edge.x + edge.widthEstimate >= -20 && edge.x + edge.widthEstimate < -18);
        QVERIFY(probe().ticks(1));
        QVERIFY(held.drain());
        QCOMPARE(held.replies->size(), 2);
        QCOMPARE(held.replies->back().removeRows, QVector<int>{0});
        held.deliver();
        const auto remaining = controller.renderSnapshot()->instances.size();
        QCOMPARE(remaining, bounded ? 0 : 1);
        if (!bounded) {
            // The worker already erased the row. Further frames cannot repeat that removal.
            for (int i = 0; i < 3; ++i) {
                QVERIFY(probe().ticks(1));
                QVERIFY(held.drain());
                QCOMPARE(held.replies->size(), 3 + i);
                QVERIFY(held.replies->back().changedRows.isEmpty());
                QVERIFY(held.replies->back().removeRows.isEmpty());
                held.deliver();
                QCOMPARE(controller.renderSnapshot()->instances.size(), 1);
                QCOMPARE(controller.renderSnapshot()->instances.front().commentId, id);
            }
        }
        qInfo().nospace() << "MOTION first_fresh_remove=1 retained_gui_rows=" << remaining
                          << " empty_followups=" << held.replies->size() - 2;
#if BOUNDED_REFERENCE
        controller.stopMotionWorker();
        QTRY_VERIFY(controller.isMotionWorkerStopped());
#endif
    }

    void viewportAfterCompletion() {
        HeldFrame held;
        QVERIFY(held.start(1, 1));
        held.release();
        QVERIFY(held.drain());
        QCOMPARE(held.replies->size(), 1);
        QCOMPARE(held.replies->front().removeRows, QVector<int>{0});
        auto &controller = *held.controller;
        controller.setViewportSize(640, 480);
        QCOMPARE(controller.renderSnapshot()->instances.size(), 1);
        held.deliver();
        const auto kept = controller.renderSnapshot()->instances.size();
        qInfo().nospace() << "MOTION cull_height=1 restored_height=480 after_old_cull=" << kept;
        QCOMPARE(kept, bounded ? 1 : 0);
#if BOUNDED_REFERENCE
        QVERIFY(probe().ticks(1));
        QVERIFY(held.drain());
        held.deliver();
        QCOMPARE(controller.renderSnapshot()->instances.size(), 1);
        QCOMPARE(controller.renderSnapshot()->instances.front().commentId, QString("old"));
        controller.stopMotionWorker();
        QTRY_VERIFY(controller.isMotionWorkerStopped());
#endif
    }

    void close_data() {
        QTest::addColumn<bool>("stall");
        QTest::newRow("drained") << false;
        QTest::newRow("held") << true;
    }

    void close() {
        QFETCH(bool, stall);
        HeldFrame held;
        QVERIFY(held.start(480, 1));
        QPointer<QThread> owner = held.worker->thread();
        auto finished = std::make_shared<std::atomic<int>>(0);
        auto cleaned = std::make_shared<std::atomic<int>>(0);
        connect(owner.data(), &QThread::finished, this, [finished] { ++*finished; }, Qt::DirectConnection);
        connect(held.worker, &QObject::destroyed, this,
                [cleaned, expected = owner.data()] { *cleaned += QThread::currentThread() == expected ? 1 : -1; },
                Qt::DirectConnection);
        if (!stall) {
            held.release();
            QVERIFY(held.drain());
            held.deliver();
            QCOMPARE(held.replies->size(), 1);
        }

        // A real queued GUI heartbeat normally releases the held computation. The rescue
        // thread can only open this fixture gate. It never owns, stops or joins the worker.
        auto heartbeat = std::make_shared<std::promise<void>>();
        auto beat = heartbeat->get_future();
        QObject receiver;
        QVERIFY(QMetaObject::invokeMethod(&receiver, [heartbeat] { heartbeat->set_value(); }, Qt::QueuedConnection));
        std::future<bool> rescued;
        if (stall) {
            held.released = true;
            rescued = std::async(std::launch::async, [gate = held.gate, beat = std::move(beat)] {
                const bool late = beat.wait_for(750ms) != std::future_status::ready;
                gate->resume.set_value();
                return late;
            });
        }
        QElapsedTimer clock;
        clock.start();
#if BOUNDED_REFERENCE
        QSignalSpy stopped(held.controller.get(), &DanmakuController::motionWorkerStopped);
        held.controller->stopMotionWorker();
        held.controller->stopMotionWorker();
#else
        held.controller.reset();
#endif
        const auto requestUs = clock.nsecsElapsed() / 1000;
        QCoreApplication::sendPostedEvents(&receiver, QEvent::MetaCall);
        const bool rescue = stall && rescued.get();
        QTRY_VERIFY_WITH_TIMEOUT(owner.isNull(), 3000);
        const auto completedUs = clock.nsecsElapsed() / 1000;
        qInfo().nospace() << "MOTION stall=" << int(stall) << " close_return_us=" << requestUs
                          << " observed_cleanup_us=" << completedUs << " rescue=" << int(rescue)
                          << " finished=" << finished->load() << " worker_cleanup=" << cleaned->load();
        QVERIFY(!held.gate->expired);
        QCOMPARE(rescue, stall && !bounded);
        QCOMPARE(finished->load(), 1);
        QCOMPARE(cleaned->load(), 1);
        QVERIFY(completedUs < 3000000);
#if BOUNDED_REFERENCE
        QCOMPARE(stopped.size(), 1);
        QVERIFY(held.controller->isMotionWorkerStopped());
        if (stall)
            QVERIFY(held.replies->isEmpty());
#endif
    }
};

int main(int argc, char **argv) {
    ProbeApp app(argc, argv);
    MotionProbe test;
    return QTest::qExec(&test, argc, argv);
}

#include "motion_probe.moc"
