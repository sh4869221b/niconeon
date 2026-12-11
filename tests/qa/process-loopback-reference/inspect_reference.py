"""Report content, device positions and packet timing separately for the test-only renderer."""

import argparse
import csv
import json
from pathlib import Path
import sys

from analyze import BIN, BIN_MS, runs, tonal


def load_csv(path, convert):
    if not path.exists():
        return []
    with path.open(newline="", encoding="ascii") as file:
        return [{k: convert(v) for k, v in row.items()} for row in csv.DictReader(file)]


def analyze(root):
    capture = json.loads((root / "capture.json").read_text()) if (root / "capture.json").is_file() else {}
    job = json.loads((root / "job-events-summary.json").read_text()) if (
        root / "job-events-summary.json").is_file() else {}
    renderer = (root / "reference-render.log").read_text().splitlines() if (
        root / "reference-render.log").is_file() else []
    packets = load_csv(root / "packets.csv", int)
    bins = load_csv(root / "bins.csv", float)

    markers = {}
    stable = {}
    boundaries = []
    for channel in ("left", "right"):
        labels = [tonal(row, channel) for row in bins]
        found = [(a, b) for a, b in runs([label == "marker" for label in labels]) if b - a >= 4]
        aligned = (len(found) == 2 and all(28 <= b - a <= 50 for a, b in found) and
                   abs((found[1][0] - found[0][0]) * BIN_MS - 10000) <= 20)
        if aligned:
            origin = found[0][0] - 1000 // BIN_MS
            first, last = origin + 2000 // BIN_MS, origin + 10000 // BIN_MS
            stable[channel] = (0 <= first < last <= len(labels) and
                               all(label == "main" for label in labels[first:last]))
            boundaries.append((bins[found[0][0]]["ordinal"], bins[found[-1][1] - 1]["ordinal"] + BIN))
        else:
            stable[channel] = False
        markers[channel] = found
    same_stereo = len(boundaries) == 2 and all(
        abs(a - b) <= 2 * BIN for a, b in zip(boundaries[0], boundaries[1], strict=True))
    observed = all(stable.values()) and same_stereo
    receipt_matches = (f"WASAPI_RENDER_STARTED pid={capture.get('pid')}" in renderer and
                       "WASAPI_RENDER_DRAINED frames=576000" in renderer)

    first = min((a for a, _ in boundaries), default=0)
    last = max((b for _, b in boundaries), default=0)
    within = [p for p in packets if p["ordinal"] < last and p["ordinal"] + p["frames"] > first]
    any_device_counter = any(p["device_frame"] != 0 for p in within)
    device_contiguous = bool(any_device_counter and len(within) >= 2 and all(
        b["device_frame"] == a["device_frame"] + a["frames"] for a, b in zip(within, within[1:]))
    )
    coverage = (len(within) >= 2 and within[0]["ordinal"] <= first and
                within[-1]["ordinal"] + within[-1]["frames"] >= last)
    stamp_steps = [b["qpc_100ns"] - a["qpc_100ns"] for a, b in zip(within, within[1:])]
    stamp_errors = [abs(step / 10 - before["frames"] * 1_000_000 / 48000)
                    for before, step in zip(within[:len(stamp_steps)], stamp_steps, strict=True)]
    stable_qpc = (coverage and all(p["flags"] in (0, 2) and p["qpc_100ns"] > 0 and p["frames"] > 0 for p in within)
                  and all(step > 0 for step in stamp_steps) and max(stamp_errors, default=0) <= 2500
                  and all(b["ordinal"] == a["ordinal"] + a["frames"] for a, b in zip(within, within[1:])))
    single_process = (capture.get("capture_completed") is True and capture.get("total_processes") == 1 and
                      capture.get("exit_code") == 0 and capture.get("active_processes") == 0)
    return {
        "scope": "fixed synthetic WASAPI renderer and its process-loopback stream",
        "reference_renderer_receipt_matches": receipt_matches,
        "reference_content_observed": observed,
        "marker_runs_in_5ms_bins": markers,
        "os_packet_count": len(packets),
        "content_window_packet_count": len(within),
        "os_qpc_checked": bool(stable_qpc),
        "max_content_qpc_interval_error_us": max(stamp_errors, default=None),
        "device_position_all_zero_in_capture": bool(packets) and all(p["device_frame"] == 0 for p in packets),
        "device_position_in_content_window": (
            "contiguous" if device_contiguous else "inconsistent" if any_device_counter else
            "all_zero" if within else "unobserved"
        ),
        "single_test_process_completed": single_process,
        "strict_device_and_signal_gate": bool(observed and receipt_matches and stable_qpc and
                                              device_contiguous and single_process),
        "capture": capture,
        "job": job,
        "renderer_receipts": renderer,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    args = parser.parse_args()
    report = analyze(args.directory)
    print(json.dumps(report, sort_keys=True))


if __name__ == "__main__":
    main()
