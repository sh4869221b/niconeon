#include "app/ApplicationController.hpp"
#include "danmaku/DanmakuUpdateWorker.hpp"

#include <QCloseEvent>
#include <QGuiApplication>
#include <QPointer>
#include <QScopeGuard>
#include <QSemaphore>
#include <QSettings>
#include <QTemporaryDir>
#include <QTest>
#include <QThreadPool>
#include <QWindow>
#include <algorithm>
#include <atomic>
#include <memory>

using namespace niconeon;

namespace {
struct Gate {
    std::atomic<bool> entered{false}, expired{false}, done{false};
    QSemaphore resume;
    void hold(int ms = 8000) {
        entered = true;
        expired = !resume.tryAcquire(1, ms);
        done = true;
    }
};
using Barrier = std::shared_ptr<Gate>;

struct Tail final : QObject {
    explicit Tail(Barrier gate) : gate(std::move(gate)) {}
    ~Tail() override {
        gate->hold();
    }
    Barrier gate;
};

// QThread::finished has already fired when the thread starts draining
// DeferredDelete. Keep the actual worker thread alive during that phase.
void holdTail(QThread *thread, const Barrier &gate) {
    QObject::connect(
        thread, &QThread::finished, thread,
        [thread, gate] {
            if (QThread::currentThread() != thread || thread == qApp->thread())
                qFatal("wrong cleanup affinity");
            (new Tail(gate))->deleteLater();
        },
        Qt::DirectConnection);
}

class ProbeApp final : public QGuiApplication {
  public:
    using QGuiApplication::QGuiApplication;
    std::atomic<QThread *> observed{nullptr};
    bool notify(QObject *receiver, QEvent *event) override {
        if (event->type() == QEvent::MetaCall && !observed.load() &&
            QByteArrayView(receiver->metaObject()->className()).endsWith("CommentWorker"))
            observed.store(QThread::currentThread());
        return QGuiApplication::notify(receiver, event);
    }
};

class Window final : public QWindow {
  public:
    ApplicationController *ctl = nullptr;
    bool approved = false;
    void closeEvent(QCloseEvent *event) override {
        if (approved) {
            event->accept();
            return;
        }
        event->ignore();
        ctl->shutdown();
    }
};

QVariantList stimulus() {
    return {QVariantMap{{"comment_id", "one"}, {"user_id", "fixture"}, {"at_ms", 0}, {"text", "Held"}}};
}
} // namespace

// Existing friend access only. Never modify the two archived production trees.
class DanmakuRasterHandoffTest final : public QObject {
    Q_OBJECT
    QTemporaryDir settings;
#if defined(HISTORICAL_RASTER) || defined(INTEGRATED_HEAD)
    static QThread *ownerFrom(QThread &worker) {
        return &worker;
    }
    static QThread *ownerFrom(QThread *worker) {
        return worker;
    }
    static QThread *ownerFrom(const QPointer<QThread> &worker) {
        return worker.data();
    }
    static QThread *rasterOwner(DanmakuController *d) {
        return ownerFrom(d->m_rasterWorker);
    }
#endif
  private slots:
    void initTestCase() {
        QCOMPARE(QGuiApplication::platformName(), QStringLiteral("windows"));
        QVERIFY(settings.isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
        QCoreApplication::setOrganizationName("JoinQA");
        QCoreApplication::setApplicationName("OwnerTail");
#if defined(INTEGRATED_HEAD) || defined(STANDALONE_HEAD)
        QVERIFY(qEnvironmentVariableIsEmpty("NICONEON_DANMAKU_WORKER"));
        QVERIFY(qEnvironmentVariableIsEmpty("NICONEON_QA_RASTER"));
#else
        qputenv("NICONEON_DANMAKU_WORKER", "on");
#endif
#if defined(HISTORICAL_RASTER)
        qputenv("NICONEON_QA_RASTER", "worker");
#endif
    }

    void close_data() {
        QTest::addColumn<QByteArray>("order");
        QTest::addColumn<bool>("destroy");
#if defined(HISTORICAL_RASTER)
        QTest::newRow("reference-early-raster") << QByteArray("R") << false;
#elif defined(MOTION_ONLY) || defined(FALLBACK_FIXED) || defined(STANDALONE_HEAD)
        for (auto tag : {"CM", "MC"})
            QTest::newRow(tag) << QByteArray(tag) << false;
        QTest::newRow("destroy") << QByteArray("CM") << true;
#if defined(STANDALONE_HEAD)
        QTest::newRow("negative") << QByteArray("CM") << false;
#endif
#else
        for (auto tag : {"CMR", "CRM", "MCR", "MRC", "RCM", "RMC"})
            QTest::newRow(tag) << QByteArray(tag) << false;
        QTest::newRow("destroy") << QByteArray("RCM") << true;
        QTest::newRow("negative") << QByteArray("CMR") << false;
#endif
    }

    void close() {
        QFETCH(QByteArray, order);
        QFETCH(bool, destroy);
        auto &app = *static_cast<ProbeApp *>(qApp);
        app.observed = nullptr;
        ServiceOptions options;
        options.memoryStore = true;
        auto ctl = std::make_unique<ApplicationController>(options);
        QPointer<ApplicationController> gui = ctl.get();
        auto *service = ctl->findChild<CommentService *>();
        auto *d = ctl->danmaku();
        QVERIFY(service && d && d->m_updateWorker);
        d->m_frameTimer.stop();
        d->setViewportSize(640, 360);
        d->appendComments(stimulus(), 0);
        QVERIFY(service->listFilters());
        QTRY_VERIFY(app.observed.load());
        QMap<char, QPointer<QThread>> owners;
        owners['C'] = app.observed.load();
        owners['M'] = d->m_updateWorker->thread();
#if defined(HISTORICAL_RASTER) || defined(INTEGRATED_HEAD)
        owners['R'] = rasterOwner(d);
#endif
        QSet<QThread *> distinct;
        for (const auto &p : std::as_const(owners)) {
            QVERIFY(p && p != qApp->thread());
            QTRY_VERIFY(p->isRunning());
            distinct.insert(p.data());
        }
        QCOMPARE(distinct.size(), owners.size());

        int ready = 0, beats = 0;
        bool premature = false;
        const bool negative = QByteArrayView(QTest::currentDataTag()) == "negative";
        bool injecting = false;
        int detected = 0;
        Window window;
        window.ctl = ctl.get();
        window.resize(480, 320);
        window.show();
        QTRY_VERIFY(window.isVisible());

        QMap<char, Barrier> tails;
        for (char id : order) {
            const auto g = std::make_shared<Gate>();
            tails.insert(id, g);
            holdTail(owners[id], g);
        }
        auto poolGate = std::make_shared<Gate>();
        auto *pool = QThreadPool::globalInstance();
        const int limit = pool->maxThreadCount();
        const auto cleanup = qScopeGuard([&] {
            poolGate->resume.release();
            pool->setMaxThreadCount(limit);
            for (const auto &g : std::as_const(tails))
                g->resume.release();
        });
#if !defined(HISTORICAL_RASTER)
        pool->setMaxThreadCount(1);
        pool->start([poolGate] { poolGate->hold(); });
        QTRY_VERIFY(poolGate->entered.load());
#endif
        connect(ctl.get(), &ApplicationController::readyToQuit, &window, [&] {
            const bool outstanding =
                std::any_of(owners.cbegin(), owners.cend(), [](const auto &p) { return !p.isNull(); });
            if (injecting && outstanding) {
                ++detected;
                return;
            }
            premature |= outstanding;
            ++ready;
            // Sample ownership synchronously. A historical controller may
            // signal inside closeEvent, where recursive close() is ignored.
            window.approved = true;
            QTimer::singleShot(0, &window, [&window] { window.close(); });
        });
        window.close();
        ctl->shutdown();
        for (const auto &g : std::as_const(tails))
            QTRY_VERIFY_WITH_TIMEOUT(g->entered.load(), 2000);

        QTimer heartbeat;
        connect(&heartbeat, &QTimer::timeout, &window, [&] { ++beats; });
        heartbeat.start(10);
        QTRY_VERIFY_WITH_TIMEOUT(beats >= 5, 750);
#if defined(HISTORICAL_RASTER)
        // Negative control. The reference accepts !isRunning() even though
        // worker-owned deletion is held. Its motion thread is still running.
        QTRY_COMPARE_WITH_TIMEOUT(ready, 1, 2000);
        QVERIFY(premature);
        QVERIFY(service->isStopped());
        QTRY_VERIFY_WITH_TIMEOUT(!window.isVisible(), 1000);
        QVERIFY(owners['M']->isRunning());
        QVERIFY(!tails['R']->done && !tails['R']->expired);
        qInfo() << "JOIN reference early_ready=1 raster_cleanup_pending=1 motion_running=1";
        tails['R']->resume.release();
        QTRY_VERIFY(tails['R']->done.load());
        QVERIFY(!tails['R']->expired);
#else
        QCOMPARE(ready, 0);
        QVERIFY(window.isVisible());
        if (destroy) {
            ctl.reset();
            QVERIFY(!gui);
            window.ctl = nullptr;
            window.approved = true;
            window.close();
        }
        int remaining = order.size();
        for (char id : order) {
            const auto &g = tails[id];
            QVERIFY(owners[id] && !g->done);
            if (negative && remaining == 1) {
                // Explicit QA fault. Run the same synchronous owner predicate
                // on the real signal while the final native tail is held.
                QCOMPARE(ready, 0);
                QVERIFY(!premature && window.isVisible());
                injecting = true;
                emit ctl->readyToQuit();
                injecting = false;
                QCOMPARE(detected, 1);
                QCOMPARE(ready, 0);
                QVERIFY(window.isVisible() && !g->done && !g->expired);
            }
            g->resume.release();
            QTRY_VERIFY_WITH_TIMEOUT(owners[id].isNull(), 2000);
            QVERIFY(g->done && !g->expired);
            --remaining;
            if (remaining || destroy) {
                QCOMPARE(ready, 0);
                QCOMPARE(window.isVisible(), !destroy);
            }
        }
        if (!destroy) {
            QTRY_COMPARE_WITH_TIMEOUT(ready, 1, 1000);
            QVERIFY(!premature && service->isStopped() && d->isMotionWorkerStopped());
            QTRY_VERIFY_WITH_TIMEOUT(!window.isVisible(), 1000);
            ctl->shutdown();
        }
        QTest::qWait(80);
        QCOMPARE(ready, int(!destroy));
        QVERIFY(!poolGate->done && !poolGate->expired);
        QCOMPARE(detected, int(negative));
        qInfo().nospace() << "JOIN order=" << order << " owners=" << owners.size() << " destroy=" << int(destroy)
                          << " premature=" << int(premature) << " ready=" << ready << " beats=" << beats
                          << " injected=" << int(negative) << " detected=" << detected;
#endif
    }

#if defined(HISTORICAL_RASTER)
    void heldPaintDuringDirectDestruction() {
        auto gate = std::make_shared<Gate>();
        std::unique_ptr<DanmakuController> d(new DanmakuController(nullptr, [gate] { gate->hold(500); }));
        d->appendComments(stimulus(), 0);
        QTRY_VERIFY(gate->entered.load());
        QVERIFY(!gate->done);
        auto callback = std::make_shared<std::atomic<bool>>(false);
        QTimer::singleShot(0, this, [gate, callback] {
            *callback = true;
            gate->resume.release();
        });
        d.reset();
        QVERIFY(!callback->load());
        QVERIFY(gate->done && gate->expired);
        QTRY_VERIFY(callback->load());
        qInfo() << "JOIN reference direct_destroy_waited_for_paint_watchdog=1";
    }
#endif
};

int main(int argc, char **argv) {
    ProbeApp app(argc, argv);
    app.setQuitOnLastWindowClosed(false);
    DanmakuRasterHandoffTest test;
    return QTest::qExec(&test, argc, argv);
}
#include "gates.moc"
