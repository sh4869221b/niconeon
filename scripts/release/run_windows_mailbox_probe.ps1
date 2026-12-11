param(
    [Parameter(Mandatory)][string]$Executable,
    [Parameter(Mandatory)][string]$Fixture,
    [Parameter(Mandatory)][string]$Result,
    [ValidateSet("g1", "sentinel", "unique400", "mixed400", "mixed400-high", "sustained-envelope", "mixed400-fixed", "mixed400-serial", "atlas-live")][string]$Mode = "g1",
    [ValidateSet("control", "bounded", "envelope")][string]$Worker = "bounded",
    [string]$ExpectedFixtureSha256,
    [string]$FixtureB,
    [string]$ExpectedFixtureBSha256,
    [string]$CompareTo,
    [switch]$AudioProbe,
    [switch]$PhaseTrace,
    [switch]$CoalesceAtlasRebuilds
)
$ErrorActionPreference = "Stop"
if ($Mode -eq "sentinel" -and $Worker -ne "bounded") {
    throw "The sentinel tests the bounded worker and its return from fallback"
}
$liveAtlas = $Mode -eq "atlas-live"
if ($liveAtlas -and ($Worker -ne "envelope" -or -not $PhaseTrace -or
    -not $ExpectedFixtureSha256 -or -not $FixtureB -or -not $ExpectedFixtureBSha256)) {
    throw "Atlas live QA requires the 4608 worker, phase tracing and two hash-pinned fixtures"
}
if (-not $liveAtlas -and ($FixtureB -or $ExpectedFixtureBSha256)) {
    throw "The second fixture is for atlas live QA"
}
$fixedWorkloads = @("mixed400-fixed", "mixed400-serial")
if (($Mode -in $fixedWorkloads -or $Mode -in @("mixed400-high", "sustained-envelope")) -and -not $ExpectedFixtureSha256) {
    throw "Pin the clip SHA-256 for the high workload"
}
if ($CompareTo -and -not $liveAtlas -and $Mode -notin $fixedWorkloads -and $Mode -notin @("mixed400-high", "sustained-envelope")) {
    throw "CompareTo is for a paired workload"
}
if ($AudioProbe -and (-not $IsWindows -or $Mode -notin $fixedWorkloads)) {
    throw "AudioProbe requires Windows PowerShell 7 and a fixed workload"
}
if ($PhaseTrace -and ($AudioProbe -or (-not $liveAtlas -and $Mode -notin $fixedWorkloads))) {
    throw "PhaseTrace requires a fixed workload in a separate launch from the audio sampler"
}
if ($CoalesceAtlasRebuilds -and (-not $PhaseTrace -or ($Mode -ne "mixed400-fixed" -and -not $liveAtlas))) {
    throw "CoalesceAtlasRebuilds requires the ordinary fixed workload and phase tracing"
}
$exe = (Resolve-Path -LiteralPath $Executable).Path
$video = (Resolve-Path -LiteralPath $Fixture).Path
$fixtureSha = (Get-FileHash -LiteralPath $video -Algorithm SHA256).Hash.ToLowerInvariant()
if ($ExpectedFixtureSha256 -and $fixtureSha -ne $ExpectedFixtureSha256.ToLowerInvariant()) {
    throw "Fixture SHA-256 mismatch"
}
$fixtureBSha = $null
if ($liveAtlas) {
    $videoB = (Resolve-Path -LiteralPath $FixtureB).Path
    $fixtureBSha = (Get-FileHash -LiteralPath $videoB -Algorithm SHA256).Hash.ToLowerInvariant()
    if ($fixtureBSha -ne $ExpectedFixtureBSha256.ToLowerInvariant() -or $fixtureBSha -eq $fixtureSha) {
        throw "Second fixture must match its SHA-256 and differ from fixture A"
    }
}
$output = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Result)
if (Test-Path -LiteralPath $output) {
    throw "Choose a fresh result path"
}
$audioReady = "$output.audio-ready"
$audioOutput = "$output.audio.json"
if ($AudioProbe -and ((Test-Path -LiteralPath $audioReady) -or (Test-Path -LiteralPath $audioOutput))) {
    throw "Choose a fresh audio result path"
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
    "NICONEON_AUTO_EXIT_MS", "NICONEON_DANMAKU_WORKER", "NICONEON_SIMD_MODE", "NICONEON_MAILBOX_QA_AUDIO_READY",
    "NICONEON_AUTO_PERF_LOG", "NICONEON_DANMAKU_RENDERER", "NICONEON_SYNTHETIC_USER_SPAN", "NICONEON_MAILBOX_QA_RENDER_PHASES",
    "NICONEON_MAILBOX_QA_COALESCE_ATLAS_REBUILDS", "NICONEON_MAILBOX_QA_VIDEO_B",
    "NICONICO_COOKIE", "NICONEON_NICONICO_COOKIE")) {
    $null = $start.Environment.Remove($name)
}
$start.Environment["QT_QPA_PLATFORM"] = "windows"
$start.Environment["TEMP"] = $temp
$start.Environment["TMP"] = $temp
$start.Environment["NICONEON_MAILBOX_QA_MODE"] = $Mode
$start.Environment["NICONEON_MAILBOX_QA_OUTPUT"] = $output
$start.Environment["NICONEON_AUTO_VIDEO_PATH"] = $video
if ($liveAtlas) {
    $start.Environment["NICONEON_MAILBOX_QA_VIDEO_B"] = $videoB
    $start.Environment["QT_SCALE_FACTOR"] = "1"
}
if ($Worker -eq "bounded") {
    $start.Environment["NICONEON_DANMAKU_WORKER"] = "bounded"
}
if ($Worker -eq "envelope") {
    $start.Environment["NICONEON_DANMAKU_WORKER"] = "bounded-4608"
}
if ($Mode -in @("unique400", "mixed400", "mixed400-high") -or $Mode -in $fixedWorkloads) {
    $start.Environment["NICONEON_AUTO_EXIT_MS"] = if ($Mode -eq "mixed400-serial") { "54000" } else { "48000" }
}
if ($AudioProbe) {
    $start.Environment["NICONEON_MAILBOX_QA_AUDIO_READY"] = $audioReady
}
if ($PhaseTrace) {
    $start.Environment["NICONEON_MAILBOX_QA_RENDER_PHASES"] = "1"
}
if ($CoalesceAtlasRebuilds) {
    $start.Environment["NICONEON_MAILBOX_QA_COALESCE_ATLAS_REBUILDS"] = "1"
}
$exeSha = (Get-FileHash -LiteralPath $exe -Algorithm SHA256).Hash.ToLowerInvariant()
Write-Host "fixture_sha256=$fixtureSha mode=$Mode worker=$Worker"
$child = [System.Diagnostics.Process]::Start($start)
$sampler = $null
$observedStore = $false
$observedIni = $false
$timeout = [System.Diagnostics.Stopwatch]::StartNew()
try {
    if ($AudioProbe) {
        $samplerStart = [System.Diagnostics.ProcessStartInfo]::new()
        $samplerStart.FileName = (Get-Process -Id $PID).Path
        $samplerStart.UseShellExecute = $false
        foreach ($argument in @("-MTA", "-NoProfile", "-File", (Join-Path $PSScriptRoot 'Measure-MailboxSessionPeak.ps1'),
            "-ChildPid", $child.Id, "-ExpectedExeSha256", $exeSha, "-Result", $audioOutput, "-ReadyFile", $audioReady)) {
            $samplerStart.ArgumentList.Add([string]$argument)
        }
        $sampler = [System.Diagnostics.Process]::Start($samplerStart)
    }
    while (-not $child.WaitForExit(125)) {
        if ($sampler -and -not (Test-Path -LiteralPath $audioReady) -and
            ($sampler.HasExited -or $timeout.Elapsed.TotalSeconds -gt 8)) {
            throw "Audio sampler did not become ready"
        }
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
        fixture_b_sha256 = $fixtureBSha
        executable_sha256 = $exeSha
        child_pid = $child.Id
        audio_requested = $AudioProbe.IsPresent
        phase_trace_requested = $PhaseTrace.IsPresent
        coalesced_atlas_rebuilds = $CoalesceAtlasRebuilds.IsPresent
        process_exit = $child.ExitCode
        isolated_store_observed = $observedStore
        isolated_ini_observed = $observedIni
        isolated_profile_cleaned = ($remaining.Count -eq 0)
    }
    $adapter | ConvertTo-Json | Set-Content -LiteralPath "$output.launch.json" -Encoding utf8
    if ($sampler -and (-not $sampler.WaitForExit(5000) -or $sampler.ExitCode -ne 0 -or
        -not (Test-Path -LiteralPath $audioOutput) -or -not $observed.audio_clock)) {
        throw "Independent audio sampler or media clock did not produce a report"
    }
    $expectedLimit = switch ($Worker) { "bounded" {4096} "envelope" {4608} default {0} }
    if ($child.ExitCode -ne 0 -or $observed.schema -ne 1 -or -not $observed.success -or
        $observed.mode -ne $Mode -or $observed.bounded_worker_row_limit -ne $expectedLimit -or
        -not $observedStore -or -not $observedIni -or $remaining.Count -ne 0 -or
        ($PhaseTrace -and (-not $observed.phase_timings -or
            [bool]$observed.phase_timings.coalesced_atlas_rebuilds -ne $CoalesceAtlasRebuilds.IsPresent))) {
        if ($liveAtlas -or $Mode -eq "sustained-envelope" -or $Mode -in $fixedWorkloads) {
            $observed | Select-Object success, media_errors, opengl_scenegraph, bounded_worker_finished,
                probe_within_25ms_cadence, worst_probe_callback_ns, all_frames, sustained, high_workload, live_atlas |
                ConvertTo-Json -Depth 6 | Write-Host
            $adapter | ConvertTo-Json | Write-Host
        }
        throw "Mailbox QA or temporary-profile verification failed. Inspect the two JSON outputs."
    }
    if ($CompareTo -and $liveAtlas) {
        $prior = Get-Content -LiteralPath $CompareTo -Raw | ConvertFrom-Json
        $priorLaunch = Get-Content -LiteralPath "$CompareTo.launch.json" -Raw | ConvertFrom-Json
        $cases = @("pressure", "forward_150ms", "backward_150ms", "same_timestamp", "hidden", "shown",
            "resized", "zero", "resumed", "source_b", "source_a") -join ","
        if ($prior.mode -ne $Mode -or -not $prior.success -or -not $prior.live_atlas.success -or
            -not $observed.live_atlas.success -or $prior.bounded_worker_row_limit -ne 4608 -or
            $priorLaunch.process_exit -ne 0 -or -not $priorLaunch.isolated_store_observed -or
            -not $priorLaunch.isolated_ini_observed -or -not $priorLaunch.isolated_profile_cleaned -or
            $priorLaunch.fixture_sha256 -ne $fixtureSha -or $priorLaunch.fixture_b_sha256 -ne $fixtureBSha -or
            $priorLaunch.executable_sha256 -ne $adapter.executable_sha256 -or
            [bool]$priorLaunch.coalesced_atlas_rebuilds -eq $CoalesceAtlasRebuilds.IsPresent -or
            ($prior.live_atlas.events.case -join ",") -ne $cases -or ($observed.live_atlas.events.case -join ",") -ne $cases) {
            throw "Atlas live pair requires two complete opposite arms with identical executable and clips"
        }
        [ordered]@{
            live_atlas_pair_passed = $true
            cases = $cases -split ","
            other_repeated_pages = $prior.live_atlas.events[0].repeated_pages
            current_repeated_pages = $observed.live_atlas.events[0].repeated_pages
        } | ConvertTo-Json | Set-Content -LiteralPath "$output.pair.json" -Encoding utf8
    } elseif ($CompareTo) {
        $prior = Get-Content -LiteralPath $CompareTo -Raw | ConvertFrom-Json
        $priorLaunch = Get-Content -LiteralPath "$CompareTo.launch.json" -Raw | ConvertFrom-Json
        $a = if ($Mode -eq "sustained-envelope") { $prior.sustained } else { $prior.high_workload }
        $b = if ($Mode -eq "sustained-envelope") { $observed.sustained } else { $observed.high_workload }
        $sameWorker = $prior.bounded_worker_row_limit -eq $expectedLimit
        $sameAtlasRebuild = [bool]$priorLaunch.coalesced_atlas_rebuilds -eq $CoalesceAtlasRebuilds.IsPresent
        if (-not $prior.success -or $prior.mode -ne $Mode -or ($sameWorker -eq $sameAtlasRebuild) -or
            $priorLaunch.process_exit -ne 0 -or -not $priorLaunch.isolated_store_observed -or
            -not $priorLaunch.isolated_ini_observed -or -not $priorLaunch.isolated_profile_cleaned -or
            $priorLaunch.fixture_sha256 -ne $fixtureSha -or $priorLaunch.executable_sha256 -ne $adapter.executable_sha256 -or
            [bool]$priorLaunch.audio_requested -ne $AudioProbe.IsPresent -or
            [bool]$priorLaunch.phase_trace_requested -ne $PhaseTrace.IsPresent -or
            $prior.viewport_dpr -ne $observed.viewport_dpr -or
            $a.overlay_width -ne $b.overlay_width -or $a.overlay_height -ne $b.overlay_height) {
            throw "Comparison requires isolated opposite worker modes with the same executable, fixture and overlay"
        }
        if ($Mode -eq "sustained-envelope") {
            $sameLayout = $a.initial_layout_sha256 -eq $b.initial_layout_sha256
            $sameIds = $a.exact_ids_at_end -and $b.exact_ids_at_end -and $a.seeded_rows -eq $b.seeded_rows
            $motionDelta = [Math]::Abs($a.anchor_advance_px - $b.anchor_advance_px)
            [ordered]@{
                same_admitted_ids = $sameIds
                same_initial_layout = $sameLayout
                absolute_anchor_advance_difference_px = $motionDelta
                replay_workload_matches = ($sameIds -and $sameLayout -and $motionDelta -le 64 -and
                    [Math]::Abs($a.moving_media_ms - $b.moving_media_ms) -le 250)
                other_commit_samples = $a.worker_commits
                current_commit_samples = $b.worker_commits
            } | ConvertTo-Json | Set-Content -LiteralPath "$output.pair.json" -Encoding utf8
        } else {
            $sameIds = $a.admitted_bitmap_sha256 -eq $b.admitted_bitmap_sha256
            $sameActivations = $a.controller_activations -eq $b.controller_activations
            if ($Mode -in $fixedWorkloads -and (-not $sameIds -or -not $sameActivations -or
                $a.natural_drain_media_ms -lt 30000 -or $b.natural_drain_media_ms -lt 30000)) {
                throw "Fixed playback requires the same admitted IDs and natural departure"
            }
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
    if ($sampler) {
        if (-not $sampler.HasExited) { $sampler.Kill(); $sampler.WaitForExit() }
        $sampler.Dispose()
        if (Test-Path -LiteralPath $audioReady) { Remove-Item -LiteralPath $audioReady }
    }
    $child.Dispose()
    if (@(Get-ChildItem -LiteralPath $temp -Force).Count -eq 0) {
        Remove-Item -LiteralPath $temp
    }
}
