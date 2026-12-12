"""Compare one workload and one compositing contract. No promotion gate."""
import argparse
from collections import Counter
import hashlib
import json
import math
from pathlib import Path

MODES = {m + str(n): n for n in (8, 12) for m in ("pages", "named", "runs", "logical")}


def check(ok, msg):
    if not ok:
        raise ValueError(msg)


def stats(values):
    series = sorted(v/1e6 for v in values)
    if not series:
        return {"samples": 0}
    return dict(samples=len(series), p95_ms=series[math.ceil(.95*len(series))-1],
                p99_ms=series[math.ceil(.99*len(series))-1], max_ms=max(series))


def names(rate):
    return [f"sm90001-dummy-{s}-{i}" for s in range(30) for i in range(rate)]


def inspect(x):
    mode, rate = x["mode"], x["rate"]
    cap = MODES[mode]
    check(rate in (40, 400), "unknown feed")
    candidate = mode.startswith(("named", "logical"))
    offered = names(rate)
    ids = x["ids"]
    active = set(x["admitted"])
    emitted = set(x["emitted"])
    check(x["offered"] == len(offered) == len(ids), "bad fixture cardinality")
    check(not x["bad"] and not x["duplicates"] and not x["overflow"], "GL, ID or observation error")
    check(len(active) == len(x["admitted"]) and len(emitted) == len(x["emitted"])
          and active <= emitted <= set(offered), "invalid admission or emission")
    check(not x["coalesced"] and len(emitted) + x["qos_drop"] == len(ids), "unexplained source differences")
    check(0 <= x["queue_drop"] <= len(emitted-active), "GUI queue accounting")
    reasons = Counter()
    times = []
    stages = Counter()
    latency = {name: [] for name in ("admit_to_bake", "bake_to_node", "node_to_placement", "placement_to_gl", "admit_to_gl")}
    sprites = set()
    for key, (snap, image, placed, first, sprite, accepted, baked, node, on_page, last, observed_sprite) in zip(offered, ids, strict=True):
        check((first == -1 or first > 0) and (first > 0) <= placed <= image <= snap <= (key in active),
              f"unlinked submission {key}")
        check(observed_sprite == (sprite if snap else 0), "different sprite at sync")
        if key in active:
            check(accepted > 0 and sprite > 0 and sprite not in sprites, "unique sprite receipts")
            sprites.add(sprite)
            check((first > 0) <= (on_page > 0) <= image <= (node > 0) <= (baked > 0)
                  and (on_page > 0) == placed and (last > 0) == snap, "stage evidence")
            for name, t in (("cpu_raster",baked), ("node_receipt",node), ("placement",on_page), ("gl",first)):
                stages[name] += int(t > 0)
            for name, a, b in (("admit_to_bake", accepted,baked), ("bake_to_node",baked,node),
                               ("node_to_placement",node,on_page), ("placement_to_gl",on_page,first),
                               ("admit_to_gl",accepted,first)):
                if b > 0:
                    check(b >= a > 0, "reversed stage time")
                    latency[name].append(b-a)
        if first > 0:
            times.append(first)
        elif key in active:
            reasons["pre_sync" if not snap else "no_bake" if baked<0 else "no_node" if node<0 else
                    "no_active_image" if not image else
                    "unplaced" if not placed else "no_submission"] += 1
    frames = x["frames"]
    check(times and frames and len(frames) <= 8192, "no submissions or sample overflow")
    multi = 0
    for at, render, sync, upload, setup, pages, uploads, draws, submitted, resident, instances, units, fallback, error, single in frames:
        check(0 <= uploads <= pages <= cap and submitted == resident <= instances and not error and not fallback,
              "GPU resource, fallback, draw or budget discrepancy")
        check(0 <= draws <= submitted and bool(draws) == bool(submitted), "draws do not cover geometry")
        if submitted and pages >= 2:
            multi += 1
        check(single == bool(candidate and pages >= 2 and submitted) and
              (not single or (units >= cap and draws == 1)), "single-draw arm failed or changed sparse behavior")
    swaps = x["swaps"]
    check(1 < len(swaps) <= 8192 and all(a < b for a, b in zip(swaps, swaps[1:])), "swap coverage")
    check(sum(row[3] > 0 for row in ids) == len(times), "missing ID")
    def phase(start, stop):
        selected = [r for r in frames if start <= r[0] <= stop and r[8]]
        check(selected, "no draw samples in measurement window")
        return dict(draw_rows=len(selected), render_call_wall=stats(r[1] for r in selected),
                    sync_wall=stats(r[2] for r in selected if r[2]), upload_call_wall=stats(r[3] for r in selected),
                    mean_draw_calls=sum(r[7] for r in selected)/len(selected),
                    submitted_quads=sum(r[8] for r in selected),
                    geometry_bytes=sum(r[8] * (48 + 4 * int(r[14])) for r in selected),
                    upload_mib=16 * sum(r[6] for r in selected),
                    swap_interval=stats(b-a for a,b in zip(swaps, swaps[1:]) if start <= a < b <= stop))
    first = min(times)
    activation = next((r for r in frames if r[14]), None)
    return dict(offered=len(ids), emitted=len(emitted), qos_excluded=x["qos_drop"], queue_drop=x["queue_drop"],
                stages=dict(stages), stage_delay={k:stats(v) for k,v in latency.items()},
                other_emitted_not_admitted=len(emitted-active)-x["queue_drop"],
                admitted=len(active), emitted_not_admitted=len(emitted-active), first_gl=len(times),
                missed=len(active)-len(times), last_observed_missing=dict(reasons), first_gl_ms=first/1e6,
                first_multi_draw_path_ms=activation[0]/1e6 if activation else None,
                setup_ms=activation[4]/1e6 if activation else None, multi_page_samples=multi,
                first_swap_ms=swaps[0]/1e6, peak_pages=max(r[5] for r in frames),
                nominal_rgba8_page_mib=max(r[5] for r in frames)*16,
                actual_cpu_backing_mib=max(r[5] for r in frames)*16, measured_vram=None,
                steady=phase(first+5_000_000_000, first+25_000_000_000), complete=phase(0, swaps[-1]+1_000_000_000),
                strict_all_ids=(not x["queue_drop"] and len(times) == len(active) == len(ids)), formal_performance_gate=False)


def compare(first, second):
    def read(folder):
        raw = (folder / "app-profile.json").read_bytes()
        receipt = json.loads((folder / "summary.json").read_text(encoding="utf8"))
        check(not receipt["diagnostic_collection_errors"] and
              receipt["app_profile_sha256"] == hashlib.sha256(raw).hexdigest(), "invalid input receipt")
        obj = json.loads(raw)
        check(receipt["summary"] == inspect(obj), "summary disagreement")
        return obj, receipt
    a, ra = read(first)
    b, rb = read(second)
    check(all(a[k] == b[k] for k in ("rate","overlay","gl_renderer","gl_version")) and
          all(ra[k] == rb[k] for k in ("source","candidate_archive_sha256","fixture_sha256","exe_sha256")),
          "different input, executable or geometry")
    pair = a["mode"], b["mode"]
    allowed = {(m+str(n), c+str(n)) for n in (8,12) for m,c in (("pages","named"),("runs","logical"))}
    capacity = {(m+"8",m+"12") for m in ("pages","named","runs","logical")}
    check(pair in allowed | capacity, "incompatible comparison")
    names_list = names(a["rate"])
    def sent(obj):
        return {k for k, row in zip(names_list, obj["ids"],strict=True) if row[3] > 0}
    ids = set(a["admitted"]), set(b["admitted"])
    ga, gb = sent(a), sent(b)
    return dict(modes=pair, capacity_only=pair in capacity, equal_admitted=ids[0]==ids[1],
                equal_admission_order=a["admitted"]==b["admitted"], equal_submitted=ga==gb,
                admitted_only_first=sorted(ids[0]-ids[1]), admitted_only_second=sorted(ids[1]-ids[0]),
                submitted_only_first=sorted(ga-gb), submitted_only_second=sorted(gb-ga),
                common_missed_then_drawn=sorted((ids[0]-ga)&gb), common_drawn_then_missed=sorted((ids[1]-gb)&ga),
                arms=[{k:r[k] for k in ("summary","process_memory")} for r in (ra,rb)],
                formal_performance_gate=False)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("first", type=Path)
    p.add_argument("second", type=Path)
    args = p.parse_args()
    print(json.dumps(compare(args.first,args.second), indent=2))
