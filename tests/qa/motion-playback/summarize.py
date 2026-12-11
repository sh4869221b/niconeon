"""Verify the A/B identity ledgers before presenting frame timing comparisons."""
import argparse
import hashlib
import json
from math import ceil
from pathlib import Path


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
    return data


def verify(row):
    expected = set(range(4609 if row["controlled_cap"] else row["rate"] * row["feed_seconds"]))
    admitted = set(row["activated"]["ids"])
    drawn = set(row["gl"]["ids"])
    errors = []
    if row["offered"] != len(expected) or admitted != expected or set(row["append"]["ids"]) != expected:
        errors.append("incomplete admission")
    if not drawn or drawn - admitted:
        errors.append("invalid GL IDs")
    if row["application_status"] or not row["media_gate"] or row["player_errors"] or not row["new_video_swaps"]:
        errors.append("incomplete playback")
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
    if any(row[k]["overflow"] for k in ("gui_frame", "qt_sync", "qt_swap_interval")):
        errors.append("trace overflow")
    if not 0 < row["shutdown_through_teardown_us"] <= 2_000_000:
        errors.append("shutdown exceeded the two-second observation gate")
    if (not row["hosted"] or row["controlled_cap"]) and row["last_rows"] != 0:
        errors.append("overlay did not drain")
    if row["controlled_cap"] and not row["cap_witness_faded"]:
        errors.append("missing cap witness fade")
    if row["arm"] == "candidate" and (row["controlled_cap"] or not row["hosted"] and row["rate"] == 600) and (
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
    runtime_match = all(b.get(k) == c.get(k) for k in ("fixture_sha256", "rate", "feed_seconds", "feed_start_ms", "audio", "qt_version", "renderer", "hosted", "profile", "controlled_cap"))
    for row in (b, c):
        errors, undrawn = verify(row)
        phase = {k: series(row[k]) for k in ("gui_frame", "qt_sync", "qt_swap_interval")}
        results.append({
            "arm": row["arm"], "errors": errors, "expected": row["offered"], "admitted": len(row["activated"]["ids"]),
            "admitted_sha256": digest(row["activated"]["ids"]), "drawn": len(row["gl"]["ids"]),
            "drawn_sha256": digest(row["gl"]["ids"]), "undrawn": undrawn, "gl_quads": row["gl_quads"],
            "peaks": row["peak_rows"], "fallback_ticks": row["gui_fallback_ticks"], "reentries_at_cap": row["reentries_at_cap"],
            "motion_requests": row["motion_requests"], "sync_requests": row["sync_requests"], "acks": row["acks"],
            "edit_intents": row["upsert_intents"] + row["remove_intents"], "request_rows": row["request_rows"],
            "edits_combined": row["edits_combined"], "edits_covered_by_reset": row["edits_covered_by_reset"],
            "reset_intents": row["reset_intents"], "reset_requests": row["reset_requests"],
            "phase": phase, "sampled_geometry": row["geometry_samples"], "shutdown_us": row["shutdown_through_teardown_us"],
        })
    coverage_ok = not any(result["errors"] or result["undrawn"] for result in results)
    comparable = coverage_ok and visual_match and admitted_match and viewport_match and runtime_match
    timing_observed = all(metric["count"] > 0 for result in results for metric in result["phase"].values())
    return {
        "rate": b["rate"], "feed_seconds": b["feed_seconds"], "feed_start_ms": b.get("feed_start_ms"),
        "viewport": b["viewport"], "renderer": b["renderer"],
        "order": b["launch"]["order"], "hosted": b["hosted"], "controlled_cap": b["controlled_cap"],
        "matched_input_and_ids": comparable, "gl_id_union_equal": visual_match, "admitted_id_equal": admitted_match,
        "viewport_equal": viewport_match, "runtime_equal": runtime_match, "timing_observed": timing_observed, "arms": results,
    }


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("paths", nargs="+", type=Path, help="Directories with paired JSONs")
    parser.add_argument("--smoke", action="store_true", help="Require complete hosted 100-ID pair")
    parser.add_argument("--cap-smoke", action="store_true", help="Require complete controlled hosted 4,609-ID pair")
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
