#include "danmaku/DanmakuAtlasPacker.hpp"
#include "danmaku/DanmakuController.hpp"
#include "danmaku/DanmakuTextSpriteCache.hpp"

#include <QRect>
#include <QSize>
#include <QTest>
#include <QVariantMap>
#include <QVector>

class DanmakuSpriteCacheTest : public QObject {
    Q_OBJECT

  private slots:
    void atlasPackerDoesNotOverlap();
    void repeatedEnsureSpriteReusesWidthMeasurement();
    void differentDevicePixelRatioCreatesDifferentSprite();
    void pendingRasterBudgetDefersRemainingSprites();
    void takePendingUploadRemovesQueuedSprite();
    void clearKeepsSpriteIdsMonotonic();
    void recreatesActiveRasterAcrossResets_data();
    void recreatesActiveRasterAcrossResets();
    void retriesAnInactiveRasterOnlyWhenRestored_data();
    void retriesAnInactiveRasterOnlyWhenRestored();
    void rapidRecreationsDoNotGrowReplayBatches();
};

void DanmakuSpriteCacheTest::atlasPackerDoesNotOverlap() {
    DanmakuAtlasPacker packer(QSize(256, 256));

    QVector<QRect> rects;
    rects.push_back(packer.insert(QSize(80, 42)));
    rects.push_back(packer.insert(QSize(96, 42)));
    rects.push_back(packer.insert(QSize(120, 42)));
    rects.push_back(packer.insert(QSize(64, 42)));

    for (const QRect &rect : rects) {
        QVERIFY(rect.isValid());
    }

    for (int i = 0; i < rects.size(); ++i) {
        for (int j = i + 1; j < rects.size(); ++j) {
            QVERIFY2(!rects[i].intersects(rects[j]), "atlas rectangles should not overlap");
        }
    }
}

void DanmakuSpriteCacheTest::repeatedEnsureSpriteReusesWidthMeasurement() {
    DanmakuTextSpriteCache cache;

    const auto first = cache.ensureSprite(QStringLiteral("same text"), 24, 1.0);
    const auto second = cache.ensureSprite(QStringLiteral("same text"), 24, 1.0);

    QVERIFY(first.queuedRaster);
    QVERIFY(!second.queuedRaster);
    QCOMPARE(first.spriteId, second.spriteId);
    QCOMPARE(cache.widthMeasurementCountForTesting(), 1);
}

void DanmakuSpriteCacheTest::differentDevicePixelRatioCreatesDifferentSprite() {
    DanmakuTextSpriteCache cache;

    const auto first = cache.ensureSprite(QStringLiteral("dpi text"), 24, 1.0);
    const auto second = cache.ensureSprite(QStringLiteral("dpi text"), 24, 2.0);

    QVERIFY(first.queuedRaster);
    QVERIFY(second.queuedRaster);
    QVERIFY(first.spriteId != second.spriteId);
}

void DanmakuSpriteCacheTest::pendingRasterBudgetDefersRemainingSprites() {
    DanmakuTextSpriteCache cache;

    cache.ensureSprite(QStringLiteral("alpha"), 24, 1.0);
    cache.ensureSprite(QStringLiteral("beta"), 24, 1.0);
    cache.ensureSprite(QStringLiteral("gamma"), 24, 1.0);

    const QVector<DanmakuSpriteUpload> firstBatch = cache.rasterizePendingSprites(2, 0);
    QCOMPARE(firstBatch.size(), 2);
    QCOMPARE(cache.pendingRasterCountForTesting(), 1);

    const QVector<DanmakuSpriteUpload> secondBatch = cache.rasterizePendingSprites(2, 0);
    QCOMPARE(secondBatch.size(), 1);
    QCOMPARE(cache.pendingRasterCountForTesting(), 0);
}

void DanmakuSpriteCacheTest::takePendingUploadRemovesQueuedSprite() {
    DanmakuTextSpriteCache cache;

    const auto first = cache.ensureSprite(QStringLiteral("eager"), 24, 1.0);
    QVERIFY(first.queuedRaster);

    const DanmakuSpriteUpload upload = cache.takePendingUpload(QStringLiteral("eager"), 24, 1.0);
    QCOMPARE(upload.spriteId, first.spriteId);
    QVERIFY(!upload.image.isNull());
    QCOMPARE(cache.pendingRasterCountForTesting(), 0);

    const QVector<DanmakuSpriteUpload> remaining = cache.rasterizePendingSprites(4, 0);
    QVERIFY(remaining.isEmpty());
}

void DanmakuSpriteCacheTest::clearKeepsSpriteIdsMonotonic() {
    DanmakuTextSpriteCache cache;

    const auto first = cache.ensureSprite(QStringLiteral("before clear"), 24, 1.0);
    QVERIFY(first.queuedRaster);

    cache.clear();

    const auto second = cache.ensureSprite(QStringLiteral("after clear"), 24, 1.0);
    QVERIFY(second.queuedRaster);
    QVERIFY(second.spriteId > first.spriteId);
}

namespace {
QVariantList commentPayload(const QString &id, const QString &text) {
    return {QVariantMap{{"comment_id", id}, {"text", text}, {"user_id", "node-recovery"}, {"at_ms", 0}}};
}
} // namespace

void DanmakuSpriteCacheTest::recreatesActiveRasterAcrossResets_data() {
    QTest::addColumn<QString>("transition");
    QTest::newRow("two-recreations-before-acknowledgement") << QStringLiteral("unchanged");
    QTest::newRow("seek-and-same-key") << QStringLiteral("seek");
    QTest::newRow("source-switch") << QStringLiteral("source");
    QTest::newRow("fractional-dpr-switch") << QStringLiteral("dpr");
}

void DanmakuSpriteCacheTest::recreatesActiveRasterAcrossResets() {
    QFETCH(QString, transition);
    DanmakuController controller;
    controller.setViewportSize(640, 192);
    controller.setPlaybackPaused(true);
    const QString originalText = QStringLiteral("retained text across node replacement");
    controller.appendComments(commentPayload(QStringLiteral("before"), originalText), 1000);
    const auto first = controller.takePendingSpriteUploads(100);
    QCOMPARE(first.size(), 1);
    QCOMPARE(controller.renderSnapshot()->instances.size(), 1);
    QVERIFY(controller.takePendingSpriteUploads(101).isEmpty());

    QString currentComment = QStringLiteral("before");
    if (transition == QStringLiteral("seek")) {
        controller.resetForSeek();
        currentComment = QStringLiteral("restored");
        controller.appendComments(commentPayload(currentComment, originalText), 1000);
    } else if (transition == QStringLiteral("source")) {
        controller.resetForSeek();
        controller.resetGlyphSession();
        currentComment = QStringLiteral("new-source");
        controller.appendComments(commentPayload(currentComment, QStringLiteral("new source only")), 1000);
    } else if (transition == QStringLiteral("dpr")) {
        controller.setRenderDevicePixelRatio(1.25);
    }
    const auto snapshot = controller.renderSnapshot();
    QCOMPARE(snapshot->instances.size(), 1);
    QCOMPARE(snapshot->instances.front().commentId, currentComment);
    const auto currentSprite = snapshot->instances.front().spriteId;
    const auto intermediate = controller.takePendingSpriteUploads(101);
    if (transition == QStringLiteral("source") || transition == QStringLiteral("dpr")) {
        QCOMPARE(intermediate.size(), 1);
        QCOMPARE(intermediate.front().spriteId, currentSprite);
    } else {
        QVERIFY(intermediate.isEmpty());
    }
    QVERIFY(controller.takePendingSpriteUploads(102).isEmpty());

    QVector<DanmakuSpriteUpload> recovered;
    auto pollLatestNode = [&] {
        if (recovered.isEmpty()) {
            recovered = controller.takePendingSpriteUploads(102);
        }
        return !recovered.isEmpty();
    };
    QTRY_VERIFY_WITH_TIMEOUT(pollLatestNode(), 1500);
    QCOMPARE(recovered.size(), 1);
    QCOMPARE(recovered.front().spriteId, currentSprite);
    QCOMPARE(controller.renderSnapshot()->instances.front().commentId, currentComment);
    if (transition == QStringLiteral("source")) {
        QVERIFY(currentSprite != first.front().spriteId);
        QVERIFY(recovered.front().image != first.front().image);
    } else if (transition == QStringLiteral("dpr")) {
        QVERIFY(currentSprite != first.front().spriteId);
        QCOMPARE(recovered.front().image.devicePixelRatio(), 1.25);
    } else {
        QCOMPARE(currentSprite, first.front().spriteId);
        QCOMPARE(recovered.front().image, first.front().image);
    }
    QTest::qWait(80);
    QVERIFY(controller.takePendingSpriteUploads(102).isEmpty());
}

void DanmakuSpriteCacheTest::retriesAnInactiveRasterOnlyWhenRestored_data() {
    QTest::addColumn<bool>("waitForGuiTick");
    QTest::newRow("before-gui-observes-new-consumer") << false;
    QTest::newRow("after-idle-gui-ticks") << true;
}

void DanmakuSpriteCacheTest::retriesAnInactiveRasterOnlyWhenRestored() {
    QFETCH(bool, waitForGuiTick);
    DanmakuController controller;
    controller.setViewportSize(640, 192);
    controller.setPlaybackPaused(true);
    const QString text = QStringLiteral("inactive shared image");
    controller.appendComments(commentPayload(QStringLiteral("initial"), text), 1000);
    const auto first = controller.takePendingSpriteUploads(200);
    QCOMPARE(first.size(), 1);
    controller.resetForSeek();
    QVERIFY(controller.renderSnapshot()->instances.isEmpty());
    QVERIFY(controller.takePendingSpriteUploads(201).isEmpty());
    if (waitForGuiTick) {
        QTest::qWait(80);
        QVERIFY(controller.takePendingSpriteUploads(201).isEmpty());
    }

    controller.appendComments(commentPayload(QStringLiteral("restored"), text), 1000);
    QVector<DanmakuSpriteUpload> restored;
    auto pollRestored = [&] {
        if (restored.isEmpty()) {
            restored = controller.takePendingSpriteUploads(201);
        }
        return !restored.isEmpty();
    };
    QTRY_VERIFY_WITH_TIMEOUT(pollRestored(), 1500);
    QCOMPARE(restored.size(), 1);
    QCOMPARE(restored.front().spriteId, first.front().spriteId);
    QCOMPARE(restored.front().image, first.front().image);
    QTest::qWait(80);
    QVERIFY(controller.takePendingSpriteUploads(201).isEmpty());
}

void DanmakuSpriteCacheTest::rapidRecreationsDoNotGrowReplayBatches() {
    DanmakuController controller;
    controller.setViewportSize(640, 192);
    controller.setPlaybackPaused(true);
    QVariantList comments;
    for (int i = 0; i < 18; ++i) {
        comments.append(commentPayload(QString::number(i), QStringLiteral("distinct %1").arg(i)).front());
    }
    controller.appendComments(comments, 1000);
    const auto frame = controller.renderSnapshot();
    QCOMPARE(frame->instances.size(), 18);
    QSet<DanmakuSpriteId> expected;
    for (const auto &instance : frame->instances) {
        expected.insert(instance.spriteId);
    }
    QSet<DanmakuSpriteId> original;
    bool originalDuplicate = false;
    auto originalComplete = [&] {
        for (const auto &upload : controller.takePendingSpriteUploads(300)) {
            originalDuplicate |= original.contains(upload.spriteId);
            original.insert(upload.spriteId);
        }
        return original == expected;
    };
    QTRY_VERIFY_WITH_TIMEOUT(originalComplete(), 1500);
    QVERIFY(!originalDuplicate);

    auto validateReplayBatch = [](const QVector<DanmakuSpriteUpload> &uploads) {
        QVERIFY(uploads.size() <= 8);
        qint64 bytes = 0;
        for (const auto &upload : uploads) {
            bytes += upload.image.sizeInBytes();
        }
        QVERIFY(bytes <= 512 * 1024);
    };
    for (quint64 consumer = 301; consumer < 307; consumer += 2) {
        QVERIFY(controller.takePendingSpriteUploads(consumer).isEmpty());
        QTest::qWait(110); // Let several producer ticks elapse before a consumer takes the batch.
        const auto uploads = controller.takePendingSpriteUploads(consumer + 1);
        QVERIFY(!uploads.isEmpty());
        validateReplayBatch(uploads);
    }
    // Lose the final intermediate node before the GUI has applied its handoff receipt.
    QVERIFY(controller.takePendingSpriteUploads(310).isEmpty());
    QSet<DanmakuSpriteId> recovered;
    bool invalidReceipt = false;
    auto finalComplete = [&] {
        const auto uploads = controller.takePendingSpriteUploads(310);
        validateReplayBatch(uploads);
        for (const auto &upload : uploads) {
            invalidReceipt |= !expected.contains(upload.spriteId) || recovered.contains(upload.spriteId);
            recovered.insert(upload.spriteId);
        }
        return recovered == expected;
    };
    QTRY_VERIFY_WITH_TIMEOUT(finalComplete(), 1500);
    QVERIFY(!invalidReceipt);
    QCOMPARE(controller.renderSnapshot().get(), frame.get());
    QTest::qWait(80);
    QVERIFY(controller.takePendingSpriteUploads(310).isEmpty());
}

QTEST_MAIN(DanmakuSpriteCacheTest)

#include "danmaku_sprite_cache_test.moc"
