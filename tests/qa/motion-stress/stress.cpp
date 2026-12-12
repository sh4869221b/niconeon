#include "app/ApplicationController.hpp"
#include "danmaku/DanmakuUpdateWorker.hpp"

#include <QCloseEvent>
#include <QDateTime>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QPointer>
#include <QScopeGuard>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QThreadPool>
#include <QWindow>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <future>
#include <memory>
#include <windows.h>

#include <psapi.h>

using namespace niconeon;
namespace {
using namespace std::chrono_literals;
constexpr int boundary = 4608;
constexpr int arm = MOTION_ARM;
constexpr int rounds = 32;

struct Gate {
    std::atomic<QThread *> holder{nullptr};
    std::atomic<bool> entered{false}, expired{false}, released{false};
    std::promise<void> resume;
    void hold() {
        holder = QThread::currentThread();
        entered = true;
        expired = resume.get_future().wait_for(10s) != std::future_status::ready;
    }
    void release() {
        if (!released.exchange(true))
            resume.set_value();
    }
};

class ProbeApp final : public QGuiApplication {
  public:
    using QGuiApplication::QGuiApplication;
    std::atomic<std::shared_ptr<Gate>> comment;
    bool notify(QObject *receiver, QEvent *event) override {
        if (event->type() == QEvent::MetaCall && comment.load() &&
            QByteArrayView(receiver->metaObject()->className()).endsWith("CommentWorker")) {
            if (auto g = comment.exchange(nullptr))
                g->hold();
        }
        return QGuiApplication::notify(receiver, event);
    }
};

class CloseProbeWindow final : public QWindow {
  public:
    ApplicationController *controller = nullptr;
    bool approved = false;
    void closeEvent(QCloseEvent *e) override {
        if (approved) {
            e->accept();
            return;
        }
        e->ignore();
        controller->shutdown();
    }
};

struct Samples {
    QList<qint64> us;
    template <class F> void timed(F f) {
        QElapsedTimer timer;
        timer.start();
        f();
        us.append(timer.nsecsElapsed() / 1000);
    }
    void report(const char *operation) {
        std::sort(us.begin(), us.end());
        const auto n = us.size();
        if (n)
            qInfo().nospace() << "STRESS arm=" << arm << " op=" << operation << " n=" << n << " median_us=" << us[n / 2]
                              << " p95_us=" << us[(n * 95 + 99) / 100 - 1] << " max_us=" << us.back() << " over_16667="
                              << std::count_if(us.cbegin(), us.cend(), [](qint64 v) { return v > 16667; });
    }
};

struct Footprint {
    quint64 peakPrivate = 0, peakWorking = 0, lastPrivate = 0;
    void sample() {
        PROCESS_MEMORY_COUNTERS_EX counters{};
        counters.cb = sizeof(counters);
        if (!GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&counters),
                                  sizeof(counters)))
            qFatal("GetProcessMemoryInfo failed");
        lastPrivate = counters.PrivateUsage;
        peakPrivate = std::max(peakPrivate, lastPrivate);
        peakWorking = std::max<quint64>(peakWorking, counters.PeakWorkingSetSize);
    }
};

QVariantList rows(int first, int count) {
    QVariantList result;
    for (int i = first; i < first + count; ++i)
        result.append(
            QVariantMap{{"comment_id", QString::number(i)}, {"user_id", "one"}, {"text", "single"}, {"at_ms", 0}});
    return result;
}

bool marker(QObject *worker) {
    auto done = std::make_shared<std::promise<void>>();
    auto ready = done->get_future();
    return QMetaObject::invokeMethod(
               worker, [done] { done->set_value(); }, Qt::QueuedConnection) &&
           ready.wait_for(5s) == std::future_status::ready;
}

struct PoolHold {
    QThreadPool *pool = QThreadPool::globalInstance();
    int limit = pool->maxThreadCount();
    std::shared_ptr<Gate> gate = std::make_shared<Gate>();
    void start() {
        pool->setMaxThreadCount(1);
        pool->start([g = gate] { g->hold(); });
    }
    ~PoolHold() {
        gate->release();
        pool->setMaxThreadCount(limit);
    }
};
} // namespace

// Both production trees already grant this test class access. No header rewriting.
class DanmakuRasterHandoffTest final : public QObject {
    Q_OBJECT
    QTemporaryDir settings;
    static void setup(DanmakuController &c) {
        c.m_frameTimer.stop();
        c.setViewportSize(1920, 1080);
        c.setPlaybackPaused(false);
        c.setGlyphWarmupEnabled(false);
    }
    static void tick(DanmakuController &c) {
        c.m_lastTickMs = QDateTime::currentMSecsSinceEpoch() - 16;
        c.onFrame();
    }
    static void deliver(DanmakuController &c) {
        QCoreApplication::sendPostedEvents(&c, QEvent::MetaCall);
    }
    static bool identity(DanmakuController &c, int first, int count, int extra = -1) {
        const auto snapshot = c.renderSnapshot();
        if (snapshot->instances.size() != count + (extra >= 0) || c.activeItemCount() != snapshot->instances.size())
            return false;
        QSet<QString> ids;
        for (const auto &item : snapshot->instances)
            ids.insert(item.commentId);
        if (ids.size() != snapshot->instances.size() || (extra >= 0 && !ids.contains(QString::number(extra))))
            return false;
        for (int i = first; i < first + count; ++i)
            if (!ids.contains(QString::number(i)))
                return false;
        return true;
    }
    static void retire(DanmakuController &c) {
#if MOTION_ARM
        c.stopMotionWorker();
        QTRY_VERIFY_WITH_TIMEOUT(c.isMotionWorkerStopped(), 3000);
#else
        Q_UNUSED(c)
#endif
    }

  private slots:
    void initTestCase() {
        QVERIFY(settings.isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
        QCoreApplication::setOrganizationName("MotionQA");
        QCoreApplication::setApplicationName("Stress");
        QVERIFY(QGuiApplication::platformName() == QStringLiteral("windows"));
        qputenv("NICONEON_DANMAKU_WORKER", "on");
    }

    void close_data() {
        QTest::addColumn<int>("hold");
        QTest::newRow("motion-held") << 0;
        QTest::newRow("comment-held") << 1;
        QTest::newRow("pool-occupied") << 2;
    }

    void close() {
        QFETCH(int, hold);
        ServiceOptions options;
        options.memoryStore = true;
        ApplicationController control(options);
        auto *service = control.findChild<CommentService *>();
        auto *motion = control.danmaku();
        QVERIFY(service && motion->m_updateWorker);
        QPointer<QThread> owner = motion->m_updateWorker->thread();
        QPointer<DanmakuUpdateWorker> worker = motion->m_updateWorker;
        motion->m_frameTimer.stop();
        CloseProbeWindow window;
        window.controller = &control;
        window.resize(480, 320);
        window.show();
        QTRY_VERIFY(window.isVisible());
        QVERIFY(marker(worker.data()));
        PoolHold pool;
        auto gate = hold == 2 ? pool.gate : std::make_shared<Gate>();
        auto &app = *static_cast<ProbeApp *>(qApp);
        auto release = qScopeGuard([&] {
            gate->release();
            app.comment.store(nullptr);
        });
        if (hold == 0) {
            QVERIFY(QMetaObject::invokeMethod(worker.data(), [gate] { gate->hold(); }, Qt::QueuedConnection));
        } else if (hold == 1)
            app.comment.store(gate);
        else
            pool.start();
        if (hold != 1)
            QTRY_VERIFY(gate->entered.load());

        bool joined = false;
        int ready = 0;
        connect(&control, &ApplicationController::readyToQuit, &window, [&] {
            ++ready;
            joined = service->isStopped() && owner.isNull() && worker.isNull();
            window.approved = true;
            window.close();
        });
        QElapsedTimer elapsed;
        elapsed.start();
        window.close();
        control.shutdown();
        QTRY_VERIFY(gate->entered.load());
        if (hold == 0)
            QTRY_VERIFY(service->isStopped());
        if (hold != 0 && arm)
            QTRY_VERIFY(worker.isNull());
        if (hold == 1 && arm)
            QTRY_VERIFY(owner.isNull());
        if (hold == 2 && arm == 2)
            QTRY_COMPARE_WITH_TIMEOUT(ready, 1, 1500);
        int beats = 0;
        QTimer heartbeat;
        connect(&heartbeat, &QTimer::timeout, &window, [&] { ++beats; });
        heartbeat.start(10);
        QTest::qWait(350);
        const int before = ready;
        const bool visible = window.isVisible();
        const bool ownerPending = bool(owner);
        const bool servicePending = !service->isStopped();
        const auto heldMs = elapsed.elapsed();
        QVERIFY(beats >= 3);
        QVERIFY(!gate->expired);
        gate->release();
        QTRY_VERIFY_WITH_TIMEOUT(ready >= 1, 3000);
        QTRY_VERIFY(!window.isVisible());
        QTest::qWait(20);
        // Main can synchronously see isStopped() and later relay the queued
        // service signal. Pin that ordering separately below. Both candidates
        // require a single notification in every case.
        if (arm)
            QCOMPARE(ready, 1);
        else
            QVERIFY(ready == 1 || ready == 2);
        qInfo().nospace() << "STRESS arm=" << arm << " hold=" << hold << " before_release=" << before
                          << " visible=" << int(visible) << " owner_pending=" << int(ownerPending)
                          << " service_pending=" << int(servicePending) << " both_joined_at_quit=" << int(joined)
                          << " ready_count=" << ready << " held_ms=" << heldMs << " beats=" << beats;
        const bool expected = arm ? (hold == 2 && arm == 2) : hold != 1;
        QCOMPARE(before > 0, expected);
        if (arm)
            QCOMPARE(before, int(expected));
        QCOMPARE(visible, !expected);
        QCOMPARE(joined, bool(arm));
        if (arm == 1 && hold == 2)
            QVERIFY(ownerPending && servicePending);
    }

    void synchronousStopBeforeQueuedRelay() {
        ServiceOptions options;
        options.memoryStore = true;
        ApplicationController control(options);
        auto *service = control.findChild<CommentService *>();
        QVERIFY(service);
        control.danmaku()->m_frameTimer.stop();
        auto &app = *static_cast<ProbeApp *>(qApp);
        auto gate = std::make_shared<Gate>();
        auto cleanup = qScopeGuard([&] {
            gate->release();
            app.comment.store(nullptr);
        });
        QSignalSpy ready(&control, &ApplicationController::readyToQuit);
        app.comment.store(gate);
        service->shutdown();
        QTRY_VERIFY(gate->entered.load());
        QPointer<QThread> owner = gate->holder.load();
        QVERIFY(owner);
        gate->release();
        // Test-only barrier: withhold GUI delivery of the queued finished signal
        // until the comment thread has reached the finished state.
        QElapsedTimer deadline;
        deadline.start();
        while (!owner->isFinished() && deadline.elapsed() < 3000)
            QThread::msleep(1);
        QVERIFY(owner->isFinished());
        QVERIFY(!gate->expired);
        QCOMPARE(ready.size(), 0);
        control.shutdown();
        control.shutdown();
        const int immediate = ready.size();
        QCOMPARE(immediate, arm ? 0 : 1);
        QTRY_COMPARE_WITH_TIMEOUT(ready.size(), arm ? 1 : 2, 3000);
        QTest::qWait(20);
        QCOMPARE(ready.size(), arm ? 1 : 2);
        QCOMPARE(owner.isNull(), bool(arm));
        qInfo().nospace() << "STRESS arm=" << arm << " sync_ready=" << immediate << " final_ready=" << ready.size();
    }

    void relayAfterControllerDestruction() {
        auto &app = *static_cast<ProbeApp *>(qApp);
        Q_UNUSED(app)
        PoolHold pool;
        pool.start();
        QTRY_VERIFY(pool.gate->entered.load());
        QList<QPointer<QThread>> owners;
        QList<QPointer<DanmakuUpdateWorker>> workers;
        int callbacks = 0;
        QObject receiver;
        for (int i = 0; i < 8; ++i) {
            auto c = std::make_unique<DanmakuController>();
            setup(*c);
            QPointer<DanmakuController> gui = c.get();
            c->appendComments(rows(i, 1), 0);
            c->scheduleWorkerFrame(16, 0);
            QVERIFY(marker(c->m_updateWorker));
            QVERIFY(c->m_workerBusy);
            owners.append(QPointer<QThread>(c->m_updateWorker->thread()));
            workers.append(QPointer<DanmakuUpdateWorker>(c->m_updateWorker));
            connect(c.get(), &DanmakuController::renderSnapshotChanged, &receiver, [&] { ++callbacks; });
            c.reset();
            QVERIFY(!gui);
        }
        const auto pending = [](const auto &list) {
            return std::count_if(list.cbegin(), list.cend(), [](const auto &p) { return !p.isNull(); });
        };
        QTRY_COMPARE_WITH_TIMEOUT(pending(workers), 0, 3000);
        if (arm == 2)
            QTRY_COMPARE_WITH_TIMEOUT(pending(owners), 0, 1500);
        QTest::qWait(200);
        const auto blocked = pending(owners);
        pool.gate->release();
        QTRY_COMPARE_WITH_TIMEOUT(pending(owners), 0, 3000);
        QVERIFY(!pool.gate->expired);
        QCOMPARE(callbacks, 0);
        qInfo().nospace() << "STRESS arm=" << arm << " destroyed_controllers=8 pending_owners=" << blocked
                          << " residual_owners=" << pending(owners) << " late_callbacks=" << callbacks;
        QCOMPARE(blocked, arm == 1 ? 8 : 0);
    }

#if MOTION_ARM
    void controllerGoneBeforeBothRelays() {
        ServiceOptions options;
        options.memoryStore = true;
        auto control = std::make_unique<ApplicationController>(options);
        QPointer<ApplicationController> ctl = control.get();
        QPointer<CommentService> service = ctl->findChild<CommentService *>();
        QPointer<DanmakuController> motion = ctl->danmaku();
        QVERIFY(service && motion && motion->m_updateWorker);
        setup(*motion);
        QPointer<QThread> motionOwner = motion->m_updateWorker->thread();
        QPointer<DanmakuUpdateWorker> worker = motion->m_updateWorker;
        motion->appendComments(rows(1, 1), 0);
        auto a = std::make_shared<Gate>(), b = std::make_shared<Gate>();
        auto &app = *static_cast<ProbeApp *>(qApp);
        const auto cleanup = qScopeGuard([&] {
            a->release();
            b->release();
            app.comment.store(nullptr);
        });
        QVERIFY(QMetaObject::invokeMethod(worker.data(), [a] { a->hold(); }, Qt::QueuedConnection));
        QTRY_VERIFY(a->entered.load());
        motion->scheduleWorkerFrame(16, 0);
        QVERIFY(motion->m_workerBusy);
        QObject receiver;
        int relayed = 0;
        connect(motion.data(), &DanmakuController::renderSnapshotChanged, &receiver, [&] { ++relayed; });
        connect(motion.data(), &DanmakuController::motionWorkerStopped, &receiver, [&] { ++relayed; });
        connect(service.data(), &CommentService::stopped, &receiver, [&] { ++relayed; });
        connect(ctl.data(), &ApplicationController::readyToQuit, &receiver, [&] { ++relayed; });
        app.comment.store(b);
        ctl->shutdown();
        QTRY_VERIFY(b->entered.load());
        QPointer<QThread> serviceOwner = b->holder.load();
        QVERIFY(serviceOwner && serviceOwner != motionOwner);
        QElapsedTimer elapsed;
        elapsed.start();
        control.reset();
        auto destroyUs = elapsed.nsecsElapsed() / 1000;
        QVERIFY(!ctl && !motion && !service && worker && serviceOwner && motionOwner);
        QVERIFY(!a->expired && !b->expired);
        a->release();
        QTRY_VERIFY(!worker && !motionOwner);
        QVERIFY(serviceOwner);
        b->release();
        QTRY_VERIFY(!serviceOwner);
        QVERIFY(!a->expired && !b->expired);
        QCOMPARE(relayed, 0);
        qInfo().nospace() << "STRESS arm=" << arm << " destroyed_while_held=2 destroy_us=" << destroyUs
                          << " late_relays=" << relayed;
    }
#endif

    void crossings() {
        DanmakuController c;
        setup(c);
        c.appendComments(rows(0, boundary), 0);
        Samples fallback, backUnder, reseed, commit, admit;
        Footprint mem;
        mem.sample();
        const auto initial = mem.lastPrivate;
        auto maxSlots = c.m_items.size();
        qsizetype warmBytes = 0, peakBytes = 0;
        int advanced = 0;
        int measured = 0;
        for (int i = 0; i < rounds; ++i) {
            c.scheduleWorkerFrame(16, 0);
            QVERIFY(marker(c.m_updateWorker));
            QVERIFY(c.m_workerBusy);
            const auto x = c.m_items.first().x;
            const auto extra = rows(100000 + i, 1);
            admit.timed([&] { c.appendComments(extra, 0); });
            maxSlots = std::max(maxSlots, c.m_items.size());
            QVERIFY(identity(c, 0, boundary, 100000 + i));
            for (int f = 0; f < 4; ++f) {
                const auto retained = c.renderSnapshot();
                const auto old = c.m_items.first().x;
                fallback.timed([&] { tick(c); });
                advanced += int(c.m_items.first().x < old);
                ++measured;
                QCOMPARE(retained->instances.size(), boundary + 1);
            }
            QVERIFY(identity(c, 0, boundary, 100000 + i));
            const auto bytes = c.m_items.capacity() * qsizetype(sizeof(DanmakuController::Item)) +
                               c.m_freeRows.capacity() * qsizetype(sizeof(int)) +
                               c.m_renderCache.capacity() * qsizetype(sizeof(DanmakuRenderInstance)) +
                               (c.m_renderRows.capacity() + c.m_rowToRenderIndex.capacity()) * qsizetype(sizeof(int));
            if (i == 3)
                warmBytes = bytes;
            peakBytes = std::max(peakBytes, bytes);
            mem.sample();
            // Retire exactly the explicitly admitted extra row while the old ACK is still held.
            c.releaseRowsDescending({boundary});
            c.flushPendingDiffs(true);
            backUnder.timed([&] { tick(c); });
            const auto beforeAck = c.m_items.first().x;
            deliver(c);
            QVERIFY(!c.m_workerBusy);
            if (arm) {
                QVERIFY(beforeAck < x);
                QCOMPARE(c.m_items.first().x, beforeAck);
            }
            reseed.timed([&] { tick(c); });
            QVERIFY(marker(c.m_updateWorker));
            commit.timed([&] { deliver(c); });
            QVERIFY(!c.m_workerBusy);
            QVERIFY(c.m_items.first().x < beforeAck);
            QVERIFY(identity(c, 0, boundary));
            QCoreApplication::processEvents();
        }
        mem.sample();
        QCOMPARE(maxSlots, boundary + 1);
        QCOMPARE(advanced, arm ? measured : 0);
        QCOMPARE(peakBytes, warmBytes);
        qInfo().nospace() << "STRESS arm=" << arm << " crossings=" << rounds << " max_slots=" << maxSlots
                          << " advanced=" << advanced << " measured=" << measured
                          << " gui_vector_bytes_peak=" << peakBytes << " private_start=" << initial
                          << " private_peak=" << mem.peakPrivate << " private_end=" << mem.lastPrivate
                          << " process_peak_ws=" << mem.peakWorking;
#if MOTION_ARM
        QCOMPARE(c.m_motion.stale, quint64(rounds));
        QCOMPARE(c.m_motion.fallbackFrames, quint64(rounds * 5));
        QVERIFY(c.m_motion.requestPeakBytes <= DanmakuMotionMailbox::maxPayloadBytes);
        QVERIFY(c.m_motion.replyPeakBytes <= DanmakuMotionMailbox::maxPayloadBytes);
        qInfo().nospace() << "STRESS arm=" << arm << " stale=" << c.m_motion.stale
                          << " local_frames=" << c.m_motion.fallbackFrames
                          << " request_bytes=" << c.m_motion.requestPeakBytes
                          << " reply_bytes=" << c.m_motion.replyPeakBytes;
#endif
        admit.report("admit_one");
        fallback.report("at_4609_held");
        backUnder.report("at_4608_held");
        reseed.report("at_4608_reseed");
        commit.report("at_4608_gui_ack");
        // Stop before the outstanding ACK reaches the GUI while the visible set contains 4,609 rows.
        c.scheduleWorkerFrame(16, 0);
        QVERIFY(marker(c.m_updateWorker));
        c.appendComments(rows(50000, 1), 0);
        tick(c);
        const auto x = c.m_items.first().x;
        retire(c);
#if MOTION_ARM
        deliver(c);
        QCOMPARE(c.m_items.first().x, x);
        QVERIFY(identity(c, 0, boundary, 50000));
#else
        Q_UNUSED(x)
#endif
    }

    void churn() {
        DanmakuController c;
        setup(c);
        Samples seek, chunk, resize, resetSubmit, resetAck, compact, sparseTick, denseTick;
        Footprint mem;
        c.appendComments(rows(0, boundary), 0);
        int resets = 0;
        for (int cycle = 1; cycle <= 8; ++cycle) {
            c.scheduleWorkerFrame(16, 0);
            QVERIFY(marker(c.m_updateWorker));
            const int first = cycle * 10000;
            seek.timed([&] { c.resetForSeek(); });
            for (int j = 0; j < boundary; j += 64) {
                auto batch = rows(first + j, 64);
                chunk.timed([&] { c.appendComments(batch, 0); });
            }
            for (int j = 0; j < 4; ++j)
                resize.timed([&] { c.setViewportSize(1920, j % 2 ? 1080 : 1120); });
            const auto initial = c.m_items.first().x;
            deliver(c);
            QCOMPARE(c.m_items.first().x, initial);
            QVERIFY(identity(c, first, boundary));
#if MOTION_ARM
            QVERIFY(c.m_motion.replace);
            QVERIFY(c.m_motion.edits.isEmpty());
#endif
            resetSubmit.timed([&] { tick(c); });
            ++resets;
            QVERIFY(marker(c.m_updateWorker));
            resetAck.timed([&] { deliver(c); });
            QCOMPARE(c.m_items.first().x < initial, bool(arm));
            QVERIFY(identity(c, first, boundary));
            mem.sample();
        }
        seek.report("seek_clear");
        chunk.report("admit_64");
        resize.report("resize_with_old_ack");
        resetSubmit.report("seek_first_submit");
        resetAck.report("seek_first_ack");

        c.resetForSeek();
        constexpr int high = 4 * boundary;
        c.appendComments(rows(0, high), 0);
        mem.sample();
        auto timedMotion = [&](const char *op, int active) {
            Samples gui, ack, roundTrip;
            QVERIFY(marker(c.m_updateWorker));
            QVERIFY(identity(c, 0, active));
            for (int i = 0; i < 32; ++i) {
                const auto retained = c.renderSnapshot();
                const auto x = c.m_items[1].x;
                QElapsedTimer total;
                total.start();
                gui.timed([&] { tick(c); });
                if (!arm) {
                    QVERIFY(marker(c.m_updateWorker));
                    ack.timed([&] { deliver(c); });
                }
                roundTrip.us.push_back(total.nsecsElapsed() / 1000);
                QVERIFY(c.m_items[1].x < x);
                QCOMPARE(retained->instances.size(), active);
                QVERIFY(identity(c, 0, active));
                mem.sample();
            }
            gui.report(op);
            if (!arm)
                ack.report(active == high ? "worker_18432_ack" : "worker_4609_sparse_ack");
            roundTrip.report(active == high ? "total_18432" : "total_4609_sparse");
        };
        timedMotion("at_18432", high);
        // An active drag defers compaction. Pin a live row while the tail retires.
        QVERIFY(c.beginDragInternal(0, 0, 0, false));
        QVector<int> expired;
        for (int row = boundary + 1; row < high; ++row)
            expired.append(row);
        c.releaseRowsDescending(expired);
        c.flushPendingDiffs(true);
        timedMotion("at_4609_sparse", boundary + 1);
        c.releaseRowsDescending({boundary});
        QVERIFY(!c.maybeCompactRows());
        c.flushPendingDiffs(true);
        QVERIFY(identity(c, 0, boundary));
        const auto highSlots = c.m_items.size();
        const auto highCapacity = c.m_items.capacity();
        QCOMPARE(highSlots, high);
        auto repeat = [&](Samples &sample, int slotsCount) {
            for (int i = 0; i < 12; ++i) {
                c.setViewportSize(1920, i % 2 ? 1080 : 1120);
                QCOMPARE(c.m_items.size(), slotsCount);
#if MOTION_ARM
                QVERIFY(c.m_motion.replace);
#endif
                sample.timed([&] { tick(c); });
                QVERIFY(marker(c.m_updateWorker));
                deliver(c);
                QVERIFY(identity(c, 0, boundary));
                mem.sample();
            }
        };
        repeat(sparseTick, high);
        c.cancelActiveDrag();
        bool compacted = false;
        compact.timed([&] {
            compacted = c.maybeCompactRows();
            c.flushPendingDiffs(true);
        });
        QVERIFY(compacted);
        QCOMPARE(c.m_items.size(), boundary);
        repeat(denseTick, boundary);
        sparseTick.report("sparse_reset_submit");
        denseTick.report("compact_reset_submit");
        compact.report("compact_rebuild");
        qInfo().nospace() << "STRESS arm=" << arm << " seek_rebinds=" << resets << " resize_events=" << resize.us.size()
                          << " high_slots=" << highSlots << " high_capacity=" << highCapacity
                          << " compact_slots=" << c.m_items.size() << " compact_capacity=" << c.m_items.capacity()
                          << " private_peak=" << mem.peakPrivate << " process_peak_ws=" << mem.peakWorking;
        retire(c);
    }
};

int main(int argc, char **argv) {
    ProbeApp app(argc, argv);
    app.setQuitOnLastWindowClosed(false);
    DanmakuRasterHandoffTest test;
    return QTest::qExec(&test, argc, argv);
}
#include "stress.moc"
