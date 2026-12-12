"""Offline audit of stock 8-page CPU occupancy and constructive placement certificates."""
import csv
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import zipfile
from collections import Counter, defaultdict

from replay import RUNTIME, check, load, manifest, quantiles, sha, summarize

REASONS = ("dimension", "area", "strip", "count", "proved_fit", "unknown")
CAP = 8 * 2048**2
NROWS = 8 * (2048 // 42)
PREVIOUS = "681d2741b39a47a1ec0cb32dfcc0d02efd4dc331"


def ints(path):
    with path.open(encoding="ascii", newline="") as f:
        return [{k: int(v) for k, v in row.items()} for row in csv.DictReader(f)]


def save(path, records):
    with path.open("x", encoding="ascii", newline="") as f:
        w = csv.DictWriter(f, fieldnames=records[0])
        w.writeheader()
        w.writerows(records)


def certificate(path, ink_only, rows=None):
    doc = json.loads(path.read_bytes())
    page, key = doc["page"], doc["requested"]
    check(0 <= page < 8 and doc["ink_only"] is ink_only, "bad certificate scope")
    rects = {}
    for sprite, x, y, width, height, digest in doc["packed"]:
        check(sprite not in rects and 0 <= x < x+width <= 2048 and 0 <= y < y+height <= 2048
              and height == 42 and y % height == 0 and len(bytes.fromhex(digest)) == 32, "invalid rectangle")
        for X, Y, W in rects.values():
            check(y != Y or X+W <= x or x+width <= X, "overlap")
        rects[sprite] = (x, y, width)
        if rows is not None:
            check(rows[sprite-1]["image_sha256"] == digest, "substituted image")
    expected = set()
    instances = doc["instances"]
    check(len(instances) == doc["protected"]+1 == len({i[0] for i in instances}), "incomplete witness")
    check(sum(i[-1] for i in instances) == doc["protected_ink"]+1, "protected ink count")
    for sprite, p, _, _, width, visible in instances:
        check((p == -1 and visible) if sprite == key else 0 <= p < 8, "page identity")
        if sprite == key or (p == page and (visible or not ink_only)):
            expected.add(sprite)
            check(rects[sprite][2] == width, "width change")
    check(set(rects) == expected and key in rects, "lost protected raster")
    if rows is not None and ink_only:
        r = rows[key-1]
        check(r["last_ink_ms"] == doc["sync_ms"] and r["placed_ink_ms"] < 0, "not a missed final opportunity")
    for k in ("before", "after"):
        check(len(bytes.fromhex(doc[k])) == 32, "missing CPU pixels")
    return {**{k: v for k, v in doc.items() if k not in ("instances", "packed")}, "page_keys": len(rects),
            "changed_pixels": doc["before"] != doc["after"], "sha256": sha(path)}


def whole(path, frames, rows, step):
    doc = json.loads(path.read_bytes())
    t = doc["sync_ms"]
    frame = frames[t//step]
    check(frame["ms"] == t and frame["ink"] == frame["ready_ink"] == doc["ink"]
          and frame["blocked_ink"] == doc["added"] and frame["active"] == doc["active"]
          and frame["active_px"] == frame["ready_px"], "cohort changed")
    seen, lanes = set(), defaultdict(list)
    expected = {i for i, r in enumerate(rows,1) if r["first_ink_ms"] <= t <= r["last_ink_ms"]}
    added = []
    for key, old, page, x, y, w, h, _, _, digest in doc["order"]:
        check(0 <= page < 8 and old in (-1, page) and key not in seen and 0 <= x < x+w <= 2048
              and 0 <= y < y+h <= 2048 and y % 42 == 0 and h == 42, "invalid page or shape")
        seen.add(key)
        check(not any(x+w > l and r > x for l,r in lanes[page,y]), "overlap in cohort")
        lanes[page,y].append((x,x+w))
        r = rows[key-1]
        check(r["image_sha256"] == digest and (old >= 0) == (0 <= r["placed_ink_ms"] <= t), "image or page")
        if old < 0:
            added.append(r["id"])
    check(seen == expected and len(added) == doc["added"] > 0, "cohort omissions")
    return {**{k:v for k,v in doc.items() if k!="order"}, "sha256":sha(path),
            "missed_in_baseline": sum(r["id"] in added and r["placed_ink_ms"] < 0 for r in rows),
            "changed_pixels":doc["before"] != doc["after"]}


def controls(out):
    edge = ints(out/"shared.frames")
    check([(s['active'], s['ready_ink'], s['placed_ink']) for s in edge] ==
          [(1,1,1), (0,0,0), (1,0,0), (1,1,1), (1,0,0)], "shared, seek or alpha-edge failure")
    s = ints(out/"shelves.frames")
    fail, = ints(out/"shelves.failed")
    proof = certificate(out/"shelves.full.json", False)
    check(s[-2]["blocked_ink"] == 1 and s[-2]["ready_ink"] == 409 and s[-2]["pages"] == 8
          and s[-1]["blocked_ink"] == 0 and s[-1]["placed_ink"] == 408
          and fail["sprite"] == 409 and fail["last_max_tail"] == 898 and fail["proved_fit"] == 1
          and fail["sealed"] == 1 and proof["page_keys"] == 73 and proof["changed_pixels"], "shelf control")
    return dict(shared_seek_edge=True, inactive_repack=True, rearrangement=proof)


def validate_failure(f, count, r, start, end, width):
    check(count and sum(f[k] for k in REASONS) == count == f["sealed"]+f["evictable"]
          == f["ink_impossible"]+f["ink_fit"]+f["ink_unknown"], "missing rejection")
    check(0 <= f["last_reason"] < len(REASONS) and f[REASONS[f["last_reason"]]]
          and f["first_block_ms"] == start and f["last_block_ms"] == end
          and f["last_max_tail"] < width and 0 <= f["last_evictable_pages"] <= 8
          and f["last_protected_ink_px"] <= f["last_protected_px"] <= CAP, "invalid refusal state")
    check(f["first_ink_fit_ms"] == -1 if not f["ink_fit"] else start <= f["first_ink_fit_ms"] <= end,
          "witness out of time range")
    check(0 <= f["min_protected"] <= f["max_protected"] and f["max_tail"] < width
          and f["last_protected_px"] + width*42 <= f["max_with_request_px"], "attempt extrema")
    check(f["dimension"] == 0 and r["take_ms"] <= start, "unreceived or oversized")


def analyze(root, rate, step, reference):
    name = f"{rate}-{step}"
    path = root/f"{name}-current.csv"
    rows, meta = load(path, rate, step)
    previous = reference[name]
    same = sha(path) == previous["sha256"][path.name] and all(
        meta[k] == previous["current"]["probe"][k] for k in ("pixel_checks", "page_commands", "ordered_instances"))
    widths = [tuple(map(int, s.split(","))) for s in Path(str(path)+".widths").read_text().splitlines()]
    check([i for i,w in widths] == list(range(1,len(rows)+1)) and all(0 < w < 1264 for i,w in widths), "width set")
    minw, maxw = min(w for _,w in widths), max(w for _,w in widths)
    max_count = NROWS*(2048//minw)
    frames = ints(Path(str(path)+".frames"))
    check([s["ms"] for s in frames] == list(range(0,frames[-1]["ms"]+1,step))
          and frames[-1]["active"] == 0, "incomplete cadence")
    failed = ints(Path(str(path)+".failed"))
    blocked = {r["sprite"]: r for r in failed}
    check(len(failed) == len(blocked), "duplicate diagnostics")
    changes = defaultdict(Counter)
    by_id = []
    for r, (idx, width) in zip(rows, widths, strict=True):
        first, last = r["first_ink_ms"], r["last_ink_ms"]
        received, placed = r["first_ink_receipt_ms"], r["placed_ink_ms"]
        end = last if placed < 0 else placed-step
        attempts = 0 if received < 0 else (end-received)//step+1
        waiting = (min(last+step, max(first,r["take_ms"]))-first)//step
        placed_ticks = (last-placed)//step+1 if placed >= 0 else 0
        check(attempts >= 0 and waiting+attempts+placed_ticks == (last-first)//step+1, "ID opportunities")
        f = blocked.pop(idx,None)
        if attempts:
            check(f is not None, "unclassified ID")
            validate_failure(f, attempts, r, received, end, width)
        else:
            check(f is None, "spurious failure")
        for kind, start, stop in [("active",r["first_snapshot_ms"],r["last_snapshot_ms"]),
                                  ("ink",first,last), ("ready_ink",received,last), ("placed_ink",placed,last),
                                  ("ready",max(r["take_ms"],r["first_snapshot_ms"]),r["last_snapshot_ms"])]:
            if start < 0 or start > stop:
                continue
            for t, sign in ((start,1),(stop+step,-1)):
                changes[t][kind] += sign
                changes[t][kind+"_px"] += sign*width*42
        by_id.append(dict(sprite=idx,id=r["id"],width=width,first_ink=first,last_ink=last,take_ms=r["take_ms"],
                          placed_ink=placed,waiting_for_image=waiting,blocked=attempts,placed_ticks=placed_ticks,
                          available_ticks=attempts+placed_ticks,ink_fit_at_end=int(f is not None and f["last_ink_fit_ms"]==last),after_ink_placement=int(placed<0 and r["first_placed_ms"]>last),
                          result="placed" if placed>=0 else "late_receipt" if received<0 else "never_placed_during_ink",
                          last_block=(REASONS[f["last_reason"]] if f else "none"),
                          **{k: f[k] if f else 0 for k in REASONS+("sealed","evictable","ink_fit","ink_impossible",
                                                                   "ink_unknown","protected_offscreen")}))
    check(not blocked, "foreign IDs")
    state = Counter()
    peaks = Counter()
    for s in frames:
        state.update(changes[s['ms']])
        for k in ("active","active_px","ready_px","ready_ink","ready_ink_px","placed_ink","placed_ink_px"):
            check(s[k] == state[k], "independent interval mismatch "+k)
        s.update(ink=state["ink"],ink_px=state["ink_px"],missing_image=state["ink"]-s["ready_ink"],
                 missing_image_px=state["ink_px"]-s["ready_ink_px"],max_count_bound=max_count)
        check(s["ready_ink"] == s["placed_ink"]+s["blocked_ink"] and
              s["protected_px"] == s["placed_ink_px"]+s["offscreen_protected_px"] <= CAP
              and 0 <= s["pages"] <= 8 and s["resident"] <= max_count, "coverage")
        for k in ("active","ink","ready_ink","resident","placed_ink","blocked_ink","missing_image",
                  "active_px","ink_px","ready_ink_px","protected_px","offscreen_protected_px","states"):
            peaks[k] = max(peaks[k],s[k])
    check(sum(s["blocked_ink"] for s in frames)==sum(r["blocked"] for r in by_id)
          and sum(s["missing_image"] for s in frames)==sum(r["waiting_for_image"] for r in by_id), "time totals")
    save(root/f"{name}-sync.csv",frames)
    save(root/f"{name}-id.csv",by_id)
    certificates = {}
    for kind in ("ink","full"):
        p = Path(str(path)+f".{kind}.json")
        if p.exists():
            certificates[kind] = certificate(p,kind=="ink",rows)
            certificates[kind]["id"] = rows[certificates[kind]["requested"]-1]["id"]
    cohort = Path(str(path)+".whole.json")
    if cohort.exists():
        certificates["whole"] = whole(cohort,frames,rows,step)
    missed = [r for r in by_id if r["result"]=="never_placed_during_ink"]
    groups = {}
    for title, group in (("missed",missed),("blocked_then_placed",[r for r in by_id if r["blocked"] and r["placed_ticks"]])):
        keys = REASONS+("blocked","sealed","evictable","ink_fit","ink_impossible","ink_unknown","protected_offscreen")
        groups[title] = dict(ids=len(group),ticks={k:sum(r[k] for r in group) for k in keys},
            ever={k:sum(r[k]>0 for r in group) for k in keys}, final_reason=Counter(r["last_block"] for r in group),
            after_ink_placement=sum(r["after_ink_placement"] for r in group),
            last_opportunity_ink_fit=sum(r["ink_fit_at_end"] for r in group),
            deadline_only=sum(r["available_ticks"]==1 for r in group),
            opportunities=quantiles(r["available_ticks"] for r in group),
            min_opportunities=min((r["available_ticks"] for r in group),default=0),
            last_ink_area_over=sum(frames[r["last_ink"]//step]["ink_px"]>CAP for r in group),
            last_ink_ready_count_over=sum(frames[r["last_ink"]//step]["ready_ink"]>max_count for r in group))
    return dict(**summarize(rows),rate=rate,step=step,previous_host_equal=same,
                widths=[minw,maxw],pages=8,cap=CAP,count_bound=max_count,
                equal_height_uniform_column_count=(2048//minw==2048//maxw),syncs=len(frames),peaks=peaks,
                over_area={k:sum(s[k+"_px"]>CAP for s in frames) for k in ("active","ink","ready_ink")},
                over_count={k:sum(s[k]>max_count for s in frames) for k in ("active","ink","ready_ink")},
                miss_with_ink_area_spare=sum(bool(s["blocked_ink"]) and s["ink_px"]<=CAP for s in frames),
                missing_image_ticks=sum(s['missing_image'] for s in frames),
                blocked_syncs=sum(s["blocked_ink"]>0 for s in frames), groups=groups, certificates=certificates,
                failed_attempt_extrema=dict(min_protected=min((f['min_protected'] for f in failed),default=None),
                    max_protected=max((f['max_protected'] for f in failed),default=None),
                    max_shelf_tail=max((f['max_tail'] for f in failed),default=None),
                    peak_protected_plus_request=max((f['max_with_request_px'] for f in failed),default=None)),
                csv_sha256=sha(path), commands=meta["page_commands"], ordered_instances=meta["ordered_instances"])


def verify(out, ref):
    result = dict(previous=PREVIOUS,controls=controls(out))
    for rate,step in [(40,17),(400,17),(400,34)]:
        name=f"{rate}-{step}"
        d=analyze(out,rate,step,ref)
        print(name,d["disposition"],d["widths"],d["groups"]["missed"],flush=True)
        result[name]=d
    (out/"assessment.json").write_text(json.dumps(result,indent=2),encoding="utf8")
    for k in ("40-17","400-17","400-34"):
        check(result[k]["previous_host_equal"], "prior fixed ID, pixels, commands or local font differed: "+k)
    check(result["40-17"]["disposition"] == {"placed_during_ink_window":1200}, "low load control")
    check(result["400-17"]["disposition"] == {"placed_during_ink_window":7182,"received_no_ink_placement":4818}
          and result["400-34"]["first_by_ink_end"]==6334 and result["400-34"]["taken_by_ink_end"]==6331,
          "fixed comparison lost its target")


def run(archive, out):
    here=Path(__file__).resolve().parent
    manifest(here,here/"SHA256SUMS")
    check(sha(archive)==RUNTIME and json.loads((here/"source.json").read_text())["old_qa"]==PREVIOUS, "bad pins")
    out.mkdir(parents=True,exist_ok=False)
    with tempfile.TemporaryDirectory(dir=out) as directory:
        work=Path(directory)
        with zipfile.ZipFile(archive) as z:
            inner=z.extract("niconeon-raster-candidate-binaries.zip",work)
        with zipfile.ZipFile(inner) as z:
            z.extractall(work)
        bundle=work/"niconeon-raster-candidate"
        manifest(bundle,here/"runtime-sha256.txt")
        exe=bundle/"fit.exe"
        shutil.copyfile(here/"fit.exe",exe)
        check(sha(here/"fit.exe")==sha(exe),"copy mismatch")
        env={k:v for k,v in os.environ.items() if not k.upper().startswith(
            ("QT_", "QML", "QSG_", "NICONICO_", "NICONEON_", "LIBGL_", "MESA_", "MPV_", "XDG_"))}
        env.update(PATH=os.environ["SystemRoot"] + r"\System32;" + os.environ["SystemRoot"],
                   TEMP=str(work),TMP=str(work),QT_QPA_PLATFORM="windows",QT_QUICK_BACKEND="software",
                   QT_HASH_SEED="0",QT_SCALE_FACTOR="1",QT_DISABLE_SHADER_DISK_CACHE="1",QML_DISK_CACHE="aot")
        for arm,target in (("controls","shared"),("shelves","shelves")):
            subprocess.run([exe,arm,out/target],cwd=bundle,env=env,check=True,timeout=50)
        for rate,step in [(40,17),(400,17),(400,34)]:
            subprocess.run([exe,str(rate),str(step),"current",out/f"{rate}-{step}-current.csv"],
                           cwd=bundle,env=env,check=True,timeout=540)
    verify(out,json.loads((here/"reference.json").read_bytes()))


if __name__=="__main__":
    if os.name!="nt" or len(sys.argv)!=3:
        sys.exit("Use Python 3.11+ on Windows: python -B fit.py RUNTIME_ZIP NEW_OUTPUT")
    run(*[Path(x).resolve() for x in sys.argv[1:]])
