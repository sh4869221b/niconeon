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
        identity += ("pixels_sha256",)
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
            "backing_plan_ns", "gl_upload_ns", "gl_upload_bytes", "render_cpu_ns")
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
    full, delta = [load(directory / f"{mode}-pixels.json", mode, "pixels") for mode in ("full", "delta")]
    require_same(full, delta, "pixels")
    full_timing, delta_timing = [load(directory / f"{mode}-timing.json", mode, "timing") for mode in ("full", "delta")]
    require_same(full_timing, delta_timing, "timing")
    for pixel_run, timing_run in ((full, full_timing), (delta, delta_timing)):
        for a, b in zip(pixel_run["frames"], timing_run["frames"]):
            if any(a[key] != b[key] for key in ("shelf", "submitted", "new_ids", "draw_ids", "draw_calls", "quads")):
                raise ValueError("Pixel and timing runs exercised different input or GL work")
        if pixel_run["renderer"] != timing_run["renderer"] or pixel_run["vendor"] != timing_run["vendor"]:
            raise ValueError("Renderer changed between pixels and timing")
    return {"same_work": True, "pixel_frames": len(full["frames"]), "timed_frames": 112,
            "renderer": full["renderer"], "vendor": full["vendor"], "full": timing(full_timing),
            "delta": timing(delta_timing)}


if __name__ == "__main__":
    if len(sys.argv) != 2:
        raise SystemExit("Usage: compare_atlas_backing_replay.py output-directory")
    try:
        print(json.dumps(compare(Path(sys.argv[1])), indent=2))
    except (KeyError, OSError, TypeError, ValueError) as error:
        raise SystemExit(f"Atlas backing replay failed: {error}") from error
