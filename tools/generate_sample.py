"""Regenerate the two original 16-second MP4 fixtures with Python 3 and FFmpeg.

No media, fonts, or comment data are downloaded. The silent copy uses exactly
the same encoded video stream for hosted Windows runners without an audio sink.
"""
import math
from pathlib import Path
import struct
import subprocess
import tempfile
import wave

WIDTH, HEIGHT, FPS, SECONDS, RATE = 480, 270, 60, 16, 48000
OUT = Path(__file__).resolve().parents[1] / "testdata"
DIGITS = ("abcdef", "bc", "abged", "abgcd", "fgbc", "afgcd",
          "afgecd", "abc", "abcdefg", "abfgcd")
SEGMENTS = dict(a=(6, 0, 36, 6), b=(42, 6, 6, 36), c=(42, 48, 6, 36),
                d=(6, 84, 36, 6), e=(0, 48, 6, 36), f=(0, 6, 6, 36),
                g=(6, 42, 36, 6))


def frame(n):
    second, sub = divmod(n, FPS)
    bg = [(16, 30, 47), (29, 21, 52), (10, 43, 43), (46, 25, 36)][second // 4]
    pixels = bytearray(bytes(bg) * WIDTH * HEIGHT)

    def box(x, y, w, h, color):
        line = bytes(color) * w
        for j in range(y, y + h):
            start = (j * WIDTH + x) * 3
            pixels[start:start + len(line)] = line

    for i, digit in enumerate(divmod(second, 10)):
        for name, (x, y, w, h) in SEGMENTS.items():
            if name in DIGITS[digit]:
                box(184 + i * 64 + x, 86 + y, w, h, (239, 247, 252))
    for i in range(16):
        box(80 + i * 20, 194, 16, 4, (99, 218, 224) if i <= second else (69, 79, 99))
    box(60, 211, 360, 2, (79, 97, 113))
    box(60 + 6 * sub, 207, 6, 10, (254, 203, 84))
    if sub < 6:
        box(80, 64, 320, 4, (254, 203, 84))
    return pixels


def tones(path):
    with wave.open(str(path), "wb") as wav:
        wav.setparams((1, 2, RATE, 0, "NONE", ""))
        for second in range(SECONDS):
            freq = 880 if second % 4 == 0 else 660
            count = RATE // 10
            pulse = b"".join(struct.pack("<h", int(4500 * math.sin(2 * math.pi * i * freq / RATE)
                                                  * math.sin(math.pi * i / count) ** 2))
                             for i in range(count))
            wav.writeframes(pulse + bytes(2 * (RATE - count)))


if __name__ == "__main__":
    OUT.mkdir(exist_ok=True)
    ffmpeg = ["ffmpeg", "-hide_banner", "-loglevel", "error", "-y"]
    with tempfile.TemporaryDirectory() as tmp:
        sound = Path(tmp, "pulse.wav")
        tones(sound)
        cmd = ffmpeg + ["-f", "rawvideo", "-s", f"{WIDTH}x{HEIGHT}", "-r", str(FPS),
                        "-pix_fmt", "rgb24", "-i", "-", "-i", str(sound), "-c:v", "libx264",
                        "-pix_fmt", "yuv420p", "-threads", "1", "-crf", "19", "-g", str(FPS),
                        "-c:a", "aac", "-b:a", "64k", "-map_metadata", "-1", "-movflags",
                        "+faststart", str(OUT / "sync.mp4")]
        with subprocess.Popen(cmd, stdin=subprocess.PIPE) as proc:
            for n in range(SECONDS * FPS):
                proc.stdin.write(frame(n))
            proc.stdin.close()
            if proc.wait():
                raise SystemExit("encoding failed")
        subprocess.run(ffmpeg + ["-i", str(OUT / "sync.mp4"), "-c:v", "copy", "-an",
                                 "-movflags", "+faststart", str(OUT / "silent.mp4")], check=True)
