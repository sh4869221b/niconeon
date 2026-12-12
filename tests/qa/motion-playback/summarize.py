"""Verify the A/B identity ledgers before presenting frame timing comparisons."""
import argparse
import hashlib
import json
import re
from math import ceil
from pathlib import Path

from entry import entry


def series(row):
    values = sorted(row["us"])
    if not values:
        return {"count": 0}
    return {"count": len(values), **{
        label: values[ceil(len(values) * pct) - 1] / 1000
        for label, pct in (("p95_ms", .95), ("p99_ms", .99), ("max_ms", 1))
    }}


def digest(ids):
    return hashlib.sha256(json.dumps(ids, separators=(",", ":")).encode()).hexdigest()


def load(path):
    data = json.loads(path.read_text(encoding="utf-8-sig"))
    launch = path.with_suffix(".launch.json")
    if not launch.is_file():
        raise SystemExit(f"missing isolated launcher record: {launch}")
    data["launch"] = json.loads(launch.read_text(encoding="utf-8-sig"))
    record = data["launch"]
    if record.get("order") not in ("AB", "BA") or record.get("arm") != data["arm"] or record.get("rate") != data["rate"]:
        raise SystemExit(f"launcher and playback metadata mismatch: {path}")
    candidate = "878b802f06f8bdb6d48045e5fd65e2ca8c5b7b2e" if record["previous"] else "ca6f3d4a935b7f8bcca53fa1d42c8f6f0ca8fe16"
    expected = "03c080b5b08caac9446f4648b16967850efe7db4" if data["arm"] == "baseline" else candidate
    if data["product_sha"] != expected or data["fixture_sha256"] != "4ffd83d6efacc4c0c89e31057bd5c274a0f54fe1780dd70568319646c919dea6":
        raise SystemExit(f"unexpected source or clip: {path}")
    return data


def hardware_path(row):
    identity = f"{row['vendor']} {row['renderer']}"
    return (not row["hosted"] and row["audio"] == "wasapi"
            and bool(re.search(r"AMD|ATI Technologies|Radeon|Intel|NVIDIA", identity, re.I))
            and not re.search(r"llvmpipe|softpipe|swiftshader|basic render|gdi generic|software|warp|virtualbox|vmware", identity, re.I))


def verify(row):
    expected = set(range(row["cap_rows"] if row["controlled_cap"] else row["rate"] * row["feed_seconds"]))
    admitted = set(row["activated"]["ids"])
    drawn = set(row["gl"]["ids"])
    errors = []
    if row["offered"] != len(expected) or admitted != expected or set(row["append"]["ids"]) != expected:
        errors.append("incomplete admission")
    if not drawn or drawn - admitted:
        errors.append("invalid GL IDs")
    if row["application_status"] or not row["media_gate"] or row["player_errors"] or not row["new_video_swaps"]:
        errors.append("incomplete playback")
    if not row["hosted"] and not hardware_path(row):
        errors.append("missing physical GPU or WASAPI")
    if row["renderer"] == "" or row["viewport"][2] != 1:
        errors.append("renderer or DPR")
    if row["profile"] != [60, 0, False]:
        errors.append("unexpected effective input settings")
    if any(row[k] for k in (
        "source_drops", "source_coalesces", "gui_drops", "gl_duplicate", "gl_trace_mismatch",
        "geometry_invalid", "geometry_duplicate", "geometry_backward", "raster_fallback",
    )):
        errors.append("invalid geometry, duplicate, fallback or upstream removal")
    if any(row[k]["foreign"] for k in ("append", "activated", "geometry", "gl")) or any(
        row[k]["duplicate_ids"] for k in ("append", "activated")
    ):
        errors.append("invalid or duplicate identity")
    if any(row[k]["overflow"] for k in ("gui_frame", "gui_local", "gui_reply", "gui_update_interval", "qt_sync", "qt_swap_interval", "new_video_swap_interval")):
        errors.append("trace overflow")
    if not 0 < row["shutdown_through_teardown_us"] <= 2_000_000:
        errors.append("shutdown exceeded the two-second observation gate")
    if (not row["hosted"] or row["controlled_cap"]) and row["last_rows"] != 0:
        errors.append("overlay did not drain")
    if row["controlled_cap"] and (row["peak_rows"] != row["cap_rows"] or set(row["retired"]["ids"]) != expected):
        errors.append("incorrect peak or retirements")
    if row["controlled_cap"] and row["cap_rows"] == 4608 and row["gui_fallback_ticks"]:
        errors.append("unexpected fallback at 4608")
    if row["cap_rows"] == 4609 and not row["cap_witness_faded"]:
        errors.append("missing cap witness fade")
    if row["arm"] == "candidate" and row["cap_rows"] == 4609 and (
        row["peak_rows"] <= 4608 or not row["gui_fallback_ticks"] or not row["reentries_at_cap"]
    ):
        errors.append("no live fallback and re-entry")
    if (row["launch"]["outer_timeout"] or row["launch"]["process_exit"] or
        not row["launch"]["private_ini_count"] or row["launch"]["private_db_count"]):
        errors.append("invalid isolated launch")
    return errors, sorted(expected - drawn)


def compare(b, c):
    results = []
    visual_match = b["gl"]["ids"] == c["gl"]["ids"]
    admitted_match = b["activated"]["ids"] == c["activated"]["ids"]
    viewport_match = b["viewport"] == c["viewport"]
    runtime_match = b["launch"]["previous"] == c["launch"]["previous"] and all(b.get(k) == c.get(k) for k in ("fixture_sha256", "rate", "feed_seconds", "feed_start_ms", "audio", "qt_version", "renderer", "vendor", "hosted", "profile", "controlled_cap", "cap_rows"))
    for row in (b, c):
        errors, undrawn = verify(row)
        phase = {label: series(row[key]) for label, key in (
            ("gui_update_duration", "gui_frame"), ("gui_update_wall_interval", "gui_update_interval"),
            ("qt_sync_duration", "qt_sync"), ("qt_swap_wall_interval", "qt_swap_interval"),
            ("new_video_swap_wall_interval", "new_video_swap_interval"),
        )}
        if row["first_draw_media_ms"] < 0 or (not row["manual"] and row["timing_viewport_changes"]):
            errors.append("missing first drawn ID or viewport changed during steady trial")
        startup = entry(row) if row["controlled_cap"] else None
        if startup:
            expected_path = "local" if row["arm"] == "candidate" and row["cap_rows"] > 4608 else "worker"
            if startup["first_move_path"] != expected_path:
                errors.append("unexpected motion path during first movement")
        results.append({
            "product_sha": row["product_sha"], "entry": startup, "gui_reply_duration": series(row["gui_reply"]),
            "gui_local_duration": series(row["gui_local"]),
            "gui_tick_plus_reply_total_us": sum(row["gui_frame"]["us"]) + sum(row["gui_reply"]["us"]),
            "arm": row["arm"], "errors": errors, "expected": row["offered"], "admitted": len(row["activated"]["ids"]),
            "admitted_sha256": digest(row["activated"]["ids"]), "drawn": len(row["gl"]["ids"]),
            "drawn_sha256": digest(row["gl"]["ids"]), "undrawn": undrawn, "gl_quads": row["gl_quads"],
            "peaks": row["peak_rows"], "fallback_ticks": row["gui_fallback_ticks"], "reentries_at_cap": row["reentries_at_cap"],
            "motion_requests": row["motion_requests"], "sync_requests": row["sync_requests"], "acks": row["acks"],
            "edit_intents": row["upsert_intents"] + row["remove_intents"], "request_rows": row["request_rows"],
            "edits_combined": row["edits_combined"], "edits_covered_by_reset": row["edits_covered_by_reset"],
            "reset_intents": row["reset_intents"], "reset_requests": row["reset_requests"],
            "phase": phase, "audio_backend": row["audio"], "mpv_abs_avsync": series(row["mpv_abs_avsync"]),
            "first_draw_media_ms": row["first_draw_media_ms"], "viewport_changes": row["viewport_changes"], "timing_viewport_changes": row["timing_viewport_changes"],
            "retired_count": len(row["retired"]["ids"]), "sampled_geometry": row["geometry_samples"], "shutdown_us": row["shutdown_through_teardown_us"],
        })
    difference = {}
    if b["controlled_cap"] and c["controlled_cap"]:
        for field in ("cached_media_ms", "trigger_media_ms", "target_to_trigger_est_us", "trigger_to_draw_us",
                      "target_to_draw_est_us", "trigger_to_swap_us", "append_us", "end_to_tick_us",
                      "tick_to_first_move_us", "move_to_crossing_us", "crossing_to_draw_us"):
            difference[field] = results[1]["entry"][field] - results[0]["entry"][field]
    coverage_ok = not any(result["errors"] or result["undrawn"] for result in results)
    comparable = coverage_ok and visual_match and admitted_match and viewport_match and runtime_match
    timing_observed = all(metric["count"] > 0 for result in results for metric in result["phase"].values())
    return {
        "rate": b["rate"], "feed_seconds": b["feed_seconds"], "feed_start_ms": b.get("feed_start_ms"),
        "viewport": b["viewport"], "renderer": b["renderer"], "vendor": b["vendor"], "fixture_sha256": b["fixture_sha256"],
        "cap_rows": b["cap_rows"], "order": b["launch"]["order"], "hosted": b["hosted"], "controlled_cap": b["controlled_cap"],
        "candidate_minus_baseline": difference,
        "matched_input_and_ids": comparable, "gl_id_union_equal": visual_match, "admitted_id_equal": admitted_match,
        "viewport_equal": viewport_match, "runtime_equal": runtime_match, "timing_observed": timing_observed, "arms": results,
    }


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("paths", nargs="+", type=Path, help="Directories with paired JSONs")
    parser.add_argument("--smoke", action="store_true", help="Require complete hosted 100-ID pair")
    parser.add_argument("--cap-smoke", action="store_true", help="Require complete controlled hosted 4,609-ID pair")
    parser.add_argument("--physical", action="store_true", help="Require both launch orders at each cap load")
    args = parser.parse_args()
    comparisons = []
    for directory in args.paths:
        groups = {}
        for path in sorted(directory.glob("*.json")):
            if path.name.endswith(".launch.json"):
                continue
            row = load(path)
            key = row["launch"]["order"], row["rate"], row["feed_seconds"]
            arms = groups.setdefault(key, {})
            if row["arm"] in arms:
                raise SystemExit(f"duplicate arm for {key}")
            arms[row["arm"]] = row
        for arms in groups.values():
            if set(arms) != {"baseline", "candidate"}:
                raise SystemExit(f"missing arm in {directory}")
            result = compare(arms["baseline"], arms["candidate"])
            comparisons.append(result)
            print(json.dumps(result))
    if args.physical:
        pairs = {(r["cap_rows"], r["order"]) for r in comparisons}
        shared = {(tuple(r["viewport"]), r["vendor"], r["renderer"], r["fixture_sha256"], r["arms"][1]["product_sha"]) for r in comparisons}
        if len(shared) != 1 or pairs != {(n, order) for n in (4608, 4609) for order in ("AB", "BA")} or len(comparisons) != 4 or any(
                r["hosted"] or not r["matched_input_and_ids"] or not r["timing_observed"] for r in comparisons):
            raise SystemExit("incomplete or unmatched physical pairs")
    if not comparisons:
        raise SystemExit("no paired reports")
    if args.smoke and (len(comparisons) != 1 or not comparisons[0]["hosted"] or comparisons[0]["rate"] != 100 or
                       comparisons[0]["feed_seconds"] != 1 or not comparisons[0]["matched_input_and_ids"] or
                       not comparisons[0]["timing_observed"]):
        raise SystemExit("hosted motion smoke failed")
    if args.cap_smoke and (len(comparisons) != 1 or not comparisons[0]["hosted"] or
                           not comparisons[0]["controlled_cap"] or not comparisons[0]["matched_input_and_ids"] or
                           not comparisons[0]["timing_observed"]):
        raise SystemExit("hosted cap replay failed")


if __name__ == "__main__":
    main()
