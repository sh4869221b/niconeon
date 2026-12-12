"""Compare a pinned normal-app control with one independent atlas QA arm."""

import argparse
import json
from pathlib import Path

from run_windows_atlas_stages import digest


def load(directory):
    receipt = json.loads((directory / "summary.json").read_text(encoding="utf-8"))
    raw = directory / "app-profile.json"
    if receipt["diagnostic_collection_errors"] or digest(raw) != receipt["app_profile_sha256"]:
        raise ValueError(f"incomplete or modified receipt in {directory}")
    return receipt, json.loads(raw.read_text(encoding="utf-8-sig"))


def compare(control_dir, experiment_dir):
    control, a = load(control_dir)
    experiment, b = load(experiment_dir)
    allowed = {"control": {"cap12", "shelf-gap8", "ordered8", "ordered12"}, "cap12": {"ordered12", "array12"},
               "ordered8": {"ordered12", "array8", "samplers8"}, "ordered12": {"array12", "samplers12"},
               "array8": {"array12", "samplers8"}, "array12": {"preallocated12", "samplers12"},
               "preallocated12": {"samplers12"}, "samplers8": {"samplers12"}}
    if experiment["qa_mode"] not in allowed.get(control["qa_mode"], ()):
        raise ValueError("use a documented QA pair")
    for name in ("source", "candidate_archive_sha256", "fixture_sha256", "rate"):
        if control[name] != experiment[name]:
            raise ValueError(f"mismatched {name}")
    a_geo, b_geo = (item["summary"]["geometry"] for item in (control, experiment))
    if any(a_geo[name] != b_geo[name] for name in a_geo if name != "max_active_tile_pixels"):
        raise ValueError("mismatched renderer, driver, overlay, or DPR")

    admitted_a, admitted_b = (set(raw["admitted_ids"]) for raw in (a, b))
    submitted_a, submitted_b = ({r["comment_id"]: r["atlas_page_mask"] for r in raw["submission_samples"]}
                               for raw in (a, b))
    common = submitted_a.keys() & submitted_b.keys()
    identical = admitted_a == admitted_b and submitted_a.keys() == submitted_b.keys()
    return {
        "experiment": experiment["qa_mode"],
        "equal_admitted_and_submitted_id_sets": identical,
        "formal_performance_gate": False,
        "common_first_gl_ids_with_changed_page_mask": sum(submitted_a[cid] != submitted_b[cid] for cid in common),
        "blend_order_and_screen_pixels": "not established by natural-playback first GL receipts",
        "admitted_only_in_control": sorted(admitted_a - admitted_b),
        "admitted_only_in_experiment": sorted(admitted_b - admitted_a),
        "submitted_only_in_control": sorted(submitted_a.keys() - submitted_b.keys()),
        "submitted_only_in_experiment": sorted(submitted_b.keys() - submitted_a.keys()),
        "control": {key: control[key] for key in ("process_memory", "app_exit", "summary")},
        "candidate": {key: experiment[key] for key in ("process_memory", "app_exit", "summary")},
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("control", type=Path)
    parser.add_argument("experiment", type=Path)
    args = parser.parse_args()
    try:
        print(json.dumps(compare(args.control, args.experiment), indent=2))
    except (OSError, KeyError, ValueError) as error:
        parser.exit(2, f"atlas comparison rejected: {error}\n")


if __name__ == "__main__":
    main()
