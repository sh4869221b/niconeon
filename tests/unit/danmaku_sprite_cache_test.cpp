#include "danmaku/DanmakuAtlasPacker.hpp"
#include "danmaku/DanmakuRenderStyle.hpp"
#include "danmaku/DanmakuTextSpriteCache.hpp"

#include <QFont>
#include <QImage>
#include <QPainter>
#include <QRect>
#include <QSize>
#include <QTest>
#include <QVector>

#include <array>
#include <cmath>
#include <limits>

namespace {
constexpr int textFontPixels = 24;

// The preflight-free raster recipe provides a golden image in the local font environment.
QImage goldenSprite(const QString &text, int logicalWidth, qreal dpr) {
    const QSize physicalSize(static_cast<int>(std::ceil(logicalWidth * dpr)),
                             static_cast<int>(std::ceil(DanmakuRenderStyle::kItemHeightPx * dpr)));
    QImage image(physicalSize, QImage::Format_RGBA8888_Premultiplied);
    image.setDevicePixelRatio(dpr);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::TextAntialiasing);
    QFont font;
    font.setPixelSize(textFontPixels);
    painter.setFont(font);
    painter.setPen(Qt::white);
    painter.drawText(QRectF(0, 0, logicalWidth, DanmakuRenderStyle::kItemHeightPx), Qt::AlignVCenter | Qt::AlignHCenter,
                     text);
    painter.end();
    return image;
}
} // namespace

class DanmakuSpriteCacheTest : public QObject {
    Q_OBJECT

  private slots:
    void atlasPackerDoesNotOverlap();
    void repeatedEnsureSpriteReusesWidthMeasurement();
    void differentDevicePixelRatioCreatesDifferentSprite();
    void pendingRasterBudgetDefersRemainingSprites();
    void byteBudgetPreservesFifoAndPixels_data();
    void byteBudgetPreservesFifoAndPixels();
    void oversizedFirstAndUnlimitedByteBudgets();
    void fractionalDprKeepsEagerAndQueuedPixels();
    void rasterSizingAndByteCheckRejectOverflow();
    void invalidDprAndUnrepresentableRasterDoNotBlockQueue();
    void takePendingUploadRemovesQueuedSprite();
    void clearKeepsSpriteIdsMonotonic();
    void immediateUploadKeepsExactDpr();
    void restoresAnUndeliveredKeyWithoutDuplicatingAnImage();
    void defersAnActiveBakedRasterInOriginalOrder();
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

void DanmakuSpriteCacheTest::byteBudgetPreservesFifoAndPixels_data() {
    QTest::addColumn<qreal>("dpr");
    QTest::addColumn<int>("budgetOffset");
    QTest::newRow("one byte short") << qreal{1.0} << -1;
    QTest::newRow("exact at fractional DPR") << qreal{1.25} << 0;
    QTest::newRow("one byte extra at rounded DPR") << qreal{1.3334} << 1;
}

void DanmakuSpriteCacheTest::byteBudgetPreservesFifoAndPixels() {
    QFETCH(qreal, dpr);
    QFETCH(int, budgetOffset);
    DanmakuTextSpriteCache cache;
    const std::array texts{QStringLiteral("first sprite"), QStringLiteral("second sprite is much wider"),
                           QStringLiteral("i")};
    std::array<DanmakuSpriteId, 3> ids{};
    std::array<QImage, 3> golden;
    const qreal queuedDpr = std::round(dpr * 1000.0) / 1000.0;
    for (size_t i = 0; i < texts.size(); ++i) {
        const auto sprite = cache.ensureSprite(texts[i], textFontPixels, dpr);
        QVERIFY(sprite.queuedRaster);
        ids[i] = sprite.spriteId;
        golden[i] = goldenSprite(texts[i], sprite.widthEstimate, queuedDpr);
    }
    QVERIFY(golden[0].sizeInBytes() > golden[2].sizeInBytes());
    QVERIFY(golden[2].sizeInBytes() + 1 < golden[1].sizeInBytes());
    QImage clear = golden[0].copy();
    clear.fill(Qt::transparent);
    QVERIFY(golden[0] != clear);
    const qint64 budget = golden[0].sizeInBytes() + golden[1].sizeInBytes() + budgetOffset;

    const auto first = cache.rasterizePendingSprites(8, budget);
    const qsizetype firstCount = budgetOffset < 0 ? 1 : 2;
    QCOMPARE(first.size(), firstCount);
    QCOMPARE(cache.pendingRasterCountForTesting(), 3 - firstCount);
    const auto reuse = cache.ensureSprite(texts[1], textFontPixels, dpr);
    QVERIFY(!reuse.queuedRaster);
    QCOMPARE(reuse.spriteId, ids[1]);
    const auto second = cache.rasterizePendingSprites(8, budget);
    QCOMPARE(first.size() + second.size(), 3);
    QCOMPARE(cache.pendingRasterCountForTesting(), 0);

    const auto all = first + second;
    for (qsizetype i = 0; i < all.size(); ++i) {
        QCOMPARE(all[i].spriteId, ids[i]);
        QCOMPARE(all[i].image.devicePixelRatio(), queuedDpr);
        QCOMPARE(all[i].image.bytesPerLine(), qsizetype(golden[i].width()) * 4);
        QCOMPARE(all[i].image, golden[i]);
    }
}

void DanmakuSpriteCacheTest::oversizedFirstAndUnlimitedByteBudgets() {
    DanmakuTextSpriteCache cache;
    const auto first = cache.ensureSprite(QStringLiteral("first"), textFontPixels, 1.25);
    const auto second = cache.ensureSprite(QStringLiteral("second"), textFontPixels, 1.25);
    const auto alone = cache.rasterizePendingSprites(8, 1);
    QCOMPARE(alone.size(), 1);
    QCOMPARE(alone.front().spriteId, first.spriteId);
    QVERIFY(alone.front().image.sizeInBytes() > 1);
    QCOMPARE(cache.pendingRasterCountForTesting(), 1);

    const auto third = cache.ensureSprite(QStringLiteral("third"), textFontPixels, 1.25);
    const auto unlimited = cache.rasterizePendingSprites(8, std::numeric_limits<qint64>::min());
    QCOMPARE(unlimited.size(), 2);
    QCOMPARE(unlimited[0].spriteId, second.spriteId);
    QCOMPARE(unlimited[1].spriteId, third.spriteId);

    cache.clear();
    cache.ensureSprite(QStringLiteral("first"), textFontPixels, 1.25);
    cache.ensureSprite(QStringLiteral("second"), textFontPixels, 1.25);
    QCOMPARE(cache.rasterizePendingSprites(8, std::numeric_limits<qint64>::max()).size(), 2);
}

void DanmakuSpriteCacheTest::fractionalDprKeepsEagerAndQueuedPixels() {
    const QString text(256, u'W');
    constexpr qreal rawDpr = 1.3334;
    constexpr qreal queuedDpr = 1.333;

    DanmakuTextSpriteCache eager;
    const auto sprite = eager.ensureSprite(text, textFontPixels, queuedDpr);
    const auto upload = eager.takePendingUpload(text, textFontPixels, rawDpr);
    QCOMPARE(upload.spriteId, sprite.spriteId);
    QCOMPARE(upload.logicalSize, QSize(sprite.widthEstimate, DanmakuRenderStyle::kItemHeightPx));
    QCOMPARE(upload.image.devicePixelRatio(), rawDpr);
    QCOMPARE(upload.image, goldenSprite(text, sprite.widthEstimate, rawDpr));

    DanmakuTextSpriteCache queued;
    const auto pending = queued.ensureSprite(text, textFontPixels, rawDpr);
    const auto uploads = queued.rasterizePendingSprites(8, 0);
    QCOMPARE(uploads.size(), 1);
    QCOMPARE(uploads.front().spriteId, pending.spriteId);
    QCOMPARE(uploads.front().logicalSize, upload.logicalSize);
    QCOMPARE(uploads.front().image.devicePixelRatio(), queuedDpr);
    QCOMPARE(uploads.front().image, goldenSprite(text, sprite.widthEstimate, queuedDpr));
    QVERIFY(upload.image.size() != uploads.front().image.size());
}

void DanmakuSpriteCacheTest::rasterSizingAndByteCheckRejectOverflow() {
    constexpr int maxDimension = std::numeric_limits<int>::max();
    constexpr qint64 stride = qint64(maxDimension) * 4;
    constexpr qint64 maxBytes = std::numeric_limits<qint64>::max();
    const QSize wide(maxDimension, 2);
    QVERIFY(DanmakuTextSpriteCache::fitsUploadBudget(wide, stride * 2));
    QVERIFY(!DanmakuTextSpriteCache::fitsUploadBudget(wide, stride * 2 - 1));
    QVERIFY(!DanmakuTextSpriteCache::fitsUploadBudget(wide, std::numeric_limits<qint64>::min()));
    QVERIFY(!DanmakuTextSpriteCache::fitsUploadBudget(QSize(0, 1), maxBytes));
    QVERIFY(!DanmakuTextSpriteCache::fitsUploadBudget(QSize(maxDimension, maxDimension), maxBytes));
    QVERIFY(DanmakuTextSpriteCache::rasterPixelSize(maxDimension, 2.0).isEmpty());
    QVERIFY(DanmakuTextSpriteCache::rasterPixelSize(80, std::numeric_limits<qreal>::infinity()).isEmpty());
}

void DanmakuSpriteCacheTest::invalidDprAndUnrepresentableRasterDoNotBlockQueue() {
    DanmakuTextSpriteCache cache;
    const QString visible = QStringLiteral("visible");
    const auto alreadyQueued = cache.ensureSprite(visible, textFontPixels, 1.0);
    for (const qreal dpr : {std::numeric_limits<qreal>::quiet_NaN(), std::numeric_limits<qreal>::infinity(),
                            std::numeric_limits<qreal>::max(), 2'147'484.0}) {
        const auto rejected = cache.ensureSprite(visible, textFontPixels, dpr);
        QCOMPARE(rejected.spriteId, DanmakuSpriteId{0});
        QVERIFY(!rejected.queuedRaster);
        QCOMPARE(cache.takePendingUpload(visible, textFontPixels, dpr).spriteId, DanmakuSpriteId{0});
    }
    QCOMPARE(cache.pendingRasterCountForTesting(), 1);

    constexpr qreal extremeDpr = 2'000'000.0;
    const auto invalidSize = cache.ensureSprite(QString(256, u'W'), textFontPixels, extremeDpr);
    QVERIFY(invalidSize.queuedRaster);
    QVERIFY(invalidSize.widthEstimate * extremeDpr > std::numeric_limits<int>::max());
    const auto last = cache.ensureSprite(QStringLiteral("last"), textFontPixels, 1.0);
    const auto batch = cache.rasterizePendingSprites(8, std::numeric_limits<qint64>::max());
    QCOMPARE(batch.size(), 2);
    QCOMPARE(batch[0].spriteId, alreadyQueued.spriteId);
    QCOMPARE(batch[1].spriteId, last.spriteId);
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

void DanmakuSpriteCacheTest::defersAnActiveBakedRasterInOriginalOrder() {
    using Priority = DanmakuTextSpriteCache::RasterPriority;
    DanmakuTextSpriteCache cache;
    const auto first = cache.ensureSprite(QStringLiteral("first"), 24, 1.25).spriteId;
    const auto original = cache.rasterizePendingSprites(1, 512 * 1024);
    QCOMPARE(original.size(), 1);
    const auto next = cache.ensureSprite(QStringLiteral("next"), 24, 1.25).spriteId;
    const auto urgent = cache.ensureSprite(QStringLiteral("urgent"), 24, 1.25).spriteId;
    const DanmakuTextSpriteCache::RasterPriorities priorities{
        {first, {Priority::Visible}}, {next, {Priority::Visible}}, {urgent, {Priority::NearExit, 24}}};
    QCOMPARE(cache.earliestPendingExit(priorities, 512 * 1024), urgent);
    QVERIFY(!cache.pendingRasterFits(urgent, 1));
    QVERIFY(cache.pendingRasterFits(urgent, 512 * 1024));
    cache.deferBakedRaster(first);
    cache.deferBakedRaster(first);
    const auto batch = cache.rasterizePendingSprites(8, 512 * 1024, priorities);
    QCOMPARE(batch.size(), 3);
    QCOMPARE(batch[0].spriteId, urgent);
    QCOMPARE(batch[1].spriteId, first);
    QCOMPARE(batch[1].image, original.first().image);
    QCOMPARE(batch[2].spriteId, next);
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
