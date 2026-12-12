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
#include <utility>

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
    m_rasters.clear();
    m_pendingRasters.clear();
    m_nextRequestOrder = 0;
    m_widthMeasurementCount = 0;
}

DanmakuTextSpriteCache::EnsureResult DanmakuTextSpriteCache::registerSprite(const QString &text, int fontPixelSize,
                                                                            qreal devicePixelRatio) {
    const int dprMilli = rasterDprMilli(devicePixelRatio);
    if (!dprMilli) {
        return {};
    }
    const SpriteKey key{text, fontPixelSize, dprMilli};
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

bool DanmakuTextSpriteCache::setSpriteConsumer(quint64 consumerId) {
    return std::exchange(m_spriteConsumerId, consumerId) != consumerId;
}

bool DanmakuTextSpriteCache::requestRaster(DanmakuSpriteId id) {
    auto raster = m_rasters.find(id);
    if (raster == m_rasters.end()) {
        return false;
    }
    const bool needsReplay = raster->state == RasterState::Delivered && raster->deliveredTo != m_spriteConsumerId;
    if (raster->state != RasterState::Registered && !needsReplay) {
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

bool DanmakuTextSpriteCache::awaitsDelivery(DanmakuSpriteId id) const {
    const auto raster = m_rasters.constFind(id);
    return raster != m_rasters.cend() &&
           (raster->state == RasterState::Pending || raster->state == RasterState::Painting ||
            raster->state == RasterState::Baked);
}

DanmakuSpriteId DanmakuTextSpriteCache::earliestPendingExit(const RasterPriorities &priorities,
                                                            qint64 availableBytes) const {
    DanmakuSpriteId earliest = 0;
    for (auto it = priorities.cbegin(); it != priorities.cend(); ++it) {
        if (it->rank != RasterPriority::NearExit || !pendingRasterFits(it.key(), availableBytes)) {
            continue;
        }
        const auto best = priorities.value(earliest);
        if (!earliest || *it < best ||
            (*it == best &&
             m_rasters.constFind(it.key())->requestOrder < m_rasters.constFind(earliest)->requestOrder)) {
            earliest = it.key();
        }
    }
    return earliest;
}

bool DanmakuTextSpriteCache::pendingRasterFits(DanmakuSpriteId id, qint64 bytes) const {
    const auto raster = m_rasters.constFind(id);
    return raster != m_rasters.cend() && raster->state == RasterState::Pending &&
           fitsUploadBudget(rasterPixelSize(raster->widthEstimate, raster->key.devicePixelRatioMilli / 1000.0), bytes);
}

void DanmakuTextSpriteCache::deferBakedRaster(DanmakuSpriteId id) {
    auto raster = m_rasters.find(id);
    if (raster != m_rasters.end() && raster->state == RasterState::Baked) {
        raster->state = RasterState::Pending;
        m_pendingRasters.emplace(raster->requestOrder, id);
    }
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

void DanmakuTextSpriteCache::markDelivered(DanmakuSpriteId id, quint64 consumerId) {
    auto raster = m_rasters.find(id);
    if (raster != m_rasters.end() && raster->state == RasterState::Baked) {
        raster->state = RasterState::Delivered;
        raster->deliveredTo = consumerId;
    }
}

DanmakuTextSpriteCache::PaintRecipe DanmakuTextSpriteCache::paintRecipe(DanmakuSpriteId id, const Raster &raster,
                                                                        const QSize &pixelSize, qreal dpr) {
    QFont font;
    font.setPixelSize(raster.key.fontPixelSize);
    return {
        id, raster.key.text, std::move(font), QSize(raster.widthEstimate, DanmakuRenderStyle::kItemHeightPx), pixelSize,
        dpr};
}

bool DanmakuTextSpriteCache::finishPaint(const DanmakuSpriteUpload &upload) {
    auto raster = m_rasters.find(upload.spriteId);
    if (raster == m_rasters.end() || raster->state != RasterState::Painting)
        return false;
    raster->state = upload.image.isNull() ? RasterState::Registered : RasterState::Baked;
    return !upload.image.isNull();
}

void DanmakuTextSpriteCache::cancelPaint(DanmakuSpriteId id) {
    auto raster = m_rasters.find(id);
    if (raster != m_rasters.end() && raster->state == RasterState::Painting)
        raster->state = RasterState::Registered;
}

DanmakuSpriteUpload DanmakuTextSpriteCache::takePendingUpload(const QString &text, int fontPixelSize,
                                                              qreal devicePixelRatio) {
    const int dprMilli = rasterDprMilli(devicePixelRatio);
    if (!dprMilli) {
        return {};
    }
    const auto id = m_spriteIds.value({text, fontPixelSize, dprMilli});
    if (!isPending(id)) {
        return {};
    }
    auto raster = m_rasters.find(id);
    const qreal dpr = std::max(devicePixelRatio, qreal{1.0});
    auto upload = paint(paintRecipe(id, *raster, rasterPixelSize(raster->widthEstimate, dpr), dpr));
    m_pendingRasters.erase(raster->requestOrder);
    raster->state = upload.image.isNull() ? RasterState::Registered : RasterState::Delivered;
    raster->deliveredTo = m_spriteConsumerId;
    return upload;
}

QVector<DanmakuSpriteUpload> DanmakuTextSpriteCache::rasterizePendingSprites(int maxSprites, qint64 maxUploadBytes,
                                                                             const RasterPriorities &priorities) {
    QVector<DanmakuSpriteUpload> uploads;
    for (const auto &recipe : takePaintRecipes(maxSprites, maxUploadBytes, priorities)) {
        auto upload = paint(recipe);
        if (finishPaint(upload))
            uploads.push_back(std::move(upload));
    }
    return uploads;
}

QVector<DanmakuTextSpriteCache::PaintRecipe>
DanmakuTextSpriteCache::takePaintRecipes(int maxSprites, qint64 maxUploadBytes, const RasterPriorities &priorities) {
    QVector<PaintRecipe> recipes;
    if (maxSprites <= 0 || m_pendingRasters.empty()) {
        return recipes;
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

    qint64 remainingBytes = maxUploadBytes;
    bool fillingExitGaps = false;
    for (int attempt = 0; attempt < maxSprites && !m_pendingRasters.empty(); ++attempt) {
        auto id = attempt < preferredCount ? preferred[attempt] : m_pendingRasters.begin()->second;
        // A new node may need several near-exit sprites in a single sync. After
        // skipping a non-fitting exit the prefix can contain already baked IDs.
        // Select only pending exits from then on, preserving the first-image allowance.
        if (!fillingExitGaps && !recipes.isEmpty() && maxUploadBytes > 0 &&
            priorities.value(id).rank == RasterPriority::NearExit && !pendingRasterFits(id, remainingBytes))
            fillingExitGaps = true;
        if (fillingExitGaps) {
            id = earliestPendingExit(priorities, remainingBytes);
            if (!id)
                break;
        }
        auto raster = m_rasters.find(id);
        const qreal dpr = raster->key.devicePixelRatioMilli / 1000.0;
        const auto pixelSize = rasterPixelSize(raster->widthEstimate, dpr);
        // Keep the first-sprite allowance so a large raster can make progress.
        if (!pixelSize.isEmpty() && maxUploadBytes > 0 && !recipes.isEmpty() &&
            !fitsUploadBudget(pixelSize, remainingBytes)) {
            break;
        }
        m_pendingRasters.erase(raster->requestOrder);
        if (pixelSize.isEmpty()) {
            raster->state = RasterState::Registered;
            continue;
        }
        raster->state = RasterState::Painting;
        if (maxUploadBytes > 0)
            remainingBytes = fitsUploadBudget(pixelSize, remainingBytes)
                                 ? remainingBytes - pixelSize.width() * kRgbaBytesPerPixel * pixelSize.height()
                                 : 0;
        recipes.push_back(paintRecipe(id, *raster, pixelSize, dpr));
        if (maxUploadBytes > 0 && remainingBytes <= 0) {
            break;
        }
    }
    return recipes;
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

DanmakuSpriteUpload DanmakuTextSpriteCache::paint(const PaintRecipe &recipe) {
    if (recipe.pixelSize.isEmpty())
        return {recipe.id, recipe.logicalSize, {}};

    QImage image(recipe.pixelSize, QImage::Format_RGBA8888_Premultiplied);
    if (image.isNull())
        return {recipe.id, recipe.logicalSize, {}};

    image.setDevicePixelRatio(recipe.dpr);
    image.fill(Qt::transparent);
    {
        QPainter painter(&image);
        painter.setRenderHint(QPainter::TextAntialiasing, true);
        painter.setFont(recipe.font);
        painter.setPen(QColor(Qt::white));
        painter.drawText(QRectF(QPointF(0.0, 0.0), QSizeF(recipe.logicalSize)), Qt::AlignVCenter | Qt::AlignHCenter,
                         recipe.text);
    }
    return {recipe.id, recipe.logicalSize, std::move(image)};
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
