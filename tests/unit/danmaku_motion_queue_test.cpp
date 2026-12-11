#include "danmaku/DanmakuController.hpp"
#include "danmaku/DanmakuUpdateWorker.hpp"

#include <QDateTime>
#include <QEventLoop>
#include <QGuiApplication>
#include <QPointer>
#include <QScopeGuard>
#include <QTest>
#include <QTimer>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>

namespace {
constexpr int timeoutMs = 5000;
constexpr int fps = 37;
constexpr int timerIntervalMs = (1000 + fps / 2) / fps;

class Gate {
  public:
    void release() {
        const std::lock_guard locker(m_mutex);
        ++m_count;
        m_changed.notify_one();
    }

    bool tryAcquire(int count, int timeout) {
        std::unique_lock locker(m_mutex);
        if (!m_changed.wait_for(locker, std::chrono::milliseconds(timeout), [&] { return m_count >= count; }))
            return false;
        m_count -= count;
        return true;
    }

    int available() const {
        const std::lock_guard locker(m_mutex);
        return m_count;
    }

  private:
    mutable std::mutex m_mutex;
    std::condition_variable m_changed;
    int m_count = 0;
};

class ProbeApplication final : public QGuiApplication {
  public:
    using QGuiApplication::QGuiApplication;
    std::atomic<bool> parkNext{false};
    std::atomic<int> dispatched{0};
    std::atomic<bool> gateExpired{false};
    Gate entered, resume;
    DanmakuUpdateWorker *worker = nullptr;
    QTimer *frameTimer = nullptr;
    QEventLoop *waitingForTicks = nullptr;
    int remainingTicks = 0;
    qint64 tickStarted = 0;
    qint64 tickFinished = 0;

    bool notify(QObject *receiver, QEvent *event) override {
        if (event->type() == QEvent::MetaCall && qobject_cast<DanmakuUpdateWorker *>(receiver)) {
            ++dispatched;
            if (parkNext.exchange(false)) {
                worker = static_cast<DanmakuUpdateWorker *>(receiver);
                entered.release();
                if (!resume.tryAcquire(1, timeoutMs))
                    gateExpired = true;
            }
        }
        if (event->type() == QEvent::Timer && QThread::currentThread() == thread() && waitingForTicks) {
            auto *timer = qobject_cast<QTimer *>(receiver);
            if (timer && timer->timerType() == Qt::PreciseTimer && timer->interval() == timerIntervalMs) {
                frameTimer = timer;
                tickStarted = QDateTime::currentMSecsSinceEpoch();
                const bool result = QGuiApplication::notify(receiver, event);
                tickFinished = QDateTime::currentMSecsSinceEpoch();
                if (!--remainingTicks)
                    waitingForTicks->quit();
                return result;
            }
        }
        return QGuiApplication::notify(receiver, event);
    }

    bool observeTicks(int count) {
        QEventLoop loop;
        QTimer watchdog;
        watchdog.setSingleShot(true);
        QObject::connect(&watchdog, &QTimer::timeout, &loop, &QEventLoop::quit);
        remainingTicks = count;
        waitingForTicks = &loop;
        watchdog.start(timeoutMs);
        loop.exec();
        waitingForTicks = nullptr;
        return remainingTicks == 0;
    }

    bool dispatchNextTick() {
        frameTimer->start();
        const bool ran = observeTicks(1);
        frameTimer->stop();
        return ran;
    }
};

ProbeApplication &probe() {
    return *static_cast<ProbeApplication *>(qApp);
}

QVariantMap comment(const QString &id, const QString &user = QStringLiteral("user")) {
    return {{"comment_id", id}, {"user_id", user}, {"text", "shared"}, {"at_ms", 0}};
}

void configure(DanmakuController &controller, int viewHeight) {
    controller.setTargetFps(fps);
    controller.setViewportSize(640, viewHeight);
    controller.setGlyphWarmupEnabled(false);
}

struct Observations {
    Gate drained;
    QVector<DanmakuWorkerFrame> replies;

    static bool postMarker(DanmakuUpdateWorker *worker, const std::shared_ptr<Observations> &observations) {
        return QMetaObject::invokeMethod(
            worker, [observations] { observations->drained.release(); }, Qt::QueuedConnection);
    }
};
} // namespace

class MotionQueueTest final : public QObject {
    Q_OBJECT
  private slots:
    void init() {
        auto &app = probe();
        QVERIFY(!app.parkNext);
        QCOMPARE(app.entered.available(), 0);
        QCOMPARE(app.resume.available(), 0);
        app.dispatched = 0;
        app.gateExpired = false;
    }

    void stalledSyncs_data() {
        QTest::addColumn<int>("burst");
        QTest::newRow("one") << 1;
        QTest::newRow("64") << 64;
        QTest::newRow("256") << 256;
    }

    void stalledSyncs() {
        QFETCH(int, burst);
        auto &app = probe();
        DanmakuController controller;
        configure(controller, 1);
        app.parkNext = true;
        controller.appendComments({comment("old")}, 0);
        QVERIFY(app.observeTicks(4));
        app.frameTimer->stop();
        QVERIFY(app.entered.tryAcquire(1, timeoutMs));
        auto releaseGate = qScopeGuard([&] { app.resume.release(); });
        auto *worker = app.worker;
        const auto observations = std::make_shared<Observations>();
        connect(
            worker, &DanmakuUpdateWorker::frameProcessed, this,
            [observations](const DanmakuWorkerFramePtr &frame) { observations->replies.append(*frame); },
            Qt::DirectConnection);

        controller.setPlaybackPaused(false);
        for (int i = 0; i < burst; ++i)
            controller.appendComments({comment(QString::number(i))}, 0);
        controller.resetForSeek();
        controller.setViewportSize(640, 480);
        controller.appendComments({comment("replacement")}, 0);
        const auto replacement = controller.renderSnapshot();
        QCOMPARE(replacement->instances.size(), 1);
        QVERIFY(Observations::postMarker(worker, observations));
        QCOMPARE(app.dispatched.load(), 1);
        app.resume.release();
        releaseGate.dismiss();
        QVERIFY(observations->drained.tryAcquire(1, timeoutMs));

        QCOMPARE(app.dispatched.load(), 2); // One production request and only the test marker.
        QCOMPARE(observations->replies.size(), 1);
        QVERIFY(observations->replies[0].removeRows.isEmpty());
        QVERIFY(observations->replies[0].changedRows.isEmpty());
        QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);
        QCOMPARE(controller.renderSnapshot()->instances[0].commentId, QString("replacement"));
        QCOMPARE(controller.renderSnapshot()->instances[0].x, replacement->instances[0].x);

        QVERIFY(app.dispatchNextTick());
        QVERIFY(Observations::postMarker(worker, observations));
        QVERIFY(observations->drained.tryAcquire(1, timeoutMs));
        QCOMPARE(observations->replies.size(), 2);
        const auto &current = observations->replies[1];
        QCOMPARE(current.changedRows.size(), 1);
        QCOMPARE(current.changedRows[0].row, 0);
        QVERIFY(current.changedRows[0].x < replacement->instances[0].x);
        QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);
        QCOMPARE(controller.renderSnapshot()->instances[0].commentId, QString("replacement"));
        QCOMPARE(controller.renderSnapshot()->instances[0].x, current.changedRows[0].x);
        QVERIFY(!app.gateExpired);
    }

    void viewportInvalidatesCullAndDuplicateAckKeepsSlot() {
        auto &app = probe();
        DanmakuController controller;
        configure(controller, 1);
        controller.setPlaybackPaused(false);
        controller.appendComments({comment("viewport-witness")}, 1000);
        const auto initial = controller.renderSnapshot()->instances[0];
        app.parkNext = true;
        QVERIFY(app.observeTicks(1));
        app.frameTimer->stop();
        QVERIFY(app.entered.tryAcquire(1, timeoutMs));
        auto releaseGate = qScopeGuard([&] { app.resume.release(); });
        auto *worker = app.worker;
        const auto observations = std::make_shared<Observations>();
        auto observer = connect(
            worker, &DanmakuUpdateWorker::frameProcessed, this,
            [observations](const DanmakuWorkerFramePtr &frame) { observations->replies.append(*frame); },
            Qt::DirectConnection);
        QVERIFY(Observations::postMarker(worker, observations));
        app.resume.release();
        releaseGate.dismiss();
        QVERIFY(observations->drained.tryAcquire(1, timeoutMs));
        QCOMPARE(observations->replies.size(), 1);
        QCOMPARE(observations->replies[0].removeRows, QVector<int>{0});
        controller.setViewportSize(640, 480);
        QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);
        QCOMPARE(controller.renderSnapshot()->instances[0].commentId, initial.commentId);
        QCOMPARE(controller.renderSnapshot()->instances[0].x, initial.x);

        app.parkNext = true;
        QVERIFY(app.dispatchNextTick());
        QVERIFY(app.entered.tryAcquire(1, timeoutMs));
        auto releaseCurrent = qScopeGuard([&] { app.resume.release(); });
        const auto requestsBeforeDuplicate = app.dispatched.load();
        disconnect(observer);
        emit worker->frameProcessed(DanmakuWorkerFramePtr::create(observations->replies[0]));
        QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);
        QVERIFY(app.dispatchNextTick());
        QVERIFY(app.dispatchNextTick());
        observer = connect(
            worker, &DanmakuUpdateWorker::frameProcessed, this,
            [observations](const DanmakuWorkerFramePtr &frame) { observations->replies.append(*frame); },
            Qt::DirectConnection);
        QVERIFY(Observations::postMarker(worker, observations));
        app.resume.release();
        releaseCurrent.dismiss();
        QVERIFY(observations->drained.tryAcquire(1, timeoutMs));
        QCOMPARE(app.dispatched.load(), requestsBeforeDuplicate + 1);
        QCOMPARE(observations->replies.size(), 2);
        QCOMPARE(observations->replies[1].changedRows.size(), 1);
        QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);
        const auto current = controller.renderSnapshot()->instances[0];
        QCOMPARE(current.commentId, initial.commentId);
        QCOMPARE(current.x, observations->replies[1].changedRows[0].x);
        QVERIFY(current.x < initial.x);
        disconnect(observer);
    }

    void admissionOverflowReentersWithLiveIds() {
        auto &app = probe();
        DanmakuController controller;
        configure(controller, 480);
        controller.setPlaybackPaused(false);
        QVariantList initial;
        for (qsizetype i = 0; i < DanmakuUpdateWorker::maxRows; ++i)
            initial.append(comment(QString::number(i)));
        controller.appendComments(initial, 0);
        app.parkNext = true;
        QVERIFY(app.observeTicks(9));
        app.frameTimer->stop();
        QVERIFY(app.entered.tryAcquire(1, timeoutMs));
        auto releaseGate = qScopeGuard([&] { app.resume.release(); });
        auto *worker = app.worker;
        const auto observations = std::make_shared<Observations>();
        connect(
            worker, &DanmakuUpdateWorker::frameProcessed, this,
            [observations](const DanmakuWorkerFramePtr &frame) { observations->replies.append(*frame); },
            Qt::DirectConnection);
        const auto xBefore = controller.renderSnapshot()->instances[0].x;
        controller.appendComments({comment("overflow", "fading-user")}, 0);
        QCOMPARE(controller.renderSnapshot()->instances.size(), DanmakuUpdateWorker::maxRows + 1);
        controller.applyNgUserFade("fading-user");
        const auto previousBegin = app.tickStarted;
        const auto previousEnd = app.tickFinished;
        QVERIFY(app.dispatchNextTick());
        QVERIFY(controller.renderSnapshot()->instances[0].x < xBefore);
        const auto firstFallback = controller.renderSnapshot();
        const auto &fading = firstFallback->instances.back();
        QCOMPARE(fading.commentId, QString("overflow"));
        const auto minElapsed = std::max<qint64>(0, app.tickStarted - previousEnd);
        const auto maxElapsed = app.tickFinished - previousBegin;
        QVERIFY(fading.alpha >= 1.0 - maxElapsed / 300.0 - 0.001);
        QVERIFY(fading.alpha <= 1.0 - minElapsed / 300.0 + 0.001);
        // Let only the explicitly fading ID retire while the old reply is still held.
        app.frameTimer->start();
        QVERIFY(app.observeTicks(16));
        app.frameTimer->stop();
        const auto beforeAck = controller.renderSnapshot();
        QCOMPARE(beforeAck->instances.size(), DanmakuUpdateWorker::maxRows);
        QVERIFY(Observations::postMarker(worker, observations));
        app.resume.release();
        releaseGate.dismiss();
        QVERIFY(observations->drained.tryAcquire(1, timeoutMs));
        QCOMPARE(app.dispatched.load(), 2);
        QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);
        QCOMPARE(controller.renderSnapshot()->instances[0].x, beforeAck->instances[0].x);
        QVERIFY(app.dispatchNextTick());
        QVERIFY(Observations::postMarker(worker, observations));
        QVERIFY(observations->drained.tryAcquire(1, timeoutMs));
        QCOMPARE(observations->replies.size(), 2);
        QCOMPARE(observations->replies[1].changedRows.size(), DanmakuUpdateWorker::maxRows);
        QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);
        const auto afterAck = controller.renderSnapshot();
        QSet<QString> actual;
        for (const auto &row : afterAck->instances)
            actual.insert(row.commentId);
        QCOMPARE(actual.size(), DanmakuUpdateWorker::maxRows);
        for (qsizetype i = 0; i < DanmakuUpdateWorker::maxRows; ++i)
            QVERIFY(actual.contains(QString::number(i)));
        QVERIFY(afterAck->instances[0].x < beforeAck->instances[0].x);
    }

    void directNotificationCannotApplySupersededPosition() {
        auto &app = probe();
        DanmakuController controller;
        configure(controller, 480);
        controller.setPlaybackPaused(false);
        controller.appendComments({comment("drag-witness")}, 1000);
        const auto initial = controller.renderSnapshot()->instances[0];
        app.parkNext = true;
        QVERIFY(app.observeTicks(1));
        app.frameTimer->stop();
        QVERIFY(app.entered.tryAcquire(1, timeoutMs));
        auto releaseGate = qScopeGuard([&] { app.resume.release(); });
        auto *worker = app.worker;
        const auto observations = std::make_shared<Observations>();
        connect(
            worker, &DanmakuUpdateWorker::frameProcessed, this,
            [observations](const DanmakuWorkerFramePtr &frame) { observations->replies.append(*frame); },
            Qt::DirectConnection);
        QVERIFY(Observations::postMarker(worker, observations));
        app.resume.release();
        releaseGate.dismiss();
        QVERIFY(observations->drained.tryAcquire(1, timeoutMs));
        QCOMPARE(observations->replies.size(), 1);
        QCOMPARE(observations->replies[0].changedRows.size(), 1);
        QVERIFY(observations->replies[0].changedRows[0].x < initial.x);

        int notifications = 0;
        connect(&controller, &DanmakuController::ngDropZoneVisibleChanged, this, [&] {
            ++notifications;
            QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);
        });
        QVERIFY(controller.beginDragAt(initial.x + 1, initial.y + 1));
        QCOMPARE(notifications, 1);
        QCOMPARE(controller.renderSnapshot()->instances[0].commentId, initial.commentId);
        QCOMPARE(controller.renderSnapshot()->instances[0].x, initial.x);
        controller.moveActiveDrag(initial.x + 26, initial.y + 1);
        const auto moved = controller.renderSnapshot()->instances[0];
        QCOMPARE(moved.x, initial.x + 25);

        QVERIFY(app.dispatchNextTick());
        QVERIFY(Observations::postMarker(worker, observations));
        QVERIFY(observations->drained.tryAcquire(1, timeoutMs));
        QCOMPARE(observations->replies.size(), 2);
        QVERIFY(observations->replies[1].changedRows.isEmpty());
        QVERIFY(observations->replies[1].removeRows.isEmpty());
        QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);
        QCOMPARE(controller.renderSnapshot()->instances[0].x, moved.x);
    }

    void stoppedWhileQueued_data() {
        QTest::addColumn<bool>("destroyDirectly");
        QTest::newRow("async") << false;
        QTest::newRow("destroy-directly") << true;
    }

    void stoppedWhileQueued() {
        QFETCH(bool, destroyDirectly);
        auto &app = probe();
        auto controller = std::make_unique<DanmakuController>();
        configure(*controller, 480);
        controller->appendComments({comment("held")}, 0);
        app.parkNext = true;
        QVERIFY(app.observeTicks(1));
        QVERIFY(app.entered.tryAcquire(1, timeoutMs));
        auto releaseGate = qScopeGuard([&] { app.resume.release(); });
        QPointer<QThread> owner = app.worker->thread();
        auto replies = std::make_shared<std::atomic<int>>(0);
        connect(
            app.worker, &DanmakuUpdateWorker::frameProcessed, this, [replies] { ++*replies; }, Qt::DirectConnection);
        if (destroyDirectly) {
            controller.reset();
        } else {
            controller->stopMotionWorker();
            QVERIFY(!controller->isMotionWorkerStopped());
        }
        QVERIFY(owner);
        QVERIFY(!app.gateExpired);
        app.resume.release();
        releaseGate.dismiss();
        QTRY_VERIFY(owner.isNull());
        if (controller)
            QVERIFY(controller->isMotionWorkerStopped());
        QCOMPARE(replies->load(), 0);
    }

    void guiRemainsResponsiveDuringDeferredWorkerCleanup() {
        struct CleanupGates {
            Gate installed, entered, resume;
            std::atomic<bool> expired{false};
        };
        struct CleanupWitness final : QObject {
            CleanupWitness(QObject *parent, std::shared_ptr<CleanupGates> gates)
                : QObject(parent), gates(std::move(gates)) {}
            ~CleanupWitness() override {
                gates->entered.release();
                gates->expired = !gates->resume.tryAcquire(1, timeoutMs);
            }
            const std::shared_ptr<CleanupGates> gates;
        };
        auto &app = probe();
        DanmakuController controller;
        configure(controller, 480);
        controller.appendComments({comment("cleanup-held")}, 0);
        app.parkNext = true;
        QVERIFY(app.observeTicks(1));
        app.frameTimer->stop();
        QVERIFY(app.entered.tryAcquire(1, timeoutMs));
        auto releaseWorker = qScopeGuard([&] { app.resume.release(); });
        auto *worker = app.worker;
        QPointer<QThread> owner = worker->thread();
        const auto gates = std::make_shared<CleanupGates>();
        QVERIFY(QMetaObject::invokeMethod(
            worker,
            [worker, gates] {
                new CleanupWitness(worker, gates);
                gates->installed.release();
            },
            Qt::QueuedConnection));
        app.resume.release();
        releaseWorker.dismiss();
        QVERIFY(gates->installed.tryAcquire(1, timeoutMs));
        controller.stopMotionWorker();
        auto releaseCleanup = qScopeGuard([&] { gates->resume.release(); });
        QVERIFY(gates->entered.tryAcquire(1, timeoutMs));
        // finished arrived, and worker-owned cleanup is deliberately still running.
        QCoreApplication::sendPostedEvents(owner.data(), QEvent::MetaCall);
        QCoreApplication::sendPostedEvents(owner.data(), QEvent::DeferredDelete);
        QVERIFY(owner);
        QVERIFY(!gates->expired);
        QVERIFY(!controller.isMotionWorkerStopped());
        gates->resume.release();
        releaseCleanup.dismiss();
        QTRY_VERIFY(owner.isNull());
        QVERIFY(controller.isMotionWorkerStopped());
    }

    void cancelMidComputation_data() {
        QTest::addColumn<int>("invalidate");
        QTest::newRow("completion") << 0;
        QTest::newRow("interrupt-after-first-block") << 1;
        QTest::newRow("replace-generation-after-first-block") << 2;
    }

    void simdAndScalarAgreeBeyondOneBlock() {
        QVector<qreal> scalar(257, 350.0), vectorized = scalar;
        QVector<qreal> speed(scalar.size(), 128.0);
        QVector<quint8> movable(scalar.size(), 1), scalarChanges(scalar.size()), vectorChanges(scalar.size());
        movable[0] = movable[128] = movable[256] = 0;
        DanmakuSimdUpdater::updatePositions(scalar, speed, movable, 0.25, scalarChanges, DanmakuSimdMode::Scalar);
        DanmakuSimdUpdater::updatePositions(vectorized, speed, movable, 0.25, vectorChanges, DanmakuSimdMode::Auto);
        QCOMPARE(vectorized, scalar);
        QCOMPARE(vectorChanges, scalarChanges);
        QCOMPARE(vectorized[128], 350.0);
        QCOMPARE(vectorized[129], 318.0);
    }

    void cancelMidComputation() {
        QFETCH(int, invalidate);
        struct Barriers {
            Gate firstBlock, resume, replied;
            std::atomic<int> blocks{0};
            DanmakuWorkerFramePtr frame;
        };
        const auto barriers = std::make_shared<Barriers>();
        QThread thread;
        auto *worker = new DanmakuUpdateWorker(nullptr, [barriers] {
            if (++barriers->blocks == 1) {
                barriers->firstBlock.release();
                barriers->resume.tryAcquire(1, timeoutMs);
            }
        });
        worker->setSimdMode(DanmakuSimdMode::Auto);
        worker->moveToThread(&thread);
        connect(&thread, &QThread::finished, worker, &QObject::deleteLater);
        connect(
            worker, &DanmakuUpdateWorker::frameProcessed, this,
            [barriers](DanmakuWorkerFramePtr frame) {
                barriers->frame = std::move(frame);
                barriers->replied.release();
            },
            Qt::DirectConnection);
        thread.start();
        const auto stop = qScopeGuard([&] {
            thread.requestInterruption();
            thread.quit();
            barriers->resume.release();
            thread.wait();
        });
        const auto frame = DanmakuWorkerFramePtr::create();
        frame->viewportHeight = 480;
        frame->elapsedMs = 100;
        DanmakuWorkerSyncBatch batch;
        batch.fullReset = true;
        for (int i = 0; i < 384; ++i)
            batch.upsertRows.append({.row = i, .x = 300.0 + i, .speed = 120, .widthEstimate = 100});
        QVERIFY(QMetaObject::invokeMethod(
            worker, [worker, batch, frame] { worker->processFrame(batch, frame); }, Qt::QueuedConnection));
        QVERIFY(barriers->firstBlock.tryAcquire(1, timeoutMs));
        QCOMPARE(barriers->blocks.load(), 1);
        if (invalidate == 1) {
            thread.requestInterruption();
            thread.quit();
        } else if (invalidate == 2) {
            worker->setGeneration(1);
        }
        barriers->resume.release();
        if (invalidate == 1) {
            QVERIFY(thread.wait(timeoutMs));
            QCOMPARE(barriers->blocks.load(), 1);
            QCOMPARE(barriers->replied.available(), 0);
            return;
        }
        if (invalidate == 2) {
            QVERIFY(barriers->replied.tryAcquire(1, timeoutMs));
            QCOMPARE(barriers->blocks.load(), 1);
            QCOMPARE(barriers->frame->generation, 0u);
            QVERIFY(barriers->frame->changedRows.isEmpty());
            const auto next = DanmakuWorkerFramePtr::create();
            next->generation = 1;
            next->viewportHeight = 480;
            next->elapsedMs = 100;
            QVERIFY(QMetaObject::invokeMethod(
                worker, [worker, batch, next] { worker->processFrame(batch, next); }, Qt::QueuedConnection));
        }
        {
            QVERIFY(barriers->replied.tryAcquire(1, timeoutMs));
            QCOMPARE(barriers->blocks.load(), invalidate == 2 ? 4 : 3);
            QCOMPARE(barriers->frame->changedRows.size(), 384);
            for (int i = 0; i < 384; ++i) {
                QCOMPARE(barriers->frame->changedRows[i].row, i);
                QCOMPARE(barriers->frame->changedRows[i].x, 288.0 + i);
            }
        }
    }
};

int main(int argc, char **argv) {
    qputenv("NICONEON_DANMAKU_WORKER", "on");
    ProbeApplication app(argc, argv);
    MotionQueueTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "danmaku_motion_queue_test.moc"
