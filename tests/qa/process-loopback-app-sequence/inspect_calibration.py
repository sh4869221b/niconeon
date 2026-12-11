"""Summarize fixed-window diagnostics without choosing a new offset or changing any gate."""

import argparse
from collections import Counter
import json
import math
from pathlib import Path
from statistics import median

OFFSETS = (-10, -6, -4, -2, 0, 2, 4, 6, 10)
GROUPS = {
    "calibration": (0, 1, 9, 55, 98, 99, 100, 140, 141, 142, 179, 180, 181, 182, 183),
    "holdout": (17, 72, 101, 143, 157, 172),
}


def read(path):
    return json.loads(path.read_text(encoding="utf-8-sig")) if path.is_file() else None


def finite_amplitude(value):
    if not math.isfinite(value) or not 0 <= value <= 2:
        raise ValueError("invalid normalized amplitude")
    return value


def expected_symbol(slot, case):
    if slot >= 180:
        return (943, 879, 965, 827)[slot - 180]
    return slot + 1 if case == "fault" and 99 <= slot <= 140 else slot


def summarize_group(source, name, case):
    if tuple(row["slot"] for row in source) != GROUPS[name]:
        raise ValueError("calibration and holdout indices are fixed")
    for row in source:
        if row["expected_symbol"] != expected_symbol(row["slot"], case):
            raise ValueError("unexpected fixture symbol at diagnostic slot")
        if tuple(value["offset_ms"] for value in row["offsets"]) != OFFSETS:
            raise ValueError("the fixed offset set changed")
    results = []
    for index, offset in enumerate(OFFSETS):
        windows = [row["offsets"][index] for row in source if row["offsets"][index]["available"]]
        energy, relative, absolute, respect_all = 0, 0, 0, 0
        band_magnitudes = ([], [], [])
        for window in windows:
            if len(window["bands"]) != 3:
                raise ValueError("need all three bands in each available slot")
            audible = finite_amplitude(window["rms"]) >= .01
            bands = window["bands"]
            enough = all(finite_amplitude(band["peak"]) >= .025 for band in bands)
            correctly_ranked = all(
                band["peak_hz"] == band["expected_hz"] and band["peak"] >= 2.5 * finite_amplitude(band["runner_up"])
                and band["peak"] > 0 for band in bands
            )
            energy += audible
            relative += audible and correctly_ranked
            absolute += audible and enough
            respect_all += audible and correctly_ranked and enough
            for target, band in zip(band_magnitudes, bands, strict=True):
                target.append(finite_amplitude(band["expected_magnitude"]))
        results.append({"offset_ms": offset, "available": len(windows), "above_rms_floor": energy,
                        "expected_winner_and_dominance": relative, "all_peaks_above_floor": absolute,
                        "all_fixed_window_checks": respect_all,
                        "median_expected_magnitude_by_band": [median(x) if x else None for x in band_magnitudes]})
    return results


def inspect(root):
    raw = read(root / "numbered-calibration.json")
    session = read(root / "session-evidence.json")
    capture = read(root / "capture.json")
    strict = read(root / "numbered-signal.json")
    launch = read(root / "launch.json")
    if session and (not capture or session["child_pid"] != capture["pid"] or
                    session["scope"] != "child_only_default_multimedia_render_session"):
        raise ValueError("session report does not match the pinned capture child")
    result = {"scope": "diagnostic only; strict sequence, device position and timing gates are unchanged",
              "calibration_available": bool(raw), "session": session, "channels": []}
    if raw:
        if (raw["version"] != 1 or raw["window_frames"] != 480 or raw["stimulus"] not in ("clean", "fault")
                or len(raw["channels"]) != 2 or not strict or len(strict["channels"]) != 2 or
                launch and launch.get("stimulus") != raw["stimulus"]):
            raise ValueError("unexpected calibration protocol or stimulus")
        result["stimulus"] = raw["stimulus"]
        for index, channel in enumerate(raw["channels"]):
            pilot = channel["pilot"]
            if (channel["channel"] != index or pilot["origin_frame"] != strict["channels"][index]["origin_frame"]
                    or pilot["windows"] != strict["channels"][index]["pilot_windows"]):
                raise ValueError("calibration must use the original alignment pilot")
            result["channels"].append({"channel": index, "pilot": pilot,
                                       **{name: summarize_group(channel[name], name, raw["stimulus"])
                                          for name in GROUPS}})
    if session:
        result["session_read_status_counts"] = Counter(row["status"] for row in session["samples"])
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    args = parser.parse_args()
    try:
        print(json.dumps(inspect(args.directory), sort_keys=True))
    except (ValueError, KeyError, TypeError, OSError) as error:
        parser.exit(2, f"calibration not summarizable: {error}\n")


if __name__ == "__main__":
    main()
