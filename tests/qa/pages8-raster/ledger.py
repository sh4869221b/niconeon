"""Join the existing pages8 GL receipts to the optional queue observer."""
from collections import Counter, defaultdict
import csv
import json
from analyze import inspect, names, stats
from split import app, check

REASONS = ("none", "active_displaced", "inactive_displaced", "stale_batch")
HEADER = ("id", "source_ms", "status", "observation", "sprite", "admit_ns", "first_snapshot_ns",
          "last_snapshot_ns", "first_start_ns", "first_baked_ns", "withdrawals", "generations",
          "last_start_ns", "last_completed_ns", "take_ns", "node_ns", "placed_ns", "first_gl_ns",
          "bake_wall_ns", "attempts_json")


def observe(x, output=None):
    summary = inspect(x)
    check(x["consumer_changes"] == 0)
    check(x["mode"] == "pages8" and x["observer"] in ("control", "trace"))
    detailed = x["observer"] == "trace"
    check(("queue" in x) == detailed and ("attempts" in x) == detailed)
    split = app(x)
    stages, censor, reasons = Counter(), Counter(), Counter()
    waits = defaultdict(list)
    events = defaultdict(list)
    prev = 0
    check(len(x.get("attempts", [])) <= 48000 and x["last_sync"] > 0)
    for sprite, start, ready, withdrawn, reason in x.get("attempts", []):
        check(0 < sprite <= 12000 and prev <= start <= ready and reason in range(4))
        check((not reason and withdrawn == -1) or (reason and withdrawn >= ready))
        prev = ready
        if reason:
            reasons[REASONS[reason]] += 1
        events[sprite].append([start, ready, withdrawn, reason])
    emitted, admitted = set(x["emitted"]), set(x["admitted"])
    rows = []
    for i, (name, row, seen) in enumerate(zip(names(x["rate"]), x["ids"], x["first_snapshot"], strict=True)):
        snap, image, placed, gl, sprite, a, first, node, page, last, observed = row
        check((snap and 0 < a <= seen <= last <= x["last_sync"]) or (not snap and seen == last == -1))
        check((page == -1 or seen <= page <= last) and (gl == -1 or page > 0))
        start = latest = done = taken = wall = count = lost = None
        history = events.pop(sprite, [])
        if detailed:
            start, latest, done, taken, wall, count, lost = x["queue"][i]
            check(count == len(history) and lost == sum(bool(h[3]) for h in history))
            if count:
                check(a <= start == history[0][0] <= first <= history[0][1])
                check((latest, done) == tuple(history[-1][:2]) and 0 <= wall <= sum(h[1]-h[0] for h in history))
                for old, new in zip(history, history[1:]):
                    check(old[3] and old[2] <= new[0])
                    waits["withdraw_to_retry_start"].append(new[0]-old[2])
                if taken > 0:
                    check(not history[-1][3] and done <= taken <= node)
                    waits["final_ready_to_take_retried" if lost else "final_ready_to_take_single"].append(taken-done)
                    if lost:
                        waits["final_withdraw_to_retry_start"].append(latest-history[-2][2])
            else:
                check(start == latest == done == taken == -1 and wall == 0)
        if name not in admitted:
            status = "not_admitted" if name in emitted else "qos"
            check(not history)
            observation = "not_admitted"
        else:
            observation = ("never_in_sync" if not snap else
                           "open_at_cutoff" if last == x["last_sync"] else "left_sync_set")
            if gl > 0:
                status = "submitted"
            elif first < 0:
                status = "no_bake_observed"
            elif node < 0:
                status = ("no_node_observed" if not detailed else "held_at_cutoff" if count > lost else
                          "deferred_at_cutoff" if history[-1][3] == 1 else "discarded_inactive")
            elif not snap:
                status = "received_no_snapshot"
            elif node > last:
                status = ("late_first_bake" if first > last else "late_retry" if detailed and done > last else
                          "late_after_ready" if detailed else "late_after_first_unknown_retry")
                waits["node_after_last_snapshot"].append(node-last)
            elif not placed:
                status = "image_not_placed"
            else:
                status = "placed_no_gl"
            if gl < 0:
                censor[observation] += 1
        stages[status] += 1
        source_ms = (i // x["rate"]) * 1000 + (i % x["rate"]) * 1000 // x["rate"]
        rows.append((name, source_ms, status, observation, sprite, a, seen, last, start, first, lost, count,
                     latest, done, taken, node, page, gl, wall, json.dumps(history) if detailed else None))
    check(not events and stages["submitted"] == summary["first_gl"] and sum(censor.values()) == summary["missed"])
    if output:
        with output.open("x", newline="", encoding="utf8") as f:
            writer = csv.writer(f)
            writer.writerow(HEADER)
            writer.writerows(rows)
    return dict(observer=x["observer"], disposition=stages, missing_by_observation=censor,
                withdrawals_by_reason=reasons if detailed else None,
                regenerated_ids=sum((r[11] or 0)>1 for r in rows) if detailed else None,
                regeneration_count=sum(max(0, (r[11] or 0)-1) for r in rows) if detailed else None,
                delay={k:stats(v) for k,v in waits.items()}, split=split)
