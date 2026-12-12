"""Inspect a deterministic probe CSV or an isolated 2ea38bb QA app-profile.json."""
import csv
import hashlib
import json
import math
import sys
from collections import Counter, defaultdict
from pathlib import Path


def check(ok):
    if not ok:
        raise ValueError("invalid ID, cohort, receipt, clock, or count")


def stats(values):
    values = sorted(values)
    if not values:
        return {"n": 0}
    return dict(n=len(values), p95=values[math.ceil(.95 * len(values)) - 1],
                p99=values[math.ceil(.99 * len(values)) - 1], maximum=values[-1])


def summarize(rows):
    groups = Counter()
    times = defaultdict(list)
    for r in rows:
        admit, first, last, take, snap = (r[k] for k in ("admit", "first", "last", "take", "snap"))
        check(admit >= 0 and (first == -1 or first >= admit)
              and (take == -1 or take >= first >= admit) and (snap == -1 or snap >= admit))
        if first >= 0:
            times["admit_to_first"].append(first - admit)
        if take >= 0:
            times["first_to_receipt"].append(take - first)
            times["admit_to_receipt"].append(take - admit)
            if last is not None:
                check(first <= last <= take)
                times["last_to_take"].append(take - last)
        if snap < 0:
            groups["never_sampled"] += 1
        elif first < 0:
            groups["no_ready_observed"] += 1
        elif take < 0:
            groups["no_receipt_observed"] += 1
        elif take <= snap:
            groups["by_last_sample"] += 1
        else:
            groups["first_after_last_sample" if first > snap else "ready_by_sample_but_receipt_late"] += 1
            times["late_by"].append(take - snap)
            if last is not None and first <= snap < last:
                times["late_after_retry"].append(take - last)
        for k in ("before_bake", "cumulative_bake_wall", "take_to_node"):
            if k in r:
                check(r[k] >= 0)
                times[k].append(r[k])
    return dict(admitted=sum(groups.values()), partition=groups, ms={k: stats(v) for k, v in times.items()})


def app(x):
    rate = x["rate"]
    check(x["mode"] in ("pages8", "named8") and rate in (40, 400) and not x["bad"]
          and not x["duplicates"] and not x["overflow"] and not x["coalesced"])
    ids = [f"sm90001-dummy-{s}-{i}" for s in range(30) for i in range(rate)]
    active, emitted = set(x["admitted"]), set(x["emitted"])
    check(len(ids) == len(x["ids"]) == x["offered"] and len(active) == len(x["admitted"])
          and len(emitted) == len(x["emitted"]) == len(ids) - x["qos_drop"]
          and active <= emitted <= set(ids) and 0 <= x["queue_drop"] <= len(emitted) - len(active))
    extra = x.get("queue")
    rows, sprites = [], set()
    draws = withdrawals = 0
    if extra is not None:
        check(len(extra) == len(ids) and x["mode"] == "pages8")
    for i, (snap, image, placed, gl, sprite, admit, first, node, on_page, end, observed) in enumerate(x["ids"]):
        check((gl > 0) <= placed <= image <= snap <= (ids[i] in active)
              and (on_page > 0) == placed and observed == (sprite if snap else 0) and snap == (end > 0))
        if ids[i] not in active:
            check(sprite == 0 and admit == first == node == -1)
            continue
        check(sprite > 0 and sprite not in sprites and admit > 0 and (not image or 0 < node <= end))
        sprites.add(sprite)
        draws += gl > 0
        row = dict(last=None)
        receipt = node
        if extra is not None:
            start, last_start, last, receipt, work, count, lost = extra[i]
            check(0 <= lost <= count <= lost + 1 and (first > 0) == (count > 0)
                  and (receipt > 0) == (node > 0) and (receipt < 0 or count == lost + 1))
            check((start == last_start == last == -1 and work == 0)
                  or (count and admit <= start <= first <= last and start <= last_start <= last))
            if count:
                row.update(last=last / 1e6, before_bake=(start - admit) / 1e6, cumulative_bake_wall=work / 1e6)
            if receipt > 0:
                row["take_to_node"] = (node - receipt) / 1e6
            withdrawals += lost
        row.update({k: v / 1e6 if v >= 0 else -1 for k, v in
                    (("admit", admit), ("first", first), ("take", receipt), ("snap", end))})
        rows.append(row)
    return dict(mode=x["mode"], rate=rate, gl=draws, overlay=x["overlay"], receipt="node" if extra is None else "take",
                withdrawals=None if extra is None else withdrawals, **summarize(rows))


def probe(path):
    groups = {17: [], 34: []}
    with path.open(encoding="utf8", newline="") as f:
        for line in csv.DictReader(f):
            name = line.pop("id")
            line.pop("image_sha256", None)
            r = {k: int(v) for k, v in line.items()}
            groups[r["period_ms"]].append((name, r))
    rate, rem = divmod(len(groups[17]), 30)
    check(not rem and rate in (40, 400))
    source = [(f"sm90001-dummy-{s}-{i}", 1000*s + i*1000//rate) for s in range(30) for i in range(rate)]
    result = {}
    for period, cohort in groups.items():
        check([(name, r["source_ms"]) for name, r in cohort] == source)
        rows = []
        for _, r in cohort:
            a, first, last, take, snap = (r[k] for k in
                                         ("admit_ms", "first_ready_ms", "last_ready_ms", "take_ms", "last_snapshot_ms"))
            check(a == (r["source_ms"] + 49)//50*50 and (take < 0 or take % period == 0))
            check(r["active_at_take"] == (0 <= take <= snap) and r["withdrawals"] >= 0)
            rows.append(dict(admit=a, first=first, last=last, take=take, snap=snap))
        result[period] = dict(withdrawals=sum(r["withdrawals"] for _, r in cohort),
                              withdrawn_ids=sum(r["withdrawals"] > 0 for _, r in cohort), **summarize(rows))
    return result


if __name__ == "__main__":
    for path in map(Path, sys.argv[1:]):
        raw = path.read_bytes()
        result = app(json.loads(raw)) if path.suffix == ".json" else probe(path)
        print(json.dumps(dict(sha256=hashlib.sha256(raw).hexdigest(), result=result)))
