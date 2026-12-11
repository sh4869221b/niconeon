#!/usr/bin/env python3
"""Attribute renderer pressure without treating diagnostic timing as acceptance."""
import argparse
from collections import Counter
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


def admission_outcomes(raw):
    admitted = set(raw["admitted_ids"])
    submitted = {row["comment_id"] for row in raw["submission_samples"]}
    timings_by_id = {row["comment_id"]: row for row in raw["comment_timings"]["records"]}
    missing = admitted - submitted
    summary = raw["summary"]
    complete_ids = (not raw.get("admission_observer_overflow") and not summary.get("diagnostics_overflow") and
                    len(admitted) == len(raw["admitted_ids"]) == summary["admitted"] and
                    len(submitted) == len(raw["submission_samples"]) == summary["submitted_unique"])
    result = {"admission_observation_complete": complete_ids,
              "observed_admitted_unique": len(admitted), "observed_submitted_unique": len(submitted),
              "admitted_without_submission": len(missing) if complete_ids else None,
              "submitted_without_admission": len(submitted - admitted) if complete_ids else None,
              "activated_without_submission":
                  sum(timings_by_id.get(comment_id, {}).get("outcome") == "activated" for comment_id in missing)
                  if complete_ids and not raw["comment_timings"].get("overflow") else None}
    trace = raw.get("atlas_residency_trace")
    if trace is None:
        return result
    comments_by_id = {row["comment_id"]: row for row in trace["comments"]}
    complete_trace = (complete_ids and bool(trace["frames"]) and not trace["dropped_observations"] and
                      not any(error.startswith("Atlas trace does not partition") for error in raw["errors"]))
    if not complete_trace:
        result["atlas_trace_observations_for_admitted_without_submission"] = None
        return result
    reason_counts = {
        "unresident_then_left_active": 0,
        "last_unresident_still_active_at_cut": 0,
        "unresident_history_other_last_observation": 0,
        "no_unresident_observation": 0,
    }
    for comment_id in sorted(missing):
        row = comments_by_id.get(comment_id)
        if row is None:
            reason_counts["no_unresident_observation"] += 1
        elif row["episode_open_at_trace_end"]:
            reason_counts["last_unresident_still_active_at_cut"] += 1
        elif row["last_observation_was_unresident"] and row["episodes_ended_by_active_exit"]:
            reason_counts["unresident_then_left_active"] += 1
        else:
            reason_counts["unresident_history_other_last_observation"] += 1
    result["atlas_trace_observations_for_admitted_without_submission"] = reason_counts
    return result


def placement_rejection_reasons(raw):
    summary = raw["summary"]
    pages = summary["policy_atlas_page_budget"]
    assert 1 <= pages <= 8
    budget = pages * 2048 * 2048
    counts = Counter({"oversize_tile": 0, "area_limit": 0, "shelf_geometry": 0, "recovery_exhausted": 0})
    free = raw.get("atlas_allocator") == "free_rectangles"
    if free:
        counts.update({"free_geometry": 0, "rectangle_limit": 0, "work_limit": 0})
    max_required = 0
    skips = set()
    errors = []
    for row in raw["atlas_placement_events"]:
        evidence = row.get("rejection")
        if row["outcome"] != "capacity_skip":
            if evidence is not None:
                errors.append(f"Non-skip carried evidence: {row['comment_id']}")
            continue
        ident = row["comment_id"]
        if ident in skips:
            errors.append(f"Repeated skipped ID: {ident}")
        skips.add(ident)
        if not isinstance(evidence, dict):
            errors.append(f"Missing reason: {ident}")
            continue
        fields = ("protected_pixels", "additional_pixels", "budget_pixels",
                  "first_failed_tile_width", "first_failed_tile_height",
                  "max_candidate_tile_width", "max_candidate_tile_height", "tested_recovery_pages")
        if any(type(evidence.get(key)) is not int or evidence[key] < 0 for key in fields):
            errors.append(f"Malformed evidence: {ident}")
            continue
        protected, additional, actual_budget, failed_w, failed_h, max_w, max_h, recoveries = (
            evidence[key] for key in fields)
        if actual_budget != budget or not (0 < failed_w <= max_w and 0 < failed_h <= max_h) or recoveries > pages:
            errors.append(f"Invalid dimensions/budget/recovery count: {ident}")
            continue
        required = protected + additional
        limit = evidence.get("search_limit", "none")
        if limit not in ("none", "rectangles", "work") or (limit != "none" and not free) or (recoveries and free):
            errors.append(f"Invalid search metadata: {ident}")
            continue
        expected = ("oversize_tile" if max(max_w, max_h) > 2048 else
                    "rectangle_limit" if limit == "rectangles" else
                    "work_limit" if limit == "work" else
                    "area_limit" if required > budget else
                    "free_geometry" if free else
                    "recovery_exhausted" if recoveries else "shelf_geometry")
        if evidence.get("reason") != expected:
            errors.append(f"Reason does not match evidence: {ident}")
            continue
        counts[expected] += 1
        max_required = max(max_required, required)
    if sum(counts.values()) != len(skips) or len(skips) != summary["atlas_capacity_skipped"]:
        errors.append("Reason evidence does not close the exact capacity-skip count")
    return {"counts": dict(counts), "maximum_required_pixels": max_required,
            "page_budget_pixels": budget, "error_count": len(errors), "errors": errors[:8]}


def positive_syncs(frames):
    positive = {}
    counters = {"zero_duration_render_rows": 0, "duplicate_positive_sync_rows": 0,
                "invalid_sync_rows": 0, "regressing_positive_sequences": 0}
    last = 0
    for frame in frames:
        sequence, duration = frame.get("frame_sequence"), frame.get("set_frame_ns")
        if type(sequence) is not int or sequence < 1 or type(duration) is not int or duration < 0:
            counters["invalid_sync_rows"] += 1
        elif duration == 0:
            counters["zero_duration_render_rows"] += 1
        elif sequence in positive:
            counters["duplicate_positive_sync_rows"] += 1
        else:
            counters["regressing_positive_sequences"] += sequence < last
            last = max(last, sequence)
            positive[sequence] = frame
    return list(positive.values()), counters


def summarize(raw):
    frames = raw["render_samples"]
    unresident = [frame for frame in frames if frame["unresident_unique"] > 0]
    meta = raw.get("metadata", {})
    start = meta.get("measurement_start_elapsed_ns")
    feed_end = meta.get("feed_end_elapsed_ns")
    result = {
        "strict_success": raw["success"],
        "strict_errors": raw["errors"],
        "video_sha256": meta.get("video_sha256"),
        "gl_renderer": meta.get("gl_renderer"),
        "unresident_render_samples": len(unresident),
        "unresident_snapshot_sequences": len({frame["frame_sequence"] for frame in unresident})
        if all("frame_sequence" in frame for frame in unresident) else None,
        "unresident_observations_distinct_sprite_per_render": sum(frame["unresident_unique"] for frame in unresident),
        "unresident_samples_at_eight_pages": sum(f["atlas_page_count"] == 8 for f in unresident)
        if all("atlas_page_count" in frame for frame in unresident) else None,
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
            "joint_repack_attempts": sum(f.get("joint_repack_attempts", 0) for f in rows),
            "joint_repack_successes": sum(f.get("joint_repack_successes", 0) for f in rows),
            "sampled_syncs_over_area_limit": sum(f["active_image_tile_pixels"] > trace["atlas_capacity_pixels"] for f in rows),
            "peak_pressure": peak_pressure(trace["peak_pressure"]) if trace["peak_pressure"]["snapshot_sequence"] else None,
        }
        geometry = [f for f in rows if f.get("allocation_attempted") and "visible_sprite_tile_pixels" in f]
        if geometry:
            peak = max(geometry, key=lambda f: f["active_image_tile_pixels"])
            visibility = lambda frame: frame["visible_sprite_tile_pixels"] + frame["near_entry_only_sprite_tile_pixels"]
            result["trace"]["visibility_geometry"] = {
                "allocation_samples": len(geometry),
                "near_entry_margin_logical_pixels": trace["near_entry_margin_logical_pixels"],
                "peak_active_tile_pixels": peak["active_image_tile_pixels"],
                "visible_tile_pixels_at_peak_active": peak["visible_sprite_tile_pixels"],
                "near_entry_only_tile_pixels_at_peak_active": peak["near_entry_only_sprite_tile_pixels"],
                "peak_visible_tile_pixels": max(f["visible_sprite_tile_pixels"] for f in geometry),
                "peak_visible_plus_entry_tile_pixels": max(map(visibility, geometry)),
                "visible_plus_entry_samples_over_area_limit": sum(visibility(f) > trace["atlas_capacity_pixels"]
                                                                  for f in geometry),
            }
    if raw.get("exact_admission_ids"):
        result["application_admission_outcomes"] = admission_outcomes(raw)
    if raw.get("summary", {}).get("atlas_placement_policy"):
        result["placement_policy"] = {key: raw["summary"][key] for key in (
            "source_qos_dropped", "admitted", "raster_failed", "raster_expired", "display_adopted",
            "atlas_capacity_skipped", "atlas_duplicate_ids_skipped", "submitted_unique", "placement_failures",
            "adopted_without_resident_image_observations")}
        if "policy_atlas_page_budget" in raw["summary"]:
            policy = result["placement_policy"]
            summary = raw["summary"]
            policy["page_budget"] = summary["policy_atlas_page_budget"]
            policy["pressure_tick_cohorts"] = summary["placement_pressure_tick_cohorts"]
            groups = {}
            for row in raw.get("atlas_placement_events", []):
                if row["pressured"] and row["source_tick"]:
                    groups.setdefault((row["snapshot_sequence"], row["source_tick"]), []).append(row)
            contested = [group for group in groups.values()
                         if any(row["reuse_priority"] and row["outcome"] == "adopted" for row in group)
                         and any(not row["reuse_priority"] and row["outcome"] == "capacity_skip" for row in group)]
            reordered = [group for group in contested if sorted(group, key=lambda row: row["instance"]) != group]
            policy["contested_reuse_ticks"] = len(contested)
            policy["reordered_contested_ticks"] = len(reordered)
            policy["pressure_order_violations"] = sum(
                sorted(group, key=lambda row: (not row["reuse_priority"], row["instance"])) != group
                for group in groups.values())
            witnesses = reordered or contested
            policy["first_contested_tick_in_attempt_order"] = witnesses[0] if witnesses else None
        if raw.get("atlas_rejection_reasons_schema") == 1:
            result["placement_rejection_reasons"] = placement_rejection_reasons(raw)
        if raw.get("atlas_allocator") == "free_rectangles":
            samples = raw.get("free_rectangle_sync_samples", [])
            result["free_rectangle_search"] = {
                "sync_samples": len(samples),
                "max_work_tests_per_sync": max((r["work_tests"] for r in samples), default=0),
                "peak_scratch_rectangles_per_page_update": max((r["scratch_rectangles_peak"] for r in samples), default=0),
                "rectangle_limit_stops": sum(r["rectangle_limit_stops"] for r in samples),
                "work_limit_stops": sum(r["work_limit_stops"] for r in samples),
                "inactive_mappings_cleared": sum(r["inactive_mappings_cleared"] for r in samples),
            }
        # A snapshot can be rendered repeatedly. set_frame is a sync cost,
        # whereas render and upload counters belong to render observations.
        syncs, sync_anomalies = positive_syncs(frames)
        result["placement_observer_timing"] = {
            "unique_snapshot_set_frame_p95_ms": p95_ms([f["set_frame_ns"] for f in syncs]),
            "positive_sync_samples": len(syncs),
            "sync_accounting": sync_anomalies,
            "sync_series_clean": all(not count for key, count in sync_anomalies.items()
                                     if key != "zero_duration_render_rows"),
            "render_cpu_p95_ms": p95_ms([f["render_cpu_ns"] for f in frames if "render_cpu_ns" in f]),
            "observed_gl_upload_bytes": sum(f.get("gl_upload_bytes", 0) for f in frames),
        }
        if "atlas_backing_update" in raw:
            names = ("page_clear_bytes", "sprite_copy_bytes", "backing_delta_rebuilds", "backing_delta_fallbacks",
                     "backing_tiles_preserved", "backing_footprint_rebuilds", "backing_footprint_fallbacks",
                     "backing_footprint_clear_bytes")
            costs = ("page_clear_ns", "sprite_copy_ns", "backing_plan_ns", "backing_footprint_write_ns")
            residual_ns = [r.get("residency_ns", 0) - sum(r.get(key, 0) for key in costs) for r in syncs]
            result["backing_work"] = {
                "mode": raw["atlas_backing_update"],
                **{key: sum(r.get(key, 0) for r in syncs) for key in names},
                **{key + "_p95_ms": p95_ms([r[key] for r in syncs if r.get(key, 0) > 0]) for key in costs},
                **{key + "_total_ms": sum(r.get(key, 0) for r in syncs) / 1e6 for key in costs},
                "placement_remaining_p95_ms": p95_ms([ns for ns in residual_ns if ns > 0]),
                "overlapping_backing_sync_samples": sum(ns < 0 for ns in residual_ns),
                "backing_footprint_regions_peak": max((r.get("backing_footprint_regions_peak", 0) for r in syncs), default=0),
            }
    return result


def compare_allocators(control, candidate, backing=False):
    a, b = (raw["summary"] for raw in (control, candidate))
    fields = ("offered", "policy_atlas_page_budget", "overlay_width", "overlay_height", "device_pixel_ratio")
    if backing:
        compatible_modes = all(raw.get("atlas_allocator", "shelves") == "shelves" for raw in (control, candidate))
        compatible_modes &= (control.get("atlas_backing_update"), candidate.get("atlas_backing_update")) in (
            ("full", "delta"), ("full", "footprint"), ("delta", "footprint"))
    else:
        compatible_modes = (control.get("atlas_allocator", "shelves") == "shelves" and
                            candidate.get("atlas_allocator") == "free_rectangles")
    compatible = (
        control["success"] and candidate["success"] and control.get("exact_admission_ids") and
        candidate.get("exact_admission_ids") and compatible_modes and
        all(field in a and field in b and a[field] == b[field] for field in fields)
    )
    same_admitted = set(control["admitted_ids"]) == set(candidate["admitted_ids"])
    same_submitted = ({f["comment_id"] for f in control["submission_samples"]} ==
                      {f["comment_id"] for f in candidate["submission_samples"]})
    return {
        "compatible_observations": bool(compatible),
        "same_admitted_ids": same_admitted, "same_submitted_ids": same_submitted,
        "matching_observed_work": bool(compatible and same_admitted and same_submitted),
        "control_submitted": a["submitted_unique"], "candidate_submitted": b["submitted_unique"],
        "control_admitted": a["admitted"], "candidate_admitted": b["admitted"],
        "control_skipped": a["atlas_capacity_skipped"], "candidate_skipped": b["atlas_capacity_skipped"],
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--require-placement-pressure", action="store_true",
                        help="fail unless exact accounting passed and reuse won a saturated source-tick cohort")
    parser.add_argument("--require-rejection-reasons", action="store_true",
                        help="fail unless the isolated reason observer closes all capacity skips")
    parser.add_argument("--require-free-rectangles", action="store_true",
                        help="fail unless the alternative recorded bounded search activity and exact reasons")
    parser.add_argument("--require-matching-work", action="store_true",
                        help="fail a paired comparison if admitted or GL-submitted IDs differ")
    pair = parser.add_mutually_exclusive_group()
    pair.add_argument("--compare-allocators", action="store_true",
                        help="compare exactly two raws, shelves first and free rectangles second")
    pair.add_argument("--compare-backing", action="store_true",
                      help="compare two shelf allocator raws in full, delta, footprint progression")
    parser.add_argument("raw", nargs="+", type=Path)
    args = parser.parse_args()
    records = [json.loads(path.read_text(encoding="utf-8-sig")) for path in args.raw]
    results = [{"input": str(path), **summarize(raw)} for path, raw in zip(args.raw, records)]
    compare = args.compare_allocators or args.compare_backing
    if args.require_matching_work and not compare:
        parser.error("matching work requires a comparison")
    if compare and len(records) != 2:
        parser.error("comparison requires exactly two input files")
    comparison = compare_allocators(*records, backing=args.compare_backing) if compare else None
    print(json.dumps({"runs": results, "comparison": comparison} if comparison else results, indent=2))
    if comparison and (not comparison["compatible_observations"] or
                       any(r.get("placement_rejection_reasons", {}).get("error_count", 1) for r in results)):
        raise SystemExit(3)
    if args.require_matching_work and not comparison["matching_observed_work"]:
        raise SystemExit(3)
    if args.require_placement_pressure and any(not result["strict_success"] or
           not result.get("placement_policy", {}).get("reordered_contested_ticks") or
           result.get("placement_policy", {}).get("pressure_order_violations") for result in results):
        raise SystemExit(3)
    if args.require_rejection_reasons and any(not result["strict_success"] or
          "placement_rejection_reasons" not in result or
          result["placement_rejection_reasons"]["error_count"] for result in results):
        raise SystemExit(3)
    if args.require_free_rectangles and any(not result["strict_success"] or
          not result.get("free_rectangle_search", {}).get("sync_samples") or
          result["free_rectangle_search"]["max_work_tests_per_sync"] > 1_500_000 or
          result["free_rectangle_search"]["peak_scratch_rectangles_per_page_update"] > 2048 or
          result.get("placement_rejection_reasons", {}).get("error_count", 1) for result in results):
        raise SystemExit(3)


if __name__ == "__main__":
    main()
