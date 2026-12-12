"""Join the verified digital decoder control with both scoped Windows playback arms."""

import json
from pathlib import Path
import sys

from compare_levels import compare, pilot_ratio
from verify_job import APP, REFERENCE, verify
from verify_digital import check


def join(root):
    digital = check(root / "digital")["results"]
    result = compare(root)
    for stimulus, row in result["fixtures"].items():
        arms = [root / name / stimulus for name in ("app", "reference")]
        launches = [json.loads((arm / "launch.json").read_text(encoding="utf-8-sig")) for arm in arms]
        trees = [verify(arm, name) for arm, name in zip(arms, (APP, REFERENCE), strict=True)]
        if "unknown" in trees or any(r["capture_exit"] != 0 for r in launches):
            raise ValueError("unverified private process tree")
        row["job_trees_app_reference"] = trees
        row["digital"] = digital[stimulus]
        for name in ("app", "reference"):
            row[f"{name}_to_digital_pilot_ratio_by_channel"] = [
                pilot_ratio(channel["pilot"], source_pilot)
                for channel, source_pilot in zip(row[name]["channels"], row["digital"]["pilot"], strict=True)]
    return result


if __name__ == "__main__":
    print(json.dumps(join(Path(sys.argv[1])), indent=2, allow_nan=False))
