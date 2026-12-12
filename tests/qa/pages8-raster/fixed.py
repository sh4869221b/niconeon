"""Same-ID controller replay. No video, no GPU, no natural pacing claims."""
import csv
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import zipfile

from split import check, probe


def replay(bundle, out, env):
    results = {}
    for rate in (40, 400):
        raw = bytearray()
        hashes = {}
        for period in (17, 34):
            reference = None
            for arm in ("pristine", "control", "trace"):
                exe = "pristine" if arm == "pristine" else "timing"
                exe = bundle / (exe + (".exe" if os.name == "nt" else ""))
                target = out / f"{rate}-{period}-{arm}.csv"
                subprocess.run([exe, str(rate), str(period), arm, target], cwd=bundle, env=env,
                               timeout=180, check=True)
                data = target.read_bytes()
                hashes[target.name] = hashlib.sha256(data).hexdigest()
                if reference is None:
                    reference = data
                    raw.extend(data if period == 17 else data.split(b"\n", 1)[1])
                elif reference != data:
                    raise ValueError(f"changed ID, timing, withdrawal, image or order: {target.name}")
        joined = out / f"fixed-{rate}.csv"
        joined.write_bytes(raw)
        with joined.open(newline="", encoding="ascii") as f:
            ordinals = {17: set(), 34: set()}
            for row in csv.DictReader(f):
                check(len(bytes.fromhex(row["image_sha256"])) == 32)
                ordinals[int(row["period_ms"])].add(int(row["ordinal"]))
        check(all(seq == set(range(1, rate*30+1)) for seq in ordinals.values()))
        results[rate] = dict(exact_match=True, sha256=hashes, timing=probe(joined))
        print(rate, results[rate]["timing"])
    (out / "fixed.json").write_text(json.dumps(results, indent=2), encoding="utf8")


def run(archive, out):
    from run import OUTER, verify, verify_manifest
    import shutil
    kit = Path(__file__).resolve().parent
    verify_manifest(kit, kit / "SHA256SUMS")
    verify(archive, OUTER)
    out.mkdir(parents=True, exist_ok=False)
    with tempfile.TemporaryDirectory(dir=out) as root:
        work = Path(root)
        with zipfile.ZipFile(archive) as z:
            inner = z.extract("niconeon-raster-candidate-binaries.zip", work)
        with zipfile.ZipFile(inner) as z:
            z.extractall(work)
        bundle = work / "niconeon-raster-candidate"
        verify_manifest(bundle, kit / "runtime-sha256.txt")
        for exe in ("pristine.exe", "timing.exe"):
            shutil.copyfile(kit / exe, bundle / exe)
        env = {k:v for k,v in os.environ.items() if not k.upper().startswith(
            ("QT_", "QML", "QSG_", "NICONICO_", "NICONEON_", "LIBGL_", "MESA_", "MPV_", "XDG_"))}
        env.update(PATH=os.environ["SystemRoot"] + r"\System32;" + os.environ["SystemRoot"],
                   TEMP=str(work), TMP=str(work), QT_QPA_PLATFORM="windows", QT_QUICK_BACKEND="software",
                   QT_HASH_SEED="0", QT_SCALE_FACTOR="1", QT_DISABLE_SHADER_DISK_CACHE="1", QML_DISK_CACHE="aot")
        replay(bundle, out, env)


if __name__ == "__main__":
    if os.name != "nt" or len(sys.argv) != 3:
        sys.exit("Usage on Windows: python -B fixed.py RUNTIME_ARCHIVE NEW_DIRECTORY")
    run(*[Path(p).resolve() for p in sys.argv[1:]])
