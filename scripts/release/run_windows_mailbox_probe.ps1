param(
    [Parameter(Mandatory)][string]$Executable,
    [Parameter(Mandatory)][string]$Fixture,
    [Parameter(Mandatory)][string]$Result,
    [ValidateSet("g1", "sentinel", "unique400", "mixed400", "mixed400-high")][string]$Mode = "g1",
    [ValidateSet("control", "bounded")][string]$Worker = "bounded",
    [string]$ExpectedFixtureSha256,
    [string]$CompareTo
)
$ErrorActionPreference = "Stop"
if ($Mode -eq "sentinel" -and $Worker -ne "bounded") {
    throw "The sentinel tests the bounded worker and its return from fallback"
}
if ($Mode -eq "mixed400-high" -and -not $ExpectedFixtureSha256) {
    throw "Pin the clip SHA-256 for the high workload"
}
if ($CompareTo -and $Mode -ne "mixed400-high") {
    throw "CompareTo is for a paired mixed400-high run"
}
$exe = (Resolve-Path -LiteralPath $Executable).Path
$video = (Resolve-Path -LiteralPath $Fixture).Path
$fixtureSha = (Get-FileHash -LiteralPath $video -Algorithm SHA256).Hash.ToLowerInvariant()
if ($ExpectedFixtureSha256 -and $fixtureSha -ne $ExpectedFixtureSha256.ToLowerInvariant()) {
    throw "Fixture SHA-256 mismatch"
}
$output = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Result)
if (Test-Path -LiteralPath $output) {
    throw "Choose a fresh result path"
}
$temp = Join-Path (Split-Path -Parent $output) ("mailbox-temp-" + [guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Path $temp | Out-Null
$start = [System.Diagnostics.ProcessStartInfo]::new()
$start.FileName = $exe
$start.WorkingDirectory = Split-Path -Parent $exe
$start.UseShellExecute = $false
$start.Environment["PATH"] = "$env:SystemRoot\System32;$env:SystemRoot"
foreach ($name in @("QT_PLUGIN_PATH", "QT_QPA_PLATFORM_PLUGIN_PATH", "QML_IMPORT_PATH", "QML2_IMPORT_PATH",
    "QT_QUICK_BACKEND", "QSG_RHI_BACKEND", "QT_OPENGL", "QT_OPENGL_DLL", "QT_LOGGING_CONF",
    "LIBGL_ALWAYS_SOFTWARE", "GALLIUM_DRIVER", "MESA_LOADER_DRIVER_OVERRIDE",
    "NICONEON_AUTO_EXIT_MS", "NICONEON_DANMAKU_WORKER", "NICONEON_SIMD_MODE",
    "NICONEON_AUTO_PERF_LOG", "NICONEON_DANMAKU_RENDERER", "NICONEON_SYNTHETIC_USER_SPAN",
    "NICONICO_COOKIE", "NICONEON_NICONICO_COOKIE")) {
    $null = $start.Environment.Remove($name)
}
$start.Environment["QT_QPA_PLATFORM"] = "windows"
$start.Environment["TEMP"] = $temp
$start.Environment["TMP"] = $temp
$start.Environment["NICONEON_MAILBOX_QA_MODE"] = $Mode
$start.Environment["NICONEON_MAILBOX_QA_OUTPUT"] = $output
$start.Environment["NICONEON_AUTO_VIDEO_PATH"] = $video
if ($Worker -eq "bounded") {
    $start.Environment["NICONEON_DANMAKU_WORKER"] = "bounded"
}
if ($Mode -in @("unique400", "mixed400", "mixed400-high")) {
    $start.Environment["NICONEON_AUTO_EXIT_MS"] = "48000"
}
Write-Host "fixture_sha256=$fixtureSha mode=$Mode worker=$Worker"
$child = [System.Diagnostics.Process]::Start($start)
$observedStore = $false
$observedIni = $false
$timeout = [System.Diagnostics.Stopwatch]::StartNew()
try {
    while (-not $child.WaitForExit(125)) {
        $folders = @(Get-ChildItem -LiteralPath $temp -Directory -Filter "niconeon-mailbox-qa-*")
        if ($folders.Count -eq 1) {
            $profile = $folders[0].FullName
            $observedStore = $observedStore -or (
                (Test-Path -LiteralPath (Join-Path $profile "data.db")) -and
                (Test-Path -LiteralPath (Join-Path $profile "comment-cache.db")))
            $observedIni = $observedIni -or (@(Get-ChildItem -LiteralPath $profile -Recurse -Filter "*.ini").Count -gt 0)
        }
        if ($timeout.Elapsed.TotalSeconds -gt 180) {
            throw "Mailbox QA process exceeded the launcher deadline"
        }
    }
    if (-not (Test-Path -LiteralPath $output)) {
        throw "Mailbox QA produced no JSON (exit $($child.ExitCode))"
    }
    $observed = Get-Content -LiteralPath $output -Raw | ConvertFrom-Json
    $remaining = @(Get-ChildItem -LiteralPath $temp -Directory -Filter "niconeon-mailbox-qa-*")
    $adapter = [ordered]@{
        fixture_sha256 = $fixtureSha
        executable_sha256 = (Get-FileHash -LiteralPath $exe -Algorithm SHA256).Hash.ToLowerInvariant()
        process_exit = $child.ExitCode
        isolated_store_observed = $observedStore
        isolated_ini_observed = $observedIni
        isolated_profile_cleaned = ($remaining.Count -eq 0)
    }
    $adapter | ConvertTo-Json | Set-Content -LiteralPath "$output.launch.json" -Encoding utf8
    if ($child.ExitCode -ne 0 -or $observed.schema -ne 1 -or -not $observed.success -or
        $observed.mode -ne $Mode -or $observed.bounded -ne ($Worker -eq "bounded") -or
        -not $observedStore -or -not $observedIni -or $remaining.Count -ne 0) {
        throw "Mailbox QA or temporary-profile verification failed. Inspect the two JSON outputs."
    }
    if ($CompareTo) {
        $prior = Get-Content -LiteralPath $CompareTo -Raw | ConvertFrom-Json
        $priorLaunch = Get-Content -LiteralPath "$CompareTo.launch.json" -Raw | ConvertFrom-Json
        $a = $prior.high_workload
        $b = $observed.high_workload
        if (-not $prior.success -or $prior.mode -ne $Mode -or $prior.bounded -eq $observed.bounded -or
            $priorLaunch.process_exit -ne 0 -or -not $priorLaunch.isolated_store_observed -or
            -not $priorLaunch.isolated_ini_observed -or -not $priorLaunch.isolated_profile_cleaned -or
            $priorLaunch.fixture_sha256 -ne $fixtureSha -or $priorLaunch.executable_sha256 -ne $adapter.executable_sha256 -or
            $prior.viewport_dpr -ne $observed.viewport_dpr -or
            $a.overlay_width -ne $b.overlay_width -or $a.overlay_height -ne $b.overlay_height) {
            throw "Comparison requires isolated opposite worker modes with the same executable, fixture and overlay"
        }
        $sameIds = $a.admitted_bitmap_sha256 -eq $b.admitted_bitmap_sha256
        $sameActivations = $a.controller_activations -eq $b.controller_activations
        [ordered]@{
            same_admitted_ids = $sameIds
            same_activation_count = $sameActivations
            equal_work_performance_eligible = ($sameIds -and $sameActivations)
            other_admitted = $a.admitted_unique_ids
            current_admitted = $b.admitted_unique_ids
            other_above_limit_frames = $a.rows_above_limit.frames
            current_above_limit_frames = $b.rows_above_limit.frames
        } | ConvertTo-Json | Set-Content -LiteralPath "$output.pair.json" -Encoding utf8
    }
    $observed | ConvertTo-Json -Depth 6
}
finally {
    if (-not $child.HasExited) {
        $null = $child.CloseMainWindow()
        if (-not $child.WaitForExit(5000)) {
            $child.Kill()
            $child.WaitForExit()
        }
    }
    $child.Dispose()
    if (@(Get-ChildItem -LiteralPath $temp -Force).Count -eq 0) {
        Remove-Item -LiteralPath $temp
    }
}
