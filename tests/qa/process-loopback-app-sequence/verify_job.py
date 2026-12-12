"""Independent, fail-closed check of one private Windows Job's bounded receipts."""

import csv
import json
from pathlib import Path
import sys

APP = 'niconeon-audio-qa.exe'
REFERENCE = 'render-coded-reference.exe'


def classify(job, rows, pid, total, direct):
    """An inclusion rule for exactly one direct app and at most its own System32 console."""
    if direct not in (APP, REFERENCE) or total not in ((1, 2) if direct == APP else (1,)):
        return "unknown"
    if not (job.get("verified_process_tree") is True and
            job.get("direct_pid") == pid and job.get("observer_pid") != pid and pid > 0 and
            job.get("active_when_sampled") == job.get("overflow") == job.get("observer_error") == 0 and
            job.get("total_processes") == job.get("verified_add_identities") ==
            job.get("observed_add_notices") == total and len(rows) == 2 * total + 1):
        return "unknown"
    members = {}
    finished = set()
    drained = 0
    for row in rows:
        event, member = int(row["event"]), int(row["pid"])
        if int(row["received_qpc"]) <= 0:
            return "unknown"
        if event == 4:
            drained += 1
        elif event == 6:
            if member <= 0 or member == job["observer_pid"] or member in members:
                return "unknown"
            primary = member == pid
            parent = job["observer_pid"] if primary else pid
            birth = job["observer_creation_filetime"] if primary else job["direct_creation_filetime"]
            created, exited = int(row["creation_filetime"]), int(row["exit_filetime"])
            if not (row["identity"] == "job_handle_verified" and
                    row["image"].lower() == (direct if primary else "conhost.exe") and
                    int(row["expected_path_and_file_id"]) == (1 if primary else 2) and
                    parent > 0 and int(row["verified_parent_pid"] or "0") == parent and
                    0 < birth == int(row["parent_creation_filetime"]) <= created <= exited and
                    created <= job["direct_exit_filetime"]):
                return "unknown"
            if primary and (created != job["direct_creation_filetime"] or exited != job["direct_exit_filetime"]):
                return "unknown"
            members[member] = created
        elif event == 7 and member in members and member not in finished:
            finished.add(member)
        else:
            return "unknown"
    if drained != 1 or pid not in members or len(members) != total or finished != members.keys():
        return "unknown"
    return "direct" if total == 1 else "direct_plus_system_console"


def verify(root, direct):
    try:
        job = json.loads((root / "job-events-summary.json").read_text())
        capture = json.loads((root / "capture.json").read_text())
        with (root / "job-events.csv").open(newline="", encoding="ascii") as stream:
            rows = list(csv.DictReader(stream))
        if (capture["mode"] == "PROCESS_LOOPBACK_MODE_INCLUDE_TARGET_PROCESS_TREE" and
                capture["active_processes"] == capture["exit_code"] == 0 and capture["capture_completed"] is True):
            return classify(job, rows, capture["pid"], capture["total_processes"], direct)
    except (KeyError, OSError, csv.Error, ValueError, TypeError):
        pass
    return "unknown"


if __name__ == "__main__":
    if len(sys.argv) != 3 or sys.argv[1] not in ('app', 'reference'):
        sys.exit(2)
    classification = verify(Path(sys.argv[2]), APP if sys.argv[1] == 'app' else REFERENCE)
    print(classification)
    sys.exit(int(classification == "unknown"))
