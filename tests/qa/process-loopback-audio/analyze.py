"""Qualify the two bounded process-loopback traces. No waveform input is accepted."""

import argparse
from bisect import bisect_right
import csv
import json
import math
from pathlib import Path

from fixture import GAP_MS, MARKERS_MS, RATE

BIN = 240
BIN_MS = 5
CHECK_MS = (2000, 10000)
FLOOR = 0.0025
MIN_GAP_MS = 20


def gate(ok, detail):
    if not ok:
        raise ValueError(detail)


def runs(values):
    start = None
    for index, value in enumerate(values):
        if value and start is None:
            start = index
        elif not value and start is not None:
            yield start, index
            start = None
    if start is not None:
        yield start, len(values)


def tonal(row, channel):
    rms, main, marker = (row[f"{k}_{channel}"] for k in ("rms", "tone_1k", "tone_2k"))
    gate(all(math.isfinite(v) and 0 <= v <= 2 for v in (rms, main, marker)), "invalid audio statistic")
    if rms <= FLOOR:
        return "quiet"
    if main >= 0.01 and main >= 2.5 * marker and main >= 0.8 * rms:
        return "main"
    if marker >= 0.01 and marker >= 2.5 * main and marker >= 0.8 * rms:
        return "marker"
    return "other"


def timeline(packets, start, end):
    starts = [packet["ordinal"] for packet in packets]
    gate(starts and starts[0] == 0, "no packet timeline")
    for prior, packet in zip(packets, packets[1:]):
        gate(prior["ordinal"] + prior["frames"] == packet["ordinal"], "sample ledger is incomplete")
    gate(all(packet["frames"] > 0 for packet in packets), "empty packet was incorrectly recorded")
    first = bisect_right(starts, start) - 1
    last = bisect_right(starts, end - 1)
    gate(first >= 0 and last > first and end <= packets[last - 1]["ordinal"] + packets[last - 1]["frames"],
         "packet timeline does not bound the test window")
    selected = packets[first:last]
    # SILENT is valid evidence. Discontinuity, timestamp error or new flags
    # invalidate this observation window, even when its RMS happens to be low.
    gate(all((p["flags"] & ~2) == 0 and p["qpc_100ns"] > 0 for p in selected),
         "capture discontinuity, timestamp error or unknown flag")
    gate(any(p["device_frame"] != 0 for p in selected), "device position unavailable (all zero)")
    max_error_us = 0
    for before, after in zip(selected, selected[1:]):
        gate(after["device_frame"] == before["device_frame"] + before["frames"],
             "device sample gap, overlap or reset")
        qpc_delta = after["qpc_100ns"] - before["qpc_100ns"]
        error_us = abs(qpc_delta / 10 - before["frames"] * 1_000_000 / RATE)
        gate(qpc_delta > 0 and error_us <= 2500, "packet QPC time does not follow the sample clock")
        max_error_us = max(max_error_us, error_us)

    def qpc_at(frame):
        packet = packets[bisect_right(starts, frame) - 1]
        return packet["qpc_100ns"] + (frame - packet["ordinal"]) * 10_000_000 / RATE

    return selected, max_error_us, qpc_at


def inspect(kind, capture, packets, bins, playback):
    gate(capture["mode"] == "PROCESS_LOOPBACK_MODE_INCLUDE_TARGET_PROCESS_TREE" and
         capture["total_processes"] == 1 and capture["active_processes"] == 0 and
         capture["exit_code"] == 0 and capture["capture_completed"],
         "not a successful isolated single-process playback")
    gate(capture["rate"] == RATE and capture["bin_frames"] == BIN and capture["qpc_hz"] > 0,
         "unexpected capture clock or format")
    gate(0 < len(bins) <= 5000 and 1 < len(packets) <= 50000, "missing or unbounded evidence")
    gate(all(row["ordinal"] == index * BIN for index, row in enumerate(bins)), "bin ledger has gaps")
    labels = []
    for row in bins:
        left, right = (tonal(row, channel) for channel in ("left", "right"))
        labels.append(left if left == right else "channel_mismatch")
    markers = [(a, b) for a, b in runs([label == "marker" for label in labels]) if b - a >= 4]
    gate(len(markers) == 2 and all(28 <= b - a <= 50 for a, b in markers),
         "did not resolve the two synthetic media timecode markers")
    first_marker, second_marker = (pair[0] for pair in markers)
    expected_spacing = MARKERS_MS[1][0] - MARKERS_MS[0][0]
    gate(abs((second_marker - first_marker) * BIN_MS - expected_spacing) <= 20,
         "sample-clock marker spacing disagrees with the fixture")
    origin = first_marker - MARKERS_MS[0][0] // BIN_MS
    start = origin + CHECK_MS[0] // BIN_MS
    end = origin + CHECK_MS[1] // BIN_MS
    packets_used, qpc_error_us, qpc_at = timeline(packets, (first_marker - 4) * BIN, (markers[-1][1] + 4) * BIN)
    marker_start_qpc = qpc_at(first_marker * BIN)
    marker_qpc_ms = (qpc_at(second_marker * BIN) - marker_start_qpc) / 10000
    resume_qpc = capture["resume_qpc"] * 10_000_000 / capture["qpc_hz"]
    gate(abs(marker_qpc_ms - expected_spacing) <= 20 and 0 <= marker_start_qpc - resume_qpc <= 100_000_000,
         "QPC marker time disagrees with the launched playback")

    positions = [ms for pid, ms, backend in playback if pid == capture["pid"] and backend == "wasapi"]
    gate(all(pid == capture["pid"] for pid, _, _ in playback) and positions and min(positions) <= CHECK_MS[0]
         and max(positions) >= MARKERS_MS[1][1], "test app did not corroborate real WASAPI playback over the fixture")
    gate(all(left < right for left, right in zip(positions, positions[1:])), "media position restarted")
    in_window = [(ms, backend) for _, ms, backend in playback if CHECK_MS[0] <= ms <= CHECK_MS[1]]
    before = max(ms for ms in positions if ms <= CHECK_MS[0])
    after = min(ms for ms in positions if ms >= CHECK_MS[1])
    boundaries = [before, *(ms for ms, _ in in_window), after]
    gate(in_window and all(backend == "wasapi" for _, backend in in_window) and
         all(right - left <= 500 for left, right in zip(boundaries, boundaries[1:])),
         "mpv WASAPI receipts did not cover the analysis window")

    quiet = [(CHECK_MS[0] + a * BIN_MS, CHECK_MS[0] + b * BIN_MS)
             for a, b in runs([label == "quiet" for label in labels[start:end]]) if (b - a) * BIN_MS >= MIN_GAP_MS]
    if kind == "gap":
        gate(len(quiet) == 1 and all(abs(actual - expected) <= 20 for actual, expected in zip(quiet[0], GAP_MS)),
             f"positive control missing or unexpected quiet interval: {quiet}")
        gate(60 <= quiet[0][1] - quiet[0][0] <= 100, "positive-control silence duration disagrees with fixture")
    else:
        gate(not quiet, f"unplanned quiet interval: {quiet}")

    for index in range(start, end):
        media_ms = (index - origin) * BIN_MS
        if kind == "gap" and GAP_MS[0] - 15 <= media_ms < GAP_MS[1] + 15:
            continue
        gate(labels[index] == "main", f"active stereo fixture tone missing at {media_ms} ms")
    return {
        "mode": capture["mode"], "fixture": kind, "app_pid": capture["pid"], "backend": "wasapi",
        "assessment_ms": list(CHECK_MS), "bin_ms": BIN_MS, "quiet_threshold_rms": FLOOR,
        "minimum_reported_quiet_interval_ms": MIN_GAP_MS, "quiet_intervals_ms": quiet,
        "marker_spacing_qpc_ms": round(marker_qpc_ms, 3), "max_packet_qpc_error_us": round(qpc_error_us, 3),
        "packets_in_verified_timeline": len(packets_used),
        "wasapi_observations_in_assessment": len(in_window),
        "signal": "both channels of application process-tree render stream; no PCM retained",
    }


def read_csv(path, convert):
    with path.open(newline="", encoding="ascii") as file:
        return [{key: convert(value) for key, value in row.items()} for row in csv.DictReader(file)]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("kind", choices=("continuous", "gap"))
    parser.add_argument("directory", type=Path)
    args = parser.parse_args()
    source = args.directory
    try:
        capture = json.loads((source / "capture.json").read_text(encoding="ascii"))
        packets = read_csv(source / "packets.csv", int)
        bins = read_csv(source / "bins.csv", float)
        playback = [(int(pid), int(ms), output) for pid, ms, output in
                    (line.split("\t") for line in (source / "playback.log").read_text(encoding="ascii").splitlines())]
        print(json.dumps(inspect(args.kind, capture, packets, bins, playback), sort_keys=True))
    except (OSError, ValueError, KeyError, TypeError) as error:
        raise SystemExit(f"audio not qualified: {error}") from error


if __name__ == "__main__":
    main()
