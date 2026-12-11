#include "danmaku/DanmakuController.hpp"
#include "danmaku/DanmakuRenderStyle.hpp"

#include <QCoreApplication>
#include <QDateTime>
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
    void boundedBurstPreservesIdsAndPixels();
    void restartsGeneration_data();
    void restartsGeneration();
    void immediateRecoveryReportsOutstandingWitness();
    void stopDoesNotWaitForPaint();
};

void DanmakuRasterSliceTest::initTestCase() {
    qputenv("NICONEON_DANMAKU_WORKER", "off");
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
    QVERIFY(control.takePendingSpriteUploads().isEmpty());
    QCOMPARE(wakes.size(), 0);
    QCOMPARE(gate.attempts.load(), 1);
    gate.release.release();

    qsizetype next = 0;
    qsizetype largestCount = 0;
    qsizetype largestBytes = 0;
    while (next < expected.size()) {
        QTRY_VERIFY_WITH_TIMEOUT(!control.m_pendingSpriteUploads.isEmpty(), 1000);
        const auto batch = control.takePendingSpriteUploads();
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
    QVERIFY(control.takePendingSpriteUploads().isEmpty());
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
    QVERIFY(control.takePendingSpriteUploads().isEmpty());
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
    QVERIFY(control.takePendingSpriteUploads().isEmpty());
    gate.release.release();
    QTRY_COMPARE_WITH_TIMEOUT(control.m_pendingSpriteUploads.size(), 2, 1000);
    const auto batch = control.takePendingSpriteUploads();
    for (qsizetype i = 0; i < batch.size(); ++i) {
        QCOMPARE(batch[i].spriteId, current->instances[i].spriteId);
        QCOMPARE(batch[i].image.devicePixelRatio(), reset == QStringLiteral("dpr") ? 1.5 : 1.0);
    }
    QCOMPARE(gate.attempts.load(), 4);
    QVERIFY(control.takePendingSpriteUploads().isEmpty());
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

    const auto first = control.takePendingSpriteUploads();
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
    const auto lateHandoff = control.takePendingSpriteUploads();
    QCOMPARE(lateHandoff.front().spriteId, witnessId);
    control.schedulePendingSpriteRaster();
    QTRY_COMPARE(control.m_pendingSpriteUploads.size(), 1);
    const auto displaced = control.takePendingSpriteUploads();
    QVERIFY(expected.contains(displaced.front().spriteId));
    QVERIFY(!received.contains(displaced.front().spriteId));
    received.insert(displaced.front().spriteId);
    QCOMPARE(received, expected);
    qInfo() << "deadline_counterexample" << "first_sync_ready" << first.size() << "witness_comments_missed"
            << late.size() << "witness_receipts_later" << lateHandoff.size() << "displaced_retried" << displaced.size();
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
    QVERIFY(control.takePendingSpriteUploads().isEmpty());
}

QTEST_MAIN(DanmakuRasterSliceTest)
#include "danmaku_raster_slice_test.moc"
