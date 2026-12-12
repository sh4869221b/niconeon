param(
    [Parameter(Mandatory)] [string] $RuntimeArchive,
    [string] $NiconeonQaArchive,
    [switch] $LevelComparison,
    [Parameter(Mandatory)] [string] $OutputDirectory,
    [string] $Python = 'python',
    [switch] $SoftwareOpenGL
)
$ErrorActionPreference = 'Stop'

function Confirm-Hash([string] $File, [string] $Digest) {
    if ((Get-FileHash -LiteralPath $File -Algorithm SHA256).Hash -ine $Digest) {
        throw "Hash mismatch: $File"
    }
}

function Confirm-Manifest([string] $Directory, [string] $Manifest) {
    foreach ($line in (Get-Content -LiteralPath $Manifest)) {
        $digest, $name = $line -split ' +', 2
        Confirm-Hash (Join-Path $Directory $name.TrimStart([char]'*')) $digest
    }
}

function Invoke-Fixture([string] $Kind, [string] $Arm) {
    $private = Join-Path $work "$Arm-$Kind"
    $temp = Join-Path $private 'temp'
    $result = if ($LevelComparison) { Join-Path (Join-Path $OutputDirectory $Arm) $Kind } else { Join-Path $OutputDirectory $Kind }
    $null = New-Item -ItemType Directory -Path $private, $temp, $result
    $appFixture = if ($Kind -eq 'clean') { 'fixture-continuous.avi' } else { 'fixture-gap.avi' }
    $clip = Join-Path $private $appFixture
    $sourceClip = Join-Path $PSScriptRoot "coded-$Kind.avi"
    Copy-Item -LiteralPath $sourceClip -Destination $clip
    $fixtureHash = (Get-FileHash -LiteralPath $sourceClip -Algorithm SHA256).Hash
    Confirm-Hash $clip $fixtureHash

    $start = [Diagnostics.ProcessStartInfo]::new()
    $start.FileName = Join-Path $bundle 'capture-process-tree.exe'
    $start.WorkingDirectory = $private
    $start.UseShellExecute = $false
    $start.CreateNoWindow = $true
    $start.RedirectStandardOutput = $true
    $start.RedirectStandardError = $true
    foreach ($key in @($start.Environment.Keys)) {
        if ($key -match '^(NICONEON_|NICONICO_|QT_|QSG_|QML|LIBGL_|GALLIUM_|MESA_|MPV_)') {
            $null = $start.Environment.Remove($key)
        }
    }
    $start.Environment['PATH'] = "$env:SystemRoot\System32;$env:SystemRoot"
    foreach ($key in @('TEMP', 'TMP', 'XDG_CONFIG_HOME', 'XDG_CACHE_HOME', 'XDG_DATA_HOME')) {
        $start.Environment[$key] = $temp
    }
    $start.Environment['NICONEON_AUDIO_QA_GUARD'] = 'synthetic-process-loopback-v1'
    $start.Environment['NICONEON_AUDIO_QA_PRIVATE'] = $private
    $start.Environment['NICONEON_AUTO_VIDEO_PATH'] = $clip
    $start.Environment['NICONEON_AUTO_EXIT_MS'] = '18000'
    $start.Environment['NICONEON_MPV_AO'] = 'wasapi'
    if ($Arm -eq 'reference') { $start.Environment['NICONEON_AUDIO_QA_REFERENCE'] = 'coded-wasapi' }
    $start.Environment['QT_DISABLE_SHADER_DISK_CACHE'] = '1'
    $start.Environment['QML_DISK_CACHE'] = 'aot'
    $start.Environment['MESA_SHADER_CACHE_DISABLE'] = 'true'
    if ($SoftwareOpenGL) { $start.Environment['QT_OPENGL'] = 'software' }

    $capture = [Diagnostics.Process]::Start($start)
    try {
        $stdout = $capture.StandardOutput.ReadToEndAsync()
        $stderr = $capture.StandardError.ReadToEndAsync()
        $finished = $capture.WaitForExit(36000)
        if (-not $finished) {
            # Closing the harness process also closes its kill-on-close child job.
            $capture.Kill()
            $capture.WaitForExit()
        }
        [IO.File]::WriteAllText((Join-Path $result 'capture.stdout.log'), $stdout.GetAwaiter().GetResult())
        [IO.File]::WriteAllText((Join-Path $result 'capture.stderr.log'), $stderr.GetAwaiter().GetResult())
        foreach ($file in @('capture.json', 'packets.csv', 'playback.log', 'audio-init.log', 'numbered-signal.json',
                            'numbered-calibration.json', 'session-evidence.json', 'job-events.csv', 'job-events-summary.json',
                            'mpv-levels.tsv', 'reference-render.log')) {
            $receipt = Join-Path $private $file
            if (Test-Path -LiteralPath $receipt) { Copy-Item -LiteralPath $receipt -Destination $result }
        }
        $iniCount = @(Get-ChildItem -LiteralPath $private -Recurse -Filter '*.ini').Count
        $dbCount = @(Get-ChildItem -LiteralPath $private -Recurse -Filter '*.db').Count
        @{
            arm = $Arm; capture_exit = $capture.ExitCode; watchdog = (-not $finished); private_ini_count = $iniCount
            private_db_count = $dbCount; fixture_sha256 = $fixtureHash; stimulus = $Kind; app_fixture_name = $appFixture
        } | ConvertTo-Json -Compress | Set-Content -LiteralPath (Join-Path $result 'launch.json')
        $classification = & $Python (Join-Path $PSScriptRoot 'verify_job.py') $Arm $result
        $verifiedTree = $LASTEXITCODE -eq 0
        Write-Host "$Arm $Kind private Job = $classification"
        $calibration = & $Python (Join-Path $PSScriptRoot 'inspect_calibration.py') $result
        if ($LASTEXITCODE -eq 0) {
            $calibration | Set-Content -LiteralPath (Join-Path $result 'calibration-summary.json')
        } else {
            Write-Warning "Optional calibration summary could not be produced for $Kind"
        }
        if ($Arm -eq 'reference') {
            $referenceReport = Get-Content -Raw -LiteralPath (Join-Path $result 'capture.json') | ConvertFrom-Json
            $renderLog = Get-Content -Raw -LiteralPath (Join-Path $result 'reference-render.log')
            if (-not $finished -or -not $verifiedTree -or $capture.ExitCode -ne 0 -or -not $referenceReport.capture_completed -or
                $renderLog -notmatch 'WASAPI_RENDER_DRAINED frames=576000' -or $iniCount -ne 0 -or $dbCount -ne 0) {
                throw "$Kind reference did not complete isolated output"
            }
            return
        }
        $json = & $Python (Join-Path $PSScriptRoot 'inspect_app_sequence.py') $Kind $result
        if ($LASTEXITCODE -ne 0) { throw "$Kind analyzer failed" }
        $json | Set-Content -LiteralPath (Join-Path $result 'summary.json')
        $report = $json | ConvertFrom-Json
        $report | Select-Object stimulus,numbered_content_matches_fixture,numbered_content_matches_clean,
            packet_qpc_checked,device_position,job_identity_observation_complete,single_niconeon_process,
            strict_audio_continuity_gate | ConvertTo-Json -Compress
        if (-not $finished -or -not $verifiedTree -or $capture.ExitCode -ne 0 -or -not $report.verified_private_process_tree -or
            $iniCount -lt 1 -or $dbCount -ne 0 -or -not $report.diagnostic_observation_complete -or
            ($LevelComparison -and -not (Test-Path -LiteralPath (Join-Path $result 'mpv-levels.tsv')))) {
            throw "$Kind numbered-content observation incomplete (capture exit $($capture.ExitCode))"
        }
    } finally {
        $capture.Dispose()
    }
}

$RuntimeArchive = (Resolve-Path -LiteralPath $RuntimeArchive).Path
if (-not $LevelComparison) { $NiconeonQaArchive = (Resolve-Path -LiteralPath $NiconeonQaArchive).Path }
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
if (Test-Path -LiteralPath $OutputDirectory) { throw 'Use a new output directory' }
Confirm-Hash $RuntimeArchive '2d618338dc2234b399932fb301949d31787eb7ae411557c82cd64c33805f1522'
if (-not $LevelComparison) {
    Confirm-Hash $NiconeonQaArchive '181ec198dc96c93dc55218b7324f2622aeb63dbf34b2bdfebb9012bbd073c1c7'
}
Confirm-Manifest $PSScriptRoot (Join-Path $PSScriptRoot 'SHA256SUMS')
$null = New-Item -ItemType Directory -Path $OutputDirectory
$work = Join-Path ([IO.Path]::GetTempPath()) "niconeon-process-loopback-$([Guid]::NewGuid())"
$null = New-Item -ItemType Directory -Path $work
try {
    Expand-Archive -LiteralPath $RuntimeArchive -DestinationPath (Join-Path $work 'outer')
    Expand-Archive -LiteralPath (Join-Path $work 'outer/niconeon-windows-x86_64-binaries.zip') -DestinationPath (Join-Path $work 'runtime')
    $bundle = Join-Path $work 'runtime/niconeon-windows-x86_64'
    if ($LevelComparison) {
        Confirm-Manifest $bundle (Join-Path $PSScriptRoot 'runtime-sha256.txt')
        Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'niconeon-audio-qa.exe') -Destination $bundle
        Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'render-coded-reference.exe') -Destination $bundle
    } else {
        Expand-Archive -LiteralPath $NiconeonQaArchive -DestinationPath (Join-Path $work 'app-qa')
        $appQa = Join-Path $work 'app-qa'
        Confirm-Manifest $bundle (Join-Path $appQa 'runtime-sha256.txt')
        $app = Join-Path $appQa 'niconeon-audio-qa.exe'
        Confirm-Hash $app '1943e6316c84c04744f569d4841d64c61c016e6602ae23336cf866fb59050d48'
        Copy-Item -LiteralPath $app -Destination $bundle
    }
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'capture-process-tree.exe') -Destination $bundle
    if ($LevelComparison) {
        $offline = Join-Path $OutputDirectory 'digital'
        $null = New-Item -ItemType Directory -Path $offline
        $decoder = Start-Process -FilePath (Join-Path $PSScriptRoot 'digital-control.exe') -WorkingDirectory $offline -PassThru -NoNewWindow
        try {
            if (-not $decoder.WaitForExit(12000)) { $decoder.Kill(); throw 'Digital control deadline expired' }
            if ($decoder.ExitCode -ne 0) { throw 'Digital control failed' }
        } finally { $decoder.Dispose() }
        $summary = & $Python (Join-Path $PSScriptRoot 'verify_digital.py') $offline
        if ($LASTEXITCODE) { throw 'Digital stimulus or decoder mismatch' }
        $summary | Set-Content -LiteralPath (Join-Path $offline 'summary.json')
    }
    $failures = @()
    $arms = if ($LevelComparison) { @('app', 'reference') } else { @('app') }
    foreach ($arm in $arms) {
        foreach ($kind in @('clean', 'fault')) {
            try { Invoke-Fixture $kind $arm }
            catch { $failures += $_.Exception.Message }
        }
    }
    if ($LevelComparison) {
        $comparison = & $Python (Join-Path $PSScriptRoot 'compare_private.py') $OutputDirectory
        if ($LASTEXITCODE -eq 0) { $comparison | Set-Content -LiteralPath (Join-Path $OutputDirectory 'levels.json') }
        else { $failures += 'Level comparison incomplete' }
    }
    if ($failures.Count) { throw ($failures -join "`n") }
} finally {
    Remove-Item -LiteralPath $work -Recurse -Force
}
if (Test-Path -LiteralPath $work) { throw 'Private work directory remains' }
