"""Validate real Windows owner tail receipts. No placeholder third owner."""
import collections
import itertools
import re
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

def require(ok, reason):
    if not ok:
        raise ValueError(reason)

def validate(lines, owners):
    orders = ["".join(p) for p in itertools.permutations(owners)]
    expected = [(s, 0, 0) for s in orders]
    expected += [("RCM" if len(owners) == 3 else "CM", 1, 0), (owners, 0, 1)]
    seen = []
    for line in lines:
        m = re.fullmatch(r'JOIN order="([CMR]+)" owners=(\d) destroy=(\d) premature=(\d) ready=(\d) beats=(\d+) injected=(\d) detected=(\d)', line)
        require(m is not None, line)
        order, number, destroy, premature, ready, beats, injected, detected = m.groups()
        require(int(number) == len(owners) and int(beats) >= 5, line)
        require(int(ready) == 1 - int(destroy) and premature == "0" and injected == detected, line)
        seen.append((order, int(destroy), int(injected)))
    require(collections.Counter(seen) == collections.Counter(expected), (expected, seen))

def check(arm, path):
    owners = {"STANDALONE_HEAD": "CM", "INTEGRATED_HEAD": "CMR"}[arm]
    expected = 6 if owners == "CM" else 10
    for run in (1, 2, 3):
        name = path / f"{arm}-{run}"
        root = ET.parse(name.with_suffix(".xml")).getroot()
        require(len(root.findall(".//testcase")) == expected, name)
        require(not any(root.findall(".//" + tag) for tag in ("failure", "skipped", "error")), name)
        require(all(int(root.get(k, 0)) == 0 for k in ("failures", "errors", "skipped")), name)
        lines = [s[s.index("JOIN order="):] for s in name.with_suffix(".txt").read_text().splitlines() if "JOIN order=" in s]
        validate(lines, owners)
        # Lose an order, repeat one, report an early release, miss the injected
        # fault, or relabel two owners as three. None can be accepted.
        for altered, expected_owners in (
            (lines[:-1], owners), ([lines[0]] + lines[2:] + [lines[0]], owners),
            ([s.replace("premature=0", "premature=1") for s in lines], owners),
            ([s.replace("detected=1", "detected=0") for s in lines], owners),
            (lines, "CMR" if owners == "CM" else "CM")):
            try:
                validate(altered, expected_owners)
            except ValueError:
                continue
            raise ValueError("accepted invalid evidence")
        print(f"VALID arm={arm} run={run} normal={len(lines)-2} destroyed=1 early_detected=1 rejected=5")

if __name__ == "__main__":
    check(sys.argv[1], Path(sys.argv[2]))
