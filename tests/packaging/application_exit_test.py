#!/usr/bin/env python3
"""Exercise the real executable's asynchronous shutdown, including Main.qml."""
from pathlib import Path
import os
import subprocess
import sys
import tempfile

with tempfile.TemporaryDirectory(prefix="niconeon-exit-test-") as directory:
    root = Path(directory)
    environment = os.environ.copy()
    for key in ["NICONEON_AUTO_VIDEO_PATH", "NICONEON_NICONICO_COOKIE", "NICONICO_COOKIE", "NICONEON_AUTO_PERF_LOG", "NICONEON_SYNTHETIC_COMMENTS", "NICONEON_QA_PROFILE"]:
        environment.pop(key, None)
    environment.update({
        "QT_QPA_PLATFORM": "offscreen",
        "QT_QUICK_BACKEND": "software",
        "NICONEON_AUTO_EXIT_MS": "150",
        "NICONEON_DANMAKU_WORKER": "off",
        "XDG_CONFIG_HOME": str(root / "config"),
        "XDG_DATA_HOME": str(root / "data"),
        "XDG_CACHE_HOME": str(root / "cache"),
    })
    for mode in ("", "default", "bilinear", "invalid-test-value"):
        environment["NICONEON_MPV_SCALE"] = mode
        result = subprocess.run([sys.argv[1]], env=environment, timeout=15,
                                text=True, capture_output=True)
        print(result.stdout, end="")
        print(result.stderr, end="", file=sys.stderr)
        if result.returncode != 0:
            raise SystemExit(result.returncode)
        if mode == "bilinear":
            assert result.stderr.count("softer compatibility scaling enabled") == 1
            assert "was rejected" not in result.stderr
        elif mode == "invalid-test-value":
            assert result.stderr.count("unknown NICONEON_MPV_SCALE") == 1
            assert "compatibility scaling enabled" not in result.stderr
        else:
            assert "NICONEON_MPV_SCALE" not in result.stderr
        print(f"Full application entered and exited its QML event loop: scale={mode or '<empty>'}")

    def regular_files():
        return {p.relative_to(root): p.read_bytes() for p in root.rglob("*") if p.is_file()}

    ordinary = regular_files()
    environment["NICONEON_MPV_SCALE"] = "default"
    for mode, code in [("temporary", 0), ("misspelled", 2)]:
        environment["NICONEON_QA_PROFILE"] = mode
        result = subprocess.run([sys.argv[1]], env=environment, timeout=15,
                                text=True, capture_output=True)
        print(result.stderr, end="", file=sys.stderr)
        assert result.returncode == code, result
        assert ("Niconeon QA profile: temporary" in result.stderr) == (code == 0)
        assert regular_files() == ordinary, "QA run changed the normal data or settings"
