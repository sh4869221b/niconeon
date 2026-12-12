"""Read bounded synthetic-content and Windows capture receipts without inferring missing clocks."""

import argparse
import csv
import json
from pathlib import Path

from sequence import DATA, SLOT, TAIL
from verify_job import APP, verify


def receipt(path):
    if not path.is_file():
        return {}
    try:
        return json.loads(path.read_text(encoding="utf-8-sig"))
    except ValueError:
        # An observer stopped halfway through analysis is explicitly unqualified.
        return {}


def read_packets(path):
    if not path.is_file():
        return []
    with path.open(newline="", encoding="ascii") as stream:
        packets = [{key: int(value) for key, value in row.items()} for row in csv.DictReader(stream)]
    if len(packets) > 50000:
        raise ValueError("too many packets for a bounded test")
    return packets


def signal(known, channels):
    received = []
    bounds = []
    for item in channels:
        origin = item["origin_frame"]
        if origin <= 0 or not 180 <= item["pilot_windows"] <= 220:
            return False, [], None
        slots = item["slots"]
        if len(slots) > 200:
            raise ValueError("too many content slots")
        endings = [i for i in range(len(slots) - len(TAIL) + 1) if tuple(slots[i:i + len(TAIL)]) == TAIL]
        if len(endings) != 1:
            return False, [], None
        received.append(slots[:endings[0]])
        bounds.append((origin, origin + (endings[0] + len(TAIL)) * SLOT))
    both = len(received) == 2 and abs(bounds[0][0] - bounds[1][0]) <= 96
    if not both:
        return False, received, None
    return all(slots == known for slots in received), received, (min(a for a, _ in bounds), max(b for _, b in bounds))


def clocks(packets, bounds):
    if not bounds:
        return False, "unobserved", 0, None
    start, end = bounds
    window = [p for p in packets if p["ordinal"] < end and p["ordinal"] + p["frames"] > start]
    linked = (len(window) >= 2 and window[0]["ordinal"] <= start and
              window[-1]["ordinal"] + window[-1]["frames"] >= end and
              all(p["frames"] > 0 and p["flags"] in (0, 2) and p["qpc_100ns"] > 0 for p in window))
    steps = [b["qpc_100ns"] - a["qpc_100ns"] for a, b in zip(window, window[1:])]
    errors = [abs(step / 10 - before["frames"] * 1_000_000 / 48000)
              for before, step in zip(window[:len(steps)], steps, strict=True)]
    qpc = (linked and all(b["ordinal"] == a["ordinal"] + a["frames"] for a, b in zip(window, window[1:]))
           and all(step > 0 for step in steps) and max(errors, default=0) <= 2500)
    counter = (
        "unobserved" if not window else
        "all_zero" if all(p["device_frame"] == 0 for p in window) else
        "contiguous" if linked and all(b["device_frame"] == a["device_frame"] + a["frames"]
                                      for a, b in zip(window, window[1:])) else "inconsistent"
    )
    return bool(qpc), counter, len(window), max(errors, default=None)


def wasapi_receipts(path, pid):
    if not path.is_file():
        return 0
    rows = [(int(process), int(position), backend) for line in path.read_text().splitlines()
            for process, position, backend in [line.split("\t")]]
    if not rows or any(process != pid for process, _, _ in rows):
        return 0
    in_window = [(ms, backend) for _, ms, backend in rows if 900 <= ms <= 5100]
    if (not in_window or in_window[0][0] > 1200 or in_window[-1][0] < 4800
            or any(backend != "wasapi" for _, backend in in_window)
            or any(not 0 < b - a <= 500 for (a, _), (b, _) in zip(in_window, in_window[1:]))):
        return 0
    return len(in_window)


def job_members(path):
    if not path.is_file():
        return [], set()
    with path.open(newline="", encoding="ascii") as stream:
        rows = list(csv.DictReader(stream))
    if len(rows) > 64:
        raise ValueError("too many events for the private Job")
    added = [{"pid": int(row["pid"]), "parent": int(row["verified_parent_pid"]) if row["verified_parent_pid"] else None,
              "creation_filetime": int(row["creation_filetime"]), "image": row["image"]}
             for row in rows if row["event"] == "6" and row["identity"] == "job_handle_verified"]
    finished = {int(row["pid"]) for row in rows if row["event"] in ("7", "8")}
    return added, finished


def inspect(kind, root):
    known = list(DATA)
    if kind == "fault":
        del known[99]
        known.insert(140, known[140])
    capture = receipt(root / "capture.json")
    job = receipt(root / "job-events-summary.json")
    symbols = receipt(root / "numbered-signal.json")
    packets = read_packets(root / "packets.csv")
    signal_ok, observed, bounds = signal(known, symbols.get("channels", [])
                                         if symbols.get("analysis_complete") and symbols.get("version") == 1 else [])
    qpc_ok, device_state, checked, qpc_error = clocks(packets, bounds)
    pid = capture.get("pid")
    wasapi = wasapi_receipts(root / "playback.log", pid)
    members, finished = job_members(root / "job-events.csv")
    member_ids = {item["pid"] for item in members}
    job_complete = bool(job and job.get("direct_pid") == pid and
                        job.get("total_processes") == capture.get("total_processes") and
                        job.get("verified_add_identities") == job.get("observed_add_notices") ==
                        job.get("total_processes") == len(members) == len(member_ids) and pid in member_ids and
                        member_ids == finished and all(item["image"] and item["creation_filetime"] for item in members)
                        and job.get("overflow") == 0 and job.get("observer_error") == 0)
    application_complete = (capture.get("mode") == "PROCESS_LOOPBACK_MODE_INCLUDE_TARGET_PROCESS_TREE" and
                            capture.get("capture_completed") and capture.get("exit_code") == 0 and
                            capture.get("active_processes") == 0)
    classification = verify(root, APP)
    tree = classification != "unknown" and job_complete
    single = bool(tree and application_complete and capture.get("total_processes") == 1 and job_complete)
    no_sequence_fault = bool(observed) and all(channel == list(DATA) for channel in observed)
    observed_experiment = bool(signal_ok and qpc_ok and wasapi and application_complete)
    return {
        "stimulus": kind,
        "registered_fault": None if kind == "clean" else {"deleted_id": 99, "repeated_id": 141, "same_length": True},
        "numbered_content_matches_fixture": signal_ok,
        "numbered_content_matches_clean": no_sequence_fault,
        "captured_slot_ids": observed,
        "content_capture_bounds_frames": bounds,
        "packet_count": len(packets),
        "packet_qpc_checked": qpc_ok,
        "content_window_packet_count": checked,
        "max_packet_qpc_interval_error_us": qpc_error,
        "device_position": device_state,
        "device_position_all_zero_in_full_capture": bool(packets) and all(p["device_frame"] == 0 for p in packets),
        "wasapi_receipts_in_media_window": wasapi,
        "job_identity_observation_complete": job_complete,
        "job_members": members,
        "job_pids_with_exit_receipts": sorted(finished),
        "job": job,
        "capture": capture,
        "verified_job_classification": classification,
        "verified_private_process_tree": tree,
        "single_niconeon_process": single,
        "verified_tree_content_and_timing": bool(observed_experiment and no_sequence_fault and tree and
                                                  device_state == "contiguous"),
        "diagnostic_observation_complete": observed_experiment,
        "strict_audio_continuity_gate": bool(observed_experiment and no_sequence_fault and single and
                                             device_state == "contiguous"),
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("kind", choices=("clean", "fault"))
    parser.add_argument("directory", type=Path)
    args = parser.parse_args()
    print(json.dumps(inspect(args.kind, args.directory), sort_keys=True))


if __name__ == "__main__":
    main()
