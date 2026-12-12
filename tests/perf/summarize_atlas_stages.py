"""Join one fixed synthetic run by admitted comment and sprite ID."""

import argparse
from collections import Counter, defaultdict
import json
from math import ceil
from pathlib import Path

BASE = "643e685faede592f2db38f6d8d00cedd0f63deeb"


def indexed(records, label):
    rows = {}
    for row in records:
        key = row["comment_id"]
        if not key or key in rows:
            raise ValueError(f"missing or duplicate {label} identity: {key!r}")
        rows[key] = row
    return rows


def distribution(values):
    values = sorted(values)
    if not values:
        return {"count": 0}
    return {"count": len(values), "p50_ms": values[ceil(len(values) * .5) - 1] / 1e6,
            "p95_ms": values[ceil(len(values) * .95) - 1] / 1e6,
            "p99_ms": values[ceil(len(values) * .99) - 1] / 1e6, "max_ms": values[-1] / 1e6}


def inspect(profile):
    trace = profile["atlas_residency_trace"]["stages"]
    if trace["schema"] not in (1, 2) or (trace["base"], trace["nodes"]) != (BASE, 1):
        raise ValueError("not the fixed one-node baseline")
    if trace["invalid"] or trace["dropped"] or trace["fallback_passes"] or profile["atlas_residency_trace"]["dropped_observations"]:
        raise ValueError("observations incomplete, changed identity, or used fallback")
    summary = profile["summary"]
    if summary["diagnostics_overflow"] or summary["sample_overflow"]:
        raise ValueError("legacy renderer observer overflow")
    timed = profile["comment_timings"]
    if not timed["enabled"] or timed["overflow"]:
        raise ValueError("comment observer incomplete")
    timing = indexed(timed["records"] + timed.get("pending", []), "timing")
    stages = indexed(trace["receipts"], "stage")
    legacy = indexed(profile["submission_samples"], "legacy GL")
    exact = profile.get("exact_admission_ids", False)
    admitted = set(profile["admitted_ids"]) if exact else set(timing)
    if exact and (profile["admission_observer_overflow"] or
                  len(admitted) != len(profile["admitted_ids"]) or len(admitted) != summary["admitted"]):
        raise ValueError("source admission ledger is incomplete")
    if set(timing) != admitted or set(stages) - admitted or set(legacy) - admitted:
        raise ValueError("stage, admission or legacy GL ledgers disagree")
    activated = {name: row for name, row in timing.items() if row["outcome"] == "activated"}
    released = indexed(timed.get("released", []), "release")
    if set(released) - activated.keys():
        raise ValueError("controller released an unactivated identity")
    cutoff = trace.get("cutoff_ns")
    last_sync = max((row["last_present_sync_ns"] for row in stages.values()), default=None)
    last_observed_sync = trace.get("last_sync_ns")
    if set(stages) - activated.keys():
        raise ValueError("render observed a non-activated comment")
    sprite_keys = [row["sprite_id"] for row in activated.values()]
    if len(set(sprite_keys)) != len(sprite_keys) or not all(sprite_keys):
        raise ValueError("synthetic unique-sprite invariant violated")
    actual = {key for key, row in stages.items() if row["first_gl_ns"] is not None}
    if actual != set(legacy):
        raise ValueError("actual-batch and legacy page-derived GL identity sets differ")

    begin = min((stages[cid]["first_gl_ns"] for cid in actual), default=None)
    window = lambda at: begin is not None and begin + 5_000_000_000 <= at <= begin + 25_000_000_000
    sync_samples = {}
    duplicate_positive_sync = 0
    for row in profile.get("render_samples", []):
        if row["set_frame_ns"] > 0:
            key = row["frame_sequence"]
            duplicate_positive_sync += key in sync_samples
            sync_samples.setdefault(key, row)
    swaps = [row["interval_ns"] for row in profile.get("frame_samples", [])
             if row["interval_ns"] > 0 and window(row["elapsed_ns"])]
    phase_timing = {
        "window": "first actual GL receipt +5 to +25 seconds, steady wall clock",
        "first_gl_receipt_elapsed_ns": begin,
        "qt_swap_interval": distribution(swaps),
        "qt_swap_intervals_at_least": {f"{ms}_ms": sum(dt >= ms * 1_000_000 for dt in swaps)
                                       for ms in (34, 50, 100)},
        "set_frame": distribution(row["set_frame_ns"] for row in sync_samples.values() if window(row["elapsed_ns"])),
        "residency": distribution(row["residency_ns"] for row in sync_samples.values() if window(row["elapsed_ns"])),
        "render_cpu": distribution(row["render_cpu_ns"] for row in profile.get("render_samples", [])
                                   if window(row["elapsed_ns"])),
        "duplicate_positive_sync": duplicate_positive_sync,
    }

    geometry = [row for row in profile.get("render_samples", [])
                if window(row["elapsed_ns"]) and "geometry_upload_bytes" in row]
    phase_timing["geometry"] = {
        "passes": len(geometry),
        "draw_calls_total": sum(row["draw_calls"] for row in geometry),
        "instanced_draw_calls_total": sum(row.get("instanced_draw_calls", 0) for row in geometry),
        "draw_calls_max": max((row["draw_calls"] for row in geometry), default=0),
        "quads_total": sum(row["submitted_quads"] for row in geometry),
        "geometry_upload_bytes": sum(row["geometry_upload_bytes"] for row in geometry),
        "ordered_staging_capacity_bytes_max": max((row["ordered_geometry_capacity_bytes"] for row in geometry),
                                                  default=0),
    }

    array_rows = [row for row in profile.get("render_samples", []) if "array_draw_calls" in row]
    phase_timing["texture_array"] = {
        "active_passes": sum(bool(row["array_draw_calls"]) for row in array_rows),
        "layer_capacity_peak": max((row["array_layer_capacity"] for row in array_rows), default=0),
        "nominal_storage_bytes_peak": max((row["array_nominal_storage_bytes"] for row in array_rows), default=0),
        "layers_uploaded_total": sum(row["array_layers_uploaded"] for row in array_rows),
        "first_allocations": [{"capacity": row["array_layer_capacity"], "layer_uploads": row["array_layers_uploaded"],
                               "allocated_bytes": row["gl_allocation_bytes"], "upload_bytes": row["gl_upload_bytes"],
                               "allocation_ns": row["gl_allocation_ns"], "upload_ns": row["gl_upload_ns"]}
                              for row in array_rows if row["array_draw_calls"] and row["gl_allocation_bytes"]],
        "failure_codes": sorted({row["array_failure"] for row in array_rows if row["array_failure"]}),
        "gl_errors": sorted({row["array_gl_error"] for row in array_rows if row["array_gl_error"]}),
    }

    sampler_rows = [row for row in array_rows if row.get("sampler_draw_calls")]
    phase_timing["named_samplers"] = {
        "active_passes": len(sampler_rows),
        "available_units": min((row["sampler_unit_limit"] for row in sampler_rows), default=0),
        "pages_peak": max((row["sampler_pages"] for row in sampler_rows), default=0),
        "nominal_storage_bytes_peak": max((row["sampler_nominal_storage_bytes"] for row in sampler_rows), default=0),
        "pages_uploaded_total": sum(row["sampler_uploads"] for row in sampler_rows),
    }
    # A dirty old page can be uploaded in the same pass as a new allocation.
    # Do not call every such upload a migration. Only fixed replays isolate it.
    def costs(row):
        return {key: row[key] for key in ("elapsed_ns", "frame_sequence", "gl_upload_ns", "gl_allocation_ns",
                                           "gl_upload_bytes", "gl_allocation_bytes", "render_cpu_ns",
                                           "array_layer_capacity", "sampler_pages", "repack_successes")}

    active = [row for row in array_rows if "sampler_pages" in row and row["submitted_quads"]]
    phase_timing["texture_costs_full_run"] = {
        "first_draw": costs(active[0]) if active else None,
        "allocating_passes": [costs(row) for row in active if row["gl_allocation_bytes"]],
        "total_uploaded_bytes": sum(row["gl_upload_bytes"] for row in active),
        "largest_upload_cpu": costs(max(active, key=lambda row: row["gl_upload_ns"])) if active else None,
        "upload_cpu_without_allocation": distribution(row["gl_upload_ns"] for row in active
                                                       if row["gl_upload_bytes"] and not row["gl_allocation_bytes"]),
    }

    totals = Counter()
    transitions = defaultdict(list)
    missing = []
    raster_preceded_admission = 0
    ever_unplaced = 0
    placement_cohorts = defaultdict(list)
    placement_wait_last = Counter()
    before_first_sync = Counter()
    for cid, meta in timing.items():
        row = stages.get(cid, {})
        outcome = meta["outcome"]
        if row and meta["sprite_id"] != row["sprite_id"]:
            raise ValueError(f"sprite changed for {cid}")
        release = released.get(cid)
        if release and (release["sprite_id"] != meta["sprite_id"] or
                        release["elapsed_ns"] < meta["resolved_elapsed_ns"]):
            raise ValueError(f"controller release does not match activation for {cid}")
        # A stage can precede the first synced active snapshot. Report a
        # censored bound rather than requiring snapshot/preparation order.
        times = dict(admitted=meta["admitted_elapsed_ns"], raster=meta["raster_completed_elapsed_ns"],
                     gui_ready=meta["gui_ready_elapsed_ns"], mailbox=row.get("mailbox_queued_ns"),
                     taken=row.get("mailbox_taken_ns"), node=row.get("node_received_ns"),
                     atlas=row.get("first_resident_ns"), gl=row.get("first_gl_ns"))
        observed = [at for stage, at in times.items() if stage != "admitted" and at is not None]
        if observed != sorted(observed):
            raise ValueError(f"clock or ownership inversion for {cid}")
        if times["admitted"] is not None and times["raster"] is not None and times["raster"] < times["admitted"]:
            raster_preceded_admission += 1
        if row.get("first_unplaced_ns") is not None:
            ever_unplaced += 1
            placement_wait_last[row.get("last_unplaced_reason", "unknown")] += 1
        if cid in actual and (legacy[cid]["sprite_id"] != row["sprite_id"] or
                              not legacy[cid]["atlas_page_mask"] or legacy[cid]["elapsed_ns"] < times["gl"]):
            raise ValueError(f"mismatched GL receipt for {cid}")
        keys = tuple(times)
        ranges = list(zip(keys[1:], keys[2:])) + [("gui_ready", "gl"), ("node", "gl"), ("admitted", "gl")]
        for before, after in ranges:
            if times[before] is not None and times[after] is not None:
                population = "submitted" if cid in actual else "not_submitted"
                transitions[(population, f"{before}_to_{after}")].append(times[after] - times[before])
        if cid in actual:
            totals["submitted"] += 1
            cohort = "observed_unplaced" if row["first_unplaced_ns"] is not None else "never_observed_unplaced"
            if times["node"] is not None and times["atlas"] is not None:
                placement_cohorts[(cohort, "node_to_atlas")].append(times["atlas"] - times["node"])
            if times["gui_ready"] is not None:
                placement_cohorts[(cohort, "gui_ready_to_gl")].append(times["gl"] - times["gui_ready"])
            continue

        first = row.get("first_unplaced_ns")
        last = row.get("last_unplaced_ns")
        absent = row.get("first_absent_sync_ns")
        last_sync = row.get("last_present_sync_ns")
        if outcome != "activated":
            reason = f"{outcome}:{meta['expiry_origin']}:{meta['cancellation_reason']}"
            before_first_sync["not_activated"] += 1
        elif not row:
            activation = meta["resolved_elapsed_ns"]
            if cutoff is not None and activation > cutoff:
                reason = "activation_after_trace_cutoff"
            elif release and cutoff is not None and release["elapsed_ns"] <= cutoff:
                reason = "controller_released_without_observed_sync"
            elif last_observed_sync is not None and activation > last_observed_sync:
                reason = "activation_after_last_observed_sync"
            else:
                reason = "activated_never_observed_in_sync"
            before_first_sync[reason] += 1
        else:
            boundary = "departed" if absent is not None else "at_cutoff"
            reason = f"{boundary}:{row['last_sync_stage']}"
        lower = (last - first) if first is not None and last is not None else None
        tail = (last_sync - times["node"]) if last_sync is not None and times["node"] is not None else None
        totals[reason] += 1
        missing.append({"id": cid, "sprite_id": meta["sprite_id"], "reason": reason, "times_ns": times,
                        "last_present_sync_ns": last_sync, "first_absent_sync_ns": absent,
                        "controller_release_ns": release["elapsed_ns"] if release else None,
                        "last_unplaced_reason": row.get("last_unplaced_reason"),
                        "unplaced_observation_span_ns": lower, "node_to_last_sync_ns": tail})
    if sum(totals.values()) != len(admitted):
        raise ValueError("terminal accounting does not close")
    return {
        "scope": "same-run synthetic IDs, no GPU execution or scanout timing",
        "source": trace["base"],
        "mode": profile.get("mode", "dedicated"),
        "offered": summary.get("offered"),
        "source_qos_dropped": summary.get("source_qos_dropped"),
        "source_queue_dropped": summary.get("source_queue_dropped"),
        "admitted": len(admitted),
        "activated": len(activated),
        "observed_in_sync": len(stages),
        "actual_gl": len(actual),
        "excluded_before_first_sync": len(admitted) - len(stages),
        "without_first_sync": dict(sorted(before_first_sync.items())),
        "still_in_last_observed_sync_without_gl": sum(
            row["reason"].startswith("at_cutoff:") for row in missing),
        "trace_cutoff_ns": cutoff,
        "last_observed_sync_ns": last_observed_sync,
        "last_nonempty_sync_ns": last_sync,
        "atlas_capacity_pixels": profile["atlas_residency_trace"].get("atlas_capacity_pixels"),
        "phase_timing": phase_timing,
        "atlas_usage": {key: trace.get(key) for key in ("atlas_page_limit", "peak_atlas_pages",
                                                       "peak_atlas_cpu_backing_bytes", "shelf_gap_attempts",
                                                       "shelf_gap_placements")},
        "geometry": {key: trace.get(key) for key in ("overlay_width", "overlay_height", "device_pixel_ratio",
                                                     "gl_vendor", "gl_renderer", "gl_version",
                                                     "max_active_tile_pixels")},
        "last_pressure_among_ids_observed_unplaced": dict(sorted(placement_wait_last.items())),
        "raster_completion_preceded_admission": raster_preceded_admission,
        "ever_observed_unplaced_at_sync": ever_unplaced,
        "strict_quality_gate": profile["success"],
        "strict_errors": profile["errors"],
        "terminal_counts": dict(sorted(totals.items())),
        "transition_statistics": {
            group: {name: distribution(values) for (population, name), values in sorted(transitions.items())
                    if population == group}
            for group in ("submitted", "not_submitted")
        },
        "submitted_placement_cohorts": {
            cohort: {stage: distribution(values) for (group, stage), values in sorted(placement_cohorts.items())
                     if group == cohort}
            for cohort in ("observed_unplaced", "never_observed_unplaced")
        },
        "miss_unplaced_observation_span": distribution(
            row["unplaced_observation_span_ns"] for row in missing if row["unplaced_observation_span_ns"] is not None),
        "miss_node_to_last_sync": distribution(
            row["node_to_last_sync_ns"] for row in missing if row["node_to_last_sync_ns"] is not None),
        "missed": missing,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("profile", type=Path)
    args = parser.parse_args()
    try:
        result = inspect(json.loads(args.profile.read_text(encoding="utf-8-sig")))
    except (KeyError, TypeError, ValueError) as error:
        parser.exit(2, f"atlas stage trace not qualified: {error}\n")
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()
