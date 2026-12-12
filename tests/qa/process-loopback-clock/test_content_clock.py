"""Check content separately from device clocks using existing digital controls only."""
from pathlib import Path
import sys

from analyze_clock import content, clock, require
from inspect_app_sequence import receipt, signal, clocks
from sequence import DATA


def check(root):
    reference = receipt(root / "clean/anchors.json")
    fault = list(DATA)
    del fault[99]
    fault.insert(140, fault[140])
    for name in ("clean", "fault", "low", "low-fault", "too-quiet"):
        damaged = name.endswith("fault")
        expected = fault if damaged else list(DATA)
        measurable = name != "too-quiet"
        observed = content(root / name, "fault" if damaged else "clean", reference)
        channels = receipt(root / name / "numbered-signal.json")["channels"]
        ok, received, bounds = signal(expected, channels)
        require(ok == observed["sequence_matches_expected"] == measurable, name)
        require(observed["matches_clean"] == (measurable and not damaged), "clean/fault distinction")
        if not measurable:
            continue
        require(received == [expected, expected] and len(expected) == 180, "missing channel or payload")
        require(not signal(list(DATA) if damaged else fault, channels)[0], "wrong label accepted")
        lo, hi = bounds
        packets = [dict(ordinal=i, frames=480, device_frame=0, flags=0, qpc_100ns=1+100000*j)
                   for j, i in enumerate(range(lo, hi, 480))]
        qpc, position, _, _ = clocks(packets, bounds)
        require(qpc and position == "all_zero", "QPC cannot substitute for device position")
        print(name, "both channels decoded", len(expected), "position", position)
    no_interface = clock(dict(role="virtual_capture", pid=31, service_hr=-2147467262, frequency_hr=-1,
                              frequency=0, overflow=False, samples=[]), "virtual_capture", 31, 123)
    require(no_interface["state"] == "unavailable" and not no_interface["all_observations_ok"],
            "missing clock promoted")


if __name__ == "__main__":
    check(Path(sys.argv[1]))
