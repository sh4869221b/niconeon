#include "danmaku/DanmakuUpdateWorker.hpp"

#include <QCoreApplication>
#include <QSemaphore>
#include <QSignalSpy>
#include <QTest>
#include <QThread>

#include <algorithm>
#include <array>
#include <atomic>
#include <bitset>
#include <limits>
#include <memory>
#include <optional>
#include <utility>

namespace {
constexpr int rowCapacity = 8;
constexpr int maxElapsedMs = 200;
constexpr int barrierTimeoutMs = 5000;

struct Barrier {
    QSemaphore arrived;
    QSemaphore proceed;
    std::atomic<bool> timedOut = false;

    void hold() {
        arrived.release();
        timedOut = !proceed.tryAcquire(1, barrierTimeoutMs);
    }
};

struct WorkerAudit {
    QSemaphore replyPosted;
    std::atomic<int> started = 0;
    std::atomic<int> queuedReplies = 0;
    std::atomic<int> suppressedReplies = 0;
    std::atomic<bool> destroyedOnOwner = false;
};

class MidpassWorker final : public DanmakuUpdateWorker {
  public:
    MidpassWorker(Barrier &barrier, std::atomic<int> &rowsVisited) : m_barrier(barrier), m_rowsVisited(rowsVisited) {}

  protected:
    void positionBlockFinished(int processedRows, int totalRows) override {
        if (totalRows <= PositionBlockRows)
            return;
        m_rowsVisited = processedRows;
        if (processedRows == PositionBlockRows)
            m_barrier.hold();
    }

  private:
    Barrier &m_barrier;
    std::atomic<int> &m_rowsVisited;
};

struct MidpassHarness {
    explicit MidpassHarness(DanmakuSimdMode mode) {
        worker = new MidpassWorker(barrier, rowsVisited);
        worker->setSimdMode(mode);
        worker->moveToThread(&thread);
        QObject::connect(&thread, &QThread::finished, worker, &QObject::deleteLater);
        QObject::connect(
            worker, &QObject::destroyed, &thread, [this] { destroyedOnOwner = QThread::currentThread() == &thread; },
            Qt::DirectConnection);
        thread.start();
    }

    ~MidpassHarness() {
        stop();
        barrier.proceed.release();
        if (!thread.wait(barrierTimeoutMs * 2))
            qFatal("Midpass simulation test worker failed to stop");
    }

    bool submit(DanmakuWorkerSyncBatchPtr batch, qint64 seq) {
        auto frame = DanmakuWorkerFramePtr::create();
        frame->seq = seq;
        frame->epoch = control->epoch.load();
        frame->elapsedMs = 100;
        frame->viewportHeight = 100;
        frame->itemHeight = 10;
        return QMetaObject::invokeMethod(
            worker,
            [worker = worker, control = control, batch = std::move(batch), frame = std::move(frame)]() mutable {
                worker->processBoundedFrame(std::move(batch), std::move(frame), *control);
            },
            Qt::QueuedConnection);
    }

    void stop() {
        control->stopping = true;
        thread.requestInterruption();
        thread.quit();
    }

    Barrier barrier;
    std::atomic<int> rowsVisited = 0;
    std::atomic<bool> destroyedOnOwner = false;
    std::shared_ptr<DanmakuWorkerControl> control = std::make_shared<DanmakuWorkerControl>();
    QThread thread;
    MidpassWorker *worker = nullptr;
};

// Uses the existing simulation and culling code in its actual QThread. The
// barrier stops publication after computation, including real worker-side culls.
class PrototypeWorker final : public DanmakuUpdateWorker {
    Q_OBJECT

  public:
    explicit PrototypeWorker(std::shared_ptr<WorkerAudit> audit) : m_audit(std::move(audit)) {
        connect(this, &DanmakuUpdateWorker::frameProcessed, this, &PrototypeWorker::publish, Qt::DirectConnection);
    }

    void dispatch(DanmakuWorkerSyncBatchPtr batch, DanmakuWorkerFramePtr frame, std::shared_ptr<Barrier> beforeReply) {
        if (thread()->isInterruptionRequested())
            return;
        ++m_audit->started;
        m_beforeReply = std::move(beforeReply);
        syncState(std::move(batch));
        processFrame(std::move(frame));
    }

  signals:
    void reply(DanmakuWorkerFramePtr frame);

  private:
    void publish(DanmakuWorkerFramePtr frame) {
        if (auto barrier = std::exchange(m_beforeReply, {}))
            barrier->hold();
        if (thread()->isInterruptionRequested()) {
            ++m_audit->suppressedReplies;
            return;
        }
        ++m_audit->queuedReplies;
        emit reply(std::move(frame));
        m_audit->replyPosted.release();
    }

    std::shared_ptr<WorkerAudit> m_audit;
    std::shared_ptr<Barrier> m_beforeReply;
};

// Test-only GUI endpoint. Row numbers are a fixed pool, so canonical state,
// pending edits, each delivered batch, and each reply have a fixed row bound.
class Mailbox final : public QObject {
    Q_OBJECT

  public:
    Mailbox() {
        m_worker = new PrototypeWorker(audit);
        m_worker->moveToThread(&m_thread);
        connect(&m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
        connect(
            m_worker, &QObject::destroyed, this,
            [audit = audit, owner = &m_thread] { audit->destroyedOnOwner = QThread::currentThread() == owner; },
            Qt::DirectConnection);
        connect(&m_thread, &QThread::finished, this, &Mailbox::finished, Qt::QueuedConnection);
        connect(m_worker, &PrototypeWorker::reply, this, &Mailbox::ack, Qt::QueuedConnection);
        m_thread.start();
    }

    ~Mailbox() override {
        stopAsync();
        // Test cleanup only. The exercised stopAsync never waits for a worker.
        if (!m_thread.wait(barrierTimeoutMs * 2))
            qFatal("Simulation mailbox test worker failed to stop");
    }

    bool upsert(const DanmakuWorkerRowState &state) {
        if (!writable(state.row))
            return false;
        auto &slot = m_rows[state.row];
        slot.state = state;
        slot.editedAt = ++m_edit;
        m_dirty.set(state.row);
        return true;
    }

    bool remove(int row) {
        if (!writable(row))
            return false;
        m_rows[row] = {std::nullopt, ++m_edit};
        m_dirty.set(row);
        m_removeFirst.set(row);
        return true;
    }

    void reset() {
        if (m_closed)
            return;
        ++m_generation;
        m_rows = {};
        m_dirty.reset();
        m_removeFirst.reset();
        m_needsReset = true;
        m_elapsedMs = 0;
    }

    // One queued/running/replying job until the exact ACK. Skipped ticks retain
    // only saturated elapsed time, and edited row payloads stay in GUI storage.
    QWeakPointer<DanmakuWorkerFrame> tick(int elapsedMs, std::shared_ptr<Barrier> beforeReply = {}) {
        if (m_closed || elapsedMs <= 0)
            return {};
        m_elapsedMs += std::min(elapsedMs, maxElapsedMs - m_elapsedMs);
        if (m_ticket)
            return {};

        auto batch = DanmakuWorkerSyncBatchPtr::create();
        batch->fullReset = m_needsReset;
        batch->upsertRows.reserve(rowCapacity);
        batch->removeRows.reserve(rowCapacity);
        for (int row = 0; row < rowCapacity; ++row) {
            if (!m_needsReset && m_removeFirst.test(row))
                batch->removeRows.push_back(row);
            const auto &state = m_rows[row].state;
            if (state && (m_needsReset || m_dirty.test(row)))
                batch->upsertRows.push_back(*state);
        }

        auto frame = DanmakuWorkerFramePtr::create();
        frame->seq = ++m_seq;
        frame->elapsedMs = m_elapsedMs;
        frame->viewportHeight = 100;
        frame->itemHeight = 10;
        const auto weakFrame = frame.toWeakRef();
        const auto upserts = batch->upsertRows.size();
        const auto removes = batch->removeRows.size();
        m_ticket = Ticket{frame->seq, m_generation, m_edit};
        const bool posted = QMetaObject::invokeMethod(
            m_worker,
            [worker = m_worker, batch = std::move(batch), frame = std::move(frame),
             barrier = std::move(beforeReply)]() mutable {
                worker->dispatch(std::move(batch), std::move(frame), std::move(barrier));
            },
            Qt::QueuedConnection);
        if (!posted) {
            m_ticket.reset();
            return {};
        }
        ++postedJobs;
        largestUpsertBatch = std::max(largestUpsertBatch, upserts);
        largestRemoveBatch = std::max(largestRemoveBatch, removes);
        m_dirty.reset();
        m_removeFirst.reset();
        m_needsReset = false;
        m_elapsedMs = 0;
        return weakFrame;
    }

    // Fault injection posts a barrier before this prototype's sole payload.
    bool holdQueue(std::shared_ptr<Barrier> barrier) {
        return QMetaObject::invokeMethod(
            m_worker, [barrier = std::move(barrier)] { barrier->hold(); }, Qt::QueuedConnection);
    }

    void stopAsync() {
        if (m_closed)
            return;
        m_closed = true;
        m_ticket.reset();
        m_rows = {};
        m_dirty.reset();
        m_removeFirst.reset();
        m_thread.requestInterruption();
        m_thread.quit();
    }

    std::optional<DanmakuWorkerRowState> row(int index) const {
        return m_rows[index].state;
    }
    size_t pendingRows() const {
        return m_dirty.count();
    }
    int pendingElapsed() const {
        return m_elapsedMs;
    }
    bool busy() const {
        return m_ticket.has_value();
    }

    const std::shared_ptr<WorkerAudit> audit = std::make_shared<WorkerAudit>();
    int postedJobs = 0;
    int acknowledged = 0;
    int discardedGenerations = 0;
    int staleCulls = 0;
    int staleUpdates = 0;
    qsizetype largestUpsertBatch = 0;
    qsizetype largestRemoveBatch = 0;

  signals:
    void finished();

  private:
    struct Slot {
        std::optional<DanmakuWorkerRowState> state;
        quint64 editedAt = 0;
    };
    struct Ticket {
        qint64 seq;
        quint64 generation;
        quint64 edit;
    };

    bool writable(int row) const {
        return !m_closed && row >= 0 && row < rowCapacity;
    }

    void ack(const DanmakuWorkerFramePtr &frame) {
        if (m_closed || !m_ticket || !frame || frame->seq != m_ticket->seq)
            return;
        const Ticket ticket = *std::exchange(m_ticket, std::nullopt);
        ++acknowledged;
        if (ticket.generation != m_generation) {
            ++discardedGenerations;
            return;
        }
        auto current = [&](int row) {
            return writable(row) && m_rows[row].state && m_rows[row].editedAt <= ticket.edit;
        };
        for (const auto &state : frame->changedRows) {
            if (current(state.row))
                m_rows[state.row].state = state;
            else
                ++staleUpdates;
        }
        for (const int row : frame->removeRows) {
            if (current(row))
                m_rows[row].state.reset(); // The worker already removed this incarnation.
            else
                ++staleCulls;
        }
    }

    QThread m_thread;
    PrototypeWorker *m_worker = nullptr;
    std::array<Slot, rowCapacity> m_rows;
    std::bitset<rowCapacity> m_dirty;
    std::bitset<rowCapacity> m_removeFirst;
    std::optional<Ticket> m_ticket;
    quint64 m_edit = 0;
    quint64 m_generation = 0;
    qint64 m_seq = 0;
    int m_elapsedMs = 0;
    bool m_needsReset = false;
    bool m_closed = false;
};

DanmakuWorkerRowState item(int row, qreal x) {
    DanmakuWorkerRowState result;
    result.row = row;
    result.x = x;
    result.speed = 100;
    result.widthEstimate = 10;
    return result;
}
} // namespace

class UpdateMailboxPrototypeTest : public QObject {
    Q_OBJECT

  private slots:
    void cancelsInsideRealPositionComputation_data() {
        QTest::addColumn<bool>("avx2");
        QTest::addColumn<bool>("stop");
        QTest::newRow("scalar-epoch-reset") << false << false;
        QTest::newRow("scalar-shutdown") << false << true;
        QTest::newRow("avx2-epoch-reset") << true << false;
        QTest::newRow("avx2-shutdown") << true << true;
    }

    void cancelsInsideRealPositionComputation() {
        QFETCH(bool, avx2);
        QFETCH(bool, stop);
        const auto mode = avx2 ? DanmakuSimdMode::Avx2 : DanmakuSimdMode::Scalar;
        if (DanmakuSimdUpdater::resolveMode(mode) != mode)
            QSKIP("The execution host does not support AVX2");
        MidpassHarness harness(mode);
        QSignalSpy replies(harness.worker, &DanmakuUpdateWorker::frameProcessed);
        QSignalSpy finished(&harness.thread, &QThread::finished);
        auto original = DanmakuWorkerSyncBatchPtr::create();
        original->fullReset = true;
        constexpr int rows = 3 * DanmakuUpdateWorker::PositionBlockRows;
        for (int row = 0; row < rows; ++row)
            original->upsertRows.push_back(item(row, -5));
        QVERIFY(harness.submit(std::move(original), 1));
        QVERIFY(harness.barrier.arrived.tryAcquire(1, barrierTimeoutMs));
        QCOMPARE(harness.rowsVisited.load(), DanmakuUpdateWorker::PositionBlockRows);
        QCOMPARE(replies.size(), 0);
        if (stop)
            harness.stop();
        else
            ++harness.control->epoch;
        harness.barrier.proceed.release();
        QTRY_COMPARE(replies.size(), 1);
        const auto stale = replies.front().front().value<DanmakuWorkerFramePtr>();
        QVERIFY(stale && stale->cancelled);
        QCOMPARE(stale->seq, 1);
        QVERIFY(stale->changedRows.isEmpty());
        QVERIFY(stale->removeRows.isEmpty());
        QCOMPARE(harness.rowsVisited.load(), DanmakuUpdateWorker::PositionBlockRows);
        if (!stop) {
            auto latest = DanmakuWorkerSyncBatchPtr::create();
            latest->fullReset = true;
            latest->upsertRows.push_back(item(0, 300));
            QVERIFY(harness.submit(std::move(latest), 2));
            QTRY_COMPARE(replies.size(), 2);
            const auto current = replies.back().front().value<DanmakuWorkerFramePtr>();
            QVERIFY(current && !current->cancelled);
            QCOMPARE(current->seq, 2);
            QCOMPARE(current->epoch, quint64(2));
            QVERIFY(current->removeRows.isEmpty());
            QCOMPARE(current->changedRows.size(), 1);
            QCOMPARE(current->changedRows.front().row, 0);
            QCOMPARE(current->changedRows.front().x, qreal(290));
            harness.stop();
        }
        QTRY_COMPARE(finished.size(), 1);
        QTRY_VERIFY(harness.destroyedOnOwner);
        QVERIFY(!harness.barrier.timedOut);
    }

    void stalledQueueCoalescesAtFixedCapacity() {
        Mailbox mailbox;
        auto barrier = std::make_shared<Barrier>();
        QVERIFY(mailbox.holdQueue(barrier));
        QVERIFY(barrier->arrived.tryAcquire(1, barrierTimeoutMs));
        QVERIFY(mailbox.upsert(item(0, 20)));
        const auto first = mailbox.tick(10);
        QVERIFY(!first.isNull());
        for (int i = 0; i < 20000; ++i) {
            QVERIFY(mailbox.upsert(item(i % rowCapacity, 100 + i)));
            QVERIFY(mailbox.tick(std::numeric_limits<int>::max()).isNull());
        }
        QVERIFY(!mailbox.upsert(item(rowCapacity, 200)));
        QVERIFY(!mailbox.remove(-1));
        QCOMPARE(mailbox.postedJobs, 1);
        QCOMPARE(mailbox.audit->started.load(), 0);
        QCOMPARE(mailbox.pendingRows(), size_t(rowCapacity));
        QCOMPARE(mailbox.pendingElapsed(), maxElapsedMs);
        barrier->proceed.release();
        // Leave the first response queued for the GUI. A queued reply is still
        // in flight even after the worker finishes computation.
        QVERIFY(mailbox.audit->replyPosted.tryAcquire(1, barrierTimeoutMs));
        QCOMPARE(mailbox.audit->queuedReplies.load(), 1);
        QVERIFY(mailbox.busy());
        QVERIFY(mailbox.tick(10).isNull());
        QTRY_COMPARE(mailbox.acknowledged, 1);
        QCOMPARE(mailbox.staleUpdates, 1);
        QVERIFY(mailbox.tick(1).toStrongRef());
        QTRY_COMPARE(mailbox.acknowledged, 2);
        QCOMPARE(mailbox.largestUpsertBatch, qsizetype(rowCapacity));
        for (int row = 0; row < rowCapacity; ++row) {
            QVERIFY(mailbox.row(row));
            QCOMPARE(mailbox.row(row)->x, qreal(100 + 20000 - rowCapacity + row - 20));
        }
        QVERIFY(!barrier->timedOut);
    }

    void emptyResetInvalidatesInFlightAndPendingState() {
        Mailbox mailbox;
        auto barrier = std::make_shared<Barrier>();
        QVERIFY(mailbox.upsert(item(0, 50)));
        QVERIFY(mailbox.upsert(item(1, 60)));
        QVERIFY(!mailbox.tick(10, barrier).isNull());
        QVERIFY(barrier->arrived.tryAcquire(1, barrierTimeoutMs));
        QVERIFY(mailbox.upsert(item(2, 70)));
        QVERIFY(mailbox.tick(200).isNull());
        mailbox.reset();
        QCOMPARE(mailbox.pendingRows(), size_t(0));
        QCOMPARE(mailbox.pendingElapsed(), 0);
        QVERIFY(mailbox.upsert(item(0, 150)));
        QVERIFY(mailbox.tick(10).isNull());
        QCOMPARE(mailbox.postedJobs, 1);
        barrier->proceed.release();
        QTRY_COMPARE(mailbox.discardedGenerations, 1);
        QVERIFY(mailbox.row(0));
        QCOMPARE(mailbox.row(0)->x, qreal(150));
        QVERIFY(!mailbox.row(1));
        QVERIFY(!mailbox.row(2));
        QVERIFY(!mailbox.tick(10).isNull());
        QTRY_COMPARE(mailbox.acknowledged, 2);
        QCOMPARE(mailbox.row(0)->x, qreal(148));
        QCOMPARE(mailbox.staleUpdates, 0); // Old worker row 1 was actually cleared.
        QVERIFY(!barrier->timedOut);
    }

    void staleExpiryDoesNotRemoveEditedRow_data() {
        QTest::addColumn<bool>("replace");
        QTest::newRow("edit-same-row") << false;
        QTest::newRow("remove-then-reuse-row") << true;
    }

    void staleExpiryDoesNotRemoveEditedRow() {
        QFETCH(bool, replace);
        Mailbox mailbox;
        auto barrier = std::make_shared<Barrier>();
        QVERIFY(mailbox.upsert(item(0, -5)));
        QVERIFY(mailbox.upsert(item(1, 40)));
        QVERIFY(!mailbox.tick(100, barrier).isNull());
        QVERIFY(barrier->arrived.tryAcquire(1, barrierTimeoutMs));
        if (replace)
            QVERIFY(mailbox.remove(0));
        QVERIFY(mailbox.upsert(item(0, 80)));
        QVERIFY(mailbox.upsert(item(0, 90)));
        barrier->proceed.release();
        QTRY_COMPARE(mailbox.acknowledged, 1);
        QCOMPARE(mailbox.staleCulls, 1);
        QVERIFY(mailbox.row(0));
        QCOMPARE(mailbox.row(0)->x, qreal(90));
        QCOMPARE(mailbox.row(1)->x, qreal(30));
        QVERIFY(!mailbox.tick(100).isNull());
        QTRY_COMPARE(mailbox.acknowledged, 2);
        QCOMPARE(mailbox.largestRemoveBatch, qsizetype(replace));
        QCOMPARE(mailbox.row(0)->x, qreal(80));
        QCOMPARE(mailbox.row(1)->x, qreal(20));
        QVERIFY(!barrier->timedOut);
    }

    void shutdown_data() {
        QTest::addColumn<bool>("afterCompute");
        QTest::newRow("queued") << false;
        QTest::newRow("running") << true;
    }

    void shutdown() {
        QFETCH(bool, afterCompute);
        Mailbox mailbox;
        QSignalSpy finished(&mailbox, &Mailbox::finished);
        auto barrier = std::make_shared<Barrier>();
        QVERIFY(afterCompute || mailbox.holdQueue(barrier));
        QVERIFY(mailbox.upsert(item(0, 60)));
        const auto frame = mailbox.tick(10, afterCompute ? barrier : nullptr);
        QVERIFY(!frame.isNull());
        QVERIFY(barrier->arrived.tryAcquire(1, barrierTimeoutMs));
        QCOMPARE(mailbox.audit->started.load(), int(afterCompute));
        mailbox.stopAsync();
        QVERIFY(!barrier->timedOut);
        QCOMPARE(finished.count(), 0);
        QVERIFY(!mailbox.upsert(item(0, 70)));
        QVERIFY(mailbox.tick(10).isNull());
        barrier->proceed.release();
        QTRY_COMPARE(finished.count(), 1);
        QTRY_VERIFY(mailbox.audit->destroyedOnOwner);
        QTRY_VERIFY(frame.isNull());
        QCOMPARE(mailbox.audit->started.load(), int(afterCompute));
        QCOMPARE(mailbox.audit->suppressedReplies.load(), int(afterCompute));
        QCOMPARE(mailbox.audit->queuedReplies.load(), 0);
        QCOMPARE(mailbox.acknowledged, 0);
        QVERIFY(!barrier->timedOut);
    }

    void shutdownWithReplyAlreadyQueued() {
        Mailbox mailbox;
        QSignalSpy finished(&mailbox, &Mailbox::finished);
        QVERIFY(mailbox.upsert(item(0, 60)));
        const auto frame = mailbox.tick(10);
        QVERIFY(!frame.isNull());
        QVERIFY(mailbox.audit->replyPosted.tryAcquire(1, barrierTimeoutMs));
        QVERIFY(mailbox.busy());
        mailbox.stopAsync();
        QTRY_COMPARE(finished.count(), 1);
        QTRY_VERIFY(mailbox.audit->destroyedOnOwner);
        QTRY_VERIFY(frame.isNull());
        QCOMPARE(mailbox.audit->queuedReplies.load(), 1);
        QCOMPARE(mailbox.acknowledged, 0);
    }
};

QTEST_GUILESS_MAIN(UpdateMailboxPrototypeTest)
#include "danmaku_update_mailbox_prototype_test.moc"
