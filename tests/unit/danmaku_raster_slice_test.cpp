#include "danmaku/DanmakuController.hpp"
#include "danmaku/DanmakuRenderStyle.hpp"

#include <QCoreApplication>
#include <QDateTime>
#include <QDeadlineTimer>
#include <QElapsedTimer>
#include <QSemaphore>
#include <QSignalSpy>
#include <QTest>
#include <QVariantMap>

#include <atomic>

namespace {
constexpr qsizetype kBatchCount = 8;
constexpr qsizetype kBatchBytes = 512 * 1024;

QVariantMap comment(const QString &id, const QString &text, qint64 atMs = 0) {
    return {{QStringLiteral("comment_id"), id},
            {QStringLiteral("user_id"), QStringLiteral("fixture")},
            {QStringLiteral("at_ms"), atMs},
            {QStringLiteral("text"), text}};
}

struct PaintGate {
    explicit PaintGate(int blockOn) : blockOn(blockOn) {}

    void beforePaint() {
        offGui.store(QThread::currentThread() != QCoreApplication::instance()->thread());
        if (++attempts == blockOn) {
            entered.store(true);
            release.tryAcquire(1, 5000);
        }
    }

    const int blockOn;
    std::atomic<int> attempts{0};
    std::atomic<bool> entered{false};
    std::atomic<bool> offGui{false};
    QSemaphore release;
};

qsizetype batchBytes(const QVector<DanmakuSpriteUpload> &batch) {
    qsizetype total = 0;
    for (const auto &upload : batch)
        total += upload.image.sizeInBytes();
    return total;
}
} // namespace

class DanmakuRasterSliceTest : public QObject {
    Q_OBJECT
  private slots:
    void initTestCase();
    void inFlightExitAndRebind();
    void failedImageCanRetry();
    void multipleExitsAndRebind();
    void boundedBurstPreservesIdsAndPixels();
    void restartsGeneration_data();
    void restartsGeneration();
    void immediateRecoveryReportsOutstandingWitness();
    void readyAtFirstSync_data();
    void readyAtFirstSync();
    void aQueuedWakeCanCoverTheNextResult_data();
    void aQueuedWakeCanCoverTheNextResult();
    void readyResultRespectsHandoffLockAndGeneration();
    void stopDoesNotWaitForPaint();
};

void DanmakuRasterSliceTest::initTestCase() {
    qputenv("NICONEON_DANMAKU_WORKER", "off");
    qputenv("NICONEON_QA_RASTER", "worker");
}

void DanmakuRasterSliceTest::boundedBurstPreservesIdsAndPixels() {
    PaintGate gate(1);
    DanmakuController control(nullptr, [&gate] { gate.beforePaint(); });
    control.setRenderDevicePixelRatio(1.25);
    control.setGlyphWarmupEnabled(false);
    QSignalSpy wakes(&control.m_rasterWorker, &DanmakuRasterWorker::resultReady);
    DanmakuTextSpriteCache synchronous;
    QVariantList offered;
    QVector<DanmakuSpriteUpload> expected;
    constexpr int distinct = 32;
    for (int i = 0; i < distinct; ++i) {
        const auto text = QStringLiteral("日本語 e\u0301 العربية 👩‍💻 %1").arg(i);
        offered.append(comment(QStringLiteral("a-%1").arg(i), text));
        offered.append(comment(QStringLiteral("b-%1").arg(i), text));
        synchronous.ensureSprite(text, DanmakuRenderStyle::kTextPixelSize, 1.25);
        expected.append(synchronous.takePendingUpload(text, DanmakuRenderStyle::kTextPixelSize, 1.25));
    }
    int heartbeats = 0;
    QTimer heartbeat;
    connect(&heartbeat, &QTimer::timeout, this, [&] { ++heartbeats; });
    heartbeat.start(1);
    QElapsedTimer elapsed;
    elapsed.start();
    control.appendComments(offered, 0);
    const auto appendUs = elapsed.nsecsElapsed() / 1000;
    const auto firstScene = control.renderSnapshot();
    QCOMPARE(control.widthMeasurementCountForTesting(), distinct);
    QCOMPARE(firstScene->instances.size(), 2 * distinct);
    for (int i = 0; i < distinct; ++i) {
        QCOMPARE(firstScene->instances[2 * i].spriteId, firstScene->instances[2 * i + 1].spriteId);
        QCOMPARE(firstScene->instances[2 * i].widthEstimate, expected[i].logicalSize.width());
    }
    QTRY_VERIFY(gate.entered.load());
    QVERIFY(gate.offGui.load());
    const int initiallyObserved = heartbeats;
    QTRY_VERIFY(heartbeats > initiallyObserved);
    QVERIFY(control.takePendingSpriteUploads(1).isEmpty());
    QCOMPARE(wakes.size(), 0);
    QCOMPARE(gate.attempts.load(), 1);
    gate.release.release();

    qsizetype next = 0;
    qsizetype largestCount = 0;
    qsizetype largestBytes = 0;
    while (next < expected.size()) {
        QTRY_VERIFY_WITH_TIMEOUT(!control.m_pendingSpriteUploads.isEmpty(), 1000);
        const auto batch = control.takePendingSpriteUploads(1);
        QVERIFY(batch.size() <= kBatchCount);
        QVERIFY(batch.size() == 1 || batchBytes(batch) <= kBatchBytes);
        largestCount = std::max(largestCount, batch.size());
        largestBytes = std::max(largestBytes, batchBytes(batch));
        for (const auto &upload : batch) {
            QVERIFY(next < expected.size());
            QCOMPARE(upload.spriteId, firstScene->instances[2 * next].spriteId);
            QCOMPARE(upload.logicalSize, expected[next].logicalSize);
            QCOMPARE(upload.image.devicePixelRatio(), expected[next].image.devicePixelRatio());
            QCOMPARE(upload.image, expected[next++].image);
        }
    }
    QCOMPARE(gate.attempts.load(), distinct);
    QCOMPARE(control.renderSnapshot()->instances.size(), offered.size());
    QVERIFY(control.takePendingSpriteUploads(1).isEmpty());
    QVERIFY(wakes.size() < distinct);
    qInfo() << "raster_slice" << "comments" << offered.size() << "unique" << distinct << "wakes" << wakes.size()
            << "peak_handoff_count" << largestCount << "peak_handoff_bytes" << largestBytes << "gui_append_us"
            << appendUs << "gui_heartbeats" << heartbeats;
}

void DanmakuRasterSliceTest::restartsGeneration_data() {
    QTest::addColumn<QString>("reset");
    QTest::newRow("seek-retains-key") << QStringLiteral("seek");
    QTest::newRow("source-new-ids") << QStringLiteral("source");
    QTest::newRow("dpr-new-ids") << QStringLiteral("dpr");
}

void DanmakuRasterSliceTest::restartsGeneration() {
    QFETCH(QString, reset);
    PaintGate gate(2); // A real first raster has completed and is still in the worker's result.
    DanmakuController control(nullptr, [&gate] { gate.beforePaint(); });
    const auto offered = QVariantList{comment(QStringLiteral("one"), QStringLiteral("One raster")),
                                      comment(QStringLiteral("two"), QStringLiteral("Two rasters"))};
    control.appendComments(offered, 0);
    const auto oldIds = control.renderSnapshot();
    QTRY_VERIFY(gate.entered.load());
    QVERIFY(gate.offGui.load());
    QVERIFY(control.takePendingSpriteUploads(1).isEmpty());
    if (reset == QStringLiteral("dpr")) {
        control.setRenderDevicePixelRatio(1.5);
    } else {
        control.resetForSeek();
        if (reset == QStringLiteral("source"))
            control.resetGlyphSession();
        control.appendComments(offered, 0);
    }
    const auto current = control.renderSnapshot();
    QCOMPARE(current->instances.size(), 2);
    for (qsizetype i = 0; i < current->instances.size(); ++i)
        QCOMPARE(current->instances[i].spriteId == oldIds->instances[i].spriteId, reset == QStringLiteral("seek"));
    QVERIFY(control.takePendingSpriteUploads(1).isEmpty());
    gate.release.release();
    QTRY_COMPARE_WITH_TIMEOUT(control.m_pendingSpriteUploads.size(), 2, 1000);
    const auto batch = control.takePendingSpriteUploads(1);
    for (qsizetype i = 0; i < batch.size(); ++i) {
        QCOMPARE(batch[i].spriteId, current->instances[i].spriteId);
        QCOMPARE(batch[i].image.devicePixelRatio(), reset == QStringLiteral("dpr") ? 1.5 : 1.0);
    }
    QCOMPARE(gate.attempts.load(), 4);
    QVERIFY(control.takePendingSpriteUploads(1).isEmpty());
}

void DanmakuRasterSliceTest::immediateRecoveryReportsOutstandingWitness() {
    PaintGate gate(9);
    DanmakuController control(nullptr, [&gate] { gate.beforePaint(); });
    control.m_frameTimer.stop();
    control.setViewportSize(640, 1000);
    control.setPlaybackPaused(false);
    const auto now = QDateTime::currentMSecsSinceEpoch();
    constexpr qint64 position = 12000;
    QVariantList early;
    for (int i = 0; i < kBatchCount; ++i)
        early.append(comment(QStringLiteral("early-%1").arg(i), QStringLiteral("short-%1").arg(i), 11000));
    control.appendComments(early, position);
    QTRY_COMPARE(control.m_pendingSpriteUploads.size(), kBatchCount);
    const auto oldFrame = control.renderSnapshot();
    QSet<DanmakuSpriteId> expected;
    for (const auto &row : oldFrame->instances)
        expected.insert(row.spriteId);

    const QString text = QStringLiteral("late new");
    const int width =
        control.m_textSpriteCache.registerSprite(text, DanmakuRenderStyle::kTextPixelSize, 1).widthEstimate;
    QVariantList late;
    for (const auto &id : {QStringLiteral("late-a"), QStringLiteral("late-b")}) {
        const int speed = 120 + qHash(id) % 70;
        const qint64 lag = (652 + width) * 1000.0 / speed - 25;
        late.append(comment(id, text, position - lag));
    }
    control.appendComments(late, position);
    const auto atArrival = control.renderSnapshot();
    QCOMPARE(atArrival->instances.size(), kBatchCount + 2);
    const auto witnessId = atArrival->instances.back().spriteId;
    QCOMPARE(atArrival->instances[kBatchCount].spriteId, witnessId);
    for (qsizetype i = kBatchCount; i < atArrival->instances.size(); ++i) {
        QVERIFY(atArrival->instances[i].x + width > 0);
        QVERIFY(atArrival->instances[i].x + width < 6);
    }
    QTRY_VERIFY(gate.entered.load());
    QCOMPARE(control.m_paintingSpriteIds, QVector<DanmakuSpriteId>{witnessId});

    const auto first = control.takePendingSpriteUploads(1);
    QCOMPARE(first.size(), kBatchCount - 1);
    QSet<DanmakuSpriteId> received;
    for (const auto &upload : first) {
        QVERIFY(expected.contains(upload.spriteId));
        received.insert(upload.spriteId);
    }
    QVERIFY(!received.contains(witnessId));
    control.runFrameSingleThread(60, now + 60);
    for (const auto &row : control.renderSnapshot()->instances) {
        if (row.spriteId == witnessId)
            QVERIFY(row.x + row.widthEstimate <= 0);
    }

    gate.release.release();
    QTRY_COMPARE(control.m_pendingSpriteUploads.size(), 1);
    const auto lateHandoff = control.takePendingSpriteUploads(1);
    QCOMPARE(lateHandoff.front().spriteId, witnessId);
    control.rasterizePendingSpritesWithinBudget();
    QTRY_COMPARE(control.m_pendingSpriteUploads.size(), 1);
    const auto displaced = control.takePendingSpriteUploads(1);
    QVERIFY(expected.contains(displaced.front().spriteId));
    QVERIFY(!received.contains(displaced.front().spriteId));
    received.insert(displaced.front().spriteId);
    QCOMPARE(received, expected);
    qInfo() << "deadline_counterexample" << "first_sync_ready" << first.size() << "witness_rectangles_missed"
            << late.size() << "witness_receipts_later" << lateHandoff.size() << "displaced_retried" << displaced.size();
}

void DanmakuRasterSliceTest::readyAtFirstSync_data() {
    QTest::addColumn<int>("stallMs");
    QTest::addColumn<int>("firstPhaseMs");
    QTest::addColumn<bool>("completedFirst");
    QTest::newRow("60ms-ready-at-zero") << 60 << 0 << true;
    QTest::newRow("60ms-not-ready-at-zero") << 60 << 0 << false;
    QTest::newRow("120ms-ready-at-zero") << 120 << 0 << true;
    QTest::newRow("120ms-not-ready-at-zero") << 120 << 0 << false;
    QTest::newRow("120ms-ready-at-eight") << 120 << 8 << true;
    QTest::newRow("120ms-ready-at-sixteen") << 120 << 16 << true;
}

void DanmakuRasterSliceTest::readyAtFirstSync() {
    QFETCH(int, stallMs);
    QFETCH(int, firstPhaseMs);
    QFETCH(bool, completedFirst);
    PaintGate gate(9);
    QElapsedTimer elapsed;
    QSemaphore announced;
    std::atomic<qint64> announcedNs{-1};
    DanmakuController control(nullptr, [&gate] { gate.beforePaint(); });
    control.m_frameTimer.stop();
    control.setViewportSize(640, 1000);
    control.setPlaybackPaused(false);
    const auto now = QDateTime::currentMSecsSinceEpoch();
    constexpr qint64 position = 12000;
    QVariantList early;
    for (int i = 0; i < kBatchCount; ++i)
        early.append(comment(QStringLiteral("early-%1").arg(i), QStringLiteral("short-%1").arg(i), 11000));
    control.appendComments(early, position);
    QTRY_COMPARE(control.m_pendingSpriteUploads.size(), kBatchCount);
    control.runFrameSingleThread(stallMs, now + stallMs);

    const QString text = QStringLiteral("late new");
    const int width =
        control.m_textSpriteCache.registerSprite(text, DanmakuRenderStyle::kTextPixelSize, 1).widthEstimate;
    QVariantList late;
    for (const auto &id : {QStringLiteral("late-a"), QStringLiteral("late-b")}) {
        const int speed = 120 + qHash(id) % 70;
        const qint64 lag = (652 + width) * 1000.0 / speed - 25;
        late.append(comment(id, text, position - lag));
    }

    elapsed.start();
    const auto completionWatch = connect(
        &control.m_rasterWorker, &DanmakuRasterWorker::resultReady, this,
        [&] {
            announcedNs.store(elapsed.nsecsElapsed());
            announced.release();
        },
        Qt::DirectConnection);
    control.appendComments(late, position);
    const auto frame = control.renderSnapshot();
    QCOMPARE(frame->instances.size(), kBatchCount + 2);
    const auto witness = frame->instances.back().spriteId;
    QCOMPARE(frame->instances[kBatchCount].spriteId, witness);
    QTRY_VERIFY(gate.entered.load());
    if (firstPhaseMs > 0)
        control.runFrameSingleThread(firstPhaseMs, now + stallMs + firstPhaseMs);

    DanmakuTextSpriteCache reference;
    reference.ensureSprite(text, DanmakuRenderStyle::kTextPixelSize, 1);
    const auto referenceImage = reference.takePendingUpload(text, DanmakuRenderStyle::kTextPixelSize, 1).image;
    if (completedFirst) {
        gate.release.release();
        // The direct observer waits for publication without processing any GUI MetaCall.
        QVERIFY(announced.tryAcquire(1, 3000));
        QVERIFY(control.m_rasterWorker.hasReadyResult());
    }

    const auto beforeCollectNs = elapsed.nsecsElapsed();
    QCOMPARE(control.collectReadySpriteRaster(), completedFirst);
    const auto first = control.takePendingSpriteUploads(1);
    const auto firstReceiptNs = elapsed.nsecsElapsed();
    QCOMPARE(first.size(), completedFirst ? kBatchCount : kBatchCount - 1);
    QVERIFY(batchBytes(first) <= kBatchBytes);
    QSet<DanmakuSpriteId> delivered;
    for (const auto &upload : first) {
        if (upload.spriteId == witness)
            QCOMPARE(upload.image, referenceImage);
        delivered.insert(upload.spriteId);
    }
    QCOMPARE(delivered.size(), first.size());
    QCOMPARE(delivered.contains(witness), completedFirst);
    const auto visible = [&] {
        qsizetype count = 0;
        for (const auto &row : control.renderSnapshot()->instances) {
            if (row.spriteId == witness && row.x + row.widthEstimate > 0)
                ++count;
        }
        return count;
    };
    QCOMPARE(visible(), 2);
    if (!completedFirst) {
        control.runFrameSingleThread(60, now + stallMs + firstPhaseMs + 60);
        QCOMPARE(visible(), 0);
        QVERIFY(!control.collectReadySpriteRaster());
        gate.release.release();
        QVERIFY(announced.tryAcquire(1, 3000));
        QVERIFY(control.collectReadySpriteRaster());
        const auto second = control.takePendingSpriteUploads(1);
        QCOMPARE(second.size(), 1);
        QCOMPARE(second.front().spriteId, witness);
        QCOMPARE(second.front().image, referenceImage);
        delivered.insert(witness);
    }
    const auto completionNs = announcedNs.load();
    QVERIFY(completedFirst ? completionNs < beforeCollectNs : completionNs > firstReceiptNs);
    disconnect(completionWatch);

    // The real, still-queued notification must be harmless after a take.
    QCoreApplication::sendPostedEvents(&control, QEvent::MetaCall);
    QVERIFY(control.takePendingSpriteUploads(1).isEmpty());
    QVERIFY(control.rasterizePendingSpritesWithinBudget());
    QTRY_COMPARE(control.m_pendingSpriteUploads.size(), 1);
    const auto retried = control.takePendingSpriteUploads(1);
    QVERIFY(!delivered.contains(retried.front().spriteId));
    delivered.insert(retried.front().spriteId);
    for (const auto &row : frame->instances)
        QVERIFY(delivered.contains(row.spriteId));
    QCOMPARE(delivered.size(), kBatchCount + 1);
    qInfo() << "raster_sync_boundary" << "media_ms" << position << "stall_ms" << stallMs << "phase_ms" << firstPhaseMs
            << "completion_ns" << completionNs << "collect_ns" << beforeCollectNs << "first_cpu_receipt_ns"
            << firstReceiptNs << "first_handoff_ids" << (completedFirst ? 2 : 0) << "unique_receipts"
            << delivered.size();
}

void DanmakuRasterSliceTest::aQueuedWakeCanCoverTheNextResult_data() {
    QTest::addColumn<bool>("deliverEmptyWakeFirst");
    QTest::newRow("one-wake-covers-two-results") << false;
    QTest::newRow("empty-old-wake-before-new-result") << true;
}

void DanmakuRasterSliceTest::aQueuedWakeCanCoverTheNextResult() {
    QFETCH(bool, deliverEmptyWakeFirst);
    QSemaphore emitted;
    std::atomic<int> notifications{0};
    DanmakuController control;
    control.m_frameTimer.stop();
    connect(
        &control.m_rasterWorker, &DanmakuRasterWorker::resultReady, this,
        [&] {
            ++notifications;
            emitted.release();
        },
        Qt::DirectConnection);
    control.appendComments({comment(QStringLiteral("first"), QStringLiteral("image A"))}, 0);
    QVERIFY(emitted.tryAcquire(1, 3000));
    QVERIFY(control.collectReadySpriteRaster());
    QCOMPARE(control.takePendingSpriteUploads(1).front().spriteId, DanmakuSpriteId{1});

    if (deliverEmptyWakeFirst)
        QCoreApplication::sendPostedEvents(&control, QEvent::MetaCall);
    control.appendComments({comment(QStringLiteral("second"), QStringLiteral("image B"))}, 0);
    if (deliverEmptyWakeFirst) {
        QVERIFY(emitted.tryAcquire(1, 3000));
    } else {
        // Atomic readiness is the barrier: event delivery would acknowledge
        // the first wake and defeat the coalescing scenario.
        QDeadlineTimer deadline(3000);
        while (!control.m_rasterWorker.hasReadyResult() && !deadline.hasExpired())
            QThread::yieldCurrentThread();
        QVERIFY(control.m_rasterWorker.hasReadyResult());
    }
    QCOMPARE(notifications.load(), deliverEmptyWakeFirst ? 2 : 1);
    QCoreApplication::sendPostedEvents(&control, QEvent::MetaCall);
    const auto next = control.takePendingSpriteUploads(1);
    QCOMPARE(next.size(), 1);
    QCOMPARE(next.front().spriteId, DanmakuSpriteId{2});
    QVERIFY(!control.collectReadySpriteRaster());
    QVERIFY(control.takePendingSpriteUploads(1).isEmpty());
}

void DanmakuRasterSliceTest::readyResultRespectsHandoffLockAndGeneration() {
    QSemaphore emitted;
    PaintGate gate(2);
    DanmakuController control(nullptr, [&gate] { gate.beforePaint(); });
    control.m_frameTimer.stop();
    connect(
        &control.m_rasterWorker, &DanmakuRasterWorker::resultReady, this, [&] { emitted.release(); },
        Qt::DirectConnection);
    const auto sameText = QStringLiteral("same text after source and DPR reset");
    control.appendComments({comment(QStringLiteral("A"), sameText)}, 0);
    QVERIFY(emitted.tryAcquire(1, 3000));
    {
        QMutexLocker lock(&control.m_pendingSpriteUploadsMutex);
        QVERIFY(!control.collectReadySpriteRaster());
    }
    QVERIFY(control.m_rasterWorker.hasReadyResult());
    const auto oldSprite = control.renderSnapshot()->instances.front().spriteId;
    control.resetForSeek();
    control.resetGlyphSession();
    control.setRenderDevicePixelRatio(1.5);
    control.appendComments({comment(QStringLiteral("B"), sameText)}, 0);
    QVERIFY(!control.collectReadySpriteRaster());
    QVERIFY(!control.m_rasterWorker.hasReadyResult());
    QVERIFY(control.takePendingSpriteUploads(1).isEmpty());
    const auto current = control.renderSnapshot();
    QCOMPARE(current->instances.front().commentId, QStringLiteral("B"));
    QVERIFY(current->instances.front().spriteId != oldSprite);
    QTRY_VERIFY(gate.entered.load());
    QCOMPARE(control.m_paintingSpriteIds, QVector<DanmakuSpriteId>{current->instances.front().spriteId});
    QCoreApplication::sendPostedEvents(&control, QEvent::MetaCall);
    QVERIFY(!control.rasterizePendingSpritesWithinBudget());
    gate.release.release();
    QTRY_COMPARE(control.m_pendingSpriteUploads.size(), 1);
    const auto next = control.takePendingSpriteUploads(1);
    QCOMPARE(next.front().spriteId, current->instances.front().spriteId);
    QCOMPARE(next.front().image.devicePixelRatio(), 1.5);
}

void DanmakuRasterSliceTest::stopDoesNotWaitForPaint() {
    PaintGate gate(1);
    DanmakuController control(nullptr, [&gate] { gate.beforePaint(); });
    QSignalSpy finished(&control, &DanmakuController::rasterWorkerFinished);
    control.appendComments({comment(QStringLiteral("one"), QStringLiteral("Held until close"))}, 0);
    QTRY_VERIFY(gate.entered.load());
    control.stopRasterWorker();
    QVERIFY(!control.rasterWorkerStopped());
    bool guiCallback = false;
    QTimer::singleShot(0, &control, [&] { guiCallback = true; });
    QTRY_VERIFY(guiCallback);
    QVERIFY(!control.rasterWorkerStopped());
    gate.release.release();
    QTRY_COMPARE(finished.size(), 1);
    QVERIFY(control.rasterWorkerStopped());
    QVERIFY(control.takePendingSpriteUploads(1).isEmpty());
}

void DanmakuRasterSliceTest::multipleExitsAndRebind() {
    DanmakuController c;
    c.m_frameTimer.stop();
    c.setViewportSize(640, 1000);
    c.setPlaybackPaused(false);
    QVariantList rows;
    for (int i = 0; i < 8; ++i)
        rows.append(comment(QString::number(i), QStringLiteral("key-%1").arg(i), 11000));
    c.appendComments(rows, 12000);
    QTRY_COMPARE(c.m_pendingSpriteUploads.size(), 8);
    rows.clear();
    for (const QString &id : {QStringLiteral("near-a"), QStringLiteral("near-b")}) {
        const int width = c.m_textSpriteCache.registerSprite(id, DanmakuRenderStyle::kTextPixelSize, 1).widthEstimate;
        const int speed = 120 + qHash(id) % 70;
        rows.append(comment(id, id, 12000 - (qint64((652 + width) * 1000.0 / speed) - 25)));
    }
    c.appendComments(rows, 12000);
    QCOMPARE(c.m_paintingSpriteIds.size(), 2);
    QTRY_COMPARE(c.m_pendingSpriteUploads.size(), 8);
    QMap<DanmakuSpriteId, QImage> received;
    for (const auto &u : c.takePendingSpriteUploads(1))
        received.insert(u.spriteId, u.image);
    QCOMPARE(received.size(), 8);
    QVERIFY(received.contains(9) && received.contains(10));
    QVERIFY(c.takePendingSpriteUploads(2).isEmpty());
    QSet<DanmakuSpriteId> replay;
    for (int pass = 0; pass < 2; ++pass) {
        QVERIFY(c.rasterizePendingSpritesWithinBudget());
        QTRY_VERIFY(!c.m_pendingSpriteUploads.isEmpty());
        QVERIFY(c.takePendingSpriteUploads(1).isEmpty());
        const auto batch = c.takePendingSpriteUploads(2);
        QVERIFY(batch.size() <= 8 && batchBytes(batch) <= kBatchBytes);
        for (const auto &u : batch) {
            if (received.contains(u.spriteId))
                QCOMPARE(received[u.spriteId], u.image);
            QVERIFY(!replay.contains(u.spriteId));
            replay.insert(u.spriteId);
        }
    }
    QCOMPARE(replay.size(), 10);
    for (const auto &i : c.renderSnapshot()->instances)
        QVERIFY(replay.contains(i.spriteId));
    QVERIFY(!c.rasterizePendingSpritesWithinBudget());
}

void DanmakuRasterSliceTest::inFlightExitAndRebind() {
    PaintGate first(1), urgent(9);
    DanmakuController c(nullptr, [&] {
        first.beforePaint();
        urgent.beforePaint();
    });
    c.m_frameTimer.stop();
    c.setViewportSize(640, 1000);
    c.setPlaybackPaused(false);
    QVariantList rows;
    for (int i = 0; i < 8; ++i)
        rows.append(comment(QString::number(i), QStringLiteral("old-%1").arg(i), 11000));
    c.appendComments(rows, 12000);
    QTRY_VERIFY(first.entered.load());
    const QString id = QStringLiteral("exit");
    const int width = c.m_textSpriteCache.registerSprite(id, DanmakuRenderStyle::kTextPixelSize, 1).widthEstimate;
    c.appendComments({comment(id, id, 12000 - (qint64((652 + width) * 1000.0 / (120 + qHash(id) % 70)) - 25))}, 12000);
    first.release.release();
    QTRY_VERIFY(urgent.entered.load());
    const auto old = c.takePendingSpriteUploads(1);
    QCOMPARE(old.size(), 7);
    QVERIFY(c.takePendingSpriteUploads(2).isEmpty());
    urgent.release.release();
    QTRY_COMPARE(c.m_pendingSpriteUploads.size(), 1);
    QVERIFY(c.takePendingSpriteUploads(1).isEmpty());
    const auto now = c.takePendingSpriteUploads(2);
    QCOMPARE(now.size(), 1);
    QCOMPARE(now.front().spriteId, DanmakuSpriteId{9});
    QVERIFY(c.rasterizePendingSpritesWithinBudget());
    QTRY_COMPARE(c.m_pendingSpriteUploads.size(), 8);
    const auto replay = c.takePendingSpriteUploads(2);
    QSet<DanmakuSpriteId> ids{9};
    for (const auto &u : replay)
        ids.insert(u.spriteId);
    QCOMPARE(ids.size(), 9);
    QVERIFY(!c.rasterizePendingSpritesWithinBudget());
}
void DanmakuRasterSliceTest::failedImageCanRetry() {
    DanmakuController c;
    c.m_frameTimer.stop();
    c.appendComments({comment("failure", "retry me")}, 0);
    QDeadlineTimer deadline(3000);
    while (!c.m_rasterWorker.hasReadyResult() && !deadline.hasExpired())
        QThread::yieldCurrentThread();
    QVERIFY(c.m_rasterWorker.hasReadyResult());
    // Release/acquire ownership is with the GUI here. Inject allocation failure before adoption.
    c.m_rasterWorker.m_result->uploads.front().image = QImage{};
    QVERIFY(!c.collectReadySpriteRaster());
    QVERIFY(c.takePendingSpriteUploads(1).isEmpty());
    QVERIFY(c.rasterizePendingSpritesWithinBudget());
    QTRY_COMPARE(c.m_pendingSpriteUploads.size(), 1);
    const auto result = c.takePendingSpriteUploads(1);
    QVERIFY(!result.front().image.isNull());
    QCOMPARE(result.front().spriteId, c.renderSnapshot()->instances.front().spriteId);
}

QTEST_MAIN(DanmakuRasterSliceTest)
#include "danmaku_raster_slice_test.moc"
