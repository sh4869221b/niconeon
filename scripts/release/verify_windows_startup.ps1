param(
    [Parameter(Mandatory = $true)][string]$Archive,
    [string]$Destination = "dist/windows-runtime-smoke",
    [string]$LogPath = "dist/windows-runtime-smoke.log",
    [switch]$RasterPerf,
    [string]$RasterFixture,
    [string]$ProfilerOverride,
    [string]$AppResidencyOverride,
    [switch]$AtlasResidencyTrace,
    [switch]$AtlasStageTrace,
    [ValidateSet("cap12", "shelf-gap8", "ordered8", "ordered12", "array8", "array12", "preallocated12", "samplers8", "samplers12")][string]$AtlasQaMode
)
$ErrorActionPreference = "Stop"
if ($AtlasQaMode -and (-not $AtlasStageTrace -or -not $RasterPerf)) { throw "Atlas QA mode requires stage smoke" }
# A fresh child directory prevents an earlier extraction from satisfying missing
# dependencies when this verification is repeated against a rebuilt archive.
$extraction = Join-Path $Destination ([guid]::NewGuid().ToString("N"))
$extractClock = [System.Diagnostics.Stopwatch]::StartNew()
Expand-Archive -LiteralPath $Archive -DestinationPath $extraction
$extractClock.Stop()
Write-Host "WINDOWS_SMOKE_EXTRACT_MS=$($extractClock.ElapsedMilliseconds)"
$executables = @(Get-ChildItem -Path $extraction -Filter niconeon.exe -Recurse)
if ($executables.Count -ne 1) { throw "Expected one packaged niconeon.exe" }
$executable = $executables[0].FullName
$appDirectory = Split-Path -Parent $executable
if ($AppResidencyOverride) {
    if (-not $RasterPerf) { throw "Application atlas diagnostics require RasterPerf" }
    Copy-Item -LiteralPath $AppResidencyOverride -Destination $executable -Force
}
foreach ($name in @("opengl32sw.dll", "libgallium_wgl.dll", "licenses/software-opengl/inventory.tsv")) {
    if (-not (Test-Path -LiteralPath (Join-Path $appDirectory $name))) {
        throw "Required OpenGL fallback artifact is missing: $name"
    }
}
if (Test-Path -LiteralPath (Join-Path $appDirectory "opengl32.dll")) {
    throw "The bundle must not override the system hardware OpenGL loader"
}

Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class NiconeonProcessErrorMode {
    [DllImport("kernel32.dll")]
    public static extern uint SetErrorMode(uint mode);
    [StructLayout(LayoutKind.Sequential)]
    public struct ClientRect {
        public int Left, Top, Right, Bottom;
    }
    [DllImport("user32.dll")]
    public static extern bool GetClientRect(IntPtr window, out ClientRect rect);
    [DllImport("user32.dll")]
    public static extern uint GetDpiForWindow(IntPtr window);
}
"@
# Only this process and its child inherit these error-dialog flags. The previous
# mode is restored below; no machine-wide or security setting is changed.
$previousMode = [NiconeonProcessErrorMode]::SetErrorMode(0x0001 -bor 0x0002 -bor 0x8000)
try {
    $start = [System.Diagnostics.ProcessStartInfo]::new()
    $start.FileName = $executable
    $start.WorkingDirectory = $appDirectory
    $start.UseShellExecute = $false
    $start.RedirectStandardOutput = $true
    $start.RedirectStandardError = $true
    $start.Environment["PATH"] = "$env:SystemRoot\System32;$env:SystemRoot"
    foreach ($name in @("QT_PLUGIN_PATH", "QML_IMPORT_PATH", "QML2_IMPORT_PATH", "QT_QPA_PLATFORM_PLUGIN_PATH",
                         "QT_QUICK_BACKEND", "QSG_RHI_BACKEND", "QT_OPENGL", "QT_OPENGL_DLL", "QT_OPENGL_BUGLIST",
                         "QT_NO_OPENGL_BUGLIST", "QSG_RHI_PREFER_SOFTWARE_RENDERER", "QT_LOGGING_CONF",
                         "LIBGL_ALWAYS_SOFTWARE", "GALLIUM_DRIVER", "MESA_LOADER_DRIVER_OVERRIDE",
                         "NICONEON_AUTO_VIDEO_PATH",
                         "NICONEON_SYNTHETIC_COMMENTS", "NICONEON_AUTO_PERF_LOG", "NICONICO_COOKIE",
                         "NICONEON_NICONICO_COOKIE", "NICONEON_APP_ATLAS_RESIDENCY_TRACE", "NICONEON_ATLAS_STAGE_TRACE",
                         "NICONEON_QA_ATLAS_MODE")) {
        $null = $start.Environment.Remove($name)
    }
    $start.Environment["NICONEON_AUTO_EXIT_MS"] = "1500"
    # Exercise the actual native Windows platform with Qt's normal hardware-first
    # OpenGL selection. Mesa is available through the standard automatic fallback.
    $start.Environment["QT_QPA_PLATFORM"] = "windows"
    $start.Environment["QT_FORCE_STDERR_LOGGING"] = "1"
    $start.Environment["QT_DEBUG_PLUGINS"] = "1"
    $start.Environment["QSG_INFO"] = "1"
    $start.Environment["QT_LOGGING_RULES"] = "qt.qpa.gl=true;qt.scenegraph.general=true"
    if ($RasterPerf) {
        $fixture = (Resolve-Path -LiteralPath $RasterFixture).Path
        $smokeDirectory = (Resolve-Path -LiteralPath $extraction).Path
        Write-Host "RASTER_SMOKE_FIXTURE_SHA256=$((Get-FileHash -LiteralPath $fixture -Algorithm SHA256).Hash)"
        $start.Environment["QT_DISABLE_SHADER_DISK_CACHE"] = "1"
        $start.Environment["QML_DISK_CACHE"] = "aot"
        $start.Environment["NICONEON_PERF_TEMP_PROFILE"] = "1"
        $start.Environment["NICONEON_RENDER_DIAGNOSTICS"] = "1"
        $start.Environment["NICONEON_RENDER_GPU_TIMING"] = "0"
        $profileResult = Join-Path $smokeDirectory "app-profile.json"
        $start.Environment["NICONEON_APP_PROFILE_OUTPUT"] = $profileResult
        if ($AppResidencyOverride) {
            $start.Environment["NICONEON_APP_ATLAS_RESIDENCY_TRACE"] = "1"
            $start.Environment["NICONEON_DANMAKU_RENDERER"] = "atlas"
        }
        if ($AtlasStageTrace) {
            if (-not $AtlasResidencyTrace -or -not $AppResidencyOverride) { throw "Stage trace requires isolated app and profiler" }
            $start.Environment["NICONEON_ATLAS_STAGE_TRACE"] = "1"
            if ($AtlasQaMode) { $start.Environment["NICONEON_QA_ATLAS_MODE"] = $AtlasQaMode }
        }
        $start.Environment["NICONEON_AUTO_VIDEO_PATH"] = $fixture
        $start.Environment["NICONEON_AUTO_EXIT_MS"] = "9000"
        $start.Environment["NICONEON_SYNTHETIC_COMMENTS"] = "ramp"
        $start.Environment["NICONEON_SYNTHETIC_DURATION_SEC"] = "3"
        $start.Environment["NICONEON_SYNTHETIC_BASE_PER_SEC"] = "5"
        $start.Environment["NICONEON_SYNTHETIC_RAMP_PER_SEC"] = "0"
        $start.Environment["NICONEON_SYNTHETIC_MAX_PER_SEC"] = "5"
        $start.Environment["QT_HASH_SEED"] = "0"
        $start.Environment["QT_SCALE_FACTOR"] = "1"
    }
    $process = [System.Diagnostics.Process]::new()
    $process.StartInfo = $start
    $startupClock = [System.Diagnostics.Stopwatch]::StartNew()
    if (-not $process.Start()) { throw "Could not start packaged application" }
    $stdout = $process.StandardOutput.ReadToEndAsync()
    $stderr = $process.StandardError.ReadToEndAsync()
    $timedOut = -not $process.WaitForExit(30000)
    if ($timedOut) {
        $process.Kill($true)
        $process.WaitForExit()
    }
    $startupClock.Stop()
    Write-Host "WINDOWS_SMOKE_APP_MS=$($startupClock.ElapsedMilliseconds)"
    $exitCode = $process.ExitCode
    $hex = "0x{0:X8}" -f ([long]$exitCode -band 0xffffffffL)
    $text = $stdout.GetAwaiter().GetResult() + $stderr.GetAwaiter().GetResult()
    $text += "`nPACKAGED_APP_EXIT=$exitCode ($hex) TIMED_OUT=$timedOut`n"
    $text | Set-Content -LiteralPath $LogPath -Encoding utf8
    Write-Host $text
    if ($timedOut) { throw "Packaged application did not exit within 30 seconds; inspect the plugin/startup log" }
    if ($exitCode -ne 0) {
        if ($hex -eq "0xC0000135") { throw "Windows loader could not resolve a required DLL ($hex)" }
        if ($hex -eq "0xC000007B") { throw "Windows loader rejected a DLL image/architecture ($hex)" }
        throw "Packaged application failed with exit code $exitCode ($hex)"
    }
    if ($text -match "Failed to create (?:RHI|QRhi)|Failed to initialize graphics backend|Failed to load opengl32sw") {
        throw "Packaged application reported graphics initialization failure"
    }
    if ($text -notmatch "Creating QRhi with backend OpenGL" -or $text -notmatch "Created QRhi") {
        throw "Packaged application did not confirm the required OpenGL scenegraph backend"
    }
    if ($RasterPerf) {
        if ($text -notmatch "Niconeon perf profile: temporary") {
            throw "Packaged application did not use its isolated performance profile"
        }
        if ($AtlasStageTrace) {
            Copy-Item -LiteralPath $profileResult -Destination "$LogPath.app.json"
        }
        $profile = Get-Content -LiteralPath $profileResult -Raw | ConvertFrom-Json
        if (-not $profile.success -or -not $profile.exact_admission_ids -or $profile.summary.admitted -ne 15) {
            throw "Packaged application did not complete the isolated 15-comment smoke test"
        }
        if ($AppResidencyOverride) {
            $trace = $profile.atlas_residency_trace
            $atlasSubmissions = @($profile.submission_samples | Where-Object { $_.atlas_page_mask -ne 0 })
            if (-not $profile.summary.isolated_atlas_residency_trace -or -not $trace -or
                $trace.frames.Count -eq 0 -or $trace.dropped_observations -ne 0 -or $atlasSubmissions.Count -ne 15) {
                throw "Packaged application did not capture a complete residency trace"
            }
            Write-Host "RASTER_APP_TRACE admitted=$($profile.summary.admitted) submitted=$($profile.summary.submitted_unique) atlas_submitted=$($atlasSubmissions.Count) frames=$($trace.frames.Count) dropped=$($trace.dropped_observations)"
        }
        if ($AtlasQaMode) {
            $expected = if ($AtlasQaMode -in @("cap12", "ordered12", "array12", "preallocated12", "samplers12")) { 12 } else { 8 }
            if ($profile.atlas_residency_trace.stages.atlas_page_limit -ne $expected) {
                throw "QA app smoke did not report the requested atlas capacity"
            }
            $array = $AtlasQaMode.StartsWith("array") -or $AtlasQaMode -eq "preallocated12"
            $named = $AtlasQaMode.StartsWith("samplers")
            $ordered = $array -or $named -or $AtlasQaMode.StartsWith("ordered")
            if ($array -or $named) {
                $drawn = @($profile.render_samples | Where-Object { $_.submitted_quads -gt 0 })
                $failures = @($profile.render_samples | Where-Object { $_.array_failure -ne 0 -or $_.array_gl_error -ne 0 })
                if ($drawn.Count -eq 0 -or $failures.Count -gt 0 -or
                    @($drawn | Where-Object {
                        $_.draw_calls -ne 1 -or $_.sampler_draw_calls -ne [int]$named -or
                        $_.array_draw_calls -ne [int]$array -or
                        ($named -and ($_.sampler_unit_limit -lt $expected -or $_.sampler_pages -le 0 -or
                         $_.sampler_pages -gt $expected -or $_.array_layer_capacity -ne 0)) -or
                        ($AtlasQaMode -eq "preallocated12" -and $_.array_layer_capacity -ne 12)
                    }).Count -gt 0) {
                    throw "QA app smoke fell back from requested single draw path"
                }
            }
            if (@($profile.render_samples | Where-Object {
                $_.submitted_quads -gt 0 -and $_.atlas_order_preserved -ne $ordered
            }).Count -ne 0) { throw "QA app smoke used the wrong atlas order" }
            return # Each QA-only arm exercises the application. The control keeps the dedicated smoke.
        }
        $start.FileName = Join-Path $appDirectory "real_render_profile.exe"
        if ($ProfilerOverride) {
            Copy-Item -LiteralPath $ProfilerOverride -Destination $start.FileName -Force
        }
        $probeResult = Join-Path $smokeDirectory "real-render.json"
        foreach ($argument in @("--video", $fixture, "--output", $probeResult, "--cps", "5",
                                "--duration-ms", "1500", "--tail-ms", "2500",
                                "--text-mode", "unique", "--sample-mode", "timing",
                                "--worker", "on", "--renderer", "atlas", "--expected-dpr", "1")) {
            $start.ArgumentList.Add($argument)
        }
        if ($AtlasResidencyTrace) {
            $start.ArgumentList.Add("--atlas-residency-trace")
        }
        $probe = [System.Diagnostics.Process]::Start($start)
        $probeOut = $probe.StandardOutput.ReadToEndAsync()
        $probeErr = $probe.StandardError.ReadToEndAsync()
        $viewport = "RASTER_SMOKE_VIEWPORT requested=1280x720 actual=unobserved"
        $client = [NiconeonProcessErrorMode+ClientRect]::new()
        $windowWait = [System.Diagnostics.Stopwatch]::StartNew()
        while (-not $probe.HasExited -and $windowWait.ElapsedMilliseconds -lt 2500) {
            $probe.Refresh()
            $window = $probe.MainWindowHandle
            if ($window -ne [IntPtr]::Zero -and [NiconeonProcessErrorMode]::GetClientRect($window, [ref]$client)) {
                $width = $client.Right - $client.Left
                $height = $client.Bottom - $client.Top
                $dpi = [NiconeonProcessErrorMode]::GetDpiForWindow($window)
                $viewport = "RASTER_SMOKE_VIEWPORT requested=1280x720 actual=${width}x${height} dpi=$dpi"
                if ($width -eq 1280 -and $height -eq 720) { break }
            }
            Start-Sleep -Milliseconds 50
        }
        Add-Content -LiteralPath $LogPath -Value $viewport
        Write-Host $viewport
        $probeTimedOut = -not $probe.WaitForExit(30000)
        if ($probeTimedOut) {
            $probe.Kill($true)
            $probe.WaitForExit()
        }
        $probeText = $probeOut.GetAwaiter().GetResult() + $probeErr.GetAwaiter().GetResult()
        $probeText += "`nPACKAGED_PROFILER_EXIT=$($probe.ExitCode) TIMED_OUT=$probeTimedOut`n"
        Add-Content -LiteralPath $LogPath -Value $probeText
        Write-Host $probeText
        if (Test-Path -LiteralPath $probeResult) {
            Copy-Item -LiteralPath $probeResult -Destination "$LogPath.profiler.json"
        }
        if ($probeTimedOut -or -not (Test-Path -LiteralPath $probeResult)) {
            throw "Packaged profiler did not complete its native OpenGL smoke test"
        }
        $capture = Get-Content -LiteralPath $probeResult -Raw | ConvertFrom-Json
        $probeErrors = @($capture.errors)
        $metadata = $capture.metadata
        $identity = "RASTER_SMOKE success=$($capture.success) qt=$($metadata.qt) mpv_api=$($metadata.mpv_client_api) " +
            "gl=$($metadata.gl_renderer) dpr=$($metadata.device_pixel_ratio) " +
            "started=$($metadata.video_started) duration_ms=$($metadata.video_duration_ms) " +
            "start_ms=$($metadata.media_start_ms) end_ms=$($metadata.media_end_ms) " +
            "errors=$($probeErrors -join ' / ')"
        Add-Content -LiteralPath $LogPath -Value $identity
        Write-Host $identity
        if ($probe.ExitCode -ne 0 -or -not $capture.success -or $capture.summary.submitted_unique -ne 7) {
            throw "Packaged profiler did not record all seven GL submissions"
        }
        if ($AtlasResidencyTrace -and (-not $capture.metadata.atlas_residency_trace_requested -or
            -not $capture.atlas_residency_trace.frames.Count -or $capture.atlas_residency_trace.dropped_observations)) {
            throw "Isolated profiler did not produce a complete residency trace"
        }
    }
} finally {
    $null = [NiconeonProcessErrorMode]::SetErrorMode($previousMode)
}
