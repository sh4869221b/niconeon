"""Compare traces from one kit. A valid collection is not a cadence pass."""
import json
import sys
from pathlib import Path
from report import summarize


def compare(paths):
    common = None
    seen = set()
    for path in paths:
        data=json.loads(Path(path).read_text(encoding="utf8"))
        info=summarize(data)
        m=info["motion"]
        arm=info["arm"]
        seen.add(arm)
        if (any(info[k] for k in ["bad_frames","paused_samples","unknown_video_flags","missing_ids","extra_ids",
                                  "overflow","event_overflow","unpaired","orphan"]) or len(info["profiles"])!=1
            or not info["rates"]["video_new"]["n"] or not m["common_bounds"].get("moved")):
            raise ValueError("Incomplete observation")
        if info["input"]=="local-pinned" and (info["profiles"]!=[("low_spec",60,60,1264,661,1)]
            or info["screens"]!=1 or not 59<=info["refresh_hz"]<=61
            or "llvmpipe" in info["renderer"].lower()):
            raise ValueError("Different physical setup")
        conditions=[info[k] for k in ("input","profiles","admitted","os","renderer","screens","refresh_hz",
                                       "screen_width","screen_height","duration_ms")]
        if common is not None and common!=conditions:
            raise ValueError("Different fixture, admission order or window")
        common=conditions
        n=m["gui_and_draw_counts"]
        print(json.dumps(dict(
            trace=Path(path).name,arm=arm,profile=info["profiles"],ids=m["all_draw_ids"],
            media_delta_ms=info["observed_media_delta_ms"],frames=info["rates"]["swap"],
            new_video=info["rates"]["video_new"]["n"],bounds=m["common_bounds"],
            moved_with_new_video=n.get("new_video_moved",0),
            repeated_with_new_video=m["retained_common_new_video"],
            intervals=m["interval_stats"]["common_motion_swap"],
            tick_hist=m["ticks_between_syncs"],counts=n,pipeline=m["pipeline"])))
    if "control" not in seen or len(seen)<2:
        raise ValueError("Supply a paired control and at least one test arm")


if __name__=="__main__":
    compare(sys.argv[1:])
