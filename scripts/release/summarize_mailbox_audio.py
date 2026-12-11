#!/usr/bin/env python3
import argparse
from bisect import bisect_left, bisect_right
import json
from pathlib import Path


def read(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def summarize(playback, launch, meter, floor):
    clock = playback["audio_clock"]
    pid = launch["child_pid"]
    frequency = clock["qpc_frequency"]
    if (not playback["success"] or playback["mode"] not in ("mixed400-fixed", "mixed400-serial") or launch["process_exit"] != 0
            or not launch["audio_requested"] or not meter["child_exited"] or not launch["isolated_profile_cleaned"]
            or not launch["isolated_ini_observed"] or not launch["isolated_store_observed"]
            or pid != clock["process_id"] or pid != meter["child_pid"] or meter["schema"] != 1
            or launch["executable_sha256"] != meter["executable_sha256"]
            or frequency != meter["qpc_frequency"] or frequency <= 0 or clock["overflow"]
            or clock["source"] != "mpv_async_requests"):
        raise ValueError("PID, hash, trace capacity, QPC or isolated-playback verification failed")
    positions = clock["samples"]
    samples = meter["samples"]
    if not (2 <= len(positions) <= 2048 and 2 <= len(samples) <= 1200 and meter["nominal_sample_ms"] == 50):
        raise ValueError("Unexpected measurement length or cadence")
    requests = [item[0] for item in positions]
    replies = [item[1] for item in positions]
    if (any(start > end or end - start > frequency / 20 for start, end, _ in positions)
            or any(a[1] >= b[0] or a[2] > b[2] for a, b in zip(positions, positions[1:]))):
        raise ValueError("Media clock contains duplicate, reversed or discontinuous playback timestamps")

    first_nonzero = None
    valid_feed = 0
    first_feed = last_feed = None
    ambiguous_boundary = 0
    missing_meter = missing_in_feed = clock_gaps = interval_gaps = 0
    valid_entry = valid_exit = False
    measuring = False
    streak = below_runs = longest_samples = 0
    start_qpc = longest_qpc = 0
    previous = previous_valid_feed = previous_valid_prefeed = None
    origins = samples[0]["read_start_qpc"]

    for item in samples:
        before, after, peak = item["read_start_qpc"], item["qpc"], item["peak"]
        if before > after or (previous is not None and before < previous) or (
                peak is not None and (not 0 <= peak <= 1 or after - before > frequency / 20)):
            raise ValueError("Invalid meter reading or time order")
        previous = after
        sample_at = before + (after - before) // 2
        left = bisect_right(replies, before) - 1
        right = bisect_left(requests, after)
        media = None
        if 0 <= left < right < len(positions):
            low, high = positions[left], positions[right]
            if high[1] - low[0] <= frequency / 10 and high[2] - low[2] <= 125:
                media = [low[2], high[2]]
        if peak is None:
            missing_meter += 1
        elif peak > 0 and first_nonzero is None:
            first_nonzero = {"since_monitor_ms": round((sample_at - origins) * 1000 / frequency, 3),
                             "media_bracket_ms": media, "peak": peak}

        if media is None:
            if measuring:
                clock_gaps += 1
        elif media[0] >= 30000:
            valid_exit = (previous_valid_feed is not None and peak is not None and
                          sample_at - previous_valid_feed <= frequency / 8 and media[1] <= 30150)
            break
        elif media[0] >= 1000 and media[1] < 30000:
            measuring = True
            if peak is None:
                missing_in_feed += 1
            else:
                consecutive = (previous_valid_feed is not None and sample_at - previous_valid_feed <= frequency / 8)
                if previous_valid_feed is not None and not consecutive:
                    interval_gaps += 1
                previous_valid_feed = sample_at
                if first_feed is None:
                    first_feed = media
                    valid_entry = (previous_valid_prefeed is not None and
                                   sample_at - previous_valid_prefeed <= frequency / 8 and media[1] <= 1150)
                last_feed = media
                valid_feed += 1
                if peak < floor:
                    if not (streak and consecutive):
                        start_qpc, streak = sample_at, 0
                    streak += 1
                    below_runs += streak == 2
                    longest_samples = max(longest_samples, streak)
                    longest_qpc = max(longest_qpc, sample_at - start_qpc)
                    continue
        elif media[1] >= 1000:
            ambiguous_boundary += 1
        elif peak is not None:
            previous_valid_prefeed = sample_at
        streak = 0

    qualified = (first_nonzero is not None and valid_entry and last_feed[0] >= 29500 and valid_exit
                 and not clock_gaps and not interval_gaps and not missing_in_feed)
    return {"schema": 1, "child_pid": pid, "executable_sha256": launch["executable_sha256"],
            "fixture_sha256": launch["fixture_sha256"], "endpoint_role": meter["endpoint_role"],
            "normalized_peak_floor": floor, "nominal_sample_ms": 50, "first_nonzero": first_nonzero,
            "qualified_feed_coverage": qualified, "first_feed_media_bracket_ms": first_feed,
            "last_feed_media_bracket_ms": last_feed, "unclassified_boundary_samples": ambiguous_boundary,
            "valid_feed_samples": valid_feed, "missing_meter_samples_before_end_of_feed": missing_meter,
            "missing_meter_samples_in_feed": missing_in_feed, "media_clock_gaps_in_feed": clock_gaps,
            "long_sample_intervals_in_feed": interval_gaps, "valid_entry_to_feed": valid_entry,
            "valid_exit_from_feed": valid_exit,
            "below_floor_runs_at_least_two_samples": below_runs, "longest_below_floor_samples": longest_samples,
            "longest_below_floor_observed_qpc_span_ms": round(longest_qpc * 1000 / frequency, 3)}


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("playback", type=Path)
    parser.add_argument("--floor", type=float, default=.001)
    args = parser.parse_args()
    if not 0 < args.floor <= .1:
        parser.error("floor must be in (0, .1]")
    result = args.playback
    try:
        analysis = summarize(read(result), read(Path(f"{result}.launch.json")), read(Path(f"{result}.audio.json")), args.floor)
    except (KeyError, OSError, TypeError, ValueError) as error:
        raise SystemExit(f"Audio analysis failed: {error}") from error
    print(json.dumps(analysis, indent=2))
    raise SystemExit(0 if analysis["qualified_feed_coverage"] else 3)
