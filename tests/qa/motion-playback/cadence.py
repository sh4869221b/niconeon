"""Join Qt swap timing by frame and verify the unchanged exact-ID gate."""
import argparse
import json
from pathlib import Path

from summarize import compare, load, series


def metrics(values):
    return series({"us": list(values)})


def window(row):
    if row["controlled_cap"]:
        return 2000, 10000
    start = row["feed_start_ms"]
    return (start + 200, start + 1400) if row["hosted"] else (start + 1000, start + 1000 * row["feed_seconds"])


def inspect(row, worker):
    trace = row["cadence"]
    if trace["schema"] != 1 or trace["overflow"] or trace["worker_requested"] != worker:
        raise ValueError("wrong mode, overflow or unexpected trace schema")
    if worker == "on" and not (row["motion_requests"] and row["acks"]):
        raise ValueError("expected worker frame traffic")
    if worker == "off" and (row["motion_requests"] or row["acks"] or row["sync_requests"]):
        raise ValueError("worker traffic in off control")
    frames = [dict(zip(trace["columns"], data, strict=True)) for data in trace["frames"]]
    if len(frames) < 2 or not trace["first_feed_clock_us"]:
        raise ValueError("incomplete cadence trace")
    lower, upper = window(row)
    wall_lower = trace["first_feed_clock_us"] + (lower - row["feed_start_ms"]) * 1000
    wall_upper = trace["first_feed_clock_us"] + (upper - row["feed_start_ms"]) * 1000
    old_intervals, by_wall, phases = [], [], []
    updates_without_overlay_sync = 0
    snapshot_versions_between_swaps = 0
    snapshot_ages = []
    for previous, current in zip(frames, frames[1:]):
        if current["frame"] <= previous["frame"] or current["swap"] <= previous["swap"]:
            raise ValueError("non-monotonic Qt frame or swap")
        if (current["snapshot"] < previous["snapshot"] or current["overlay_requests"] < previous["overlay_requests"] or
                current["video_requests"] < previous["video_requests"]):
            raise ValueError("regressed snapshot or repaint request sequence")
        if current["snapshot_published"] > current["swap"]:
            raise ValueError("snapshot timestamp follows its swap")
        elapsed = current["swap"] - previous["swap"]
        if wall_lower <= previous["swap"] < current["swap"] < wall_upper:
            by_wall.append(elapsed)
        if not (lower <= previous["media_end"] < upper and lower <= current["media_end"] < upper):
            continue
        old_intervals.append(elapsed)
        changed_publications = current["snapshot"] - previous["snapshot"]
        snapshot_versions_between_swaps += max(0, changed_publications - 1)
        updates_without_overlay_sync += (
            current["overlay_requests"] > previous["overlay_requests"] and not current["overlay_synchronized"]
        )
        age = current["sync_begin"] - current["snapshot_published"]
        if current["overlay_synchronized"] and current["snapshot_published"] and age >= 0:
            snapshot_ages.append(age)
        marks = (previous["swap"], current["begin"], current["sync_begin"], current["sync_end"],
                 current["render_end"], current["swap"])
        if current["frame"] != previous["frame"] + 1 or 0 in marks or list(marks) != sorted(marks):
            # Validation reports unattributed frames instead of assigning gaps
            # to CPU or present work when Qt omitted or reordered a signal,
            # or started an intervening frame without a swap.
            continue
        phases.append((elapsed, current["new_video"], current["overlay_synchronized"],
                       [b - a for a, b in zip(marks, marks[1:])]))
    if row["qt_swap_interval"]["us"] != old_intervals:
        raise ValueError("frame join does not reproduce original media-window interval samples")
    if not phases or not by_wall:
        raise ValueError("no complete phase samples or wall-clock alternative")
    phase_names = ("previous_swap_to_begin", "begin_to_sync", "synchronizing", "sync_to_after_rendering",
                   "after_rendering_to_qt_swap")
    threshold = sorted(old_intervals)[max(0, (len(old_intervals) * 95 + 99) // 100 - 1)]
    slow = [phase for phase in phases if phase[0] >= threshold]
    return {
        "arm": row["arm"], "worker": worker, "original_media_window": metrics(old_intervals),
        "first_media_tick_anchored_wall_window": metrics(by_wall), "unattributed": len(old_intervals) - len(phases),
        "media_window_intervals_ge_25ms": sum(value >= 25000 for value in old_intervals),
        "media_window_intervals_ge_33ms": sum(value >= 33000 for value in old_intervals),
        "snapshot_publication_to_sync_start": metrics(snapshot_ages),
        "intermediate_snapshot_versions_between_swaps": snapshot_versions_between_swaps,
        "overlay_updates_without_same_frame_overlay_sync": updates_without_overlay_sync,
        "from_p95_threshold_us": threshold, "classified_tail_count": len(slow),
        "tail_new_video": sum(phase[1] for phase in slow), "tail_overlay_synchronized": sum(phase[2] for phase in slow),
        "phases": {name: metrics(p[3][i] for p in phases) for i, name in enumerate(phase_names)},
        "tail_phases": {name: metrics(p[3][i] for p in slow) for i, name in enumerate(phase_names)},
        "scope": "Qt swap signal and CPU-side phase boundaries; physical presentation unobserved",
    }


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("directory", type=Path)
    parser.add_argument("--worker", choices=("on", "off"), default="on")
    args = parser.parse_args()
    reports = [load(path) for path in sorted(args.directory.glob("*.json")) if not path.name.endswith(".launch.json")]
    if len(reports) != 2 or {row["arm"] for row in reports} != {"baseline", "candidate"}:
        raise SystemExit("expected exactly one pair")
    baseline, candidate = sorted(reports, key=lambda row: row["arm"])
    if baseline["launch"]["order"] != candidate["launch"]["order"]:
        raise SystemExit("comparison order disagrees between arms")
    if not compare(baseline, candidate)["matched_input_and_ids"]:
        raise SystemExit("original exact-work comparison failed")
    for row in (baseline, candidate):
        print(json.dumps(inspect(row, args.worker)))


if __name__ == "__main__":
    main()
