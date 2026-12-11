#!/usr/bin/env python3
"""Require equivalent physical output and at most one final commit per page."""

import json
import sys
from pathlib import Path


def load(directory, name, phase):
    result = json.loads((directory / f"{name}-{phase}.json").read_text(encoding="utf-8-sig"))
    if (result["schema"], result["success"], result["mode"], result["phase"]) != (1, True, name, phase):
        raise ValueError(f"Incomplete {name}/{phase} replay: {result.get('error')}")
    if result["viewport"] != [1280, 720, 1] or len(result["frames"]) != 12:
        raise ValueError("Unexpected replay geometry or frame count")
    return result


def compare(directory):
    identity = ("step", "empty", "seed", "sequence", "draws", "logical_rebuilds")
    summary = {}
    for phase in ("pixels", "timing"):
        a, b = [load(directory, arm, phase) for arm in ("full", "coalesced")]
        if (a["renderer"], a["vendor"]) != (b["renderer"], b["vendor"]):
            raise ValueError("Replay arms used different GL implementations")
        logical = committed = reused_frames = 0
        for first, second in zip(a["frames"], b["frames"], strict=True):
            keys = identity + (("viewport_sha256", "page_sha256") if phase == "pixels" else ())
            if any(first[key] != second[key] for key in keys):
                raise ValueError(f"Replay output mismatch at step {first['step']}")
            if (first["committed_rebuilds"] != first["logical_rebuilds"] or
                    second["committed_rebuilds"] > min(8, second["logical_rebuilds"])):
                raise ValueError(f"Unexpected physical rebuild count at step {first['step']}")
            logical += first["logical_rebuilds"]
            committed += second["committed_rebuilds"]
            reused_frames += second["committed_rebuilds"] < second["logical_rebuilds"]
        if not reused_frames:
            raise ValueError("Replay did not witness repeated page rebuild consolidation")
        summary[phase] = {"output_matches": True, "renderer": a["renderer"], "frames": len(a["frames"]),
                          "logical_rebuilds": logical, "full_commits": logical, "coalesced_commits": committed,
                          "frames_with_consolidation": reused_frames}
    return summary


if __name__ == "__main__":
    if len(sys.argv) != 2:
        raise SystemExit("Usage: compare_mailbox_atlas_commit_replay.py result-directory")
    try:
        print(json.dumps(compare(Path(sys.argv[1])), indent=2))
    except (KeyError, OSError, TypeError, ValueError) as error:
        raise SystemExit(f"Atlas commit replay failed: {error}") from error
