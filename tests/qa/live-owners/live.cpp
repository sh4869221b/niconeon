#include "app/ApplicationController.hpp"
#include "danmaku/DanmakuRenderNodeItem.hpp"
#include "danmaku/DanmakuUpdateWorker.hpp"
#include "playback/MpvItem.hpp"
#include "ui/LicenseProvider.hpp"

#include <QElapsedTimer>
#include <QGuiApplication>
#include <QMetaMethod>
#include <QNetworkReply>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickWindow>
#include <QSemaphore>
#include <QSqlQuery>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <atomic>
#include <cstdio>
#include <cstdlib>

using namespace niconeon;
#define CHECK(x)                                                                                                       \
    do {                                                                                                               \
        if (!(x)) {                                                                                                    \
            std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x);                                                  \
            std::fflush(stderr);                                                                                       \
            std::abort();                                                                                              \
        }                                                                                                              \
    } while (false)

class ProbeApp final : public QGuiApplication {
  public:
    using QGuiApplication::QGuiApplication;
    std::atomic<QObject *> dispatcher{nullptr};
    std::atomic<bool> markSql{false}, sqlFinished{false};
    QSemaphore sqlEntered;
    bool notify(QObject *target, QEvent *ev) override {
        if (ev->type() == QEvent::MetaCall &&
            QByteArrayView(target->metaObject()->className()).endsWith("CommentWorker")) {
            dispatcher = target;
            if (markSql.exchange(false)) {
                sqlEntered.release();
                const bool ok = QGuiApplication::notify(target, ev);
                sqlFinished = true;
                return ok;
            }
        }
        return QGuiApplication::notify(target, ev);
    }
};

class Observer final : public QObject {
    Q_OBJECT
  public:
    QSemaphore entered, resume;
    std::atomic<int> failed{0};
  public slots:
    void hold() {
        entered.release();
        CHECK(resume.tryAcquire(1, 8000));
    }
    void failedOperation() {
        ++failed;
    }
};

struct Report {
    int about = 0, ready = 0, retired = 0, code = -1, beats = 0, late = 0, requests = 0;
    int reentered = 0;
    qint64 elapsed = -1;
    std::atomic<int> workers{0}, replyGone{0};
    QByteArray order;
    bool windowGone = false, engineGone = false, controllerGone = false, appGone = false;
};

class DanmakuMotionTest {
  public:
    static void run(ProbeApp &app, Report &r, const QByteArray &mode, const QString &root) {
        const bool windowClose = mode == "window" || mode.contains("-window-");
        const bool held = mode == "held-CM" || mode == "held-MC";
        const bool io = mode.startsWith("socket");
        const bool busy = mode.startsWith("writer");
        const bool cmIo = (io || busy) && mode.endsWith("CM");
        const bool mcIo = (io || busy) && mode.endsWith("MC");
        const bool recursive = mode == "reenter";
        CHECK(held || io || busy || windowClose || recursive);
        QTcpServer server;
        CHECK(server.listen(QHostAddress::LocalHost));
        ServiceOptions options;
        options.storePaths = StorePaths{root + "/data.db", root + "/cache.db"};
        options.fetch.watchBaseUrl = QUrl(QString("http://127.0.0.1:%1/").arg(server.serverPort()));
        options.fetch.allowLoopbackHttp = true;
        options.fetch.timeoutMs = 60000;
        const auto lock = QStringLiteral("qa-peer");
        QSqlDatabase peer;
        Observer observer;
        QSemaphore inMotion, resumeMotion;
        QElapsedTimer close;
        {
            ApplicationController controller(options);
            auto *service = controller.findChild<CommentService *>();
            auto *d = controller.danmaku();
            CHECK(service && d && d->m_updateWorker);
            QObject::connect(&controller, &QObject::destroyed, &app, [&] {
                CHECK(r.engineGone && r.windowGone && r.retired == 2);
                r.controllerGone = true;
            });
            {
                QQmlApplicationEngine engine;
                QObject::connect(&engine, &QObject::destroyed, &app, [&] {
                    CHECK(r.retired == 2);
                    r.engineGone = true;
                });
                engine.rootContext()->setContextProperty("application", &controller);
                engine.load(QUrl("qrc:/qt/qml/Niconeon/Main.qml"));
                CHECK(engine.rootObjects().size() == 1);
                auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
                CHECK(window && window->objectName() == "mainWindow");
                QObject::connect(window, &QObject::destroyed, &app, [&] {
                    CHECK(r.retired == 2);
                    r.windowGone = true;
                });
                bool armed = false, closing = false, released = false, pending = false;
                int initialLists = 0;
                QPointer<QThread> c, m;
                QObject *worker = nullptr;
                QTimer pulse;
                pulse.setInterval(10);
                QObject::connect(service, &CommentService::filtersChanged, &pulse, [&] {
                    if (closing)
                        ++r.late;
                    else
                        ++initialLists;
                });
                QObject::connect(service, &CommentService::operationFailed, &pulse, [&] {
                    if (closing)
                        ++r.late;
                });
                QObject::connect(service, &CommentService::opened, &pulse, [&] {
                    if (closing)
                        ++r.late;
                });
                QObject::connect(d, &DanmakuController::renderSnapshotChanged, &pulse, [&] {
                    if (closing)
                        ++r.late;
                });
                QObject::connect(&controller, &ApplicationController::readyToQuit, &pulse, [&] {
                    CHECK(!c && !m && r.workers == 2 && r.retired >= 1 && service->queueDepth() == 0);
                    CHECK(++r.ready == 1);
                    controller.shutdown();
                });
                QObject::connect(&app, &QCoreApplication::aboutToQuit, &pulse, [&] {
                    CHECK(closing && ++r.about <= 6);
                    if (cmIo || mcIo)
                        return; // Pure observation on both I/O exit paths.
                    if (recursive && r.about == 1) {
                        ++r.reentered;
                        QCoreApplication::exit(43);
                    }
                    controller.shutdown();
                    controller.shutdown();
                    CHECK(!service->listFilters());
                    if (held && r.about == 1) {
                        CHECK(!r.ready && c && m);
                        QTimer::singleShot(0, &pulse, [&] {
                            ++r.reentered;
                            QCoreApplication::exit(39);
                        });
                    }
                });
                auto stop = [&] {
                    CHECK(!closing && window->isVisible());
                    if (cmIo) {
                        // Hold a real motion publication until the comment owner is gone.
                        QObject::connect(
                            d->m_updateWorker, &DanmakuUpdateWorker::frameProcessed, &pulse,
                            [&] {
                                inMotion.release();
                                CHECK(resumeMotion.tryAcquire(1, 8000));
                            },
                            Qt::DirectConnection);
                        d->setPlaybackPaused(false);
                        d->appendComments(
                            {QVariantMap{{"comment_id", "1"}, {"user_id", "u"}, {"text", "fixture"}, {"at_ms", 0}}}, 0);
                        d->scheduleWorkerFrame(16, 0);
                        CHECK(inMotion.tryAcquire(1, 3000) && d->m_workerBusy);
                    }
                    if (mcIo) {
                        // The I/O is handled normally. Hold only C's native tail.
                        QObject::connect(c.data(), &QThread::finished, &observer, &Observer::hold,
                                         Qt::DirectConnection);
                    }
                    closing = true;
                    close.start();
                    if (windowClose) {
                        CHECK(!window->close());
                        CHECK(window->isVisible() && !service->listFilters());
                        CHECK(!window->close());
                    } else {
                        QCoreApplication::exit(37);
                    }
                };
                QObject::connect(&server, &QTcpServer::newConnection, &pulse, [&] {
                    auto *client = server.nextPendingConnection();
                    CHECK(io && client);
                    QObject::connect(client, &QTcpSocket::readyRead, &pulse, [&, client] {
                        if (!client->canReadLine() || r.requests)
                            return;
                        CHECK(client->readLine().startsWith("GET /sm1234?"));
                        ++r.requests;
                        // The server deliberately never sends a byte or closes the socket.
                        CHECK(QMetaObject::invokeMethod(
                            worker,
                            [&] {
                                auto *reply = worker->findChild<QNetworkReply *>();
                                CHECK(reply && reply->isRunning());
                                QObject::connect(
                                    reply, &QObject::destroyed, &pulse, [&] { ++r.replyGone; }, Qt::DirectConnection);
                                CHECK(QMetaObject::invokeMethod(&pulse, stop, Qt::QueuedConnection));
                            },
                            Qt::QueuedConnection));
                    });
                });
                QObject::connect(&pulse, &QTimer::timeout, &pulse, [&] {
                    if (closing) {
                        ++r.beats;
                        if (!released && cmIo && !c) {
                            CHECK(m && !r.ready);
                            released = true;
                            resumeMotion.release();
                        }
                        if (!released && mcIo && !m && observer.entered.tryAcquire()) {
                            CHECK(c && !r.ready);
                            released = true;
                            observer.resume.release();
                        }
                        if (held && r.reentered) {
                            const bool cm = mode == "held-CM";
                            if (!released) {
                                CHECK(c && m && !r.ready);
                                released = true;
                                (cm ? observer.resume : resumeMotion).release();
                            } else if (!pending && (cm ? !c : !m)) {
                                CHECK((cm ? bool(m) : bool(c)) && !r.ready);
                                pending = true;
                                (cm ? resumeMotion : observer.resume).release();
                            }
                        }
                        return;
                    }
                    if (armed || !initialLists || service->queueDepth() != 0 || !app.dispatcher.load() ||
                        !window->isVisible() || d->m_workerBusy)
                        return;
                    armed = true;
                    worker = app.dispatcher.load();
                    c = worker->thread();
                    m = d->m_updateWorker->thread();
                    CHECK(c && m && c != m && c != app.thread() && m != app.thread());
                    d->m_frameTimer.stop();
                    for (QObject *w : {worker, static_cast<QObject *>(d->m_updateWorker)}) {
                        char id = (w == worker) ? 'C' : 'M';
                        QObject::connect(w, &QObject::destroyed, &pulse, [&] { ++r.workers; }, Qt::DirectConnection);
                        QObject::connect(w->thread(), &QObject::destroyed, &pulse, [&, id] {
                            CHECK((!r.ready || r.retired == 1) && !r.engineGone && !r.appGone &&
                                  QThread::currentThread() == app.thread());
                            r.order += id;
                            ++r.retired;
                        });
                    }
                    auto tap = [&](const char *signal, const char *slot) {
                        const auto *meta = worker->metaObject();
                        for (int i = meta->methodOffset(); i < meta->methodCount(); ++i) {
                            const auto method = meta->method(i);
                            if (method.methodType() == QMetaMethod::Signal && method.name() == signal) {
                                const auto *target = observer.metaObject();
                                CHECK(QObject::connect(worker, method, &observer,
                                                       target->method(target->indexOfSlot(slot)),
                                                       Qt::DirectConnection));
                                return;
                            }
                        }
                        CHECK(false);
                    };
                    tap("operationFailed", "failedOperation()");
                    if (io) {
                        service->openVideo({}, "sm1234");
                        return;
                    }
                    if (busy) {
                        peer = QSqlDatabase::addDatabase("QSQLITE", lock);
                        peer.setDatabaseName(options.storePaths->dataPath);
                        CHECK(peer.open() && QSqlQuery(peer).exec("BEGIN IMMEDIATE"));
                        app.markSql = true;
                        CHECK(service->addNgUser("locked-ng"));
                        CHECK(app.sqlEntered.tryAcquire(1, 2000));
                        QTimer::singleShot(100, &pulse, [&] {
                            CHECK(!app.sqlFinished && service->queueDepth() == 1);
                            stop();
                        });
                        return;
                    }
                    if (held) {
                        tap("ngAdded", "hold()");
                        QObject::connect(
                            d->m_updateWorker, &DanmakuUpdateWorker::frameProcessed, &pulse,
                            [&] {
                                inMotion.release();
                                CHECK(resumeMotion.tryAcquire(1, 8000));
                            },
                            Qt::DirectConnection);
                        d->setPlaybackPaused(false);
                        d->appendComments(
                            {QVariantMap{{"comment_id", "1"}, {"user_id", "u"}, {"text", "fixture"}, {"at_ms", 0}}}, 0);
                        for (int i = 0; i < 15; ++i)
                            CHECK(service->listFilters());
                        CHECK(service->addNgUser("synthetic"));
                        for (int i = 0; i < 16; ++i)
                            CHECK(service->listFilters());
                        d->scheduleWorkerFrame(16, 0);
                        CHECK(observer.entered.tryAcquire(1, 3000) && inMotion.tryAcquire(1, 3000));
                        CHECK(d->m_workerBusy && service->queueDepth() == 32 && !service->listFilters());
                    }
                    stop();
                });
                CHECK(service->listFilters());
                pulse.start();
                QTimer::singleShot(16000, &pulse, [] { CHECK(false); });
                r.code = controller.exec();
                r.elapsed = close.elapsed();
                pulse.stop();
                CHECK(armed && closing && r.ready == 1 && r.retired == 2 && r.late == 0 && r.about >= 1);
                CHECK(r.code == (windowClose ? 0 : 37));
                CHECK(!r.windowGone && !r.engineGone && !r.appGone);
                if (cmIo || mcIo)
                    CHECK(released && r.order == mode.right(2) && r.beats > 0);
                if (io)
                    CHECK(r.requests == 1 && r.replyGone == 1);
                if (held)
                    CHECK(r.reentered == 1 && pending && r.beats >= 2 && r.order == mode.right(2));
                if (busy) {
                    CHECK(app.sqlFinished && observer.failed == 1 && r.beats >= 5);
                    CHECK(QSqlQuery(peer).exec("ROLLBACK"));
                    peer.close();
                    peer = QSqlDatabase();
                    QSqlDatabase::removeDatabase(lock);
                }
                CHECK(r.elapsed < 8000);
            }
            CHECK(r.engineGone && r.windowGone && !r.controllerGone);
        }
        CHECK(r.controllerGone && !r.appGone);
    }
};

int main(int argc, char **argv) {
    CHECK(argc == 2);
    QByteArray mode(argv[1]);
    Report r;
    {
        ProbeApp app(argc, argv);
        CHECK(QGuiApplication::platformName() == "windows" && qEnvironmentVariableIsEmpty("NICONEON_DANMAKU_WORKER"));
        QObject::connect(&app, &QObject::destroyed, [&] {
            CHECK(r.controllerGone && r.retired == 2);
            r.appGone = true;
        });
        QTemporaryDir root;
        CHECK(root.isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, root.path());
        QCoreApplication::setOrganizationName("LifetimeQA");
        QCoreApplication::setApplicationName("Isolated");
        QQuickWindow::setGraphicsApi(QSGRendererInterface::Software);
        qmlRegisterType<MpvItem>("Niconeon", 1, 0, "MpvItem");
        qmlRegisterType<DanmakuController>("Niconeon", 1, 0, "DanmakuController");
        qmlRegisterType<DanmakuRenderNodeItem>("Niconeon", 1, 0, "DanmakuRenderNodeItem");
        qmlRegisterType<LicenseProvider>("Niconeon", 1, 0, "LicenseProvider");
        DanmakuMotionTest::run(app, r, mode, root.path());
    }
    CHECK(r.appGone);
    std::printf("LIFETIME %s code=%d about=%d reentered=%d ready=%d order=%s beats=%d close_ms=%lld requests=%d "
                "reply_gone=%d workers=%d owners=%d late=%d window=1 engine=1 controller=1 app=1\n",
                mode.constData(), r.code, r.about, r.reentered, r.ready, r.order.constData(), r.beats,
                static_cast<long long>(r.elapsed), r.requests, r.replyGone.load(), r.workers.load(), r.retired, r.late);
    return 0;
}
#include "live.moc"
