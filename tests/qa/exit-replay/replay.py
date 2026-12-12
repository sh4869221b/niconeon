"""Same inputs, same callback schedule. Only simulated timestamps, CPU pixels and atlas commands."""
from bisect import bisect_right
from collections import Counter
import csv
import hashlib
import json
import math
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import zipfile

RUNTIME = "40757536a1290a9cfb0dc829f3494eee613adaa682c2cef38ecc80c398583df0"
def check(test, why):
    if not test:
        raise ValueError(why)


def sha(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def manifest(folder, name):
    for line in name.read_text(encoding="ascii").splitlines():
        digest, file = line.split(maxsplit=1)
        file = file.lstrip("*")
        check(Path(file).name == file and sha(folder/file) == digest, "bad package file " + file)


def quantiles(ms):
    values = sorted(ms)
    if not values:
        return dict(n=0)
    return dict(n=len(values), p50=values[math.ceil(len(values)*.50)-1],
                p95=values[math.ceil(len(values)*.95)-1], p99=values[math.ceil(len(values)*.99)-1], max=values[-1])


def load(path, rate, period):
    metrics = json.loads(Path(str(path) + ".json").read_text())
    check(metrics['held_peak'] <= 8 and metrics['byte_peak'] <= 524288 and 1 <= metrics['peak_pages'] <= 8,
          "synthetic producer or atlas budget")
    check([x[0] for x in metrics["pixel_checks"]] == [510,2040,5100,8092,15300,25500,29988,34000,40800]
          and all(1 <= x[1] <= 8 and x[2] >= 0 and len(x[3]) == len(x[4]) == 64
                  for x in metrics["pixel_checks"])
          and all(x[2] > 0 for x in metrics["pixel_checks"][:4])
          and len(set(x[4] for x in metrics["pixel_checks"][:4]))==4, "incomplete atlas observations")
    with path.open(encoding="ascii", newline="") as f:
        rows = [{key: value if key in ("id","image_sha256") else int(value) for key, value in row.items()}
                for row in csv.DictReader(f)]
    check(len(rows) == rate * 30 and sorted(r["ordinal"] for r in rows) == list(range(1, len(rows)+1)),
          "missing or duplicated receipt")
    for n, r in enumerate(rows):
        sec, index = divmod(n,rate)
        at = sec*1000 + index*1000//rate
        check(r['id'] == f"sm90001-dummy-{sec}-{index}" and r["source_ms"] == at and
              r["admit_ms"] == (at+49)//50*50 and r["period_ms"] == period, "source, ID, time or order mismatch")
        check(r["admit_ms"] <= r["first_ready_ms"] <= r["last_ready_ms"] <= r["take_ms"] and
              r["take_ms"] % period == 0 and r["withdrawals"] >= 0 and
              len(bytes.fromhex(r["image_sha256"])) == 32, "invalid production receipt")
        check(r["admit_ms"] <= r["first_snapshot_ms"] <= r["first_rect_ms"] <= r["first_ink_ms"]
              <= r["last_ink_ms"] <= r["last_rect_ms"] <= r["last_snapshot_ms"] and
              r["active_at_take"] == int(r["take_ms"] <= r["last_snapshot_ms"]), "bad eligibility window")
        check(r["first_ink_receipt_ms"] == (max(r["take_ms"],r["first_ink_ms"])
              if r["take_ms"] <= r["last_ink_ms"] else -1), "incorrect ink-eligible receipt")
        if r["first_placed_ms"] >= 0:
            check(r["take_ms"] <= r["first_placed_ms"] <= r["last_snapshot_ms"], "unreceived placement")
        if r["placed_ink_ms"] >= 0:
            check(0 <= r["first_placed_ms"] <= r["placed_ink_ms"] <= r["last_ink_ms"]
                  and 0 <= r["first_ink_receipt_ms"] <= r["placed_ink_ms"], "invalid ink placement")
    return rows, metrics


def schedule_bound(rows):
    # Prefix bound for distinct-image handoffs. Every callback can take at most
    # eight of the images offered up to t. Ignore bytes, CPU, atlas and withdrawals.
    step = rows[0]['period_ms']
    release = [r['admit_ms'] for r in rows]
    deadlines = sorted(r['last_ink_ms'] for r in rows)
    possible = 0
    worst = dict(missing=0)
    for t in range(0, deadlines[-1]+1, step):
        possible = min(possible+8, bisect_right(release,t))
        due = bisect_right(deadlines,t)
        if due-possible > worst['missing']:
            worst = dict(missing=due-possible, by_ms=t, due=due, possible=possible)
    maximum = len(rows)-worst['missing']
    check(sum(r["first_ink_receipt_ms"] >= 0 for r in rows) <= maximum, "impossible handoff count")
    return dict(upper_bound=maximum, limiting_prefix=worst)


def summarize(rows):
    groups = Counter()
    for r in rows:
        if r["first_ready_ms"] > r["last_ink_ms"]:
            groups["first_bake_late"] += 1
        elif r["take_ms"] > r["last_ink_ms"]:
            groups["withdrawn_then_late" if r["withdrawals"] else "late_without_withdrawal"] += 1
        elif r["placed_ink_ms"] < 0:
            groups["received_no_ink_placement"] += 1
        else:
            groups["placed_during_ink_window"] += 1
    check(sum(groups.values()) == len(rows), "disposition")
    return dict(n=len(rows), optimistic_handoff=schedule_bound(rows),
                first_before_ink_entry=sum(r["first_ready_ms"] < r["first_ink_ms"] for r in rows),
                first_by_rect_end=sum(r["first_ready_ms"] <= r["last_rect_ms"] for r in rows),
                take_by_rect_end=sum(r["take_ms"] <= r["last_rect_ms"] for r in rows),
                first_by_ink_end=sum(r["first_ready_ms"] <= r["last_ink_ms"] for r in rows),
                taken_by_ink_end=sum(r["first_ink_receipt_ms"] >= 0 for r in rows),
                before_snapshot_exit=sum(r["active_at_take"] for r in rows),
                first_by_snapshot_exit=sum(r["first_ready_ms"] <= r["last_snapshot_ms"] for r in rows),
                withdrawals=sum(r["withdrawals"] for r in rows), disposition=groups,
                waits_from_admission_ms={field: quantiles(r[field]-r['admit_ms'] for r in rows if r[field] >= 0)
                                         for field in ("first_ready_ms", "take_ms", "first_ink_receipt_ms",
                                                       "first_placed_ms", "placed_ink_ms")},
                timely_first_ms=quantiles(r["first_ready_ms"]-r["admit_ms"] for r in rows
                                         if r["first_ready_ms"] <= r["last_ink_ms"]),
                first_snapshot_to_first_ms=quantiles(r['first_ready_ms']-r['first_snapshot_ms'] for r in rows
                                                     if r['first_ready_ms'] >= r['first_snapshot_ms']),
                first_before_snapshot=sum(r["first_ready_ms"] < r["first_snapshot_ms"] for r in rows),
                first_to_last_ready_for_withdrawn_ms=quantiles(r["last_ready_ms"]-r["first_ready_ms"] for r in rows if r["withdrawals"]))


def replay(bundle,out,env):
    results={}
    ok=True
    for rate in (40,100,200,400):
        pair={}
        for arm in ("gui","worker"):
            path=out/f"{rate}-{arm}.csv"
            subprocess.run([bundle/(arm+".exe"),str(rate),"17","current",path],cwd=bundle,
                           env=dict(env,NICONEON_QA_RASTER=arm),timeout=360,check=True)
            rows,meta=load(path,rate,17)
            raw=json.loads(Path(str(path)+".timing.json").read_text())
            timings={k:quantiles(ns/1e6 for ns in v) for k,v in raw.items()}
            check(all(0<=ns for v in raw.values() for ns in v),"negative elapsed")
            check(len(raw[arm+"Paint"])==len(rows)+sum(r['withdrawals'] for r in rows)
                  and not raw["guiPaint" if arm=="worker" else "workerPaint"],"bake thread or count")
            counts={len(raw[k]) for k in ("queue","publishToClaim","guiClaim","testBarrier")}
            check(len(counts)==1 and (counts!={0})==(arm=="worker"),"batch count")
            summary=summarize(rows)
            pair[arm]=dict(csv=sha(path),meta=meta,summary=summary,elapsed_ms=timings)
            print(rate,arm,summary["disposition"],timings,flush=True)
        pair["same"]=pair["gui"]["csv"]==pair["worker"]["csv"] and pair["gui"]["meta"]==pair["worker"]["meta"]
        ok &= pair["same"]
        results[str(rate)]=pair
        (out/"comparison.json").write_text(json.dumps(results,indent=2))
    check(ok,"per-ID, timing, order, geometry, or pixel differences")

def run(archive, out):
    here = Path(__file__).resolve().parent
    manifest(here,here/"SHA256SUMS")
    check(sha(archive)==RUNTIME, "archive or old probe mismatch")
    out.mkdir(parents=True,exist_ok=False)
    with tempfile.TemporaryDirectory(dir=out) as directory:
        work = Path(directory)
        with zipfile.ZipFile(archive) as z:
            inner = z.extract("niconeon-raster-candidate-binaries.zip",work)
        with zipfile.ZipFile(inner) as z:
            z.extractall(work)
        bundle = work/"niconeon-raster-candidate"
        manifest(bundle,here/"runtime-sha256.txt")
        for name in ("gui.exe","worker.exe"):
            shutil.copyfile(here/name,bundle/name)
            check(sha(here/name)==sha(bundle/name),"copy mismatch")
        env = {k:v for k,v in os.environ.items() if not k.upper().startswith(
            ("QT_", "QML", "QSG_", "NICONICO_", "NICONEON_", "LIBGL_", "MESA_", "MPV_", "XDG_"))}
        env.update(PATH=os.environ["SystemRoot"] + r"\System32;" + os.environ["SystemRoot"],
                   TEMP=str(work), TMP=str(work), QT_QPA_PLATFORM="windows", QT_QUICK_BACKEND="software",
                   QT_HASH_SEED="0", QT_SCALE_FACTOR="1", QT_DISABLE_SHADER_DISK_CACHE="1", QML_DISK_CACHE="aot")
        replay(bundle,out,env)


if __name__ == "__main__":
    if os.name!="nt" or len(sys.argv)!=3:
        sys.exit("Use Python 3.11+ on Windows: python -B replay.py RUNTIME_ZIP NEW_OUTPUT")
    run(*[Path(x).resolve() for x in sys.argv[1:]])
