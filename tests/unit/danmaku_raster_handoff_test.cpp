#include "comments/CommentTimeline.hpp"
#include "danmaku/DanmakuController.hpp"
#include "danmaku/DanmakuRenderStyle.hpp"

#include <QFontMetrics>
#include <QScopeGuard>
#include <QTest>

#include <algorithm>
#include <cmath>

namespace {
constexpr int viewportWidth = 1264;
constexpr int position = 12000;

QString idAtSpeed(int index, int speed) {
    for (int suffix = 0; suffix < 5000; ++suffix) {
        const auto id = QStringLiteral("row-%1-%2").arg(index).arg(suffix);
        if (120 + int(qHash(id) % 70) == speed)
            return id;
    }
    qFatal("Cannot construct a synthetic row at the requested speed");
}

int lagForExit(const QString &text, int rate, int remainingMs) {
    QFont font;
    font.setPixelSize(DanmakuRenderStyle::kTextPixelSize);
    const int width = std::max(DanmakuRenderStyle::kMinWidthPx, QFontMetrics(font).horizontalAdvance(text) +
                                                                    2 * DanmakuRenderStyle::kHorizontalPaddingPx);
    return int((viewportWidth + 12 + width) * 1000.0 / (189 * rate) - remainingMs);
}

QString wideText(int minimumWidth) {
    QFont font;
    font.setPixelSize(DanmakuRenderStyle::kTextPixelSize);
    const QFontMetrics metrics(font);
    QString text;
    while (text.size() < 256 && metrics.horizontalAdvance(text) < minimumWidth)
        text += u'W';
    return text;
}

QVariantMap comment(const QString &id, const QString &text, qint64 atMs) {
    return {{"comment_id", id}, {"user_id", id}, {"text", text}, {"at_ms", atMs}};
}

bool hasVisibleInk(const QImage &image, qreal x) {
    const int left = std::max(0, int(std::ceil(-x * image.devicePixelRatio())));
    const int right = std::min(image.width(), int(std::floor((viewportWidth - x) * image.devicePixelRatio())));
    for (int y = 0; y < image.height(); ++y)
        for (int column = left; column < right; ++column)
            if (image.pixelColor(column, y).alpha() > 0)
                return true;
    return false;
}

void verifyBatch(const QVector<DanmakuSpriteUpload> &batch) {
    qint64 bytes = 0;
    QSet<DanmakuSpriteId> ids;
    for (const auto &upload : batch) {
        QVERIFY(!upload.image.isNull());
        QVERIFY(!ids.contains(upload.spriteId));
        ids.insert(upload.spriteId);
        bytes += upload.image.sizeInBytes();
    }
    QVERIFY(batch.size() <= 8);
    QVERIFY(batch.size() == 1 || bytes <= 512 * 1024);
}
} // namespace

class DanmakuRasterHandoffTest : public QObject {
    Q_OBJECT
  private slots:
    void seekSiblingsBeforeFirstSync_data();
    void seekSiblingsBeforeFirstSync();
    void fullBatchRespectsDeadlinesAndRetriesInOrder();
    void protectedBatchDefersOverflowAcrossSeek();
    void oversizedHeadCannotBlockAFittingExit();
    void bytePressureRequeuesTwoLowerPriorityImages();
    void replayYieldsToNewExitsAndRetriesInOrder();
    void replayDoesNotBlockSmallerExits();
};

void DanmakuRasterHandoffTest::seekSiblingsBeforeFirstSync_data() {
    QTest::addColumn<bool>("worker");
    QTest::addColumn<int>("rate");
    QTest::newRow("worker, 120 ms") << true << 1;
    QTest::newRow("no worker, 120 ms") << false << 1;
    QTest::newRow("worker, 60 ms at 3x") << true << 3;
    QTest::newRow("no worker, 60 ms at 3x") << false << 3;
}

void DanmakuRasterHandoffTest::seekSiblingsBeforeFirstSync() {
    QFETCH(bool, worker);
    QFETCH(int, rate);
    const auto previous = qgetenv("NICONEON_DANMAKU_WORKER");
    const auto restore = qScopeGuard([&] {
        if (previous.isNull())
            qunsetenv("NICONEON_DANMAKU_WORKER");
        else
            qputenv("NICONEON_DANMAKU_WORKER", previous);
    });
    qputenv("NICONEON_DANMAKU_WORKER", worker ? "on" : "off");
    DanmakuController controller;
    controller.m_frameTimer.stop();
    QCOMPARE(controller.m_workerEnabled, worker);
    controller.setViewportSize(viewportWidth, 661);
    controller.setPlaybackPaused(false);
    controller.setPlaybackRate(rate);

    // One prepared, still-live image in the first GUI chunk. Two distinct short
    // texts in the next chunk have only one remaining opportunity to be seen.
    niconeon::CommentList comments;
    for (int i = 0; i < 64; ++i) {
        const auto id = idAtSpeed(i, 120);
        comments.push_back({id, position - 1 - 9300 / rate, id, QStringLiteral("early")});
    }
    const int remaining = rate == 1 ? 100 : 40;
    for (const auto &text : {QStringLiteral("WWWWWWWW"), QStringLiteral("MMMMMMMM")}) {
        const auto id = idAtSpeed(comments.size(), 189);
        comments.push_back({id, position - 1 - lagForExit(text, rate, remaining), id, text});
    }
    niconeon::CommentTimeline timeline(QStringLiteral("seek"), comments);
    const auto result = timeline.process({niconeon::PlaybackTick{position, false, true}}, niconeon::FilterEngine{},
                                         niconeon::makeRuntimeProfile(niconeon::RuntimeProfile::Balanced));
    QVERIFY(result && result->replacesOverlay);
    QCOMPARE(result->emitComments.size(), 66);
    QCOMPARE(result->droppedComments, 0);
    QCOMPARE(result->coalescedComments, 0);
    controller.resetForSeek();
    for (int start : {0, 64}) {
        QVariantList chunk;
        for (const auto &row : result->emitComments.mid(start, 64))
            chunk.append(comment(row.commentId, row.text, row.atMs));
        controller.appendComments(chunk, result->lastPositionMs);
    }
    const auto first = controller.renderSnapshot();
    QCOMPARE(first->instances.size(), 66);
    const auto batch = controller.takePendingSpriteUploads(1);
    verifyBatch(batch);
    QCOMPARE(batch.size(), 3);
    QHash<DanmakuSpriteId, QImage> images;
    for (const auto &upload : batch)
        images.insert(upload.spriteId, upload.image);
    QSet<QString> actual;
    for (const auto &item : first->instances) {
        actual.insert(item.commentId);
        QVERIFY(images.contains(item.spriteId));
        if (item.spriteId == first->instances.first().spriteId)
            continue;
        const QImage &image = images[item.spriteId];
        QVERIFY(item.y >= 0 && item.y + image.height() <= 661);
        QVERIFY(hasVisibleInk(image, item.x));
    }
    QCOMPARE(actual.size(), 66);
    for (const auto &row : result->emitComments)
        QVERIFY(actual.contains(row.commentId));

    const int elapsed = rate == 1 ? 120 : 60;
    controller.rasterizePendingSpritesWithinBudget();
    if (worker) {
        controller.scheduleWorkerFrame(elapsed, elapsed);
        QTRY_VERIFY_WITH_TIMEOUT(!controller.m_workerBusy, 2000);
    } else {
        controller.runFrameSingleThread(elapsed, elapsed);
    }
    const auto next = controller.renderSnapshot();
    QCOMPARE(next->instances.size(), 66);
    for (const auto &item : next->instances) {
        if (item.spriteId != first->instances.first().spriteId)
            QVERIFY(item.x + item.widthEstimate <= 0);
    }
    QVERIFY(controller.takePendingSpriteUploads(1).isEmpty());
}

void DanmakuRasterHandoffTest::fullBatchRespectsDeadlinesAndRetriesInOrder() {
    DanmakuController controller;
    controller.m_frameTimer.stop();
    controller.setViewportSize(viewportWidth, 661);
    controller.setPlaybackPaused(false);

    QVariantList ordinary;
    for (int i = 0; i < 10; ++i)
        ordinary.append(comment(idAtSpeed(i, 120), QStringLiteral("ordinary-%1").arg(i), position - 1000));
    controller.appendComments(ordinary, position);
    const auto original = controller.renderSnapshot();
    QCOMPARE(original->instances.size(), 10);

    // Equal-width strings with the same velocity and lag tie on deadline.
    // Keep their FIFO order even though victims are chosen from the tail.
    QVariantList urgent;
    for (int i = 0; i < 3; ++i) {
        const auto text = i == 1 ? QStringLiteral("B") : QStringLiteral("A");
        urgent.append(comment(idAtSpeed(10 + i, 189), text, position - lagForExit(text, 1, 90)));
    }
    controller.appendComments(urgent, position);
    const auto snapshot = controller.renderSnapshot();
    const auto &rows = snapshot->instances;
    QCOMPARE(rows.size(), 13);
    QCOMPARE(rows[10].spriteId, rows[12].spriteId);
    QCOMPARE(rows[10].widthEstimate, rows[11].widthEstimate);
    for (int i = 0; i < 10; ++i)
        QCOMPARE(rows[i].spriteId, original->instances[i].spriteId);

    const auto first = controller.takePendingSpriteUploads(1);
    verifyBatch(first);
    QCOMPARE(first.size(), 8);
    for (int i = 0; i < 6; ++i)
        QCOMPARE(first[i].spriteId, rows[i].spriteId);
    QCOMPARE(first[6].spriteId, rows[10].spriteId);
    QCOMPARE(first[7].spriteId, rows[11].spriteId);

    QVERIFY(controller.rasterizePendingSpritesWithinBudget());
    const auto retried = controller.takePendingSpriteUploads(1);
    verifyBatch(retried);
    QCOMPARE(retried.size(), 4);
    for (int i = 0; i < 4; ++i)
        QCOMPARE(retried[i].spriteId, rows[i + 6].spriteId);
    QVERIFY(!controller.rasterizePendingSpritesWithinBudget());
    QVERIFY(controller.takePendingSpriteUploads(1).isEmpty());
}

void DanmakuRasterHandoffTest::protectedBatchDefersOverflowAcrossSeek() {
    DanmakuController controller;
    controller.m_frameTimer.stop();
    controller.setViewportSize(viewportWidth, 661);
    controller.setPlaybackPaused(false);
    QVariantList nearExit;
    for (int i = 0; i < 8; ++i) {
        const auto text = QString::number(i);
        nearExit.append(comment(idAtSpeed(i, 189), text, position - lagForExit(text, 1, 150)));
    }
    controller.appendComments(nearExit, position);
    const auto late = comment(idAtSpeed(8, 189), "last", position - lagForExit("last", 1, 75));
    controller.appendComments({late}, position);
    const auto before = controller.renderSnapshot();
    QCOMPARE(before->instances.size(), 9);
    const auto pending = before->instances.last().spriteId;
    QVERIFY(controller.m_textSpriteCache.isPending(pending));
    const auto full = controller.takePendingSpriteUploads(1);
    verifyBatch(full);
    QCOMPARE(full.size(), 8);
    for (int i = 0; i < 8; ++i)
        QCOMPARE(full[i].spriteId, before->instances[i].spriteId);

    controller.resetForSeek();
    QVERIFY(!controller.m_textSpriteCache.isPending(pending));
    controller.appendComments({late, nearExit.first()}, position);
    const auto restored = controller.takePendingSpriteUploads(1);
    QCOMPARE(restored.size(), 1);
    QCOMPARE(restored.first().spriteId, pending);
    // Retire an unacknowledged receipt and then an undelivered DPR batch.
    controller.setRenderDevicePixelRatio(1.25);
    const auto resized = controller.renderSnapshot();
    QCOMPARE(resized->instances.size(), 2);
    controller.resetForSeek();
    controller.resetGlyphSession();
    controller.appendComments({late}, position);
    const auto fresh = controller.takePendingSpriteUploads(1);
    QCOMPARE(fresh.size(), 1);
    QCOMPARE(fresh.first().image.devicePixelRatio(), 1.25);
    QCOMPARE(fresh.first().spriteId, controller.renderSnapshot()->instances.first().spriteId);
    for (const auto &old : resized->instances)
        QVERIFY(fresh.first().spriteId > old.spriteId);
    QVERIFY(!controller.rasterizePendingSpritesWithinBudget());
}

void DanmakuRasterHandoffTest::oversizedHeadCannotBlockAFittingExit() {
    DanmakuController controller;
    controller.m_frameTimer.stop();
    controller.setViewportSize(viewportWidth, 661);
    controller.setPlaybackPaused(false);
    controller.setPlaybackRate(2);
    controller.setRenderDevicePixelRatio(2);
    const auto nearExit = [](int i, const QString &text, int ms) {
        return comment(idAtSpeed(i, 189), text, position - lagForExit(text, 2, ms));
    };
    controller.appendComments({nearExit(0, "held", 160)}, position);
    controller.appendComments({nearExit(1, wideText(900), 60), nearExit(2, "short", 100)}, position);
    const auto snapshot = controller.renderSnapshot();
    QCOMPARE(snapshot->instances.size(), 3);
    const auto first = controller.takePendingSpriteUploads(1);
    verifyBatch(first);
    QCOMPARE(first.size(), 2);
    QCOMPARE(first.first().spriteId, snapshot->instances[0].spriteId);
    QCOMPARE(first.last().spriteId, snapshot->instances[2].spriteId);
    QVERIFY(controller.rasterizePendingSpritesWithinBudget());
    const auto next = controller.takePendingSpriteUploads(1);
    QCOMPARE(next.size(), 1);
    QVERIFY(next.first().image.sizeInBytes() > 512 * 1024);
    QCOMPARE(next.first().spriteId, snapshot->instances[1].spriteId);
    QVERIFY(!controller.rasterizePendingSpritesWithinBudget());
}

void DanmakuRasterHandoffTest::bytePressureRequeuesTwoLowerPriorityImages() {
    DanmakuController controller;
    controller.m_frameTimer.stop();
    controller.setViewportSize(viewportWidth, 661);
    controller.setPlaybackPaused(false);
    controller.setRenderDevicePixelRatio(2);
    QVariantList ordinary;
    for (int i = 0; i < 8; ++i)
        ordinary.append(comment(idAtSpeed(i, 120), QString::number(i), position - 1000));
    controller.appendComments(ordinary, position);
    const auto text = wideText(220);
    controller.appendComments({comment(idAtSpeed(8, 189), text, position - lagForExit(text, 1, 100))}, position);
    const auto snapshot = controller.renderSnapshot();
    const auto &rows = snapshot->instances;
    QCOMPARE(rows.size(), 9);
    for (int i = 0; i < 8; ++i)
        QCOMPARE(rows[i].widthEstimate, DanmakuRenderStyle::kMinWidthPx);
    const int bytesPerColumn = 2 * 2 * 4 * DanmakuRenderStyle::kItemHeightPx;
    const int ordinaryBytes = rows[0].widthEstimate * bytesPerColumn;
    const int urgentBytes = rows.last().widthEstimate * bytesPerColumn;
    QVERIFY(7 * ordinaryBytes + urgentBytes > 512 * 1024);
    QVERIFY(6 * ordinaryBytes + urgentBytes <= 512 * 1024);

    const auto batch = controller.takePendingSpriteUploads(1);
    verifyBatch(batch);
    QCOMPARE(batch.size(), 7);
    for (int i = 0; i < 6; ++i)
        QCOMPARE(batch[i].spriteId, rows[i].spriteId);
    QCOMPARE(batch.last().spriteId, rows.last().spriteId);
    QCOMPARE(batch.last().image.sizeInBytes(), urgentBytes);
    QVERIFY(controller.rasterizePendingSpritesWithinBudget());
    const auto retried = controller.takePendingSpriteUploads(1);
    QCOMPARE(retried.size(), 2);
    QCOMPARE(retried[0].spriteId, rows[6].spriteId);
    QCOMPARE(retried[1].spriteId, rows[7].spriteId);
    QVERIFY(!controller.rasterizePendingSpritesWithinBudget());
}

void DanmakuRasterHandoffTest::replayYieldsToNewExitsAndRetriesInOrder() {
    DanmakuController controller;
    controller.m_frameTimer.stop();
    controller.setViewportSize(viewportWidth, 661);
    controller.setPlaybackPaused(false);
    QVariantList ordinary;
    for (int i = 0; i < 8; ++i)
        ordinary.append(comment(idAtSpeed(i, 120), QString::number(i), position - 1000));
    controller.appendComments(ordinary, position);
    const auto original = controller.takePendingSpriteUploads(10);
    QCOMPARE(original.size(), 8);
    // The original receipt is still outstanding when the next node starts.
    QVERIFY(controller.takePendingSpriteUploads(11).isEmpty());
    QVERIFY(controller.rasterizePendingSpritesWithinBudget());
    for (int i = 0; i < 4; ++i)
        QVERIFY(!controller.rasterizePendingSpritesWithinBudget());

    QVariantList urgent;
    for (const auto &text : {QStringLiteral("12345"), QStringLiteral("54321"), QStringLiteral("12345")})
        urgent.append(comment(idAtSpeed(8 + urgent.size(), 189), text, position - lagForExit(text, 1, 150)));
    controller.appendComments(urgent, position);
    const auto snapshot = controller.renderSnapshot();
    QCOMPARE(snapshot->instances.size(), 11);
    QCOMPARE(snapshot->instances[8].spriteId, snapshot->instances[10].spriteId);
    // An obsolete sync cannot consume the new batch or move the observer backwards.
    QVERIFY(controller.takePendingSpriteUploads(10).isEmpty());
    const auto batch = controller.takePendingSpriteUploads(11);
    verifyBatch(batch);
    QCOMPARE(batch.size(), 8);
    for (int i = 0; i < 6; ++i) {
        QCOMPARE(batch[i].spriteId, original[i].spriteId);
        QCOMPARE(batch[i].image, original[i].image);
    }
    QCOMPARE(batch[6].spriteId, snapshot->instances[8].spriteId);
    QCOMPARE(batch[7].spriteId, snapshot->instances[9].spriteId);
    QVERIFY(hasVisibleInk(batch[6].image, snapshot->instances[8].x));
    QVERIFY(hasVisibleInk(batch[7].image, snapshot->instances[9].x));
    QVERIFY(controller.rasterizePendingSpritesWithinBudget());
    const auto retried = controller.takePendingSpriteUploads(11);
    verifyBatch(retried);
    QCOMPARE(retried.size(), 2);
    for (int i = 0; i < 2; ++i) {
        QCOMPARE(retried[i].spriteId, original[i + 6].spriteId);
        QCOMPARE(retried[i].image, original[i + 6].image);
    }
    QVERIFY(!controller.rasterizePendingSpritesWithinBudget());
    QVERIFY(controller.takePendingSpriteUploads(11).isEmpty());
    QCOMPARE(controller.renderSnapshot().get(), snapshot.get());
}

void DanmakuRasterHandoffTest::replayDoesNotBlockSmallerExits() {
    DanmakuController controller;
    controller.m_frameTimer.stop();
    controller.setViewportSize(viewportWidth, 661);
    controller.setPlaybackPaused(false);
    controller.setPlaybackRate(2);
    controller.setRenderDevicePixelRatio(2);
    const QStringList texts{QStringLiteral("12345"), wideText(900), QStringLiteral("54321")};
    QVector<DanmakuSpriteUpload> originals;
    for (int i = 0; i < texts.size(); ++i) {
        const int lag = lagForExit(texts[i], 2, 100 + i * 30);
        controller.appendComments({comment(idAtSpeed(i, 189), texts[i], position - lag)}, position);
        const auto batch = controller.takePendingSpriteUploads(20);
        QCOMPARE(batch.size(), 1);
        originals.append(batch.first());
    }
    QVERIFY(originals[1].image.sizeInBytes() > 512 * 1024);
    QVERIFY(controller.takePendingSpriteUploads(21).isEmpty());
    QVERIFY(controller.rasterizePendingSpritesWithinBudget());
    const auto batch = controller.takePendingSpriteUploads(21);
    verifyBatch(batch);
    QCOMPARE(batch.size(), 2);
    QCOMPARE(batch[0].spriteId, originals[0].spriteId);
    QCOMPARE(batch[1].spriteId, originals[2].spriteId);
    QCOMPARE(batch[0].image, originals[0].image);
    QCOMPARE(batch[1].image, originals[2].image);
    const auto snapshot = controller.renderSnapshot();
    QCOMPARE(snapshot->instances.size(), 3);
    QVERIFY(hasVisibleInk(batch[0].image, snapshot->instances[0].x));
    QVERIFY(hasVisibleInk(batch[1].image, snapshot->instances[2].x));
    QVERIFY(controller.rasterizePendingSpritesWithinBudget());
    const auto remaining = controller.takePendingSpriteUploads(21);
    verifyBatch(remaining);
    QCOMPARE(remaining.size(), 1);
    QCOMPARE(remaining[0].spriteId, originals[1].spriteId);
    QCOMPARE(remaining[0].image, originals[1].image);
    QVERIFY(!controller.rasterizePendingSpritesWithinBudget());
}

QTEST_MAIN(DanmakuRasterHandoffTest)
#include "danmaku_raster_handoff_test.moc"
