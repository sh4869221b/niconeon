#!/usr/bin/env python3
"""Verify one UI setting is written and read by separate Niconeon processes."""
import configparser
import os
from pathlib import Path
import subprocess
import sys
import tempfile


def settings_environment(root):
    # Start with the toolchain's environment but never with a user profile or
    # the video's path, cookies or automatic diagnostic settings.
    env = {name: value for name, value in os.environ.items()
           if not name.startswith("NICONEON_") and name != "NICONICO_COOKIE"}
    for name, child in (
        ("HOME", "home"), ("XDG_CONFIG_HOME", "config"),
        ("XDG_DATA_HOME", "data"), ("XDG_CACHE_HOME", "cache"),
        ("XDG_CONFIG_DIRS", "system-config"), ("XDG_DATA_DIRS", "system-data"),
        ("XDG_RUNTIME_DIR", "runtime"),
    ):
        path = root / child
        path.mkdir(mode=0o700, parents=True)
        env[name] = str(path)
    env.update({
        "QT_QPA_PLATFORM": "offscreen",
        "QT_QUICK_BACKEND": "software",
        "QT_LOGGING_RULES": "default.info=true",
        "NICONEON_DANMAKU_WORKER": "off",
        # Give the controller's two-second performance timer a full window.
        "NICONEON_AUTO_EXIT_MS": "3200",
    })
    return env


def run(executable, environment, label):
    result = subprocess.run([executable], env=environment, timeout=12, check=False,
                            text=True, encoding="utf-8", errors="replace",
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    print(f"{label}: exit={result.returncode}", flush=True)
    print(result.stdout, end="")
    if result.returncode:
        raise RuntimeError(f"{label}: Niconeon did not shut down normally")
    return "[perf-ui] window_ms=2000 " in result.stdout


def read_saved_performance_logging(environment):
    profile = Path(environment["XDG_CONFIG_HOME"]) / "sh4869221b" / "Niconeon.conf"
    parser = configparser.ConfigParser(interpolation=None)
    with profile.open(encoding="utf-8") as file:
        parser.read_file(file)
    return parser.getboolean("ui", "perfLogEnabled")


def main(executable):
    with tempfile.TemporaryDirectory(prefix="niconeon-settings-restart-") as directory:
        root = Path(directory)
        original = settings_environment(root / "original")
        if not run(executable, original | {"NICONEON_AUTO_PERF_LOG": "1"}, "enable and exit"):
            raise RuntimeError("enabling the diagnostic setting did not produce a performance log")
        if not read_saved_performance_logging(original):
            raise RuntimeError("the diagnostic setting was not written to the test profile")
        if not run(executable, original, "restart with the same profile"):
            raise RuntimeError("the second process did not restore the setting without the override")
        if run(executable, settings_environment(root / "control"), "start with a fresh profile"):
            raise RuntimeError("the setting leaked into a separate profile")
        print("Niconeon persisted and restored the UI setting across independent processes")


if __name__ == "__main__":
    main(sys.argv[1])
