"""Independent stream-clock, packet-clock and landmark observations. No device access."""
import argparse
from collections import Counter
import json
from pathlib import Path
from statistics import median

from inspect_app_sequence import clocks, read_packets, receipt, signal
from sequence import DATA, RATE
from verify_job import REFERENCE, verify

ANCHORS = (19200, 257280, 518400)
LEVELS = ((2000, 8000), (4000, 2000), (8000, 4000), (6000, 6000), (0, 8000), (8000, 0))
TOTAL = 12 * RATE


def require(condition, why):
    if not condition:
        raise ValueError(why)


def clock(record, role, pid, frames):
    """Position/frequency is the stream's time, independent of packet DevicePosition."""
    rows = record["samples"]
    require(record["role"] == role and record["pid"] == pid > 0 and len(rows) <= 8192, "clock identity/bound")
    rendering = role == "render"
    key = "sent" if rendering else "drained"
    require(all(0 <= a[key] <= b[key] <= frames for a, b in zip(rows, rows[1:])), "invalid transfer counts")
    if rendering:
        require(all(0 <= row["padding"] <= min(record["buffer_frames"], row["sent"]) for row in rows),
                "invalid padding")
    freq = record["frequency"]
    valid = [r for r in rows if r["hr"] == 0]
    pairs = list(zip(valid, valid[1:]))
    usable_freq = record["service_hr"] == record["frequency_hr"] == 0 and freq > 0
    backwards = sum(a["position"] > b["position"] for a, b in pairs)
    repeated = sum(a["position"] == b["position"] for a, b in pairs)
    qpc_bad = sum(r["qpc_100ns"] <= 0 for r in valid) + sum(a["qpc_100ns"] > b["qpc_100ns"] for a, b in pairs)
    qpc_bad += sum(a["qpc_100ns"] == b["qpc_100ns"] and a["position"] != b["position"] for a, b in pairs)
    progressing = (usable_freq and len(valid) >= 2 and not backwards and
                   valid[-1]["position"] > valid[0]["position"])
    state = ("unavailable" if not usable_freq or len(valid) < 2 else "backwards" if backwards else
             "all_zero" if not valid[-1]["position"] else "progress" if progressing else "stationary")
    complete = bool(rows and rows[-1][key] == frames and not record["overflow"]
                    and (not rendering or rows[-1]["padding"] == 0))
    linked = progressing and not qpc_bad and complete
    result = {k: v for k, v in record.items() if k != "samples"}
    result.update(state=state, count=len(rows), hr_counts=dict(Counter(r["hr"] for r in rows)),
                  s_false=sum(r["hr"] == 1 for r in rows), backwards=backwards, repeated=repeated,
                  transfer_covered=complete, qpc_anomalies=qpc_bad, first_ok=valid[0] if valid else None,
                  all_observations_ok=bool(linked and len(rows) == len(valid)),
                  last_ok=valid[-1] if valid else None)
    if linked:
        result["first_to_last_ok_ms"] = (valid[-1]["position"] - valid[0]["position"]) * 1000 / freq
        result["qpc_first_to_last_ok_ms"] = (valid[-1]["qpc_100ns"] - valid[0]["qpc_100ns"]) / 10000
    if rendering:
        result["empty_padding_before_end"] = sum(r["padding"] == 0 and r["sent"] < TOTAL for r in rows)
        # Nominal stream-position crossings only. Do not interpolate across a failed sample.
        result["nominal_brackets"] = [
            next(([i, i + 1] for i, (a, b) in enumerate(zip(rows, rows[1:]))
                  if a["hr"] == b["hr"] == 0 and a["qpc_100ns"] < b["qpc_100ns"]
                  and a["position"] * RATE <= frame * freq < b["position"] * RATE), None)
            if linked else None for frame in ANCHORS]
    return result


def steps(channel, control, side):
    require(len(channel["steps"]) == len(control["steps"]) == 6, "incomplete level sweep")
    measures = []
    for i, (meas, ref) in enumerate(zip(channel["steps"], control["steps"], strict=True)):
        level = LEVELS[i][side]
        measures.append(dict(level=level, fundamental=meas["fundamental"], rms=meas["rms"],
                             gain=meas["fundamental"] / ref["fundamental"] if level else None,
                             rms_gain=meas["rms"] / ref["rms"] if level else None))
    # First three distinct nonzero steps are calibration, 6000 is held out.
    estimate = median(m["gain"] for m in measures[:3])
    return dict(measurements=measures, calibration_median=estimate,
                calibration_range=max(m["gain"] for m in measures[:3])-min(m["gain"] for m in measures[:3]),
                held_out_gain_error=measures[3]["gain"] - estimate,
                silent_channel_peak=measures[4 + side]["fundamental"])


def content(root, kind, control):
    numbered = receipt(root / "numbered-signal.json")
    landmarks = receipt(root / "anchors.json")
    cal = receipt(root / "numbered-calibration.json")
    require(numbered["analysis_complete"] and numbered["captured_frames"] == landmarks["frames"]
            and len(numbered["channels"]) == len(landmarks["channels"]) == len(cal["channels"]) == 2
            and cal["stimulus"] == kind, "mismatched analysis")
    known = list(DATA)
    if kind == "fault":
        del known[99]
        known.insert(140, known[140])
    matches, received, bounds = signal(known, numbered["channels"])
    clean = signal(list(DATA), numbered["channels"])[0]
    channels = []
    for side, track in enumerate(landmarks["channels"]):
        points = [m["ordinal"] for m in track["markers"]]
        errors = None
        if len(points) == 3:
            errors = [(b - a) - (d - c) for a, b, c, d in zip(points, points[1:], ANCHORS, ANCHORS[1:])]
        channels.append(dict(markers=track["markers"], spacing_error_frames=errors,
                             step_alignment_exact=errors == [0, 0],
                             levels=steps(track, control["channels"][side], side)
                             if errors and max(map(abs, errors)) <= 48 and len(track["steps"]) == 6 else None,
                             pilot=cal["channels"][side]["pilot"]))
    return dict(frames=landmarks["frames"], sequence_matches_expected=matches, matches_clean=clean,
                payload_lengths=[len(x) for x in received], numbered_bounds=bounds, channels=channels,
                markers_identical_both_channels=all(c["spacing_error_frames"] == [0, 0] for c in channels)
                and all(a["ordinal"] == b["ordinal"] for a, b in
                        zip(channels[0]["markers"], channels[1]["markers"])))


def link_packets(packets, observed):
    require(packets and packets[0]["ordinal"] == 0 and all(p["frames"] > 0 for p in packets)
            and all(a["ordinal"] + a["frames"] == b["ordinal"] for a, b in zip(packets, packets[1:]))
            and packets[-1]["ordinal"] + packets[-1]["frames"] == observed["frames"], "packet coverage")
    qpc, device, n, error = clocks(packets, observed["numbered_bounds"])
    links, trains = [], []
    for ch in observed["channels"]:
        per_channel = []
        for marker in ch["markers"]:
            point = marker["ordinal"]
            index, row = next((i, p) for i, p in enumerate(packets)
                              if p["ordinal"] <= point < p["ordinal"] + p["frames"])
            per_channel.append(dict(packet=index, offset=point - row["ordinal"], raw_packet_start=row))
        links.append(per_channel)
        span = ((ch["markers"][0]["ordinal"], ch["markers"][-1]["ordinal"] + 3024)
                if len(per_channel) == 3 else None)
        train_qpc, train_device, count, max_error = clocks(packets, span)
        trains.append(dict(bounds=span, qpc=train_qpc, device_position=train_device,
                           packets=count, max_qpc_error_us=max_error))
    return dict(count=len(packets), flags=dict(Counter(p["flags"] for p in packets)),
                all_device_positions_zero=all(p["device_frame"] == 0 for p in packets),
                numbered_qpc=qpc, numbered_device_position=device, numbered_packets=n,
                numbered_max_qpc_error_us=error, marker_packets=links, marker_trains=trains)


def live(root, kind, control):
    require(verify(root, REFERENCE) == "direct", "unverified private Job or incomplete capture")
    cap = receipt(root / "capture.json")
    job = receipt(root / "job-events-summary.json")
    launch = receipt(root / "launch.json")
    pinned = {"clean": "3297a5e5df19fdc5708cec73532ff1dd64b29623cdcac3f249c5475156ce30d1",
              "fault": "72250de5dea9324533f569750aba1fe6059a64e36b4173f9b9be4e3ae766631d"}
    require(launch["observer_pid"] == job["observer_pid"] and launch["watchdog"] is False
            and launch["exit_code"] == 0 and launch["fixture_sha256"].lower() == pinned[kind], "launch receipt")
    pid = cap["pid"]
    require(cap["rate"] == RATE and (root / "reference-render.log").read_text().splitlines() ==
            [f"WASAPI_RENDER_STARTED pid={pid}", f"WASAPI_RENDER_PCM_MATCH frames={TOTAL}",
             f"WASAPI_RENDER_DRAINED frames={TOTAL}"], "renderer receipt")
    observed = content(root, kind, control)
    packets = link_packets(read_packets(root / "packets.csv"), observed)
    output = clock(receipt(root / "render-clock.json"), "render", pid, TOTAL)
    capture = clock(receipt(root / "capture-clock.json"), "virtual_capture",
                    job["observer_pid"], observed["frames"])
    return dict(verified_direct_pid=pid, render=output, virtual_capture=capture, content=observed,
                packets=packets, strict_audio_continuity_gate=False,
                scope="direct synthetic collection only, no app or physical output qualification")


def offline(root):
    control = receipt(root / "clean/anchors.json")
    cases = {}
    for name in ("clean", "fault", "low", "low-fault", "too-quiet", "splice", "blank", "extra", "swap"):
        fault = name.endswith("fault")
        obs = content(root / name, "fault" if fault else "clean", control)
        cases[name] = obs
        require(obs["sequence_matches_expected"] == (name != "too-quiet") and
                obs["matches_clean"] == (not fault and name != "too-quiet"), f"{name} sequence")
        for side, ch in enumerate(obs["channels"]):
            points = [m["ordinal"] for m in ch["markers"]]
            expected = list(ANCHORS)
            if name in ("low", "low-fault", "too-quiet"):
                expected = [i + 317 for i in expected]
            if name == "splice":
                expected[-1] -= 960
            if name == "blank":
                expected.pop(1)
            if name == "extra":
                expected.insert(2, 6300 * 48)
            require(points == expected, f"{name} landmarks")
            if name in ("splice", "blank", "extra"):
                require(not obs["markers_identical_both_channels"] and ch["levels"] is None, "bad timing accepted")
                continue
            levels = ch["levels"]
            if name == "swap":
                require(levels["silent_channel_peak"] > .19 and levels["calibration_range"] > 1, "swapped channel")
                continue
            gain = .199 if name.startswith("low") else .1 if name == "too-quiet" else 1
            require(levels["silent_channel_peak"] == 0 and
                    all(abs(m[k] - gain) < .001 for m in levels["measurements"] if m["level"]
                        for k in ("gain", "rms_gain")), "gain control")
            if name == "clean":
                require(abs(levels["measurements"][2 if side == 0 else 0]["fundamental"] - .197938) < .00001,
                        "incorrect digital reference")
    return cases


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path)
    parser.add_argument("--live", action="store_true")
    args = parser.parse_args()
    digital = args.root / "digital"
    result = {"offline": offline(digital), "strict_audio_continuity_gate": False}
    if args.live:
        result["live"] = {k: live(args.root / k, k, receipt(digital / k / "anchors.json"))
                          for k in ("clean", "fault")}
    (args.root / ("live-results.json" if args.live else "offline-results.json")).write_text(
        json.dumps(result, indent=2, allow_nan=False) + "\n", encoding="utf-8")
    print("Nine synthetic controls verified." + (" Direct receipts analyzed." if args.live else "") +
          " No app continuity or device acceptance.")
