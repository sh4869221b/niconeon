"""Synthetic audio content controls. This module does not open an audio device."""

import argparse
from array import array
from difflib import SequenceMatcher
from functools import lru_cache
import json
from math import cos, pi, sin, sqrt
from pathlib import Path
from statistics import median
from subprocess import run
from tempfile import TemporaryDirectory
import wave

RATE = 48000
MILLISECOND = RATE // 1000
SLOT = 20 * MILLISECOND
WINDOW = 10 * MILLISECOND
PILOT = 10 * SLOT
BANDS = tuple(range(start, start + 1000, 100) for start in (500, 1800, 3100))
DATA = tuple(range(180))
TAIL = (943, 879, 965, 827)
START = 317


@lru_cache(maxsize=None)
def basis(frequency):
    return tuple(cos(2 * pi * frequency * index / RATE) for index in range(WINDOW)), tuple(
        sin(2 * pi * frequency * index / RATE) for index in range(WINDOW)
    )


def strength(samples, frequency):
    c, s = basis(frequency)
    x = sum(a * b for a, b in zip(samples, c, strict=True))
    y = sum(a * b for a, b in zip(samples, s, strict=True))
    return 2 * sqrt(x * x + y * y) / WINDOW


def pilot_origin(channel):
    hits = []
    for center in range(WINDOW // 2, 600 * MILLISECOND, MILLISECOND):
        data = channel[center - WINDOW // 2:center + WINDOW // 2]
        if len(data) == WINDOW and strength(data, 400) >= 0.12:
            hits.append(center)
    if not hits or not 180 * MILLISECOND <= len(hits) * MILLISECOND <= 220 * MILLISECOND:
        raise ValueError("the 200 ms alignment pilot is absent or ambiguous")
    if any(b - a != MILLISECOND for a, b in zip(hits, hits[1:])):
        raise ValueError("alignment pilot is not continuous")
    return int(median((hits[0], hits[-1] - PILOT + MILLISECOND))) + PILOT


def decode_slot(samples):
    if sqrt(sum(v * v for v in samples) / len(samples)) < 0.01:
        return "blank"
    digits = []
    for band in BANDS:
        scores = sorted(((strength(samples, frequency), i) for i, frequency in enumerate(band)), reverse=True)
        maximum, index = scores[0]
        if maximum < 0.025 or maximum < 2.5 * scores[1][0]:
            return "unknown"
        digits.append(index)
    return 100 * digits[0] + 10 * digits[1] + digits[2]


def compare(channel):
    origin = pilot_origin(channel)
    observed = []
    trailer_at = None
    # Only bounded test windows are searched. The full trailer is necessary
    # to separate a cut near EOF from expected trailing silence.
    for start in range(origin, min(len(channel) - SLOT + 1, origin + (len(DATA) + 20) * SLOT), SLOT):
        first = start + (SLOT - WINDOW) // 2
        observed.append(decode_slot(channel[first:first + WINDOW]))
        if tuple(observed[-len(TAIL):]) == TAIL:
            trailer_at = len(observed) - len(TAIL)
            break
    if trailer_at is None:
        return {"ok": False, "trailer_seen": False, "origin_frame": origin, "observed": observed}
    observed = observed[:trailer_at]
    changes = [
        {"op": tag, "expected": list(DATA[a:b]), "observed": observed[c:d], "slot": a}
        for tag, a, b, c, d in SequenceMatcher(None, DATA, observed, autojunk=False).get_opcodes() if tag != "equal"
    ]
    return {"ok": not changes, "trailer_seen": True, "origin_frame": origin, "observed_slots": len(observed),
            "changes": changes}


@lru_cache(maxsize=None)
def tone_slot(symbol):
    if symbol is None:
        return (0.0,) * SLOT
    digits = (symbol // 100, symbol // 10 % 10, symbol % 10)
    frequencies = [band[digit] for band, digit in zip(BANDS, digits, strict=True)]
    return tuple(
        0.15 * sum(sin(2 * pi * frequency * i / RATE) for frequency in frequencies)
        * min(1, i / 48, (SLOT - 1 - i) / 48) for i in range(SLOT)
    )


def make_wave(path, case):
    slots = list(DATA)
    first = 60
    last = 64
    if case == "blank":
        slots[first:last] = [None] * (last - first)
    elif case == "delete":
        del slots[first:last]
    elif case == "repeat":
        slots[first:first] = slots[first:last]
    elif case == "replace-with-repeat":
        slots[first:last] = slots[first - (last - first):first]
    elif case == "last-delete":
        slots.pop()
    elif case == "equal-length":
        del slots[99]
        slots.insert(140, slots[140])
    elif case not in ("clean", "left-blank"):
        raise ValueError(case)
    lead = (0.0,) * START + tuple(0.24 * sin(2 * pi * 400 * i / RATE) for i in range(PILOT))
    left = lead
    right = lead
    left += tuple(v for item in slots + list(TAIL) for v in tone_slot(item))
    right_slots = slots[:]
    if case == "left-blank":
        left = lead + tuple(v for i, item in enumerate(slots + list(TAIL))
                            for v in tone_slot(None if first <= i < last else item))
    right += tuple(v for item in right_slots + list(TAIL) for v in tone_slot(item))
    tail = (0.0,) * (2 * SLOT)
    pcm = array("h", (round(v * 32767) for pair in zip(left + tail, right + tail, strict=True) for v in pair))
    with wave.open(str(path), "wb") as stream:
        stream.setparams((2, 2, RATE, 0, "NONE", "raw"))
        stream.writeframes(pcm.tobytes())


def inspect_wave(path):
    with wave.open(str(path), "rb") as stream:
        if (stream.getnchannels(), stream.getsampwidth(), stream.getframerate()) != (2, 2, RATE):
            raise ValueError("expected stereo 48 kHz PCM16")
        if stream.getnframes() > 6 * RATE:
            raise ValueError("fixture is longer than six seconds")
        pcm = array("h", stream.readframes(stream.getnframes()))
    results = {channel: compare([v / 32768 for v in pcm[i::2]]) for i, channel in enumerate(("left", "right"))}
    if abs(results["left"]["origin_frame"] - results["right"]["origin_frame"]) > 2 * MILLISECOND:
        raise ValueError("stereo preambles disagree")
    return results


def transcoded(root, ffmpeg, source, mode):
    encoded = root / ("encoded.m4a" if mode == "aac-44k1" else "encoded.wav")
    args = ("-c:a", "aac", "-b:a", "128k") if mode == "aac-44k1" else ("-c:a", "pcm_s16le")
    run((ffmpeg, "-v", "error", "-y", "-i", str(source), "-ar", "44100", *args, str(encoded)), check=True)
    decoded = root / "decoded.wav"
    run((ffmpeg, "-v", "error", "-y", "-i", str(encoded), "-ar", str(RATE), "-c:a", "pcm_s16le",
         str(decoded)), check=True)
    return decoded


def check_controls(ffmpeg):
    _expected = {
        "blank": [{"op": "replace", "expected": [60, 61, 62, 63], "observed": ["blank"] * 4, "slot": 60}],
        "delete": [{"op": "delete", "expected": [60, 61, 62, 63], "observed": [], "slot": 60}],
        "repeat": [{"op": "insert", "expected": [], "observed": [60, 61, 62, 63], "slot": 60}],
        "replace-with-repeat": [{"op": "replace", "expected": [60, 61, 62, 63], "observed": [56, 57, 58, 59],
                                "slot": 60}],
        "last-delete": [{"op": "delete", "expected": [179], "observed": [], "slot": 179}],
        "equal-length": [{"op": "delete", "expected": [99], "observed": [], "slot": 99},
                         {"op": "insert", "expected": [], "observed": [141], "slot": 142}],
    }
    reports = []
    with TemporaryDirectory(prefix="niconeon-sequence-controls-") as folder:
        root = Path(folder)
        source = root / "fixture.wav"
        for case in ("clean", "blank", "delete", "repeat", "replace-with-repeat", "left-blank", "last-delete",
                     "equal-length"):
            make_wave(source, case)
            for transport in ("pcm48", "pcm-44k1", "aac-44k1"):
                audio = source if transport == "pcm48" else transcoded(root, ffmpeg, source, transport)
                results = inspect_wave(audio)
                for channel, value in results.items():
                    expected = _expected.get("blank" if case == "left-blank" and channel == "left" else case, [])
                    if (not value["trailer_seen"] or value.get("changes") != expected or value["ok"] != (not expected)):
                        raise ValueError(f"{case} via {transport} on {channel}: {value}")
                # A duplicate block may be localized just before or after its identical copy.
                reports.append({"case": case, "transport": transport, "channels": results})
    return reports


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--ffmpeg", default="ffmpeg")
    args = parser.parse_args()
    print(json.dumps({"scope": "offline synthetic PCM, AAC and resampling", "controls": check_controls(args.ffmpeg)}))


if __name__ == "__main__":
    main()
