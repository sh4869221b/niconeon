#pragma once

#include "danmaku/DanmakuAtlasPacker.hpp"

#include <QColorSpace>
#include <QImage>
#include <QRegion>
#include <cstring>
#include <optional>

inline constexpr int DanmakuAtlasRegionLimit = 1024;

inline std::optional<QRegion> danmakuAtlasOccupiedRegion(const QRect &page,
                                                         const QVector<DanmakuAtlasPlacement> &placements) {
    constexpr qsizetype MaxTiles = 512;
    if (page.isEmpty() || placements.size() > MaxTiles)
        return std::nullopt;
    QRegion occupied;
    for (const auto &tile : placements) {
        if (tile.rect.isEmpty() || !page.contains(tile.rect) || occupied.intersects(tile.rect))
            return std::nullopt;
        occupied += tile.rect;
        if (occupied.rectCount() > DanmakuAtlasRegionLimit)
            return std::nullopt;
    }
    return occupied;
}

inline std::optional<QRegion> danmakuAtlasSubtractRegion(const QRegion &oldRegion, const QRegion &newRegion) {
    auto holes = oldRegion.subtracted(newRegion);
    if (holes.rectCount() > DanmakuAtlasRegionLimit)
        return std::nullopt;
    return holes;
}

// The final placements are shelf rectangles in physical pixels. Clear every
// hole, including retired areas no longer discoverable in the resident map.
inline std::optional<QRegion> danmakuAtlasRebuildHoles(const QRect &page,
                                                       const QVector<DanmakuAtlasPlacement> &placements) {
    const auto occupied = danmakuAtlasOccupiedRegion(page, placements);
    return occupied ? danmakuAtlasSubtractRegion(QRegion(page), *occupied) : std::nullopt;
}

// Mapping retirement never subtracts this history: the texels still exist.
inline void danmakuMarkAtlasWrite(std::optional<QRegion> &written, const QRect &rect) {
    if (!written)
        return;
    *written += rect;
    if (written->rectCount() > DanmakuAtlasRegionLimit)
        written.reset();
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

inline bool danmakuCopyAtlasTileRows(QImage &target, const QRect &targetRect, const QImage &source,
                                     const QRect &sourceRect) {
    constexpr auto Format = QImage::Format_RGBA8888_Premultiplied;
    if (!target.isDetached() || target.format() != Format || source.format() != Format ||
        target.devicePixelRatio() != 1.0 || source.devicePixelRatio() != 1.0 ||
        target.colorSpace() != source.colorSpace() || targetRect.isEmpty() || targetRect.size() != sourceRect.size() ||
        !target.rect().contains(targetRect) || !source.rect().contains(sourceRect))
        return false;

    auto *dstBits = target.bits();
    if (!dstBits)
        return false;
    const auto srcStride = source.bytesPerLine();
    const auto dstStride = target.bytesPerLine();
    const auto srcColumn = qsizetype(sourceRect.x()) * 4;
    const auto dstColumn = qsizetype(targetRect.x()) * 4;
    const auto bytes = qsizetype(targetRect.width()) * 4;
    if (srcColumn + bytes > srcStride || dstColumn + bytes > dstStride)
        return false;

    const auto sourceAddress = reinterpret_cast<quintptr>(source.constBits());
    const auto targetAddress = reinterpret_cast<quintptr>(dstBits);
    // Separately constructed QImages can wrap overlapping external memory.
    if (sourceAddress <= targetAddress ? targetAddress - sourceAddress < quintptr(source.sizeInBytes())
                                       : sourceAddress - targetAddress < quintptr(target.sizeInBytes()))
        return false;

    auto *dst = dstBits + qsizetype(targetRect.y()) * dstStride + dstColumn;
    const auto *src = source.constBits() + qsizetype(sourceRect.y()) * srcStride + srcColumn;
    for (int row = 0; row < targetRect.height(); ++row)
        std::memcpy(dst + qsizetype(row) * dstStride, src + qsizetype(row) * srcStride, size_t(bytes));
    return true;
}
