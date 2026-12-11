#include "danmaku/DanmakuAtlasPacker.hpp"
#include "danmaku/DanmakuTextSpriteCache.hpp"

#include <QRect>
#include <QSize>
#include <QTest>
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
    void immediateUploadKeepsExactDpr();
    void restoresAnUndeliveredKeyWithoutDuplicatingAnImage();
    void dispatchesRelevantPrioritiesWithFifoTiesAndIdenticalPixels();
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

void DanmakuSpriteCacheTest::immediateUploadKeepsExactDpr() {
    DanmakuTextSpriteCache cache;
    const QString text = QStringLiteral("fractional pixel size");
    const qreal dpr = 1.0004;
    const auto sprite = cache.ensureSprite(text, 24, dpr);
    const auto upload = cache.takePendingUpload(text, 24, dpr);
    QCOMPARE(upload.spriteId, sprite.spriteId);
    QCOMPARE(upload.image.devicePixelRatio(), dpr);
    QCOMPARE(upload.image.width(), sprite.widthEstimate + 1);
}

void DanmakuSpriteCacheTest::restoresAnUndeliveredKeyWithoutDuplicatingAnImage() {
    DanmakuTextSpriteCache cache;
    const QString text = QStringLiteral("Seek and hide keep this key");
    const auto registered = cache.registerSprite(text, 24, 1.25);
    QVERIFY(!registered.queuedRaster);
    QVERIFY(!cache.hasPendingRasters());
    QVERIFY(cache.requestRaster(registered.spriteId));
    cache.suspendPendingRasters();
    QVERIFY(!cache.hasPendingRasters());

    const auto restored = cache.ensureSprite(text, 24, 1.25);
    QCOMPARE(restored.spriteId, registered.spriteId);
    QVERIFY(restored.queuedRaster);
    QVERIFY(!cache.ensureSprite(text, 24, 1.25).queuedRaster);
    const auto withdrawn = cache.rasterizePendingSprites(8, 512 * 1024);
    QCOMPARE(withdrawn.size(), 1);
    QVERIFY(!cache.ensureSprite(text, 24, 1.25).queuedRaster);
    cache.discardBakedRaster(restored.spriteId);
    cache.discardBakedRaster(restored.spriteId);
    QVERIFY(!cache.hasPendingRasters());
    QVERIFY(cache.ensureSprite(text, 24, 1.25).queuedRaster);
    const auto ready = cache.rasterizePendingSprites(8, 512 * 1024);
    QCOMPARE(ready.size(), 1);
    QCOMPARE(ready.front().spriteId, restored.spriteId);
    QCOMPARE(ready.front().image, withdrawn.front().image);
    cache.markDelivered(restored.spriteId);
    cache.markDelivered(restored.spriteId);
    cache.discardBakedRaster(restored.spriteId);
    QVERIFY(!cache.ensureSprite(text, 24, 1.25).queuedRaster);
    QVERIFY(!cache.hasPendingRasters());

    cache.clear();
    const auto fresh = cache.ensureSprite(text, 24, 1.25);
    QVERIFY(fresh.spriteId > restored.spriteId);
    cache.markDelivered(restored.spriteId);
    QVERIFY(cache.isPending(fresh.spriteId));
}

void DanmakuSpriteCacheTest::dispatchesRelevantPrioritiesWithFifoTiesAndIdenticalPixels() {
    using Priority = DanmakuTextSpriteCache::RasterPriority;
    DanmakuTextSpriteCache cache;
    DanmakuTextSpriteCache control;
    const QVector<QString> texts{QStringLiteral("stale"),
                                 QStringLiteral("eligible A"),
                                 QStringLiteral("eligible B"),
                                 QString(350, QChar('W')),
                                 QStringLiteral("near the visible exit"),
                                 QStringLiteral("exiting first")};
    QVector<DanmakuSpriteId> ids;
    QHash<DanmakuSpriteId, QImage> expectedImages;
    for (const auto &text : texts) {
        ids.append(cache.ensureSprite(text, 24, 1.25).spriteId);
        const auto reference = control.ensureSprite(text, 24, 1.25);
        expectedImages.insert(reference.spriteId, control.takePendingUpload(text, 24, 1.25).image);
    }
    const DanmakuTextSpriteCache::RasterPriorities priorities{{ids[1], {Priority::Visible}},
                                                              {ids[2], {Priority::Visible}},
                                                              {ids[3], {Priority::Active}},
                                                              {ids[4], {Priority::NearExit, 175}},
                                                              {ids[5], {Priority::NearExit, 15}}};
    QVector<DanmakuSpriteId> delivered;
    for (int round = 0; round < texts.size(); ++round) {
        const auto batch = cache.rasterizePendingSprites(8, 512 * 1024, priorities);
        for (const auto &upload : batch) {
            delivered.append(upload.spriteId);
            QCOMPARE(upload.image, expectedImages.value(upload.spriteId));
            QCOMPARE(upload.image.devicePixelRatio(), 1.25);
        }
    }
    QCOMPARE(delivered, QVector<DanmakuSpriteId>({ids[5], ids[4], ids[1], ids[2], ids[3], ids[0]}));
    QVERIFY(expectedImages.value(ids[3]).width() > 2048);
    QVERIFY(!cache.hasPendingRasters());
}

QTEST_MAIN(DanmakuSpriteCacheTest)

#include "danmaku_sprite_cache_test.moc"
