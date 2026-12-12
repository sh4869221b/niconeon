"""Run the fixed GL compositing replay beside the pinned runtime on Windows."""

import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import zipfile

from run_windows_atlas_stages import OUTER, verify, verify_manifest


def renderers(item):
    if isinstance(item, dict):
        if "renderer" in item:
            yield item["renderer"], item["gl_version"]
        for child in item.values():
            yield from renderers(child)
    elif isinstance(item, list):
        for child in item:
            yield from renderers(child)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--candidate-archive", required=True, type=Path)
    parser.add_argument("--output", required=True, type=lambda path: Path(path).resolve())
    parser.add_argument("--frames", type=int, metavar="8..500", default=120)
    args = parser.parse_args()
    if not 8 <= args.frames <= 500:
        parser.error("--frames must be between 8 and 500")
    if os.name != "nt":
        parser.error("requires Windows")
    if args.output.exists():
        parser.error("use a new output path")
    kit = Path(__file__).resolve().parent
    try:
        verify_manifest(kit, kit / "SHA256SUMS")
        verify(args.candidate_archive, OUTER)
        with tempfile.TemporaryDirectory(prefix="isolated-atlas-replay-") as folder:
            scratch = Path(folder)
            with zipfile.ZipFile(args.candidate_archive) as outer:
                with outer.open("niconeon-raster-candidate-binaries.zip") as archive:
                    with (scratch / "runtime.zip").open("wb") as packed:
                        shutil.copyfileobj(archive, packed)
            with zipfile.ZipFile(scratch / "runtime.zip") as inner:
                inner.extractall(scratch)
            bundle = scratch / "niconeon-raster-candidate"
            verify_manifest(bundle, kit / "runtime-sha256.txt")
            exe = bundle / "atlas_order_replay.exe"
            shutil.copyfile(kit / exe.name, exe)
            excluded = ("QT_", "QSG_", "QML", "NICONEON_", "NICONICO_", "XDG_", "GALLIUM_", "MESA_", "LIBGL_")
            env = {k: v for k, v in os.environ.items() if not k.upper().startswith(excluded)}
            system = Path(os.environ["SystemRoot"])
            env.update({"PATH": f"{system / 'System32'};{system}", "TMP": folder, "TEMP": folder,
                        "QT_QPA_PLATFORM": "windows", "QT_SCALE_FACTOR": "1",
                        "QT_FORCE_STDERR_LOGGING": "1", "QML_DISK_CACHE": "aot",
                        "QT_DISABLE_SHADER_DISK_CACHE": "1", "QSG_RHI_DISABLE_SHADER_DISK_CACHE": "1"})
            result = subprocess.run([str(exe), str(args.output), str(args.frames)], cwd=bundle,
                                    env=env, timeout=180, check=False)
        if result.returncode or not args.output.is_file():
            parser.exit(3, f"replay failed (exit {result.returncode})\n")
        report = json.loads(args.output.read_text(encoding="utf-8"))
        devices = set(renderers(report))
        renderer = report["samplers12"]["renderer"].lower()
        if len(devices) != 1 or "intel" not in renderer or any(
                word in renderer for word in ("llvmpipe", "software", "warp")):
            parser.exit(4, "all replay contexts must use the same Intel hardware renderer and driver\n")
        if not report["success"]:
            parser.exit(3, "replay did not pass\n")
    except (OSError, ValueError, KeyError, zipfile.BadZipFile, subprocess.SubprocessError) as error:
        parser.exit(2, f"atlas replay error: {error}\n")


if __name__ == "__main__":
    main()
