#!/usr/bin/env python3
import argparse
from bisect import bisect_right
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
            or frequency != meter["qpc_frequency"] or frequency <= 0 or clock["overflow"]):
        raise ValueError("PID, hash, trace capacity, QPC or isolated-playback verification failed")
    positions = clock["samples"]
    samples = meter["samples"]
    if not (2 <= len(positions) <= 2048 and 2 <= len(samples) <= 1200 and meter["nominal_sample_ms"] == 50):
        raise ValueError("Unexpected measurement length or cadence")
    ticks = [sample[0] for sample in positions]
    if any(a >= b for a, b in zip(ticks, ticks[1:])) or any(a[1] > b[1] for a, b in zip(positions, positions[1:])):
        raise ValueError("Media clock contains duplicate, reversed or discontinuous playback timestamps")

    first_nonzero = None
    valid_feed = 0
    first_feed = last_feed = None
    missing_meter = missing_in_feed = clock_gaps = interval_gaps = 0
    valid_exit = False
    measuring = False
    streak = below_runs = longest_samples = 0
    start_media = longest_media = 0
    previous = previous_valid_feed = None
    origins = samples[0]["read_start_qpc"]

    for item in samples:
        before, after, peak = item["read_start_qpc"], item["qpc"], item["peak"]
        if before > after or (previous is not None and before < previous) or (
                peak is not None and (not 0 <= peak <= 1 or after - before > frequency / 20)):
            raise ValueError("Invalid meter reading or time order")
        previous = after
        sample_at = before + (after - before) // 2
        left = bisect_right(ticks, sample_at) - 1
        media = None
        if 0 <= left < len(ticks) - 1:
            start_tick, start_position = positions[left]
            end_tick, end_position = positions[left + 1]
            if end_tick - start_tick <= frequency / 10 and end_position - start_position <= 125:
                media = start_position + (end_position - start_position) * (sample_at - start_tick) / (end_tick - start_tick)
        if peak is None:
            missing_meter += 1
        elif peak > 0 and first_nonzero is None:
            first_nonzero = {"since_monitor_ms": round((sample_at - origins) * 1000 / frequency, 3),
                             "estimated_media_ms": media, "peak": peak}

        if media is None:
            if measuring:
                clock_gaps += 1
        elif media >= 30000:
            valid_exit = (previous_valid_feed is not None and peak is not None and
                          sample_at - previous_valid_feed <= frequency / 8 and media <= 30150)
            break
        elif media >= 1000:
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
                last_feed = media
                valid_feed += 1
                if peak < floor:
                    if not (streak and consecutive):
                        start_media, streak = media, 0
                    streak += 1
                    below_runs += streak == 2
                    longest_samples = max(longest_samples, streak)
                    longest_media = max(longest_media, media - start_media)
                    continue
        streak = 0

    qualified = (first_nonzero is not None and first_feed is not None and first_feed <= 1500 and last_feed >= 29500
                 and valid_exit and not clock_gaps and not interval_gaps and not missing_in_feed)
    return {"schema": 1, "child_pid": pid, "executable_sha256": launch["executable_sha256"],
            "fixture_sha256": launch["fixture_sha256"], "endpoint_role": meter["endpoint_role"],
            "normalized_peak_floor": floor, "nominal_sample_ms": 50, "first_nonzero": first_nonzero,
            "qualified_feed_coverage": qualified, "first_feed_media_ms": first_feed, "last_feed_media_ms": last_feed,
            "valid_feed_samples": valid_feed, "missing_meter_samples_before_end_of_feed": missing_meter,
            "missing_meter_samples_in_feed": missing_in_feed, "media_clock_gaps_in_feed": clock_gaps,
            "long_sample_intervals_in_feed": interval_gaps, "valid_exit_from_feed": valid_exit,
            "below_floor_runs_at_least_two_samples": below_runs, "longest_below_floor_samples": longest_samples,
            "longest_below_floor_observed_media_span_ms": round(longest_media, 3)}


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
