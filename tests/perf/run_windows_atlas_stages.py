"""Run the fixed #65 normal Windows application diagnostic in a disposable bundle."""

import argparse
import ctypes
from ctypes import wintypes
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time
import zipfile

from summarize_atlas_stages import inspect

OUTER = "40757536a1290a9cfb0dc829f3494eee613adaa682c2cef38ecc80c398583df0"
FIXTURE = "08146bc284b6aaf0d6975ce6b38e47e38e991dce09895a3a521953e5c2cbdc16"
APP = "niconeon-atlas-diagnostic.exe"
PROFILE_FILES = ("settings.ini", "data.db", "comment-cache.db")
MODES = {"control": 8, "cap12": 12, "shelf-gap8": 8, "ordered8": 8, "ordered12": 12, "array8": 8, "array12": 12,
         "preallocated12": 12, "samplers8": 8, "samplers12": 12}


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def verify(path, expected):
    actual = digest(path)
    if actual != expected:
        raise ValueError(f"digest mismatch for {path.name}: {actual}")
    return actual


def verify_manifest(directory, manifest):
    for row in manifest.read_text(encoding="ascii").splitlines():
        expected, target = row.split(maxsplit=1)
        name = target.lstrip("*")
        if Path(name).name != name:
            raise ValueError("only flat manifest paths are accepted")
        verify(directory / name, expected)


def visible_client(pid):
    user32 = ctypes.windll.user32
    callback_type = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    user32.EnumWindows.argtypes = [callback_type, wintypes.LPARAM]
    user32.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
    user32.GetDpiForWindow.argtypes = [wintypes.HWND]
    user32.GetDpiForWindow.restype = wintypes.UINT
    user32.GetClientRect.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.RECT)]
    user32.IsWindowVisible.argtypes = [wintypes.HWND]
    matches = []

    @callback_type
    def inspect_window(hwnd, _):
        owner = wintypes.DWORD()
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(owner))
        rect = wintypes.RECT()
        if owner.value == pid and user32.IsWindowVisible(hwnd) and user32.GetClientRect(hwnd, ctypes.byref(rect)):
            matches.append((rect.right - rect.left, rect.bottom - rect.top, user32.GetDpiForWindow(hwnd)))
        return True

    user32.EnumWindows(inspect_window, 0)
    return max(matches, key=lambda item: item[0] * item[1], default=None)


class ProcessMemoryCountersEx(ctypes.Structure):
    _fields_ = [("size", wintypes.DWORD), ("faults", wintypes.DWORD)] + [
        (key, ctypes.c_size_t) for key in (
            "peak_working_set", "working_set", "peak_paged_pool", "paged_pool",
            "peak_nonpaged_pool", "nonpaged_pool", "pagefile", "peak_pagefile", "private_bytes")
    ]


class ChildMemory:
    def __init__(self, pid):
        self.api = ctypes.WinDLL("kernel32", use_last_error=True)
        self.api.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
        self.api.OpenProcess.restype = wintypes.HANDLE
        self.api.CloseHandle.argtypes = [wintypes.HANDLE]
        self.api.K32GetProcessMemoryInfo.argtypes = [
            wintypes.HANDLE, ctypes.POINTER(ProcessMemoryCountersEx), wintypes.DWORD
        ]
        self.api.K32GetProcessMemoryInfo.restype = wintypes.BOOL
        self.handle = self.api.OpenProcess(0x1000, False, pid)  # PROCESS_QUERY_LIMITED_INFORMATION
        self.result = {"samples": 0, "failed_samples": 0, "period_target_ms": 300,
                       "sampled_peak_working_set_bytes": 0, "sampled_peak_private_bytes": 0,
                       "reported_peak_working_set_bytes": 0}

    def measure(self):
        values = ProcessMemoryCountersEx()
        values.size = ctypes.sizeof(values)
        if not self.handle or not self.api.K32GetProcessMemoryInfo(self.handle, ctypes.byref(values), values.size):
            self.result["failed_samples"] += 1
            return
        self.result["samples"] += 1
        for label, value in (("sampled_peak_working_set_bytes", values.working_set),
                             ("sampled_peak_private_bytes", values.private_bytes),
                             ("reported_peak_working_set_bytes", values.peak_working_set)):
            self.result[label] = max(self.result[label], value)

    def close(self):
        if self.handle:
            self.api.CloseHandle(self.handle)


def run(args):
    if os.name != "nt":
        raise ValueError("native Windows is required")
    kit = Path(__file__).resolve().parent
    verify_manifest(kit, kit / "SHA256SUMS")
    verify(args.candidate_archive, OUTER)
    verify(args.video, FIXTURE)
    args.output.mkdir(parents=True, exist_ok=False)
    raw = args.output / "app-profile.json"
    observed = False
    clients = set()
    with tempfile.TemporaryDirectory(prefix="isolated-atlas-", dir=args.output) as work:
        work = Path(work)
        with zipfile.ZipFile(args.candidate_archive) as outer:
            with outer.open("niconeon-raster-candidate-binaries.zip") as archive, (work / "runtime.zip").open("wb") as out:
                shutil.copyfileobj(archive, out)
        with zipfile.ZipFile(work / "runtime.zip") as archive:
            archive.extractall(work)
        bundle = work / "niconeon-raster-candidate"
        verify_manifest(bundle, kit / "runtime-sha256.txt")
        shutil.copyfile(kit / APP, bundle / APP)
        fixture = work / "sm90001.mp4"
        shutil.copyfile(args.video, fixture)
        verify(fixture, FIXTURE)
        temp = work / "child-temp"
        temp.mkdir()
        prefixes = ("NICONEON_", "NICONICO_", "QT_", "QSG_", "QML", "GALLIUM_", "LIBGL_", "MESA_", "MPV_", "XDG_")
        env = {k: v for k, v in os.environ.items() if not k.upper().startswith(prefixes)}
        system = Path(os.environ["SystemRoot"])
        env.update({
            "PATH": f"{system / 'System32'};{system}",
            "TEMP": str(temp), "TMP": str(temp),
            "QT_QPA_PLATFORM": "windows", "QT_SCALE_FACTOR": "1", "QT_HASH_SEED": "0",
            "QT_DISABLE_SHADER_DISK_CACHE": "1", "QML_DISK_CACHE": "aot",
            "NICONEON_PERF_TEMP_PROFILE": "1", "NICONEON_RENDER_DIAGNOSTICS": "1",
            "NICONEON_APP_ATLAS_RESIDENCY_TRACE": "1", "NICONEON_ATLAS_STAGE_TRACE": "1",
            "NICONEON_DANMAKU_RENDERER": "atlas", "NICONEON_DANMAKU_WORKER": "on",
            "NICONEON_APP_PROFILE_OUTPUT": str(raw), "NICONEON_AUTO_VIDEO_PATH": str(fixture),
            "NICONEON_AUTO_EXIT_MS": "48000", "NICONEON_SYNTHETIC_COMMENTS": "ramp",
            "NICONEON_SYNTHETIC_DURATION_SEC": "30", "NICONEON_SYNTHETIC_BASE_PER_SEC": str(args.rate),
            "NICONEON_SYNTHETIC_RAMP_PER_SEC": "0", "NICONEON_SYNTHETIC_MAX_PER_SEC": str(args.rate),
            "NICONEON_MPV_AO": "null",
        })
        if args.mode != "control":
            env["NICONEON_QA_ATLAS_MODE"] = args.mode
        started = time.monotonic()
        timed_out = False
        with (args.output / "stdout.log").open("wb") as stdout, (args.output / "stderr.log").open("wb") as stderr:
            child = subprocess.Popen([str(bundle / APP)], cwd=bundle, env=env, stdout=stdout, stderr=stderr)
            memory = None
            try:
                memory = ChildMemory(child.pid)
                next_memory = started
                while child.poll() is None:
                    now = time.monotonic()
                    if now >= next_memory:
                        memory.measure()
                        next_memory = now + .3
                    if client := visible_client(child.pid):
                        clients.add(client)
                    if not observed:
                        observed = any(all((settings.parent / f).is_file() for f in PROFILE_FILES)
                                       for settings in temp.rglob("settings.ini"))
                    if time.monotonic() - started > 85:
                        timed_out = True
                        child.kill()
                        break
                    time.sleep(.075)
            finally:
                if memory is not None:
                    memory.close()
                if child.poll() is None:
                    child.kill()
                child.wait(timeout=10)
        leftover = len(list(temp.rglob("*")))
    errors = []
    if not memory.result["samples"]:
        errors.append("child process memory counters unavailable")
    if timed_out or child.returncode not in (0, 3) or not observed or leftover:
        errors.append("incomplete process or profile isolation")
    if not clients or any(client[2] != 96 for client in clients):
        errors.append("native window did not stay at 96 DPI")
    if not raw.is_file():
        errors.append("application profile JSON missing")
        result = {}
    else:
        payload = json.loads(raw.read_text(encoding="utf-8-sig"))
        try:
            result = inspect(payload)
        except (ValueError, KeyError, TypeError) as error:
            result = {}
            errors.append(f"stage ledger rejected: {error}")
        if result:
            order = [row["atlas_order_preserved"] for row in payload["render_samples"] if row["submitted_quads"]]
            if not order or any(value != args.mode.startswith(("ordered", "array", "preallocated", "samplers")) for value in order):
                errors.append("ordered atlas path did not match the requested arm")
            if args.mode.startswith(("array", "preallocated", "samplers")):
                sampler = args.mode.startswith("samplers")
                passes = payload["render_samples"]
                draws = [row for row in passes if row["submitted_quads"]]
                if (not draws or any(row["array_failure"] or row["array_gl_error"] for row in passes)
                        or any(row["draw_calls"] != 1 or row["sampler_draw_calls"] != int(sampler)
                               or row["array_draw_calls"] != int(not sampler) for row in draws)):
                    errors.append("requested one-draw path fell back or failed")
                if sampler and any(row["array_layer_capacity"] or row["sampler_unit_limit"] < MODES[args.mode]
                                   or not 0 < row["sampler_pages"] <= MODES[args.mode] for row in draws):
                    errors.append("invalid 2D page capacity or texture-unit coverage")
                if args.mode == "preallocated12" and any(row["array_layer_capacity"] != 12 for row in draws):
                    errors.append("reserved array did not allocate twelve layers on first use")
            if result["offered"] != 30 * args.rate or result["mode"] != "normal_adaptive_qos":
                errors.append("not the fixed normal-app workload")
            usage = result["atlas_usage"]
            cap = MODES[args.mode]
            if (result["atlas_capacity_pixels"] != cap * 2048 * 2048 or usage["atlas_page_limit"] != cap or
                    not 0 < usage["peak_atlas_pages"] <= cap):
                errors.append("the configured or observed atlas page budget does not match the requested arm")
            if args.mode != "shelf-gap8" and (usage["shelf_gap_attempts"] or usage["shelf_gap_placements"]):
                errors.append("the shelf-gap experiment was unintentionally active")
            geometry = result["geometry"]
            renderer = f"{geometry['gl_vendor']} {geometry['gl_renderer']}".lower()
            if "intel" not in renderer or any(s in renderer for s in ("llvmpipe", "software", "warp")):
                errors.append("physical Intel OpenGL was not confirmed")
            actual = (geometry["overlay_width"], geometry["overlay_height"])
            if geometry["device_pixel_ratio"] != 1 or args.overlay and actual != args.overlay:
                errors.append("overlay dimensions or DPR differ from the requested reference")
    receipt = {"source": json.loads((kit / "source.json").read_text(encoding="utf-8-sig")),
               "candidate_archive_sha256": OUTER, "fixture_sha256": FIXTURE, "app_exit": child.returncode,
               "app_profile_sha256": digest(raw) if raw.is_file() else None,
               "qa_mode": args.mode, "rate": args.rate, "process_memory": memory.result,
               "client_windows_width_height_dpi": sorted(clients), "isolated_ini_and_dbs": observed,
               "profile_files_remaining": leftover, "historical_overlay_requested": args.overlay,
               "diagnostic_collection_errors": errors, "summary": result}
    (args.output / "summary.json").write_text(json.dumps(receipt, indent=2), encoding="utf-8")
    print(json.dumps({"diagnostic_collected": not errors, "errors": errors, "app_exit": child.returncode,
                      "strict_quality_gate": result.get("strict_quality_gate")}))
    return bool(errors)


def dimensions(value):
    try:
        width, height = (int(item) for item in value.lower().split("x"))
    except ValueError as error:
        raise argparse.ArgumentTypeError("use WIDTHxHEIGHT") from error
    if min(width, height) <= 0:
        raise argparse.ArgumentTypeError("dimensions must be positive")
    return width, height


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for option in ("candidate-archive", "video", "output"):
        parser.add_argument("--" + option, type=lambda value: Path(value).resolve(), required=True)
    parser.add_argument("--rate", type=int, choices=(40, 400), default=400)
    parser.add_argument("--mode", choices=MODES, default="control")
    parser.add_argument("--overlay", type=dimensions, help="Require the archived control's Qt overlay WIDTHxHEIGHT")
    args = parser.parse_args()
    try:
        return run(args)
    except (OSError, ValueError, subprocess.SubprocessError, zipfile.BadZipFile) as error:
        parser.exit(2, f"atlas stage collection failed: {error}\n")


if __name__ == "__main__":
    sys.exit(main())
