#include "danmaku/DanmakuAtlasPlacementPolicy.hpp"

#include <QHash>
#include <algorithm>
#include <numeric>
#include <utility>

DanmakuAtlasPlacementPolicy::DanmakuAtlasPlacementPolicy(QSize pageSize, int pageLimit, QVector<Page> pages)
    : m_pageSize(pageSize), m_pageLimit(pageLimit), m_pages(std::move(pages)) {}

bool DanmakuAtlasPlacementPolicy::placeTile(QVector<Page> &pages, const DanmakuAtlasRepackCandidate &tile) const {
    for (auto &page : pages) {
        const auto rect = page.packer.insert(tile.size);
        if (!rect.isValid())
            continue;
        page.placed.push_back({tile.spriteId, rect});
        return true;
    }
    if (pages.size() < m_pageLimit) {
        DanmakuAtlasPacker packer(m_pageSize);
        const auto rect = packer.insert(tile.size);
        if (!rect.isValid())
            return false;
        pages.push_back({std::move(packer), {{tile.spriteId, rect}}, 0, false});
        return true;
    }
    QVector<int> order(pages.size());
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
        return std::as_const(pages)[a].inactivePixels > std::as_const(pages)[b].inactivePixels;
    });
    for (const int index : std::as_const(order)) {
        auto &page = pages[index];
        if (!page.inactivePixels)
            break;
        QVector<DanmakuAtlasRepackCandidate> pinned;
        pinned.reserve(page.placed.size());
        for (const auto &resident : std::as_const(page.placed))
            pinned.push_back({resident.spriteId, resident.rect.size()});
        auto repack = planDanmakuAtlasRepack(m_pageSize, std::move(pinned), {tile});
        if (repack.canCommit) {
            page = {std::move(repack.packer), std::move(repack.placements), 0, true};
            return true;
        }
    }
    return false;
}

bool DanmakuAtlasPlacementPolicy::stageSprite(const Sprite &sprite) {
    if (sprite.alreadyPlaced || m_committed.contains(sprite.key))
        return true;
    if (sprite.tiles.isEmpty())
        return false;
    for (const auto &tile : sprite.tiles)
        if (!placeTile(m_pages, tile))
            return false;
    m_committed.insert(sprite.key);
    return true;
}

bool DanmakuAtlasPlacementPolicy::place(const Sprite &sprite) {
    if (sprite.alreadyPlaced || m_committed.contains(sprite.key))
        return true;
    auto trial = *this;
    if (!trial.stageSprite(sprite))
        return false;
    *this = std::move(trial);
    return true;
}

DanmakuAtlasPlacementPolicy::Selection DanmakuAtlasPlacementPolicy::placeTick(const QVector<Sprite> &sprites) {
    Selection selected{QVector<bool>(sprites.size(), true), QVector<qsizetype>(sprites.size()),
                       QVector<bool>(sprites.size(), false), false};
    std::iota(selected.attemptOrder.begin(), selected.attemptOrder.end(), 0);
    auto originalOrder = *this;
    for (const auto &sprite : sprites) {
        // Keep one transaction for the full first pass. A failed candidate
        // discards this whole trial; only the pressure pass needs per-sprite copies.
        if (!originalOrder.stageSprite(sprite)) {
            QHash<quint32, int> multiplicity;
            for (const auto &member : sprites)
                ++multiplicity[member.key];
            selected.pressured = true;
            qsizetype next = 0;
            for (const bool reusePass : {true, false}) {
                for (qsizetype i = 0; i < sprites.size(); ++i) {
                    const auto &member = sprites.at(i);
                    const bool reusable = member.alreadyPlaced || multiplicity.value(member.key) > 1;
                    if (reusePass == reusable) {
                        selected.reusePriority[i] = reusable;
                        selected.attemptOrder[next++] = i;
                        selected.accepted[i] = place(member);
                    }
                }
            }
            return selected;
        }
    }
    *this = std::move(originalOrder);
    return selected;
}
