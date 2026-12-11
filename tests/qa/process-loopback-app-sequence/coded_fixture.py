"""Generate fixed AVI controls for the already-built Niconeon audio QA executable."""

import argparse
from pathlib import Path
from struct import pack

from fixture import RATE, SECONDS, write_clip
from sequence import BANDS, DATA, PILOT, SLOT, START, TAIL


def triangular(frequency, index, amplitude):
    phase = frequency * index % RATE
    return amplitude * (4 * min(phase, RATE - phase) - RATE) // RATE


def slot(symbol):
    frequencies = [band[digit] for band, digit in zip(
        BANDS, (symbol // 100, symbol // 10 % 10, symbol % 10), strict=True
    )]
    for index in range(SLOT):
        edge = min(48, index, SLOT - 1 - index)
        yield sum(triangular(frequency, index, 5000) for frequency in frequencies) * edge // 48


def pcm(case):
    data = list(DATA)
    if case == "fault":
        del data[99]
        data.insert(140, data[140])
    elif case != "clean":
        raise ValueError(case)
    lead = RATE + START
    frames = [0] * lead
    frames.extend(triangular(400, index, 8000) for index in range(PILOT))
    for symbol in data + list(TAIL):
        frames.extend(slot(symbol))
    frames.extend([0] * (RATE * SECONDS - len(frames)))
    return b"".join(pack("<hh", value, value) for value in frames)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    for case in ("clean", "fault"):
        name = f"coded-{case}.avi"
        print(write_clip(args.output / name, False, pcm(case)), "*" + name)


if __name__ == "__main__":
    main()
