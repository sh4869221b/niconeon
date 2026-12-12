"""Check both isolated PCM stimuli, without a player, endpoint, packet clocks or waveform files."""

import json
from pathlib import Path
import sys

from inspect_calibration import inspect
from inspect_app_sequence import signal
from sequence import DATA


def check(root):
    results = {}
    for kind in ("clean", "fault"):
        directory = root / kind
        receipt = json.loads((directory / "numbered-signal.json").read_text())
        expected = list(DATA)
        if kind == "fault":
            del expected[99]
            expected.insert(140, expected[140])
        matches, observed, bounds = signal(expected, receipt["channels"])
        calibration = inspect(directory)
        if not (receipt["analysis_complete"] and receipt["version"] == 1 and receipt["captured_frames"] == 576000 and
                calibration["stimulus"] == kind and matches and
                all((row == list(DATA)) == (kind == "clean") for row in observed)):
            raise ValueError(f"wrong offline control {kind}")
        results[kind] = dict(verified=True, bounds=bounds, pilot=[c["pilot"] for c in calibration["channels"]])
    return {"scope": "digital fixture through decoder only", "results": results}


if __name__ == "__main__":
    print(json.dumps(check(Path(sys.argv[1])), sort_keys=True))
