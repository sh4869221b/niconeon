"""Generate two synthetic-only 48 kHz controls. No device or system media is read."""
from array import array
from pathlib import Path
import sys

from coded_fixture import pcm, triangular
from fixture import RATE, write_clip
from sequence import PILOT, SLOT, START, DATA, TAIL

ANCHORS = (400, 5360, 10800)
STEPS = ((2000, 8000), (4000, 2000), (8000, 4000), (6000, 6000), (0, 8000), (8000, 0))
MS = RATE // 1000


def marker():
    state = 63
    visited = set()
    samples = []
    for _ in range(63):
        visited.add(state)
        sign = 1 if state & 1 else -1
        samples.extend(sign * triangular(1000, i + 12, 6000) for i in range(MS))
        state = (state >> 1) | (((state ^ (state >> 1)) & 1) << 5)
    assert len(visited) == 63 and state == 63
    return samples


def generate(kind):
    if sys.byteorder != 'little':
        raise RuntimeError("requires a little-endian QA generator")
    stream = array('h', pcm(kind))
    # Keep the original 400 Hz pilot and decoder. Only the diagnostic
    # stimulus's numbered section has 7/5 the previous sample magnitude.
    first = RATE + START + PILOT
    for i in range(first * 2, 2 * (first + (len(DATA) + len(TAIL)) * SLOT)):
        stream[i] = stream[i] * 7 // 5
    for stamp in ANCHORS:
        for i, sample in enumerate(marker()):
            j = (stamp * MS + i) * 2
            stream[j] = stream[j + 1] = sample
    # All steps are beyond the existing seven-second pilot search.
    for block, levels in enumerate(STEPS):
        for i in range(160 * MS):
            j = ((8100 + block * 320) * MS + i) * 2
            for channel, level in enumerate(levels):
                stream[j + channel] = triangular(400, i, level)
    assert len(stream) == 2 * 12 * RATE and max(map(abs, stream)) <= 21000
    return stream


if __name__ == "__main__":
    for kind in ("clean", "fault"):
        path = Path(sys.argv[1]) / f"coded-{kind}.avi"
        stream = generate(kind)
        print(write_clip(path, False, stream.tobytes()), kind, min(stream), max(stream))
