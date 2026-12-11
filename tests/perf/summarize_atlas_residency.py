#!/usr/bin/env python3
"""Attribute renderer pressure without treating diagnostic timing as acceptance."""
import argparse
import json
import math
from pathlib import Path


def p95_ms(values):
    if not values:
        return None
    ordered = sorted(values)
    return round(ordered[math.ceil(len(ordered) * .95) - 1] / 1e6, 3)


def timings(raw):
    draws = {row["comment_id"]: row["elapsed_ns"] for row in raw.get("submission_samples", [])}
    intervals = {
        "admission_to_gui_ready": [],
        "raster_complete_to_gui_ready": [],
        "gui_ready_to_first_draw": [],
    }
    joined = 0
    for record in raw.get("comment_timings", {}).get("records", []):
        draw = draws.get(record["comment_id"])
        ready = record.get("gui_ready_elapsed_ns")
        if record["outcome"] != "activated" or draw is None or ready is None:
            continue
        joined += 1
        for name, start, end in (
            ("admission_to_gui_ready", record.get("admitted_elapsed_ns"), ready),
            ("raster_complete_to_gui_ready", record.get("raster_completed_elapsed_ns"), ready),
            ("gui_ready_to_first_draw", ready, draw),
        ):
            if start is not None:
                intervals[name].append(end - start)
    return {
        "joined_draw_ids": joined,
        "stages": {name: {"samples": len(values), "negative": sum(value < 0 for value in values),
                          "p95_ms": p95_ms(values)}
                   for name, values in intervals.items()},
    }


def shelf_placements(tiles, sort=True):
    """Replay the same shelf geometry on an empty 2048×2048 page."""
    shelves = []
    admitted = set()
    if sort:
        tiles = sorted(tiles, key=lambda tile: (-tile["height"], -tile["width"], tile["tile_key"]))
    for tile in tiles:
        w, h = tile["width"], tile["height"]
        for index, (height, next_x) in enumerate(shelves):
            if h <= height and next_x + w <= 2048:
                shelves[index] = (height, next_x + w)
                admitted.add(tile["tile_key"])
                break
        else:
            if sum(height for height, _ in shelves) + h <= 2048:
                shelves.append((h, w))
                admitted.add(tile["tile_key"])
    return admitted


def peak_pressure(peak):
    tiles = peak["active_tiles"]
    unplaced = [tile for tile in tiles if tile["page"] < 0]
    area = sum(tile["width"] * tile["height"] for tile in tiles)
    result = {"snapshot_sequence": peak["snapshot_sequence"],
              "active_tiles": len(tiles), "active_tile_pixels": area,
              "unplaced_tiles": len(unplaced), "page_capacity_pixels": 2048 * 2048 * 8}
    if len(unplaced) != peak["unplaced_tiles"]:
        raise ValueError("Incomplete peak tile snapshot")
    result["active_tile_area_exceeds_capacity"] = area > result["page_capacity_pixels"]
    replay = []
    pending_ids = {tile["tile_key"] for tile in unplaced}
    for page in range(8):
        protected_tiles = [tile for tile in tiles if tile["page"] == page]
        protected_ids = {tile["tile_key"] for tile in protected_tiles}
        ordered = lambda group: sorted(group, key=lambda tile: (-tile["height"], -tile["width"], tile["tile_key"]))
        old = shelf_placements(ordered(protected_tiles) + ordered(unplaced), sort=False)
        joint = shelf_placements(protected_tiles + unplaced)
        replay.append({
            "page": page,
            "protected_tiles": len(protected_tiles),
            "protected_pixels": sum(tile["width"] * tile["height"] for tile in protected_tiles),
            "protected_first_admitted_pending": len(old & pending_ids) if protected_ids <= old else None,
            "joint_order_admitted_pending": len(joint & pending_ids) if protected_ids <= joint else None,
        })
    result["empty_page_replay_protecting_all_active"] = replay
    return result


def summarize(raw):
    frames = raw["render_samples"]
    unresident = [frame for frame in frames if frame["unresident_unique"] > 0]
    meta = raw["metadata"]
    start = meta.get("measurement_start_elapsed_ns")
    feed_end = meta.get("feed_end_elapsed_ns")
    result = {
        "strict_success": raw["success"],
        "strict_errors": raw["errors"],
        "video_sha256": meta.get("video_sha256"),
        "gl_renderer": meta.get("gl_renderer"),
        "unresident_render_samples": len(unresident),
        "unresident_snapshot_sequences": len({frame["frame_sequence"] for frame in unresident}),
        "unresident_observations_distinct_sprite_per_render": sum(frame["unresident_unique"] for frame in unresident),
        "unresident_samples_at_eight_pages": sum(f["atlas_page_count"] == 8 for f in unresident),
        "peak_unresident_unique_sprites": max((frame["unresident_unique"] for frame in unresident), default=0),
        "repack_attempts": sum(frame["repack_attempts"] for frame in frames),
        "first_unresident_from_start_ms": (unresident[0]["elapsed_ns"] - start) / 1e6 if unresident and start else None,
        "feed_unresident_observations": sum(f["unresident_unique"] for f in unresident if f["elapsed_ns"] < feed_end)
        if feed_end is not None else None,
        "timeline": timings(raw),
    }
    if trace := raw.get("atlas_residency_trace"):
        rows = trace["frames"]
        comments = trace["comments"]
        result["trace"] = {
            "dropped_observations": trace["dropped_observations"],
            "sprite_passes_before_first_draw": sum(f["unresident_sprites_before_first_draw"] for f in rows),
            "sprite_passes_after_first_draw": sum(f["unresident_sprites_after_first_draw"] for f in rows),
            "sprite_passes_mixed": sum(f["unresident_sprites_mixed"] for f in rows),
            "ever_unresident_comments": len(comments),
            "comments_with_post_draw_unresident": sum(c["unresident_passes_after_first_draw"] > 0 for c in comments),
            "unresident_comments_never_drawn_by_trace_end": sum(not c["submitted_by_trace_end"] for c in comments),
            "fallback_draws_while_atlas_unresident": sum(f["fallback_draws_while_unresident"] for f in rows),
            "sampled_syncs_over_area_limit": sum(f["active_image_tile_pixels"] > trace["atlas_capacity_pixels"] for f in rows),
            "peak_pressure": peak_pressure(trace["peak_pressure"]) if trace["peak_pressure"]["snapshot_sequence"] else None,
        }
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("raw", nargs="+", type=Path)
    args = parser.parse_args()
    print(json.dumps([{"input": str(path), **summarize(json.loads(path.read_text(encoding="utf-8-sig")))}
                      for path in args.raw], indent=2))


if __name__ == "__main__":
    main()
