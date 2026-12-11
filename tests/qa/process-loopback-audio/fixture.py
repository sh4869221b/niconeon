"""Write two deterministic, synthetic AVI files using only the standard library."""

import argparse
import hashlib
import json
import struct
from pathlib import Path

RATE = 48000
FPS = 30
SECONDS = 12
WIDTH, HEIGHT = 160, 90
PCM_FRAME_BYTES = 4
MARKERS_MS = ((1000, 1200), (11000, 11200))
GAP_MS = (6000, 6080)
FIXTURES = ("continuous", "gap")


def chunk(tag, data):
    return tag + struct.pack("<I", len(data)) + data + bytes(len(data) % 2)


def listing(kind, data):
    return chunk(b"LIST", kind + data)


def stream(kind, handler, scale, rate, length, buffer, sample_size, width=0, height=0):
    return struct.pack("<4s4sIHH8I4h", kind, handler, 0, 0, 0, 0, scale, rate, 0, length,
                       buffer, 0xFFFFFFFF, sample_size, 0, 0, width, height)


def triangle_tone(frame, gap):
    ms = frame * 1000 // RATE
    if gap and GAP_MS[0] <= ms < GAP_MS[1]:
        return 0
    period = 24 if any(start <= ms < end for start, end in MARKERS_MS) else 48
    phase = frame % period
    return 6144 * (4 * min(phase, period - phase) - period) // period


def write_clip(path, gap, pcm_samples=None):
    frame_count = FPS * SECONDS
    if pcm_samples is not None and len(pcm_samples) != RATE * SECONDS * PCM_FRAME_BYTES:
        raise ValueError("PCM input must cover the complete fixed clip")
    frame_bytes = WIDTH * HEIGHT * 3
    per_video_frame = RATE // FPS
    max_buffer = max(frame_bytes, per_video_frame * PCM_FRAME_BYTES)
    header = chunk(b"avih", struct.pack("<14I", 1000000 // FPS, frame_bytes * FPS + RATE * PCM_FRAME_BYTES,
                                        0, 0x110, frame_count, 0, 2, max_buffer, WIDTH, HEIGHT, 0, 0, 0, 0))
    video = stream(b"vids", b"DIB ", 1, FPS, frame_count, frame_bytes, 0, WIDTH, HEIGHT)
    video_format = struct.pack("<IiiHHIIiiII", 40, WIDTH, HEIGHT, 1, 24, 0, frame_bytes, 0, 0, 0, 0)
    audio = stream(b"auds", b"\0" * 4, PCM_FRAME_BYTES, RATE * PCM_FRAME_BYTES,
                   RATE * SECONDS, per_video_frame * PCM_FRAME_BYTES, PCM_FRAME_BYTES)
    audio_format = struct.pack("<HHIIHH", 1, 2, RATE, RATE * PCM_FRAME_BYTES, PCM_FRAME_BYTES, 16)
    headers = listing(b"hdrl", header + listing(b"strl", chunk(b"strh", video) + chunk(b"strf", video_format))
                      + listing(b"strl", chunk(b"strh", audio) + chunk(b"strf", audio_format)))
    index = bytearray()
    with path.open("wb") as out:
        out.write(b"RIFF\0\0\0\0AVI " + headers)
        movie = out.tell()
        out.write(b"LIST\0\0\0\0movi")
        for seq in range(frame_count):
            # A changing stripe makes this a video fixture, without large encoded media or external codecs.
            seconds = seq // FPS
            row = bytes((32 + seconds * 4, 70, 105)) * WIDTH
            stripe = bytes((120, 84, 58)) * WIDTH
            top = seconds * 5
            video_bytes = row * top + stripe * 5 + row * (HEIGHT - top - 5)
            start = seq * per_video_frame
            pcm = (pcm_samples[start * PCM_FRAME_BYTES:(start + per_video_frame) * PCM_FRAME_BYTES]
                   if pcm_samples is not None else b"".join(
                       struct.pack("<hh", value, value)
                       for value in (triangle_tone(f, gap) for f in range(start, start + per_video_frame))
                   ))
            for tag, data in ((b"00db", video_bytes), (b"01wb", pcm)):
                index.extend(struct.pack("<4sIII", tag, 0x10, out.tell() - movie - 8, len(data)))
                out.write(chunk(tag, data))
        end_movie = out.tell()
        out.write(chunk(b"idx1", index))
        file_size = out.tell()
        out.seek(movie + 4)
        out.write(struct.pack("<I", end_movie - movie - 8))
        out.seek(4)
        out.write(struct.pack("<I", file_size - 8))
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    digests = {}
    for kind in FIXTURES:
        name = f"fixture-{kind}.avi"
        digests[name] = write_clip(args.output / name, kind == "gap")
    (args.output / "fixture-sha256.json").write_text(json.dumps(digests, sort_keys=True) + "\n", encoding="ascii")
    print(json.dumps(digests))


if __name__ == "__main__":
    main()
