#pragma once

#include "danmaku/DanmakuRenderFrame.hpp"

#include <QFont>
#include <QHash>
#include <QString>

#include <compare>
#include <map>

class DanmakuTextSpriteCache {
  public:
    struct WidthKey {
        QString text;
        int fontPixelSize = 0;

        friend bool operator==(const WidthKey &lhs, const WidthKey &rhs) {
            return lhs.fontPixelSize == rhs.fontPixelSize && lhs.text == rhs.text;
        }
    };

    struct SpriteKey {
        QString text;
        int fontPixelSize = 0;
        int devicePixelRatioMilli = 1000;

        friend bool operator==(const SpriteKey &lhs, const SpriteKey &rhs) {
            return lhs.fontPixelSize == rhs.fontPixelSize && lhs.devicePixelRatioMilli == rhs.devicePixelRatioMilli &&
                   lhs.text == rhs.text;
        }
    };

    struct EnsureResult {
        DanmakuSpriteId spriteId = 0;
        int widthEstimate = 0;
        bool queuedRaster = false;
    };

    enum class RasterState { Registered, Pending, Painting, Baked, Delivered };
    struct PaintRecipe {
        DanmakuSpriteId id = 0;
        QString text;
        QFont font;
        QSize logicalSize;
        QSize pixelSize;
        qreal dpr = 1;
    };
    struct RasterPriority {
        enum Class { NearExit, Visible, Active };
        Class rank = Active;
        qreal remainingMs = 0;
        auto operator<=>(const RasterPriority &) const = default;
    };
    using RasterPriorities = QHash<DanmakuSpriteId, RasterPriority>;

    DanmakuTextSpriteCache() = default;

    void clear();
    EnsureResult registerSprite(const QString &text, int fontPixelSize, qreal devicePixelRatio);
    EnsureResult ensureSprite(const QString &text, int fontPixelSize, qreal devicePixelRatio);
    DanmakuSpriteUpload takePendingUpload(const QString &text, int fontPixelSize, qreal devicePixelRatio);
    bool requestRaster(DanmakuSpriteId id);
    bool isPending(DanmakuSpriteId id) const;
    bool awaitsDelivery(DanmakuSpriteId id) const;
    DanmakuSpriteId earliestPendingExit(const RasterPriorities &priorities) const;
    bool pendingRasterFits(DanmakuSpriteId id, qint64 bytes) const;
    void deferBakedRaster(DanmakuSpriteId id);
    bool hasPendingRasters() const;
    void suspendPendingRasters();
    void discardBakedRaster(DanmakuSpriteId id);
    void markDelivered(DanmakuSpriteId id);
    QVector<DanmakuSpriteUpload> rasterizePendingSprites(int maxSprites, qint64 maxUploadBytes,
                                                         const RasterPriorities &priorities = {});
    QVector<PaintRecipe> takePaintRecipes(int maxSprites, qint64 maxUploadBytes, const RasterPriorities &priorities);
    static DanmakuSpriteUpload paint(const PaintRecipe &recipe);
    bool finishPaint(const DanmakuSpriteUpload &upload);
    void cancelPaint(DanmakuSpriteId id);
    int widthMeasurementCountForTesting() const;
    int pendingRasterCountForTesting() const;

  private:
    friend class DanmakuSpriteCacheTest;
    friend class DanmakuRasterWorker;
    friend class StartupRasterProof;

    struct Raster {
        SpriteKey key;
        int widthEstimate;
        RasterState state = RasterState::Registered;
        quint64 requestOrder = 0;
    };

    static PaintRecipe paintRecipe(DanmakuSpriteId id, const Raster &raster, const QSize &pixelSize, qreal dpr);

    static bool measureInitialRecipe(PaintRecipe &recipe);
    static int measureWidth(const QString &text, const QFont &font);
    int ensureWidthEstimate(const QString &text, int fontPixelSize);
    static QSize rasterPixelSize(int widthEstimate, qreal dpr);
    static bool fitsUploadBudget(const QSize &pixelSize, qint64 remainingBytes);

    QHash<WidthKey, int> m_widthCache;
    QHash<SpriteKey, DanmakuSpriteId> m_spriteIds;
    QHash<DanmakuSpriteId, Raster> m_rasters;
    std::map<quint64, DanmakuSpriteId> m_pendingRasters;
    quint64 m_nextRequestOrder = 0;
    quint32 m_nextSpriteId = 1;
    int m_widthMeasurementCount = 0;
};

size_t qHash(const DanmakuTextSpriteCache::WidthKey &key, size_t seed = 0) noexcept;
size_t qHash(const DanmakuTextSpriteCache::SpriteKey &key, size_t seed = 0) noexcept;
