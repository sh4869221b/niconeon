#pragma once

#include <QRect>
#include <QVector>
#include <algorithm>
#include <utility>

class DanmakuAtlasFreeRects {
  public:
    enum class Limit { None, Rectangles, Work };
    struct Meter {
        qsizetype remaining = 1'500'000;
        qsizetype tests = 0;
        qsizetype peakRectangles = 0;
        qsizetype rectangleLimitHits = 0;
        qsizetype workLimitHits = 0;
        bool step() {
            if (remaining == 0)
                return false;
            --remaining;
            ++tests;
            return true;
        }
    };
    static constexpr qsizetype RectangleLimit = 512;
    static constexpr qsizetype ScratchLimit = RectangleLimit * 4;

    void reset(QSize pageSize) {
        m_free = {QRect(QPoint(), pageSize)};
    }

    const QVector<QRect> &rectangles() const {
        return m_free;
    }

    // Overlapping free rectangles are allowed. Removing a new occupied area
    // from every intersecting rectangle prevents a later placement crossing it.
    Limit occupy(const QRect &used, Meter &meter) {
        QVector<QRect> kept;
        QVector<QRect> split;
        kept.reserve(m_free.size());
        for (const auto &region : m_free) {
            if (!meter.step())
                return Limit::Work;
            const QRect hit = region.intersected(used);
            if (hit.isEmpty()) {
                kept.push_back(region);
                continue;
            }
            const QRect pieces[] = {
                QRect(region.left(), region.top(), hit.left() - region.left(), region.height()),
                QRect(hit.right() + 1, region.top(), region.right() - hit.right(), region.height()),
                QRect(region.left(), region.top(), region.width(), hit.top() - region.top()),
                QRect(region.left(), hit.bottom() + 1, region.width(), region.bottom() - hit.bottom()),
            };
            for (const auto &piece : pieces)
                if (!piece.isEmpty())
                    split.push_back(piece);
        }
        // Only new pieces can introduce containment. The kept list was
        // already maximal, and changes commit only after the whole update.
        meter.peakRectangles = std::max(meter.peakRectangles, kept.size() + split.size());
        if (kept.size() + split.size() > ScratchLimit)
            return Limit::Rectangles;
        for (const auto &piece : std::as_const(split)) {
            bool covered = false;
            for (qsizetype i = 0; i < kept.size();) {
                if (!meter.step())
                    return Limit::Work;
                if (kept.at(i).contains(piece)) {
                    covered = true;
                    break;
                }
                if (piece.contains(kept.at(i))) {
                    kept.removeAt(i);
                    continue;
                }
                ++i;
            }
            if (!covered)
                kept.push_back(piece);
        }
        if (kept.size() > RectangleLimit)
            return Limit::Rectangles;
        m_free = std::move(kept);
        return Limit::None;
    }

  private:
    QVector<QRect> m_free;
};
