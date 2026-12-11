#!/usr/bin/env python3
import json
import math
from pathlib import Path
import sys


def load(path, mode, phase):
    result = json.loads(path.read_text(encoding="utf-8"))
    if (result["schema"], result["success"], result["mode"], result["phase"]) != (1, True, mode, phase):
        raise ValueError(f"Incomplete {mode}/{phase} replay: {result.get('error', '')}")
    if result["viewport"] != [1280, 720, 1] or result["page_limit"] != 8:
        raise ValueError(f"Unexpected replay geometry in {path.name}")
    return result


def require_same(full, delta, phase):
    for field in ("renderer", "vendor", "cadence_ms", "warmup_frames"):
        if full[field] != delta[field]:
            raise ValueError(f"Different {field} in {phase} replay")
    identity = ("step", "new_ids", "shelf", "submitted", "draw_ids", "draw_calls", "quads", "rebuilds", "gl_upload_bytes")
    if phase == "pixels":
        identity += ("pixels_sha256", "rebuilt_page_sha256")
    count = 17 if phase == "pixels" else 129
    if len(full["frames"]) != count or len(delta["frames"]) != count:
        raise ValueError(f"Incorrect number of {phase} frames")
    for step, (a, b) in enumerate(zip(full["frames"], delta["frames"], strict=True)):
        if a["step"] != step or any(a[key] != b[key] for key in identity):
            raise ValueError(f"Replay mismatch in {phase} at step {step}")
        if step and (a["rebuilds"] != 1 or b["preserved"] != 1):
            raise ValueError(f"Rebuild and preservation witness missing at step {step}")


def stats(samples):
    if not samples:
        return None
    ordered = sorted(samples)
    return {"samples": len(ordered), "p95": ordered[math.ceil(len(ordered) * .95) - 1],
            "p99": ordered[math.ceil(len(ordered) * .99) - 1], "max": ordered[-1], "sum": sum(ordered)}


def timing(result):
    warmup = result["warmup_frames"]
    total = len(result["frames"])
    frames = result["frames"][warmup + 1:]
    keys = ("start_interval_ns", "render_control_ns", "sync_ns", "clear_ns", "clear_bytes", "copy_ns", "copy_bytes",
            "row_copy_tiles", "row_copy_bytes", "row_copy_fallbacks", "backing_plan_ns", "gl_upload_ns",
            "gl_upload_bytes", "render_cpu_ns", "footprint_rebuilds", "footprint_fallbacks", "footprint_write_ns",
            "footprint_clear_bytes", "footprint_rects_peak")
    summary = {key: stats([frame[key] for frame in frames]) for key in keys}
    gpu = {}
    for frame in result["frames"]:
        sequence = frame.get("gpu_for_sequence", 0)
        if sequence > warmup + 1:
            if sequence in gpu or sequence > total or frame["gpu_elapsed_ns"] <= 0:
                raise ValueError("Duplicate, invalid or out-of-range GPU observation")
            gpu[sequence] = frame["gpu_elapsed_ns"]
    summary["gpu"] = {"supported": any(frame["gpu_timing_supported"] for frame in frames),
                      "skipped": sum(frame["gpu_skips"] for frame in frames),
                      "invalid": sum(frame["gpu_invalid"] for frame in frames),
                      "elapsed_ns": stats(list(gpu.values())), "unobserved_steps": len(frames) - len(gpu)}
    return summary


def compare(directory):
    modes = ("full", "delta", "delta-footprint")
    results = {phase: {mode: load(directory / f"{mode}-{phase}.json", mode, phase) for mode in modes}
               for phase in ("pixels", "timing")}
    for phase, arms in results.items():
        for candidate in ("delta", "delta-footprint"):
            require_same(arms["full"], arms[candidate], phase)
        exact_clear_bytes = 0
        for a, b in zip(arms["delta"]["frames"], arms["delta-footprint"]["frames"], strict=True):
            if a["copy_bytes"] != b["copy_bytes"] or (a["step"] and
                    (b["footprint_rebuilds"] != 1 or b["footprint_fallbacks"] or
                     b["footprint_clear_bytes"] != b["clear_bytes"] or b["clear_bytes"] > a["clear_bytes"])):
                raise ValueError(f"Footprint clearing changed copy work or exceeded its bound at step {a['step']}")
            exact_clear_bytes += b["footprint_clear_bytes"]
        if not exact_clear_bytes:
            raise ValueError(f"Missing stale-pixel clearance witness in {phase}")
    for mode in modes:
        pixel_run, timing_run = results["pixels"][mode], results["timing"][mode]
        for a, b in zip(pixel_run["frames"], timing_run["frames"]):
            if any(a[key] != b[key] for key in ("shelf", "submitted", "new_ids", "draw_ids", "draw_calls", "quads")):
                raise ValueError("Pixel and timing runs exercised different input or GL work")
        if pixel_run["renderer"] != timing_run["renderer"] or pixel_run["vendor"] != timing_run["vendor"]:
            raise ValueError("Renderer changed between pixels and timing")
    full = results["pixels"]["full"]
    return {"same_work": True, "pixel_frames": len(full["frames"]), "timed_frames": 112,
            "renderer": full["renderer"], "vendor": full["vendor"],
            **{mode: timing(results["timing"][mode]) for mode in modes}}


if __name__ == "__main__":
    if len(sys.argv) != 2:
        raise SystemExit("Usage: compare_atlas_backing_replay.py output-directory")
    try:
        print(json.dumps(compare(Path(sys.argv[1])), indent=2))
    except (KeyError, OSError, TypeError, ValueError) as error:
        raise SystemExit(f"Atlas backing replay failed: {error}") from error
