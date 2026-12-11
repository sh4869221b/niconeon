#include "danmaku/DanmakuTextSpriteCache.hpp"

#include "danmaku/DanmakuRenderStyle.hpp"

#include <QColor>
#include <QFont>
#include <QFontMetrics>
#include <QImage>
#include <QPainter>

#include <algorithm>
#include <cmath>
#include <limits>

namespace {
constexpr qint64 kRgbaBytesPerPixel = 4;

int rasterDprMilli(qreal dpr) {
    constexpr auto maxInt = std::numeric_limits<int>::max();
    if (!std::isfinite(dpr) || dpr > maxInt)
        return 0;

    const qreal rounded = std::round(std::max(dpr, qreal{1.0}) * 1000.0);
    return rounded <= maxInt ? static_cast<int>(rounded) : 0;
}
} // namespace

void DanmakuTextSpriteCache::clear() {
    m_widthCache.clear();
    m_spriteIds.clear();
    m_pendingRasters.clear();
    m_pendingRasterQueue.clear();
    m_widthMeasurementCount = 0;
}

DanmakuTextSpriteCache::EnsureResult DanmakuTextSpriteCache::ensureSprite(const QString &text, int fontPixelSize,
                                                                          qreal devicePixelRatio) {
    const int dprMilli = rasterDprMilli(devicePixelRatio);
    if (!dprMilli)
        return {};

    EnsureResult result;
    result.widthEstimate = ensureWidthEstimate(text, fontPixelSize);
    const SpriteKey key{
        text,
        fontPixelSize,
        dprMilli,
    };
    const auto spriteIt = m_spriteIds.constFind(key);
    if (spriteIt != m_spriteIds.constEnd()) {
        result.spriteId = spriteIt.value();
        return result;
    }

    result.spriteId = m_nextSpriteId++;
    m_spriteIds.insert(key, result.spriteId);
    const PendingRaster pending{
        key,
        result.spriteId,
        result.widthEstimate,
    };
    m_pendingRasters.insert(key, pending);
    m_pendingRasterQueue.enqueue(pending);
    result.queuedRaster = true;
    return result;
}

DanmakuSpriteUpload DanmakuTextSpriteCache::takePendingUpload(const QString &text, int fontPixelSize,
                                                              qreal devicePixelRatio) {
    const int dprMilli = rasterDprMilli(devicePixelRatio);
    if (!dprMilli)
        return {};
    const SpriteKey key{
        text,
        fontPixelSize,
        dprMilli,
    };
    const auto pendingIt = m_pendingRasters.constFind(key);
    if (pendingIt == m_pendingRasters.constEnd()) {
        return {};
    }

    const PendingRaster pending = pendingIt.value();
    DanmakuSpriteUpload upload;
    upload.spriteId = pending.spriteId;
    upload.logicalSize = QSize(pending.widthEstimate, DanmakuRenderStyle::kItemHeightPx);
    const qreal dpr = std::max(devicePixelRatio, qreal{1.0});
    upload.image =
        rasterizeSprite(text, fontPixelSize, pending.widthEstimate, rasterPixelSize(pending.widthEstimate, dpr), dpr);
    m_pendingRasters.remove(key);
    for (qsizetype i = 0; i < m_pendingRasterQueue.size(); ++i) {
        const PendingRaster &queued = m_pendingRasterQueue.at(i);
        if (queued.spriteId == pending.spriteId && queued.key == key) {
            m_pendingRasterQueue.removeAt(i);
            break;
        }
    }
    return upload;
}

QVector<DanmakuSpriteUpload> DanmakuTextSpriteCache::rasterizePendingSprites(int maxSprites, qint64 maxUploadBytes) {
    QVector<DanmakuSpriteUpload> uploads;
    if (maxSprites <= 0) {
        return uploads;
    }

    qint64 remainingBytes = maxUploadBytes;
    while (uploads.size() < maxSprites && !m_pendingRasterQueue.isEmpty()) {
        const PendingRaster pending = m_pendingRasterQueue.dequeue();
        const auto pendingIt = m_pendingRasters.constFind(pending.key);
        if (pendingIt == m_pendingRasters.constEnd() || pendingIt->spriteId != pending.spriteId) {
            continue;
        }

        const qreal dpr = pending.key.devicePixelRatioMilli / 1000.0;
        const QSize pixelSize = rasterPixelSize(pending.widthEstimate, dpr);
        if (pixelSize.isEmpty()) {
            m_pendingRasters.remove(pending.key);
            continue;
        }

        // Keep the first-sprite allowance so a large raster can make progress.
        if (maxUploadBytes > 0 && !uploads.isEmpty() && !fitsUploadBudget(pixelSize, remainingBytes)) {
            m_pendingRasterQueue.prepend(pending);
            break;
        }

        DanmakuSpriteUpload upload;
        upload.spriteId = pending.spriteId;
        upload.logicalSize = QSize(pending.widthEstimate, DanmakuRenderStyle::kItemHeightPx);
        upload.image =
            rasterizeSprite(pending.key.text, pending.key.fontPixelSize, pending.widthEstimate, pixelSize, dpr);
        if (maxUploadBytes > 0)
            remainingBytes -= upload.image.sizeInBytes();
        uploads.push_back(std::move(upload));
        m_pendingRasters.remove(pending.key);
    }

    return uploads;
}

int DanmakuTextSpriteCache::widthMeasurementCountForTesting() const {
    return m_widthMeasurementCount;
}

int DanmakuTextSpriteCache::pendingRasterCountForTesting() const {
    return m_pendingRasters.size();
}

int DanmakuTextSpriteCache::ensureWidthEstimate(const QString &text, int fontPixelSize) {
    const WidthKey key{
        text,
        fontPixelSize,
    };
    const auto it = m_widthCache.constFind(key);
    if (it != m_widthCache.constEnd()) {
        return it.value();
    }

    QFont font;
    font.setPixelSize(fontPixelSize);
    QFontMetrics metrics(font);
    const int textWidth = metrics.horizontalAdvance(text);
    const qint64 paddedWidth = qint64(textWidth) + DanmakuRenderStyle::kHorizontalPaddingPx * 2;
    const int widthEstimate = static_cast<int>(
        std::clamp(paddedWidth, qint64(DanmakuRenderStyle::kMinWidthPx), qint64(std::numeric_limits<int>::max())));
    m_widthCache.insert(key, widthEstimate);
    ++m_widthMeasurementCount;
    return widthEstimate;
}

QSize DanmakuTextSpriteCache::rasterPixelSize(int widthEstimate, qreal dpr) {
    constexpr auto maxDimension = std::numeric_limits<int>::max();
    if (widthEstimate <= 0 || !(dpr >= 1.0 && dpr <= maxDimension))
        return {};

    const qreal width = std::ceil(widthEstimate * dpr);
    const qreal height = std::ceil(DanmakuRenderStyle::kItemHeightPx * dpr);
    if (width > maxDimension || height > maxDimension)
        return {};

    const QSize size(static_cast<int>(width), static_cast<int>(height));
    return fitsUploadBudget(size, std::numeric_limits<qsizetype>::max()) ? size : QSize{};
}

bool DanmakuTextSpriteCache::fitsUploadBudget(const QSize &pixelSize, qint64 remainingBytes) {
    if (pixelSize.isEmpty() || remainingBytes <= 0)
        return false;

    // Every RGBA8888 scanline is already 32-bit aligned. Divide instead of
    // multiplying stride and height, which may exceed a signed byte count.
    const qint64 rowBytes = pixelSize.width() * kRgbaBytesPerPixel;
    return pixelSize.height() <= remainingBytes / rowBytes;
}

QImage DanmakuTextSpriteCache::rasterizeSprite(const QString &text, int fontPixelSize, int widthEstimate,
                                               const QSize &pixelSize, qreal dpr) const {
    QImage image(pixelSize, QImage::Format_RGBA8888_Premultiplied);
    if (image.isNull())
        return {};

    image.setDevicePixelRatio(dpr);
    image.fill(Qt::transparent);

    QPainter painter(&image);
    painter.setRenderHint(QPainter::TextAntialiasing, true);
    QFont font;
    font.setPixelSize(fontPixelSize);
    painter.setFont(font);
    painter.setPen(QColor(Qt::white));
    painter.drawText(
        QRectF(0.0, 0.0, static_cast<qreal>(widthEstimate), static_cast<qreal>(DanmakuRenderStyle::kItemHeightPx)),
        Qt::AlignVCenter | Qt::AlignHCenter, text);
    return image;
}

size_t qHash(const DanmakuTextSpriteCache::WidthKey &key, size_t seed) noexcept {
    seed = qHash(key.text, seed);
    return qHash(key.fontPixelSize, seed);
}

size_t qHash(const DanmakuTextSpriteCache::SpriteKey &key, size_t seed) noexcept {
    seed = qHash(key.text, seed);
    seed = qHash(key.fontPixelSize, seed);
    return qHash(key.devicePixelRatioMilli, seed);
}
