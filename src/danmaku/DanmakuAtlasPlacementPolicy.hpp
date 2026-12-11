#pragma once

#include "danmaku/DanmakuAtlasPacker.hpp"

#include <QSet>
#include <QSize>
#include <QVector>

// A trial owns shelf and placement metadata only. Pixels, textures, and
// committed sprite records stay on the render owner until a plan succeeds.
class DanmakuAtlasPlacementPolicy {
  public:
    struct Page {
        DanmakuAtlasPacker packer;
        QVector<DanmakuAtlasPlacement> placed;
        quint64 inactivePixels = 0;
        bool rebuild = false;
    };
    struct Sprite {
        quint32 key = 0; // Existing raster cache identity, never text equality.
        bool alreadyPlaced = false;
        QVector<DanmakuAtlasRepackCandidate> tiles;
    };
    struct Selection {
        QVector<bool> accepted;
        QVector<qsizetype> attemptOrder;
        QVector<bool> reusePriority;
        bool pressured = false;
    };

    DanmakuAtlasPlacementPolicy(QSize pageSize, int pageLimit, QVector<Page> pages);
    static constexpr quint64 eligibleTick(quint64 tick, qint64 deadlineNs, qint64 readyNs) {
        return readyNs < deadlineNs ? tick : 0;
    }
    bool place(const Sprite &sprite);
    // Call for one source tick's render-ready subset, in source order. Existing
    // placements and previously accepted ticks are pinned throughout.
    Selection placeTick(const QVector<Sprite> &sprites);
    const QVector<Page> &pages() const {
        return m_pages;
    }

  private:
    // Mutates only a trial. The caller discards it if any tile fails to fit.
    bool stageSprite(const Sprite &sprite);
    bool placeTile(QVector<Page> &pages, const DanmakuAtlasRepackCandidate &tile) const;
    QSize m_pageSize;
    int m_pageLimit;
    QVector<Page> m_pages;
    QSet<quint32> m_committed;
};
