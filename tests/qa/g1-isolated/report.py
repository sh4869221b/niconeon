"""Report a fixed ten seconds. No performance pass flag."""
import json
import math
import sys
from pathlib import Path


def summarize(data):
    rows, samples = data["frames"], data["samples"]
    expected = {f"sm90001-dummy-{s}-{i}" for s in range(12) for i in range(3)}
    ids = set(data["submitted"])
    start = next(s[0] for s in samples if s[1] >= 2000)
    end = start + 10_000_000
    obs = [s for s in samples if start <= s[0] < end]
    if not obs or samples[-1][0] < end or rows[-1][11] < end:
        raise ValueError("Incomplete steady window")
    streams = {s: [] for s in ["swap", "render", "video_call", "video_new", "overlay_gl",
                              "overlay_new_sync", "overlay_in_bounds", "position_changed",
                              "position_changed_and_new_video"]}
    last_seq = last_anchor = None
    bad = unknown = switches = 0
    for begin, video, flags, status, draw, seq, quads, bounds, anchor, x, render, swap in rows:
        inside = start <= swap < end
        if inside:
            bad += int(not (0 <= begin <= render <= swap) or (video >= 0 and status < 0))
            unknown += int(video >= 0 and flags < 0)
        new = video >= 0 and status == 0 and flags >= 0 and (flags & 7) == 1
        gl = draw >= 0 and quads > 0
        moving = gl and anchor and last_anchor and last_anchor[0] == anchor and last_anchor[1] != x
        if inside:
            for name, condition in zip(streams, [True, render >= 0, video >= 0 and status == 0, new,
                    gl, gl and seq != last_seq, gl and bounds > 0, moving, moving and new]):
                if condition:
                    streams[name].append(swap)
            switches += int(bool(anchor and last_anchor and last_anchor[0] != anchor))
        if gl:
            last_seq = seq
            last_anchor = (anchor, x) if anchor else None

    def stats(series):
        dt = sorted((y-x)/1000 for x,y in zip(series, series[1:]))
        return {"n":len(series), "per_s":len(series)/10,
                "ms_p50_p95_p99_max":[dt[math.ceil(p*len(dt))-1] for p in [.5,.95,.99,1]] if dt else [],
                "over_33_33_ms":sum(x > 100/3 for x in dt)}

    out = {k:v for k,v in data.items() if k not in ("frames","submitted","samples","cuts","gui")}
    out.update(window_start_us=start, window_wall_s=10,
               observed_media_delta_ms=obs[-1][1]-obs[0][1],
               observed_wall_delta_ms=(obs[-1][0]-obs[0][0])/1000,
               paused_samples=sum(s[2] for s in obs), profiles=sorted(set(tuple(s[4:]) for s in obs)),
               missing_ids=sorted(expected-ids), extra_ids=sorted(ids-expected), anchor_switches=switches,
               unknown_video_flags=unknown, bad_frames=bad, rates={k:stats(v) for k,v in streams.items()})
    if "cuts" in data:
        from motion import analyze
        out["motion"] = analyze(data,start)
    return out


if __name__ == "__main__":
    result = summarize(json.loads(Path(sys.argv[1]).read_text(encoding="utf8")))
    print(json.dumps(result, indent=2))
    if any(result[k] for k in ["missing_ids","extra_ids","bad_frames","paused_samples","overflow"]) or not all(
            result["rates"][k]["n"] for k in ("video_call","position_changed","overlay_gl")):
        raise SystemExit("Incomplete observations")
