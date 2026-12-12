#include "OperationTap.hpp"
#include "app/ApplicationController.hpp"
#include "danmaku/DanmakuUpdateWorker.hpp"

#include <QElapsedTimer>
#include <QGuiApplication>
#include <QPointer>
#include <QScopeGuard>
#include <QSemaphore>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QWindow>
#include <array>
#include <atomic>
#include <memory>

using namespace niconeon;
using activeqa::Operation;

namespace {
struct Barrier {
    explicit Barrier(Operation operation) : target(operation) {}
    Operation target;
    std::array<std::atomic<int>, 3> counts{};
    std::atomic<QThread *> entered{nullptr};
    std::atomic<bool> expired{false};
    QSemaphore resume;
};
std::atomic<std::shared_ptr<Barrier>> armed;

class TestApp final : public QGuiApplication {
  public:
    using QGuiApplication::QGuiApplication;
    std::atomic<QObject *> comment{nullptr};
    bool notify(QObject *receiver, QEvent *event) override {
        if (event->type() == QEvent::MetaCall && !comment.load() &&
            QByteArrayView(receiver->metaObject()->className()).endsWith("CommentWorker"))
            comment.store(receiver);
        return QGuiApplication::notify(receiver, event);
    }
};

// The GUI deliberately withholds delivery until a real worker has posted
// all preceding results. Only test setup uses this barrier, before shutdown.
bool afterWork(QObject *worker) {
    auto posted = std::make_shared<QSemaphore>();
    return QMetaObject::invokeMethod(
               worker, [posted] { posted->release(); }, Qt::QueuedConnection) &&
           posted->tryAcquire(1, 3000);
}

QMetaMethod workerSignal(const QObject *worker, const QByteArray &name) {
    const auto *meta = worker->metaObject();
    for (int i = meta->methodOffset(); i < meta->methodCount(); ++i) {
        const auto method = meta->method(i);
        if (method.methodType() == QMetaMethod::Signal && method.name() == name)
            return method;
    }
    qFatal("missing comment worker signal");
}

QVariantList rows() {
    QVariantList input;
    for (int i = 0; i < 384; ++i)
        input.append(QVariantMap{{"comment_id", QString::number(i)},
                                 {"user_id", i == 0 ? "target" : "other"},
                                 {"at_ms", 0},
                                 {"text", "motion"}});
    return input;
}
} // namespace

void activeqa::checkpoint(Operation op) {
    if (auto gate = armed.load()) {
        const int n = ++gate->counts[size_t(op)];
        if (op == gate->target && n == 1) {
            gate->entered = QThread::currentThread();
            gate->expired = !gate->resume.tryAcquire(1, 10000);
        }
    }
}

class DanmakuRasterHandoffTest final : public QObject {
    Q_OBJECT
    QTemporaryDir settings;

  private slots:
    void initTestCase() {
        QCOMPARE(QGuiApplication::platformName(), QStringLiteral("windows"));
        QVERIFY(settings.isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
        QCoreApplication::setOrganizationName("JoinQA");
        QCoreApplication::setApplicationName("InFlight");
        qputenv("NICONEON_DANMAKU_WORKER", "on");
        qputenv("NICONEON_SYNTHETIC_COMMENTS", "ramp");
        qputenv("NICONEON_SYNTHETIC_DURATION_SEC", "1");
        qputenv("NICONEON_SYNTHETIC_BASE_PER_SEC", "8");
    }

    void closing_data() {
        QTest::addColumn<int>("operation");
        QTest::addColumn<bool>("hold");
        QTest::addColumn<bool>("liveControl");
#ifdef ACTIVE_TAPS
        QTest::newRow("inside-write") << int(Operation::Insert) << true << false;
        QTest::newRow("inside-tick") << int(Operation::Comment) << true << false;
        QTest::newRow("inside-motion") << int(Operation::Chunk) << true << false;
#else
        QTest::newRow("posted-tick-and-frame") << int(Operation::Comment) << false << false;
        QTest::newRow("posted-write-and-frame") << int(Operation::Insert) << false << false;
        QTest::newRow("open-control") << int(Operation::Insert) << false << true;
#endif
    }

    void closing() {
        QFETCH(int, operation);
        QFETCH(bool, hold);
        QFETCH(bool, liveControl);
        const Operation op = Operation(operation);
        auto &app = *static_cast<TestApp *>(qApp);
        app.comment = nullptr;
        ServiceOptions options;
        options.memoryStore = true;
        ApplicationController ctl(options);
        auto *service = ctl.findChild<CommentService *>();
        auto *d = ctl.danmaku();
        QVERIFY(service && d && d->m_updateWorker);
        d->m_frameTimer.stop();
        d->setGlyphWarmupEnabled(false);
        d->setViewportSize(640, 360);
        d->setPlaybackPaused(false);
        QSignalSpy initial(service, &CommentService::filtersChanged);
        QTRY_COMPARE(initial.size(), 1);
        QSignalSpy opened(service, &CommentService::opened);
        service->openVideo("fixture.mp4", "sm90001");
        QTRY_COMPARE(opened.size(), 1);
        QCOMPARE(ctl.totalComments(), 8);
        QTRY_COMPARE(service->queueDepth(), 0);
        QObject *worker = app.comment.load();
        QVERIFY(worker);
        QSignalSpy rawAdded(worker, workerSignal(worker, "ngAdded"));
        QSignalSpy rawTick(worker, workerSignal(worker, "tickCompleted"));
        QVERIFY(rawAdded.isValid() && rawTick.isValid());
        QPointer<QThread> commentOwner = worker->thread();
        QPointer<QThread> motionOwner = d->m_updateWorker->thread();
        QVERIFY(commentOwner && motionOwner && commentOwner != motionOwner);
        QVERIFY(commentOwner != qApp->thread() && motionOwner != qApp->thread());
        d->appendComments(rows(), 0);
        QCOMPARE(d->activeItemCount(), 384);
        const auto before = d->renderSnapshot();
        const auto x = d->m_items.first().x;
        const auto stale = service->staleResults();
        QSignalSpy published(service, &CommentService::commentsReady);
        QSignalSpy mutation(service, &CommentService::ngAdded);
        QSignalSpy filters(service, &CommentService::filtersChanged);
        QSignalSpy changed(&ctl, &ApplicationController::changed);
        QSignalSpy toast(&ctl, &ApplicationController::toastRequested);
        QSignalSpy snapshot(d, &DanmakuController::renderSnapshotChanged);
        QSignalSpy commentStopped(service, &CommentService::stopped);
        QSignalSpy motionStopped(d, &DanmakuController::motionWorkerStopped);
        QSignalSpy ready(&ctl, &ApplicationController::readyToQuit);
        auto replies = std::make_shared<std::atomic<int>>(0);
        connect(
            d->m_updateWorker, &DanmakuUpdateWorker::frameProcessed, this, [replies] { ++*replies; },
            Qt::DirectConnection);
        bool joined = false;
        QWindow window;
        connect(&ctl, &ApplicationController::readyToQuit, &window, [&] {
            joined = !commentOwner && !motionOwner;
            window.close();
        });
        window.resize(480, 320);
        window.show();
        QTRY_VERIFY(window.isVisible());
        auto gate = std::make_shared<Barrier>(op);
        auto cleanup = qScopeGuard([&] {
            gate->resume.release();
            armed.store(nullptr);
        });
        if (hold)
            armed.store(gate);
        if (op == Operation::Insert)
            QVERIFY(service->addNgUser("target"));
        if (op == Operation::Comment)
            service->requestTick(900, false, false);
        if (op == Operation::Chunk || !hold) {
            d->scheduleWorkerFrame(16, 0);
            QVERIFY(d->m_workerBusy);
        }
        if (hold) {
            QTRY_VERIFY_WITH_TIMEOUT(gate->entered.load(), 2000);
            QCOMPARE(gate->entered.load(), op == Operation::Chunk ? motionOwner.data() : commentOwner.data());
            if (op != Operation::Chunk) {
                // Fill all remaining slots with real writes. The acknowledged
                // queue must drain without starting any of them.
                for (int i = 1; i < 32; ++i)
                    QVERIFY(service->addNgUser(QString("pending-%1").arg(i)));
                QCOMPARE(service->queueDepth(), 32);
                QVERIFY(!service->addNgUser("overflow"));
                QVERIFY(service->setRuntimeProfile({}));
                service->requestTick(975, false, false);
                if (op == Operation::Insert)
                    service->openVideo("pending.mp4", "sm90002");
            }
        } else {
            QVERIFY(afterWork(worker));
            QVERIFY(afterWork(d->m_updateWorker));
            QCOMPARE(replies->load(), 1);
            QCOMPARE(d->m_items.first().x, x);
            QCOMPARE(service->queueDepth(), 1);
            QVERIFY(mutation.isEmpty() && published.isEmpty() && snapshot.isEmpty());
        }
        if (liveControl) {
            QTRY_COMPARE(mutation.size(), 1);
            QTRY_COMPARE(filters.size(), 1);
            QTRY_VERIFY(!d->m_workerBusy);
            QVERIFY(ctl.ngUsers().contains("target"));
            QVERIFY(d->m_items[0].fading);
            QVERIFY(d->m_items[1].x < x);
            service->requestTick(900, false, false);
            QTRY_COMPARE(published.size(), 1);
            ctl.shutdown();
            QTRY_COMPARE(ready.size(), 1);
            QVERIFY(joined);
            qInfo() << "ACTIVE live mutation=1 filters=1 fade=1 motion=1 tick=1";
            return;
        }
        const auto sequence = d->m_workerSeq;
        int beats = 0;
        QTimer pulse;
        connect(&pulse, &QTimer::timeout, &window, [&] { ++beats; });
        pulse.start(10);
        if (hold) {
            const auto ownerName = op == Operation::Chunk ? "danmaku-motion" : "comment-network-storage";
            QTest::ignoreMessage(
                QtWarningMsg,
                QRegularExpression(QString("Still awaiting worker cleanup after 2000 ms.*%1").arg(ownerName)));
        }
        QElapsedTimer elapsed;
        elapsed.start();
        ctl.shutdown();
        ctl.shutdown();
        const auto elapsedStop = elapsed.elapsed();
        const auto depth = service->queueDepth();
        const auto high = service->highWaterMark();
        QVERIFY(!service->addNgUser("late"));
        QVERIFY(!service->listFilters());
        QVERIFY(!service->setRuntimeProfile({}));
        const auto generation = service->openVideo("late.mp4", "sm90003");
        QCOMPARE(service->openVideo("late2.mp4", "sm90004"), generation);
        service->requestTick(1000, false, true);
        QCOMPARE(service->queueDepth(), depth);
        d->scheduleWorkerFrame(16, 0);
        d->onFrame();
        QCOMPARE(d->m_workerSeq, sequence);
        QVERIFY(!d->m_frameTimer.isActive() && !d->m_workerBusy && !d->m_updateWorker);
        qint64 healthyMs = -1;
        if (hold) {
            QVERIFY(elapsedStop < 500);
            QTRY_VERIFY_WITH_TIMEOUT(op == Operation::Chunk ? commentOwner.isNull() : motionOwner.isNull(), 1500);
            healthyMs = elapsed.elapsed();
            QTRY_VERIFY_WITH_TIMEOUT(beats >= 3, 500);
            QTest::qWait(2250);
            const auto held = op == Operation::Chunk ? motionOwner : commentOwner;
            QVERIFY(held && window.isVisible() && ready.isEmpty());
            QVERIFY(!gate->expired && beats >= 20);
            const int prior = beats;
            QTRY_VERIFY_WITH_TIMEOUT(beats > prior, 500);
            gate->resume.release();
        }
        QTRY_COMPARE_WITH_TIMEOUT(ready.size(), 1, 3000);
        QTRY_COMPARE(service->queueDepth(), 0);
        QTest::qWait(50);
        QVERIFY(joined && !window.isVisible() && !gate->expired);
        QCOMPARE(rawAdded.size(), int(op == Operation::Insert));
        QCOMPARE(rawTick.size(), int(op == Operation::Comment));
        QVERIFY(!service->addNgUser("after-drain"));
        QVERIFY(!service->listFilters());
        QCOMPARE(service->queueDepth(), 0);
        QCOMPARE(service->highWaterMark(), high);
        QCOMPARE(ready.size(), 1);
        QCOMPARE(motionStopped.size(), 1);
        QCOMPARE(commentStopped.size(), 1);
        QCOMPARE(opened.size(), 1);
        QCOMPARE(published.size(), 0);
        QCOMPARE(toast.size(), 0);
        QCOMPARE(service->staleResults() - stale, quint64(op == Operation::Comment));
        QCOMPARE(replies->load(), int(!hold));
        if (hold) {
            for (int i = 0; i < 3; ++i)
                QCOMPARE(gate->counts[i].load(), int(i == operation));
        }
        qInfo().nospace() << "ACTIVE " << QTest::currentDataTag() << " stop_ms=" << elapsedStop
                          << " healthy_ms=" << healthyMs << " end_ms=" << elapsed.elapsed() << " beats=" << beats
                          << " warning_expected=" << int(hold) << " depth=" << depth
                          << " drained=1 joined=1 ready=1 stale=" << service->staleResults() - stale
                          << " raw_ng=" << rawAdded.size() << " raw_tick=" << rawTick.size()
                          << " frame_replies=" << replies->load() << " ng=" << mutation.size()
                          << " filters=" << filters.size() << " changed=" << changed.size()
                          << " fade=" << int(d->m_items.first().fading) << " snapshots=" << snapshot.size();
        QCOMPARE(d->m_items.first().x, x);
        QVERIFY2(mutation.isEmpty() && filters.isEmpty() && changed.isEmpty() && ctl.ngUsers().isEmpty() &&
                     !d->m_items.first().fading && snapshot.isEmpty() && d->renderSnapshot() == before,
                 "late worker result changed the closing GUI");
    }
};

int main(int argc, char **argv) {
    TestApp app(argc, argv);
    app.setQuitOnLastWindowClosed(false);
    DanmakuRasterHandoffTest test;
    return QTest::qExec(&test, argc, argv);
}
#include "active.moc"
