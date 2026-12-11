#include "danmaku/DanmakuAtlasPlacementPolicy.hpp"

#include <QHash>
#include <algorithm>
#include <limits>
#include <numeric>
#include <utility>

DanmakuAtlasPlacementPolicy::DanmakuAtlasPlacementPolicy(QSize pageSize, int pageLimit, QVector<Page> pages)
    : m_pageSize(pageSize), m_pageLimit(pageLimit), m_pages(std::move(pages)) {}

bool DanmakuAtlasPlacementPolicy::placeTile(QVector<Page> &pages, const DanmakuAtlasRepackCandidate &tile,
                                           [[maybe_unused]] FailedTile *failure) const {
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
#ifdef NICONEON_ATLAS_REASON_QA
        if (failure)
            ++failure->recoveryPages;
#endif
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

bool DanmakuAtlasPlacementPolicy::stageSprite(const Sprite &sprite, FailedTile *failure) {
    if (sprite.alreadyPlaced || m_committed.contains(sprite.key))
        return true;
    if (sprite.tiles.isEmpty())
        return false;
    for (const auto &tile : sprite.tiles) {
#ifdef NICONEON_ATLAS_REASON_QA
        if (failure)
            *failure = {tile.size, 0};
#endif
        if (!placeTile(m_pages, tile, failure))
            return false;
    }
    m_committed.insert(sprite.key);
    return true;
}

bool DanmakuAtlasPlacementPolicy::place(const Sprite &sprite) {
    return tryPlace(sprite, nullptr);
}

bool DanmakuAtlasPlacementPolicy::tryPlace(const Sprite &sprite, FailedTile *failure) {
    if (sprite.alreadyPlaced || m_committed.contains(sprite.key))
        return true;
    auto trial = *this;
    if (!trial.stageSprite(sprite, failure))
        return false;
    *this = std::move(trial);
    return true;
}

#ifdef NICONEON_ATLAS_REASON_QA
DanmakuAtlasPlacementPolicy::Rejection
DanmakuAtlasPlacementPolicy::classifyRejection(const Sprite &sprite, const FailedTile &failure) const {
    Rejection result;
    result.firstFailedTile = failure.size;
    result.testedRecoveryPages = failure.recoveryPages;
    const auto pixels = [](QSize size) { return quint64(size.width()) * quint64(size.height()); };
    if (m_pageSize.isEmpty() || m_pageLimit <= 0 || sprite.tiles.isEmpty() ||
        pixels(m_pageSize) > std::numeric_limits<quint64>::max() / quint64(m_pageLimit))
        return result;
    result.budgetPixels = pixels(m_pageSize) * quint64(m_pageLimit);
    QHash<quint64, QSize> tiles;
    const auto account = [&](quint64 key, QSize size, quint64 &total) {
        if (size.isEmpty())
            return false;
        const auto found = tiles.constFind(key);
        if (found != tiles.cend())
            return found.value() == size;
        if (pixels(size) > std::numeric_limits<quint64>::max() - total)
            return false;
        total += pixels(size);
        tiles.insert(key, size);
        return true;
    };
    // Use the pre-attempt plan. Successful earlier members are protected.
    // The failed transaction's partial tiles were never committed.
    for (const auto &page : m_pages)
        for (const auto &tile : page.placed)
            if (!account(tile.spriteId, tile.rect.size(), result.protectedPixels))
                return result;
    bool oversize = false;
    for (const auto &tile : sprite.tiles) {
        if (!account(tile.spriteId, tile.size, result.additionalPixels))
            return result;
        result.maxCandidateTile = result.maxCandidateTile.expandedTo(tile.size);
        oversize |= tile.size.width() > m_pageSize.width() || tile.size.height() > m_pageSize.height();
    }
    if (oversize)
        result.reason = RejectReason::OversizeTile;
    else if (result.protectedPixels > result.budgetPixels ||
             result.additionalPixels > result.budgetPixels - result.protectedPixels)
        result.reason = RejectReason::AreaLimit;
    else
        result.reason = failure.recoveryPages ? RejectReason::RecoveryExhausted : RejectReason::ShelfGeometry;
    return result;
}
#endif

DanmakuAtlasPlacementPolicy::Selection DanmakuAtlasPlacementPolicy::placeTick(const QVector<Sprite> &sprites) {
    Selection selected;
    selected.accepted = QVector<bool>(sprites.size(), true);
    selected.attemptOrder.resize(sprites.size());
    selected.reusePriority = QVector<bool>(sprites.size(), false);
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
#ifdef NICONEON_ATLAS_REASON_QA
                        if (m_traceRejections) {
                            FailedTile failure;
                            selected.accepted[i] = tryPlace(member, &failure);
                            if (!selected.accepted.at(i))
                                selected.rejections.insert(i, classifyRejection(member, failure));
                            continue;
                        }
#endif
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
