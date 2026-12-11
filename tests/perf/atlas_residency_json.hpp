#pragma once

#include "danmaku/DanmakuRenderNodeItem.hpp"
#include "comment_timing_json.hpp"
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
    QJsonObject result{{"render_passes_including_warmup", qint64(trace.renderPasses)},
            {"dropped_observations", qint64(trace.droppedObservations)},
            {"atlas_capacity_pixels", qint64(trace.stages.atlasPageLimit) * 2048 * 2048},
            {"peak_pressure", QJsonObject{{"snapshot_sequence", qint64(trace.peakPressure.snapshotSequence)},
                                          {"unplaced_tiles", trace.peakPressure.unplacedTiles},
                                          {"active_tiles", peakTiles}}},
            {"frames", frames},
            {"comments", comments}};
    const auto &stages = trace.stages;
    if (stages.enabled) {
        QJsonArray receipts;
        auto stageIds = stages.rows.keys();
        std::sort(stageIds.begin(), stageIds.end());
        for (const auto &id : std::as_const(stageIds)) {
            const auto &row = *stages.rows.constFind(id);
            const auto time = [&](qint64 at) { return relativeTimestamp(at, epoch); };
            using Stage = DanmakuAtlasStageTrace::Stage;
            const auto stage = row.lastStage == Stage::ImageAbsent ? "image_absent" :
                               row.lastStage == Stage::WaitingForPlacement ? "unplaced" :
                               row.lastStage == Stage::Placed ? "placed" : "other_backend";
            using Pressure = DanmakuAtlasStageTrace::Pressure;
            const auto pressure = row.lastPressure == Pressure::ActiveAreaOverBudget ? "active_area_over_budget" :
                                  row.lastPressure == Pressure::NoFitAtPageLimit ? "no_fit_at_page_limit" :
                                  "unknown";
            const qint64 departure = row.lastSync < stages.syncTimes.size() ? stages.syncTimes[row.lastSync] : 0;
            receipts.append(QJsonObject{{"comment_id", id},
                                        {"sprite_id", qint64(row.sprite)},
                                        {"node", qint64(row.node)},
                                        {"first_sync_ns", time(row.activeAt)},
                                        {"mailbox_queued_ns", time(row.queuedAt)},
                                        {"mailbox_taken_ns", time(row.handedAt)},
                                        {"node_received_ns", time(row.receivedAt)},
                                        {"first_resident_ns", time(row.residentAt)},
                                        {"first_unplaced_ns", time(row.firstUnplacedAt)},
                                        {"last_unplaced_ns", time(row.lastUnplacedAt)},
                                        {"first_gl_ns", time(row.submittedAt)},
                                        {"last_present_sync_ns", time(stages.syncTimes[row.lastSync - 1])},
                                        {"first_absent_sync_ns", time(departure)},
                                        {"last_unplaced_reason", QString::fromLatin1(pressure)},
                                        {"last_sync_stage", QString::fromLatin1(stage)}});
        }
        if (stages.nodes != 1 || stages.invalid || stages.dropped || stages.fallbackPasses)
            errors.append(QStringLiteral("Atlas stage trace is incomplete or outside the one-node atlas workload"));
        result["stages"] = QJsonObject{{"schema", 2},
                                       {"base", "643e685faede592f2db38f6d8d00cedd0f63deeb"},
                                       {"nodes", qint64(stages.nodes)},
                                       {"invalid", qint64(stages.invalid)},
                                       {"dropped", qint64(stages.dropped)},
                                       {"fallback_passes", qint64(stages.fallbackPasses)},
                                       {"cutoff_ns", relativeTimestamp(stages.cutoffAt, epoch)},
                                       {"last_sync_ns", relativeTimestamp(stages.syncTimes.isEmpty() ? 0 :
                                                                            stages.syncTimes.constLast(), epoch)},
                                       {"overlay_width", stages.viewport.width()},
                                       {"overlay_height", stages.viewport.height()},
                                       {"device_pixel_ratio", stages.dpr},
                                       {"gl_vendor", stages.glVendor},
                                       {"gl_renderer", stages.glRenderer},
                                       {"gl_version", stages.glVersion},
                                       {"max_active_tile_pixels", qint64(stages.maxActiveTilePixels)},
                                       {"atlas_page_limit", stages.atlasPageLimit},
                                       {"peak_atlas_pages", qint64(stages.peakAtlasPages)},
                                       {"peak_atlas_cpu_backing_bytes", qint64(stages.peakAtlasBackingBytes)},
                                       {"shelf_gap_attempts", qint64(stages.shelfGapAttempts)},
                                       {"shelf_gap_placements", qint64(stages.shelfGapPlacements)},
                                       {"sync_count", stages.syncTimes.size()},
                                       {"receipts", receipts}};
    }
    return result;
}
} // namespace niconeon::perf
