#pragma once

#include "danmaku/DanmakuRenderNodeItem.hpp"
#include <QJsonArray>
#include <QJsonObject>
#include <QStringList>
#include <algorithm>
#include <utility>

namespace niconeon::perf {
inline QJsonObject atlasResidencyJson(const QVector<DanmakuRenderFrameDiagnostics> &samples,
                                      const DanmakuAtlasResidencyTrace::Result &trace, qint64 epoch,
                                      QStringList &errors) {
    QJsonArray frames;
    for (const auto &frame : samples) {
        const auto &sample = frame.residencyTrace;
        if (!sample.renderSequence)
            continue;
        if (frame.unresidentUnique != sample.unresidentSpritesBeforeFirstDraw + sample.unresidentSpritesAfterFirstDraw +
                                          sample.unresidentSpritesMixed &&
            !errors.contains(QStringLiteral("Atlas trace does not partition the legacy unresident count")))
            errors.append(QStringLiteral("Atlas trace does not partition the legacy unresident count"));
        frames.append(QJsonObject{{"render_sequence", qint64(sample.renderSequence)},
                                  {"snapshot_sequence", qint64(frame.frameSequence)},
                                  {"elapsed_ns", frame.capturedAtNs - epoch},
                                  {"unresident_sprites_before_first_draw", sample.unresidentSpritesBeforeFirstDraw},
                                  {"unresident_sprites_after_first_draw", sample.unresidentSpritesAfterFirstDraw},
                                  {"unresident_sprites_mixed", sample.unresidentSpritesMixed},
                                  {"unresident_comments_before_first_draw", sample.unresidentCommentsBeforeFirstDraw},
                                  {"unresident_comments_after_first_draw", sample.unresidentCommentsAfterFirstDraw},
                                  {"missing_image_comments", sample.missingImageComments},
                                  {"placed_without_draw_comments", sample.placedWithoutDrawComments},
                                  {"fallback_draws_while_unresident", sample.fallbackDrawsWhileUnresident},
                                  {"allocation_attempted", sample.allocationAttempted},
                                  {"active_image_tile_pixels", qint64(sample.activeTilePixels)},
                                  {"visible_sprite_tile_pixels", qint64(sample.visibleTilePixels)},
                                  {"near_entry_only_sprite_tile_pixels", qint64(sample.nearEntryOnlyTilePixels)},
                                  {"unplaced_tiles_before_repack", sample.unplacedTilesBeforeRepack},
                                  {"reclaimable_pages", sample.reclaimablePages},
                                  {"unplaced_tiles_after_repack", sample.unplacedTilesAfterRepack},
                                  {"joint_repack_attempts", sample.jointRepackAttempts},
                                  {"joint_repack_successes", sample.jointRepackSuccesses}});
    }
    QJsonArray comments;
    auto ids = trace.comments.keys();
    std::sort(ids.begin(), ids.end());
    for (const auto &id : std::as_const(ids)) {
        const auto &entry = *trace.comments.constFind(id);
        comments.append(
            QJsonObject{{"comment_id", id},
                        {"first_unresident_elapsed_ns", entry.firstUnresidentNs - epoch},
                        {"last_unresident_elapsed_ns", entry.lastUnresidentNs - epoch},
                        {"max_consecutive_unresident_observation_span_ns", entry.maxUnresidentSpanNs},
                        {"unresident_passes_before_first_draw", entry.framesBeforeFirstDraw},
                        {"unresident_passes_after_first_draw", entry.framesAfterFirstDraw},
                        {"episodes_before_first_draw", entry.episodesBeforeFirstDraw},
                        {"episodes_after_first_draw", entry.episodesAfterFirstDraw},
                        {"episodes_ended_by_next_draw", entry.drewOnNextObservation},
                        {"episodes_ended_by_fallback_draw", entry.drewThroughFallback},
                        {"episodes_ended_by_other_wait", entry.otherWaitOnNextObservation},
                        {"episodes_ended_by_active_exit", entry.leftActive},
                        {"episode_open_at_trace_end", entry.episodeOpen},
                        {"last_observation_was_unresident", entry.lastObservedPass == entry.lastUnresidentPass},
                        {"submitted_by_trace_end", entry.submittedByTraceEnd}});
    }
    if (frames.isEmpty() || trace.droppedObservations)
        errors.append(QStringLiteral("Atlas residency trace unavailable or incomplete"));
    QJsonArray peakTiles;
    auto tiles = trace.peakPressure.activeTiles;
    std::sort(tiles.begin(), tiles.end(), [](const auto &a, const auto &b) { return a.key < b.key; });
    for (const auto &tile : std::as_const(tiles))
        peakTiles.append(QJsonObject{{"tile_key", qint64(tile.key)},
                                     {"width", tile.size.width()},
                                     {"height", tile.size.height()},
                                     {"page", tile.page},
                                     {"x", tile.pixels.x()},
                                     {"y", tile.pixels.y()}});
    return {{"render_passes_including_warmup", qint64(trace.renderPasses)},
            {"dropped_observations", qint64(trace.droppedObservations)},
            {"atlas_capacity_pixels", qint64(8) * 2048 * 2048},
            {"near_entry_margin_logical_pixels", 64},
            {"peak_pressure", QJsonObject{{"snapshot_sequence", qint64(trace.peakPressure.snapshotSequence)},
                                          {"unplaced_tiles", trace.peakPressure.unplacedTiles},
                                          {"active_tiles", peakTiles}}},
            {"frames", frames},
            {"comments", comments}};
}
} // namespace niconeon::perf
