"""Compare actual playback QA records. The swap event is a software notification."""
import argparse
import hashlib
import json
import math
from pathlib import Path


def metrics(values):
    if not values:
        return {"intervals": 0}
    values = sorted(values)
    def percent(p):
        return values[math.ceil(len(values) * p) - 1] / 1000
    return {"intervals": len(values), "p50_ms": percent(.50), "p95_ms": percent(.95),
            "p99_ms": percent(.99), "max_ms": values[-1] / 1000}


def report(path):
    r = json.loads(Path(path).read_text(encoding="utf-8-sig"))
    origin = r["first_video_swap_us"]
    if (not origin or not r["profile_guard_ok"] or r["trace_overflow"] or r["errors"] or r["timed_out"]
            or any(f["frame_image_fallback"] for f in r["frames"])):
        raise ValueError(f"{path}: incomplete renderer/profile trace")
    events = [(e["id"], e["at_ms"], e["admission_checkpoint_ms"], e["text"]) for e in r["admissions"]]
    input_ids = {e[0] for e in events}
    if len(events) != len(input_ids) or len(events) != r["expected_ids"] or input_ids != set(r["controller_admitted_ids"]):
        raise ValueError(f"{path}: input/admission mismatch")
    if r["timeline_dropped"] or r["timeline_coalesced"]:
        raise ValueError(f"{path}: unexpected timeline disposition")
    if set(r["sprite_by_id"]) != input_ids:
        raise ValueError(f"{path}: sprite identities missing")
    sprite_images = {h["sprite"]: h for h in r["cpu_handoffs"]}
    if len(sprite_images) != len(r["cpu_handoffs"]):
        raise ValueError(f"{path}: duplicate sprite handoff")
    first_quad = {}
    for frame in r["frames"]:
        for ident in frame["atlas_quad_ids"]:
            first_quad.setdefault(ident, frame["swap_us"])
    if set(first_quad) - input_ids:
        raise ValueError(f"{path}: unadmitted submitted ID")
    first_video_rows = [f for f in r["frames"] if f["video_render_end_us"]]
    if not first_video_rows or first_video_rows[0]["swap_us"] != origin:
        raise ValueError(f"{path}: first video frame is missing from the swap trace")
    video_overlay_swap = next((f["swap_us"] for f in first_video_rows if f["atlas_quad_ids"]), None)
    images = {}
    first_cpu = {}
    for ident, sprite in r["sprite_by_id"].items():
        if sprite in sprite_images:
            images[ident] = sprite_images[sprite]["sha256"]
            first_cpu[ident] = sprite_images[sprite]["wall_us"]
    windows = {}
    for ms in [100, 1000, 3000]:
        end = origin + ms * 1000
        rows = [f for f in r["frames"] if origin <= f["swap_us"] <= end]
        swaps = [f["swap_us"] for f in rows]
        videos = [f["swap_us"] for f in rows if f["video_render_end_us"]]
        sample = [e for e in r["av_samples"] if origin <= e["wall_us"] <= end]
        av = [abs(e["mpv_avsync_ms"]) for e in sample if e["mpv_avsync_ms"] is not None]
        windows[str(ms)] = {
            "swaps": metrics([b-a for a, b in zip(swaps, swaps[1:])]),
            "new_video_swaps": metrics([b-a for a, b in zip(videos, videos[1:])]),
            "cpu_ids_by_end": sum(value <= end for value in first_cpu.values()),
            "gl_ids_by_end": sum(value <= end for value in first_quad.values()),
            "av_samples": len(sample), "valid_av_samples": len(av),
            "max_abs_mpv_avsync_ms": max(av, default=None),
            "has_configured_audio": any(e["mpv_audio_configured"] for e in sample),
        }
    description = {
        "arm": r["arm"], "strategy": r["strategy"], "case": r["case"],
        "fixture_start_to_open_ms": (r["open_request_us"] - r["fixture_start_us"]) / 1000,
        "fixture_start_to_first_video_swap_ms": (origin - r["fixture_start_us"]) / 1000,
        "open_request_to_first_video_swap_ms": (origin - r["open_request_us"]) / 1000,
        "first_gl_quad_relative_to_video_ms": (min(first_quad.values()) - origin) / 1000 if first_quad else None,
        "gl_ids_before_first_video_swap": sorted(ident for ident, when in first_quad.items() if when < origin),
        "gl_ids_on_first_video_swap": sorted(set(first_video_rows[0]["atlas_quad_ids"])),
        "first_video_and_overlay_swap_ms": ((video_overlay_swap - origin) / 1000
                                            if video_overlay_swap is not None else None),
        "prepared_images": r.get("prepared_images", 0),
        "prepared_images_reused": r.get("prepared_images_reused", 0),
        "missing_cpu_ids": sorted(input_ids - set(first_cpu)),
        "missing_gl_ids": sorted(input_ids - set(first_quad)),
        "retired_ids": r["retired_instance_ids"],
        "image_hash_by_id_digest": hashlib.sha256(json.dumps(images, sort_keys=True).encode()).hexdigest(),
        "gl_renderer": r["gl_renderer"], "audio_output_option": r["audio_output_option"],
        "origin_windows_ms": windows,
    }
    pair_key = tuple(r[k] for k in ("fixture_sha256", "case", "width", "height", "dpr", "audio_output_option"))
    return pair_key, events, images, description


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("reports", nargs="+")
    parser.add_argument("--minimum", action="store_true", help="Require valid none and complete zero GL cases")
    args = parser.parse_args()
    prior = {}
    accepted = set()
    for path in args.reports:
        key, events, images, desc = report(path)
        old = prior.setdefault(key, (events, images))
        if old[0] != events:
            raise ValueError(f"{path}: unequal offered ID, text or fixed media checkpoint")
        if any(images[ident] != old[1][ident] for ident in images.keys() & old[1].keys()):
            raise ValueError(f"{path}: unequal CPU image bytes for a shared received ID")
        if args.minimum:
            if desc["case"] == "none" and (events or images or desc["first_gl_quad_relative_to_video_ms"] is not None):
                raise ValueError(f"{path}: no-comment control unexpectedly has overlay work")
            if desc["case"] == "zero" and (
                len(events) != 24 or desc["missing_cpu_ids"] or desc["missing_gl_ids"]
                or desc["first_video_and_overlay_swap_ms"] is None
            ):
                raise ValueError(f"{path}: zero-time case lacks complete CPU/GL evidence")
            accepted.add((desc["arm"], desc["strategy"], desc["case"]))
        print(json.dumps(desc, ensure_ascii=False))
    if args.minimum:
        expected = {
            (arm, strategy, case)
            for arm, strategy in [("baseline", "ordinary"), ("candidate", "ordinary"), ("candidate", "prepare")]
            for case in ("none", "zero")
        }
        if accepted != expected:
            raise ValueError("missing hosted minimum cases")


if __name__ == "__main__":
    main()
