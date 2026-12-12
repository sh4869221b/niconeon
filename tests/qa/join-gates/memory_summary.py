"""Verify and summarize Windows NG refresh trials from a held-delivery artifact."""

import hashlib
import statistics
import sys
import xml.etree.ElementTree as et
import zipfile
from pathlib import Path

HEADS = {
    "PRIOR": "e7eb5bdd718daafbe3b4f8a2ce1cc4dfcfb04a47",
    "FIXED": "51935e711e7e94a3c43b8f1f389600fcedecae65",
}
SOURCES = {
    "PRIOR": "64e6351b8d902ef4b557579d5738229ca43aba9be1cd13fe7680c15a006352f3",
    "FIXED": "dd89d23abfb137053a69e5b352a18f474de7519489a9d525367eba6020755429",
}


def require(ok, message):
    if not ok:
        raise ValueError(message)


def trial(archive, mode, prefix):
    report = et.fromstring(archive.read(prefix + ".xml"))
    require(len(report.findall(".//testcase")) == 3, prefix)
    require(all(report.get(k) == "0" for k in ("errors", "failures", "skipped")), prefix)
    lines = archive.read(prefix + ".txt").decode().splitlines()
    records = [line.split("MEM ", 1)[1] for line in lines if "MEM " in line]
    require(len(records) == 1, prefix)
    case, *values = records[0].split()
    require(case == mode, prefix)
    row = {k: int(v) for k, v in (p.split("=") for p in values)}
    rollback = int(case == "invalid")
    lists = 32 - rollback
    require(row["admitted"] == 32 and row["lists"] == lists, prefix)
    require(row["rows"] == lists * 10_000 and row["vectors"] == 2 * lists, prefix)
    require(row["rollback"] == rollback and row["depth"] == 0 and row["gone"] == 1, prefix)
    require(row["cycles"] > 0 and row["next_wait_ns"] > 0, prefix)
    require(row["fence_ns"] >= row["work_ns"] > 0, prefix)
    require(row["high_private"] >= max(row["base_private"], row["pending_private"]) > 0, prefix)
    require(row["process_peak_ws"] >= row["high_ws"] >= row["pending_ws"] > 0, prefix)
    return row


def summarize(mode, arm, rows):
    def timings(key):
        series = [r[key] / 1e6 for r in rows]
        return f"{statistics.median(series):.2f} / {max(series):.2f}"

    def memory(key, base=None):
        series = [(r[key] - (r[base] if base else 0)) / 2**20 for r in rows]
        return f"{statistics.median(series):.2f}"

    return [
        mode, HEADS[arm][:8], timings("work_ns"), timings("next_wait_ns"),
        timings("fence_ns"), memory("cap_bytes"), memory("high_private", "base_private"),
        memory("pending_ws", "base_ws"), memory("pending_private", "base_private"),
        memory("retired_private", "base_private"),
    ]


def verify(path, digest):
    require(hashlib.sha256(path.read_bytes()).hexdigest() == digest, "wrong SHA-256")
    with zipfile.ZipFile(path) as archive:
        require(archive.testzip() is None, "ZIP error")
        lines = archive.read("source.txt").decode().splitlines()
        require(len(lines) == 5, "missing source pins")
        for i, arm in enumerate(HEADS):
            require(lines[2 * i + 1] == f"{arm}={HEADS[arm]}", arm)
            require(lines[2 * i + 2].split()[0] == SOURCES[arm], arm)
        table = []
        for mode in ("same", "last", "all", "invalid"):
            observations = {arm: [] for arm in HEADS}
            for i, arm in enumerate(("FIXED", "PRIOR", "PRIOR", "FIXED") * 4, 1):
                observations[arm].append(trial(archive, mode, f"{mode}-{arm}-{i}"))
            table.extend(summarize(mode, arm, rows) for arm, rows in observations.items())

    print(lines[0])
    print("| Case | Product | Work ms | Next wait ms | All posted ms | Vector MiB | "
          "Peak private Δ MiB | Pending WS Δ MiB | Pending private Δ MiB | Retired private Δ MiB |")
    print("| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |")
    for row in table:
        print("| " + " | ".join(row) + " |")


if __name__ == "__main__":
    verify(Path(sys.argv[1]), sys.argv[2])
