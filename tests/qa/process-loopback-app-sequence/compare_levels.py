"""Compare per-process calibration aggregates for the same hashed AVI stimuli."""

import argparse
import json
from math import isfinite
from pathlib import Path

from inspect_calibration import inspect


def levels(directory, pid):
    allowed_slots = (900, 1800, 3000, 4800, 7000, 10000)
    result = []
    seen = set()
    for line in (directory / "mpv-levels.tsv").read_text().splitlines():
        owner, position, slot, volume, mute, rate, channels = line.split("\t")
        slot, position = int(slot), int(position)
        if (int(owner) != pid or not 0 <= slot < len(allowed_slots) or slot in seen or
                not allowed_slots[slot] <= position < allowed_slots[slot] + 450 or
                mute not in ("-", "0", "1")):
            raise ValueError("invalid isolated libmpv property receipt")
        seen.add(slot)
        result.append(dict(media_ms=position, volume=None if volume == "-" else float(volume),
                           mute=None if mute == "-" else mute == "1",
                           audio_output_samplerate=None if rate == "-" else int(rate),
                           audio_output_channels=None if channels == "-" else int(channels)))
    if not result:
        raise ValueError("no libmpv sample was obtained on WASAPI")
    return result


def pilot_ratio(measured, control):
    for pilot in (measured, control):
        strength = pilot["peak_400hz"]
        if (not pilot["origin_frame"] or not 180 <= pilot["windows"] <= 220 or pilot["ambiguous"] or
                not isfinite(strength) or strength <= 0):
            return None
    return measured["peak_400hz"] / control["peak_400hz"]


def compare(root):
    fixtures = {}
    for stimulus in ("clean", "fault"):
        app, ref = (root / arm / stimulus for arm in ("app", "reference"))
        receivers = [json.loads((arm / "launch.json").read_text(encoding="utf-8-sig")) for arm in (app, ref)]
        source = receivers[0]["fixture_sha256"]
        if (source != receivers[1]["fixture_sha256"] or [r["arm"] for r in receivers] != ["app", "reference"] or
                any(r["watchdog"] or r["stimulus"] != stimulus for r in receivers)):
            raise ValueError("unmatched synthetic fixtures")
        capture = json.loads((app / "capture.json").read_text())
        reference, observed = inspect(ref), inspect(app)
        if not (observed["calibration_available"] and reference["calibration_available"]):
            raise ValueError("missing calibration")
        observed["libmpv"] = levels(app, capture["pid"])
        pilot_ratios = [pilot_ratio(measured["pilot"], control["pilot"])
                        for measured, control in zip(observed["channels"], reference["channels"], strict=True)]
        fixtures[stimulus] = {"fixture_sha256": source, "app": observed, "reference": reference,
                              "app_to_direct_wasapi_pilot_ratio_by_channel": pilot_ratios}
    return {"qualification": "diagnostic only; original per-stream, content and device timing checks stay separate",
            "fixtures": fixtures}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    args = parser.parse_args()
    try:
        print(json.dumps(compare(args.directory), indent=2, allow_nan=False))
    except (ValueError, OSError, KeyError, TypeError) as error:
        parser.exit(2, f"level comparison could not be qualified: {error}\n")


if __name__ == "__main__":
    main()
