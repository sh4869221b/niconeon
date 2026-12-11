#include "danmaku/DanmakuTextSpriteCache.hpp"

#include "danmaku/DanmakuRenderStyle.hpp"

#include <QColor>
#include <QFont>
#include <QFontMetrics>
#include <QImage>
#include <QPainter>

#include <algorithm>
#include <cmath>

namespace {
int rasterDprMilli(qreal devicePixelRatio) {
    return std::max(1, static_cast<int>(std::lround(std::max(devicePixelRatio, 1.0) * 1000.0)));
}
} // namespace

void DanmakuTextSpriteCache::clear() {
    m_widthCache.clear();
    m_spriteIds.clear();
    m_rasters.clear();
    m_pendingRasters.clear();
    m_nextRequestOrder = 0;
    m_widthMeasurementCount = 0;
}

DanmakuTextSpriteCache::EnsureResult DanmakuTextSpriteCache::registerSprite(const QString &text, int fontPixelSize,
                                                                            qreal devicePixelRatio) {
    const SpriteKey key{text, fontPixelSize, rasterDprMilli(devicePixelRatio)};
    const auto spriteIt = m_spriteIds.constFind(key);
    if (spriteIt != m_spriteIds.constEnd()) {
        const auto id = spriteIt.value();
        return {id, m_rasters.constFind(id)->widthEstimate, false};
    }

    const auto id = m_nextSpriteId++;
    const int widthEstimate = ensureWidthEstimate(text, fontPixelSize);
    m_spriteIds.insert(key, id);
    m_rasters.insert(id, Raster{key, widthEstimate});
    return {id, widthEstimate, false};
}

DanmakuTextSpriteCache::EnsureResult DanmakuTextSpriteCache::ensureSprite(const QString &text, int fontPixelSize,
                                                                          qreal devicePixelRatio) {
    auto result = registerSprite(text, fontPixelSize, devicePixelRatio);
    result.queuedRaster = requestRaster(result.spriteId);
    return result;
}

bool DanmakuTextSpriteCache::requestRaster(DanmakuSpriteId id) {
    auto raster = m_rasters.find(id);
    if (raster == m_rasters.end() || raster->state != RasterState::Registered) {
        return false;
    }
    raster->state = RasterState::Pending;
    raster->requestOrder = m_nextRequestOrder++;
    m_pendingRasters.emplace(raster->requestOrder, id);
    return true;
}

bool DanmakuTextSpriteCache::isPending(DanmakuSpriteId id) const {
    const auto raster = m_rasters.constFind(id);
    return raster != m_rasters.cend() && raster->state == RasterState::Pending;
}

bool DanmakuTextSpriteCache::hasPendingRasters() const {
    return !m_pendingRasters.empty();
}

void DanmakuTextSpriteCache::suspendPendingRasters() {
    for (const auto &[order, id] : m_pendingRasters) {
        m_rasters.find(id)->state = RasterState::Registered;
    }
    m_pendingRasters.clear();
}

void DanmakuTextSpriteCache::discardBakedRaster(DanmakuSpriteId id) {
    auto raster = m_rasters.find(id);
    if (raster != m_rasters.end() && raster->state == RasterState::Baked) {
        raster->state = RasterState::Registered;
    }
}

void DanmakuTextSpriteCache::markDelivered(DanmakuSpriteId id) {
    auto raster = m_rasters.find(id);
    if (raster != m_rasters.end() && raster->state == RasterState::Baked) {
        raster->state = RasterState::Delivered;
    }
}

DanmakuSpriteUpload DanmakuTextSpriteCache::bakeSprite(DanmakuSpriteId id, const Raster &raster,
                                                       qreal devicePixelRatio) const {
    const auto &key = raster.key;
    return {id, QSize(raster.widthEstimate, DanmakuRenderStyle::kItemHeightPx),
            rasterizeSprite(key.text, key.fontPixelSize, raster.widthEstimate, devicePixelRatio)};
}

DanmakuSpriteUpload DanmakuTextSpriteCache::takePendingUpload(const QString &text, int fontPixelSize,
                                                              qreal devicePixelRatio) {
    const auto id = m_spriteIds.value({text, fontPixelSize, rasterDprMilli(devicePixelRatio)});
    if (!isPending(id)) {
        return {};
    }
    auto raster = m_rasters.find(id);
    auto upload = bakeSprite(id, *raster, devicePixelRatio);
    m_pendingRasters.erase(raster->requestOrder);
    raster->state = upload.image.isNull() ? RasterState::Registered : RasterState::Delivered;
    return upload;
}

QVector<DanmakuSpriteUpload> DanmakuTextSpriteCache::rasterizePendingSprites(int maxSprites, qint64 maxUploadBytes,
                                                                             const RasterPriorities &priorities) {
    QVector<DanmakuSpriteUpload> uploads;
    if (maxSprites <= 0 || m_pendingRasters.empty()) {
        return uploads;
    }

    QVector<DanmakuSpriteId> preferred;
    preferred.reserve(priorities.size());
    for (auto it = priorities.cbegin(); it != priorities.cend(); ++it) {
        if (isPending(it.key())) {
            preferred.append(it.key());
        }
    }
    const auto preferredCount = std::min<qsizetype>(maxSprites, preferred.size());
    std::partial_sort(preferred.begin(), preferred.begin() + preferredCount, preferred.end(),
                      [this, &priorities](DanmakuSpriteId a, DanmakuSpriteId b) {
                          if (priorities.value(a) != priorities.value(b)) {
                              return priorities.value(a) < priorities.value(b);
                          }
                          return m_rasters.constFind(a)->requestOrder < m_rasters.constFind(b)->requestOrder;
                      });

    qint64 totalUploadBytes = 0;
    for (int attempt = 0; attempt < maxSprites && !m_pendingRasters.empty(); ++attempt) {
        const auto id = attempt < preferredCount ? preferred[attempt] : m_pendingRasters.begin()->second;
        auto raster = m_rasters.find(id);
        auto upload = bakeSprite(id, *raster, raster->key.devicePixelRatioMilli / 1000.0);
        const qint64 bytes = upload.image.sizeInBytes();
        if (maxUploadBytes > 0 && !uploads.isEmpty() && bytes > maxUploadBytes - totalUploadBytes) {
            break;
        }

        m_pendingRasters.erase(raster->requestOrder);
        if (upload.image.isNull()) {
            raster->state = RasterState::Registered;
            continue;
        }
        raster->state = RasterState::Baked;
        totalUploadBytes += bytes;
        uploads.push_back(std::move(upload));
        if (maxUploadBytes > 0 && totalUploadBytes >= maxUploadBytes) {
            break;
        }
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
    const int paddedWidth = textWidth + DanmakuRenderStyle::kHorizontalPaddingPx * 2;
    const int widthEstimate = std::max(DanmakuRenderStyle::kMinWidthPx, paddedWidth);
    m_widthCache.insert(key, widthEstimate);
    ++m_widthMeasurementCount;
    return widthEstimate;
}

QImage DanmakuTextSpriteCache::rasterizeSprite(const QString &text, int fontPixelSize, int widthEstimate,
                                               qreal devicePixelRatio) const {
    const qreal dpr = std::max(devicePixelRatio, 1.0);
    const QSize pixelSize(std::max(1, static_cast<int>(std::ceil(widthEstimate * dpr))),
                          std::max(1, static_cast<int>(std::ceil(DanmakuRenderStyle::kItemHeightPx * dpr))));

    QImage image(pixelSize, QImage::Format_RGBA8888_Premultiplied);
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
