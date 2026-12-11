#pragma once

#include "danmaku/DanmakuAtlasPacker.hpp"

#include <QImage>
#include <QRegion>
#include <cstring>
#include <optional>

// The final placements are shelf rectangles in physical pixels. Clear every
// hole, including retired areas no longer discoverable in the resident map.
inline std::optional<QRegion> danmakuAtlasRebuildHoles(const QRect &page,
                                                       const QVector<DanmakuAtlasPlacement> &placements) {
    constexpr qsizetype MaxTiles = 512;
    constexpr int MaxRegions = 1024;
    if (page.isEmpty() || placements.size() > MaxTiles)
        return std::nullopt;
    QRegion occupied;
    for (const auto &tile : placements) {
        if (tile.rect.isEmpty() || !page.contains(tile.rect) || occupied.intersects(tile.rect))
            return std::nullopt;
        occupied += tile.rect;
        if (occupied.rectCount() > MaxRegions)
            return std::nullopt;
    }
    auto holes = QRegion(page).subtracted(occupied);
    if (holes.rectCount() > MaxRegions)
        return std::nullopt;
    return holes;
}

// The caller verifies RGBA8888_Premultiplied, DPR 1 and page bounds before
// choosing the delta path. A zero texel is transparent premultiplied RGBA.
inline quint64 danmakuClearAtlasHoles(QImage &image, const QRegion &holes) {
    if (holes.isEmpty())
        return 0;
    auto *pixels = image.bits();
    const auto stride = image.bytesPerLine();
    quint64 clearedBytes = 0;
    for (const auto &rect : holes) {
        const auto bytes = qsizetype(rect.width()) * 4;
        for (int y = rect.top(); y <= rect.bottom(); ++y)
            std::memset(pixels + qsizetype(y) * stride + qsizetype(rect.left()) * 4, 0, size_t(bytes));
        clearedBytes += quint64(bytes) * quint64(rect.height());
    }
    return clearedBytes;
}
