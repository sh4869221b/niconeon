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
#include <atomic>
#include <memory>

using namespace niconeon;

class ProbeApp final : public QGuiApplication {
  public:
    using QGuiApplication::QGuiApplication;
    std::atomic<QObject *> dispatcher{nullptr};
    bool notify(QObject *receiver, QEvent *event) override {
        if (!dispatcher.load() && event->type() == QEvent::MetaCall &&
            QByteArrayView(receiver->metaObject()->className()).endsWith("CommentWorker"))
            dispatcher.store(receiver);
        return QGuiApplication::notify(receiver, event);
    }
};

struct Barrier {
    QSemaphore entered, resume;
    std::atomic<bool> expired{false};
    std::atomic<QThread *> owner{nullptr};
    std::atomic<int> visits{0};
    void hold() {
        if (++visits != 1)
            return;
        owner = QThread::currentThread();
        entered.release();
        expired = !resume.tryAcquire(1, 8000);
    }
};

class Observer final : public QObject {
    Q_OBJECT
  public:
    std::shared_ptr<Barrier> gate = std::make_shared<Barrier>();
    std::atomic<int> count{0};
  public slots:
    void snapshot() {
        ++count;
    }
    void hold() {
        auto work = gate;
        work->hold();
    }
};

class DanmakuMotionTest final : public QObject {
    Q_OBJECT
    QTemporaryDir settings;
  private slots:
    void initTestCase() {
        QCOMPARE(QGuiApplication::platformName(), QStringLiteral("windows"));
        QVERIFY(qEnvironmentVariableIsEmpty("NICONEON_DANMAKU_WORKER"));
        QVERIFY(settings.isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
        QCoreApplication::setOrganizationName("ShutdownQA");
        QCoreApplication::setApplicationName("LiveController");
    }
    void held_data() {
        QTest::addColumn<bool>("interrupt");
        QTest::addColumn<bool>("stopping");
        QTest::newRow("normal") << false << true;
        QTest::newRow("exit-live") << true << false;
        QTest::newRow("exit-closing") << true << true;
    }
    void held() {
        QFETCH(bool, interrupt);
        QFETCH(bool, stopping);
        auto &app = *static_cast<ProbeApp *>(qApp);
        app.dispatcher = nullptr;
        ServiceOptions options;
        options.memoryStore = true;
        auto ctl = std::make_unique<ApplicationController>(options);
        QPointer<ApplicationController> gui = ctl.get();
        auto *service = ctl->findChild<CommentService *>();
        auto *d = ctl->danmaku();
        QVERIFY(service && d && d->m_updateWorker);
        d->m_frameTimer.stop();
        d->setViewportSize(640, 480);
        d->setPlaybackPaused(false);
        d->setGlyphWarmupEnabled(false);
        QWindow window;
        window.resize(480, 320);
        window.show();
        QTRY_VERIFY(window.isVisible());
        QSignalSpy init(service, &CommentService::filtersChanged);
        QVERIFY(service->listFilters());
        QTRY_VERIFY(init.size() >= 1 && !service->queueDepth() && app.dispatcher.load());
        auto *comment = app.dispatcher.load();
        QPointer<QThread> c = comment->thread(), m = d->m_updateWorker->thread();
        QVERIFY(c && m && c != m && c != qApp->thread() && m != qApp->thread());
        QVariantList rows;
        for (int i = 0; i < 4608; ++i)
            rows.append(
                QVariantMap{{"comment_id", QString::number(i)}, {"user_id", "one"}, {"text", "motion"}, {"at_ms", 0}});
        d->appendComments(rows, 0);
        QCOMPARE(d->activeItemCount(), 4608);

        QSignalSpy changed(d, &DanmakuController::renderSnapshotChanged);
        QSignalSpy posted(service, &CommentService::filtersChanged);
        QSignalSpy ready(ctl.get(), &ApplicationController::readyToQuit);
        Observer observer;
        auto cg = observer.gate, mg = std::make_shared<Barrier>();
        auto bytes = std::make_shared<std::atomic<qsizetype>>(0);
        // Installed after production connections. Both owner signal stacks
        // remain live and the GUI has not consumed the queued replies.
        const auto *meta = comment->metaObject();
        QMetaMethod published, mutating;
        for (int i = meta->methodOffset(); i < meta->methodCount(); ++i) {
            const auto method = meta->method(i);
            if (method.methodType() == QMetaMethod::Signal && method.name() == "filtersChanged")
                published = method;
            if (method.methodType() == QMetaMethod::Signal && method.name() == "ngAdded")
                mutating = method;
        }
        const auto *sink = observer.metaObject();
        QVERIFY(published.isValid() && mutating.isValid());
        QVERIFY(connect(comment, published, &observer, sink->method(sink->indexOfSlot("snapshot()")),
                        Qt::DirectConnection));
        auto weak = std::make_shared<QWeakPointer<DanmakuWorkerFrame>>();
        QVERIFY(connect(comment, mutating, &observer, sink->method(sink->indexOfSlot("hold()")), Qt::DirectConnection));
        connect(
            d->m_updateWorker, &DanmakuUpdateWorker::frameProcessed, &observer,
            [mg, bytes, weak](const DanmakuWorkerFramePtr &f) {
                *weak = f.toWeakRef();
                *bytes = f->changedRows.size() * qsizetype(sizeof(DanmakuWorkerRowState)) +
                         f->removeRows.size() * qsizetype(sizeof(int));
                mg->hold();
            },
            Qt::DirectConnection);
        const auto release = qScopeGuard([cg, mg] {
            cg->resume.release();
            mg->resume.release();
        });
        auto workerGone = std::make_shared<QSemaphore>();
        auto threadDone = std::make_shared<QSemaphore>();
        for (QObject *worker : {comment, static_cast<QObject *>(d->m_updateWorker)}) {
            connect(
                worker, &QObject::destroyed, &observer, [workerGone] { workerGone->release(); }, Qt::DirectConnection);
            connect(
                worker->thread(), &QThread::finished, &observer, [threadDone] { threadDone->release(); },
                Qt::DirectConnection);
        }
        int depth = -1;
        bool armed = false;
        bool timedOut = false;
        int queueAtEnd = -1;
        connect(ctl.get(), &ApplicationController::readyToQuit, &window, [&] {
            queueAtEnd = service->queueDepth();
        });
        bool firstReleased = false, secondReleased = false, retried = false;
        QTimer advance;
        advance.setInterval(10);
        const auto first = stopping ? mg : cg, second = stopping ? cg : mg;
        const auto firstOwner = stopping ? m : c, secondOwner = stopping ? c : m;
        connect(&advance, &QTimer::timeout, &window, [&] {
            // Only fresh event dispatch can drive release after the first exit.
            QVERIFY(ready.isEmpty() && secondOwner && !second->expired && !first->expired);
            QVERIFY(!service->listFilters());
            if (!retried) {
                retried = true;
                QCoreApplication::exit(39);
                return;
            }
            if (!firstReleased) {
                QVERIFY(c && m);
                firstReleased = true;
                first->resume.release();
            } else if (!firstOwner) {
                secondReleased = true;
                advance.stop();
                second->resume.release();
            }
        });
        QTimer::singleShot(18000, &window, [&] {
            timedOut = true;
            QCoreApplication::exit(88);
        });
        QTimer::singleShot(0, &window, [&] {
            const auto emergencyExit = qScopeGuard([&] {
                if (!armed)
                    QCoreApplication::exit(99);
            });
            // First 15 filter lists are already queued back to the GUI. Command
            // 16 holds the mutator just before its list. Sixteen are still queued.
            for (int i = 0; i < 15; ++i)
                QVERIFY(service->listFilters());
            QVERIFY(service->addNgUser("synthetic"));
            for (int i = 0; i < 16; ++i)
                QVERIFY(service->listFilters());
            QVERIFY(!service->listFilters());
            d->scheduleWorkerFrame(16, 0);
            QVERIFY(cg->entered.tryAcquire(1, 3000) && mg->entered.tryAcquire(1, 3000));
            QVERIFY(cg->owner.load() == c.data() && mg->owner.load() == m.data());
            depth = service->queueDepth();
            QCOMPARE(depth, 32);
            QCOMPARE(observer.count.load(), 15);
            QCOMPARE(posted.size(), 0);
            QVERIFY(d->m_workerBusy && !weak->isNull());
            QCOMPARE(d->m_motion.requestPeakBytes, DanmakuMotionMailbox::maxPayloadBytes);
            QCOMPARE(bytes->load(), DanmakuMotionMailbox::maxPayloadBytes);
            auto seq = d->m_workerSeq;
            for (int i = 0; i < 513; ++i) {
                d->syncWorkerRows({i});
                d->scheduleWorkerFrame(16, 0);
            }
            QCOMPARE(d->m_workerSeq, seq);
            QVERIFY(d->m_motion.replace && d->m_motion.edits.isEmpty());
            if (stopping) {
                ctl->shutdown();
                QVERIFY(!service->listFilters());
            }
            armed = true;
            if (interrupt) {
                advance.start();
                QCoreApplication::exit(37);
            } else {
                cg->resume.release();
                mg->resume.release();
            }
        });
        const int code = ctl->exec();
        QVERIFY(armed && !timedOut);
        QCOMPARE(code, interrupt ? 37 : 0);
        QVERIFY(gui && !c && !m);
        QCOMPARE(firstReleased, interrupt);
        QCOMPARE(secondReleased, interrupt);
        QCOMPARE(retried, interrupt);
        QVERIFY(threadDone->tryAcquire(2, 3000));
        QVERIFY(workerGone->tryAcquire(2, 3000));
        const int pendingOwners = int(bool(c)) + int(bool(m));

        QVERIFY(!timedOut && !cg->expired && !mg->expired);
        QCOMPARE(observer.count.load(), 16);
        QCOMPARE(cg->visits.load(), 1);
        QCOMPARE(mg->visits.load(), 1);
        QCOMPARE(ready.size(), 1);
        QCOMPARE(queueAtEnd, 0);
        QCOMPARE(posted.size(), 0);
        QCOMPARE(changed.size(), 0);
        QVERIFY(weak->isNull());
        qInfo().nospace() << "LOOP " << QTest::currentDataTag() << " exit=" << code << " admitted=" << depth
                          << " pending_lists=15 running=1 queued=16 motion_flight=1 request=258048 reply="
                          << bytes->load() << " workers_destroyed=2 stranded=" << pendingOwners
                          << " ready=" << ready.size() << " late=0 frame_released=1 cleaned=2"
                          << " external_retry=" << int(retried) << " independent=" << int(secondReleased);
        QVERIFY2(pendingOwners == 0, "worker owners still pending at application teardown");
    }
};
int main(int argc, char **argv) {
    ProbeApp app(argc, argv);
    app.setQuitOnLastWindowClosed(false);
    DanmakuMotionTest test;
    return QTest::qExec(&test, argc, argv);
}
#include "live.moc"
