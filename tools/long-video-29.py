"""Build one continuous 2 h 1 min H.264 timeline from the repository's silent MP4."""
from hashlib import sha256
from pathlib import Path
import json
from struct import pack, unpack_from
from sys import argv

src = Path("testdata/silent.mp4").read_bytes()
assert sha256(src).hexdigest() == "00ef83586e440c59e7946d94490c2d5b64933dfbe795e82a87a314e24bf57ec1"
# Fields below are specific to this fixture. Each 16 s starts on a sync sample.
copies = 454
samples = 960
chunk = src[6397:]

def u32(x):
    return pack(">I", x)

def table(kind, count, entries, prefix=b""):
    payload = bytes(4) + prefix + u32(count) + entries
    return u32(8 + len(payload)) + kind + payload

def build(offset):
    header = bytearray(src[:640])
    # Movie, track, edit list and media durations, then STTS sample count.
    for idx in (40+24, 156+28, 256+16, 292+24, 616+16):
        value, = unpack_from(">I", src, idx)
        header[idx:idx+4] = u32(copies * value)
    sync = table(b"stss", 16*copies, b"".join(u32(i+1) for i in range(0, samples*copies, 60)))
    times = table(b"ctts", 205*copies, src[736:2376]*copies)
    sizes = table(b"stsz", samples*copies, src[2424:6264]*copies, bytes(4))
    offsets = table(b"stco", copies, b"".join(u32(offset + i*len(chunk)) for i in range(copies)))
    header += sync + times + src[2376:2404] + sizes + offsets + src[6284:6389]
    for box in (32, 148, 284, 369, 433):
        old, = unpack_from(">I", src, box)
        header[box:box+4] = u32(old + len(header)-6389)
    return header + u32(8 + len(chunk)*copies) + b"mdat"

movie = Path(argv[1])
with movie.open("wb") as f:
    f.write(build(len(build(0))))
    for _ in range(copies):
        f.write(chunk)
cues = []
for t in range(0, copies*16000, 2500):
    cues.append(dict(vposMs=t, body=f"LONG {t//1000:04d}", commands=["ue","big","yellow"]))
    cues.append(dict(vposMs=t+1000, body=f"MOVING {t//1000:04d}", commands=["green"]))
movie.with_suffix(".comments.json").write_text(json.dumps(cues),encoding="utf-8")
print(f"{copies*16}s, {samples*copies} samples, {len(cues)} cues, SHA256 {sha256(movie.read_bytes()).hexdigest()}")
