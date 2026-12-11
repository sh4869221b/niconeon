"""Inspect a worker-on pair built from one baseline executable."""
import argparse
from collections import Counter
import json
from pathlib import Path
import re
from statistics import median

from cadence import inspect, metrics, window
from summarize import compare, load


def inspect_pacing(row, *, cloud_software=False):
    mode = row["launch"]["pacing_mode"]
    reported = row["overlay_pacing"]
    delay = {"immediate": 0, "delay-4ms": 4, "next-event": 0}[mode]
    if (reported["delay_ms"] != delay or row["arm"] != "baseline" or
            reported.get("next_event", False) != (mode == "next-event")):
        raise ValueError("effective pacing policy or source arm is incorrect")
    if not row["hosted"]:
        viewport = [1264, 663, 1] if cloud_software else [1264, 661, 1]
        if (row["rate"], row["feed_seconds"], row["viewport"]) != (400, 30, viewport):
            raise ValueError("unexpected viewport or workload")
    if cloud_software and "llvmpipe" not in row["renderer"].lower():
        raise ValueError("expected llvmpipe in the software qualification")
    if row["gui_fallback_ticks"]:
        raise ValueError("GUI fallback changed the worker-on workload")
    timing = inspect(row, "on")
    observed = reported["delay_observed"]
    values = observed["us"]
    if observed["overflow"] or len(values) < (10 if row["hosted"] else 100) or min(values) < 0:
        raise ValueError("missing or invalid overlay dispatch samples")
    if (delay and median(values) < 3500) or (mode == "immediate" and
            (median(values) > 500 or reported["coalesced_while_pending"])):
        raise ValueError("the positive control did not distinguish immediate and delayed dispatch")
    notification_counts = {}
    if "received_total" in reported:
        received, dispatched, folded, pending = (reported[key] for key in
            ("received_total", "dispatched_total", "coalesced_total", "pending_at_report"))
        latest = reported["latest_delay_observed"]
        if (min(received, dispatched, folded) < 0 or not received or pending not in (0, 1) or
                received != dispatched + folded + pending or (mode == "immediate" and (folded or pending)) or
                not 0 <= reported["coalesced_while_pending"] <= folded):
            raise ValueError("unaccounted overlay notifications")
        if (latest["overflow"] or len(latest["us"]) != len(values) or
                any(not 0 <= last <= first for first, last in zip(values, latest["us"], strict=True)) or
                (mode == "next-event" and max(values) <= 0)):
            raise ValueError("invalid first and latest receipt-to-dispatch timings")
        notification_counts = {
            "received": received, "dispatched": dispatched, "coalesced": folded, "pending": pending,
            "fold_percent": 100 * folded / received, "latest_receipt_to_dispatch": metrics(latest["us"]),
        }
    elif mode == "next-event":
        raise ValueError("next-event arm requires the notification ledger")

    lower, upper = window(row)
    cadence = row["cadence"]
    frames = [dict(zip(cadence["columns"], data, strict=True)) for data in cadence["frames"]]
    counts = Counter()
    skipped_frame_gaps = 0
    for prior, current in zip(frames, frames[1:]):
        if not all(lower <= frame["media_end"] < upper for frame in (prior, current)):
            continue
        if current["frame"] != prior["frame"] + 1:
            skipped_frame_gaps += 1
            continue
        overlay = current["overlay_requests"] > prior["overlay_requests"]
        video = current["video_requests"] > prior["video_requests"]
        counts[("overlay_and_video" if video else "overlay_only") if overlay else
               ("video_only" if video else "neither")] += 1
    return {
        "policy": mode, "overlay_dispatch_delay": metrics(values),
        "median_dispatch_delay_ms": median(values) / 1000,
        "coalesced_notifications": reported["coalesced_while_pending"],
        "notification_counts_entire_run": notification_counts,
        "request_overlaps_between_frame_begins": dict(counts),
        "unclassified_begin_intervals": skipped_frame_gaps, "timing": timing,
        "scope": "Qt swap timing under a deliberately changed overlay update schedule",
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    parser.add_argument("--cloud-software", action="store_true", help="Accept the isolated Cloud llvmpipe viewport only")
    args = parser.parse_args()
    paths = sorted(path for path in args.directory.glob("*.json") if not path.name.endswith(".launch.json"))
    reports = [load(path) for path in paths]
    if len(reports) != 2 or {row["launch"]["pacing_mode"] for row in reports} not in (
        {"immediate", "next-event"}, {"immediate", "delay-4ms"}
    ):
        raise SystemExit("expected an immediate arm and exactly one pacing arm")
    left, right = reports
    hashes = {row["launch"]["executable_sha256"] for row in reports}
    if len(hashes) != 1 or not re.fullmatch("[0-9a-f]{64}", next(iter(hashes))):
        raise SystemExit("the pair must run the same executable")
    if left["launch"]["order"] != right["launch"]["order"] or not compare(left, right)["matched_input_and_ids"]:
        raise SystemExit("original exact-work comparison failed")
    for row in reports:
        print(json.dumps(inspect_pacing(row, cloud_software=args.cloud_software)))


if __name__ == "__main__":
    main()
