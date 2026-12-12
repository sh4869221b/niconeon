"""Summarize a downloaded Windows NG refresh evidence archive. Standard library only."""
import argparse
import collections
import hashlib
import math
import statistics
import xml.etree.ElementTree as ET
import zipfile
from pathlib import Path


def require(valid, what):
    if not valid:
        raise ValueError(what)


def rows(archive, prefix, tag, count):
    report = ET.fromstring(archive.read(prefix + ".xml"))
    require(len(report.findall(".//testcase")) == count + 2, prefix)
    require(all(int(report.get(field, 0)) == 0 for field in ("failures", "errors", "skipped")), prefix)
    for line in archive.read(prefix + ".txt").decode().splitlines():
        if tag + " " not in line:
            continue
        label, *pairs = line.split(tag + " ")[1].split()
        yield label, {k: int(v) for k, v in (pair.split("=") for pair in pairs)}


def fmt(values):
    values = sorted(values)
    return f"{statistics.median(values) / 1e6:.3f} / {values[math.ceil(len(values) * .95) - 1] / 1e6:.3f}"


def summarize(archive):
    source = archive.read("source.txt").decode().splitlines()
    identities = dict(line.split("=") for line in source[1::2])
    print(source[0], identities)
    data = collections.defaultdict(list)
    expected = {f"{n}-{action}" for n in (0, 9000) for action in ("known", "duplicate", "insert")}
    for index, arm in enumerate(("FIXED", "PRIOR", "PRIOR", "FIXED"), 1):
        prefix = f"{arm}-{index}"
        seen = set()
        for case, row in rows(archive, prefix, "REFRESH", len(expected)):
            require(case in expected, case)
            seen.add((case, row["rep"]))
            stale = identities[arm].startswith("95bdd573") and not case.endswith("known")
            require(row["count"] == 10000 + stale, prefix)
            data[case, arm].append(row)
        require(len(seen) == 72, prefix)
    print("| Regexes and case | Product | Work ms | M cycles | To GUI ms | Next wait ms | Next to GUI ms |")
    print("| --- | --- | --- | --- | --- | --- | --- |")
    for case in sorted(expected):
        for arm in ("PRIOR", "FIXED"):
            records = data[case, arm]
            require([r["rep"] for r in records] == list(range(12)) * 2, case)
            values = [fmt(r[field] for r in records)
                      for field in ("work_ns", "cycles", "gui_ns", "next_wait_ns", "next_gui_ns")]
            print("|", case, "|", identities[arm][:8], "|", " | ".join(values), "|")
    print()
    for arm, product in identities.items():
        previous = {}
        for index in (1, 2, 3):
            prefix = f"backlog-{arm}-{index}"
            records = list(rows(archive, prefix, "BACKLOG", 2))
            require([case for case, _ in records] == ["deliver", "stop"], prefix)
            for case, obs in records:
                normal = case == "deliver"
                total = 32 if normal else 16
                entries = total * 10000 + (total - 15) * product.startswith("95bdd573")
                require(obs["slots"] == obs["ack"] == 32 and obs["depth"] == 0, prefix)
                require(obs["waiting"] == 16 and obs["active"] == 1 and obs["posted"] == 15, prefix)
                require(obs["entries"] == 150000 <= obs["capacity"], prefix)
                require(obs["final_lists"] == obs["distinct"] == total, prefix)
                require(obs["final_entries"] == entries <= obs["final_capacity"], prefix)
                require(obs["delivered"] == 32 * normal and obs["retired"] == 1, prefix)
                require(previous.setdefault(case, obs) == obs, prefix)
        for case, obs in previous.items():
            print(product[:8], case, obs)


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("archive", type=Path)
    cli.add_argument("sha256")
    args = cli.parse_args()
    require(hashlib.sha256(args.archive.read_bytes()).hexdigest() == args.sha256, "archive SHA-256 mismatch")
    with zipfile.ZipFile(args.archive) as archive:
        require(archive.testzip() is None, "bad ZIP checksum")
        summarize(archive)
