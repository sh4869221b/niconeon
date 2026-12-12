# Windows-only, generated clips and a private direct-output child. No app, PID or media parameter.
param(
    [Parameter(Mandatory)] [string] $OutputDirectory,
    [switch] $OfflineOnly,
    [string] $Python = 'python'
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$OutputDirectory = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutputDirectory)
if (Test-Path -LiteralPath $OutputDirectory) { throw 'Choose a fresh output directory' }

$hashes = @{}
foreach ($line in Get-Content -LiteralPath "$PSScriptRoot/SHA256SUMS") {
    if ($line -notmatch '^([a-f0-9]{64})  ([a-zA-Z0-9_.-]+)$') { throw 'Unexpected manifest entry' }
    $digest = $Matches[1]
    $name = $Matches[2]
    if ($hashes.ContainsKey($name) -or (Get-FileHash -LiteralPath "$PSScriptRoot/$name").Hash -ine $digest) {
        throw "Duplicate or mismatched package file $name"
    }
    $hashes[$name] = $digest
}
$required = @('run-clock.ps1','source.json','coded-clean.avi','coded-fault.avi','offline.exe',
    'render-coded-reference.exe','capture-process-tree.exe','analyze_clock.py',
    'inspect_app_sequence.py','verify_job.py','sequence.py')
foreach ($name in $required) {
    if (!$hashes.ContainsKey($name)) { throw "Missing $name" }
}

function Invoke-Child([string] $Dir, [string] $Exe, [string] $Clip) {
    $start = [Diagnostics.ProcessStartInfo]::new()
    $start.WorkingDirectory = $Dir
    $start.FileName = Join-Path $work $Exe
    $start.UseShellExecute = $false
    $start.Environment.Clear()
    $start.Environment['SystemRoot'] = $env:SystemRoot
    $start.Environment['WINDIR'] = $env:SystemRoot
    $start.Environment['PATH'] = "$env:SystemRoot\System32;$env:SystemRoot"
    $start.Environment['TMP'] = $Dir
    $start.Environment['TEMP'] = $Dir
    if ($Clip) {
        $start.Environment['NICONEON_AUDIO_QA_GUARD'] = 'synthetic-process-loopback-v1'
        $start.Environment['NICONEON_AUDIO_QA_PRIVATE'] = $Dir
        $start.Environment['NICONEON_AUTO_VIDEO_PATH'] = $Clip
        $start.Environment['NICONEON_MPV_AO'] = 'wasapi'
        $start.Environment['NICONEON_AUDIO_QA_REFERENCE'] = 'coded-wasapi'
    }
    $process = [Diagnostics.Process]::Start($start)
    try {
        $done = $process.WaitForExit(36000)
        if (!$done) {
            $process.Kill()
            if (!$process.WaitForExit(3000)) { throw 'Watchdog termination unconfirmed' }
        }
        return @{ observer_pid = $process.Id; exit_code = $process.ExitCode; watchdog = !$done }
    } finally {
        $process.Dispose()
    }
}

function Invoke-Check([switch] $Live) {
    # A single string emitted by an if pipeline splats into individual characters.
    [string[]] $opts = @()
    if ($Live) { $opts = @('--live') }
    # Import only stdlib and the manifest-verified scripts in the new scratch directory.
    & $Python -I -B -c 'import sys,runpy; sys.path.insert(0,sys.argv.pop(1)); runpy.run_module("analyze_clock",run_name="__main__")' $work $OutputDirectory @opts
    if ($LASTEXITCODE) { throw 'Unverified receipts. Preserve output for diagnosis.' }
}

$work = Join-Path ([IO.Path]::GetTempPath()) ("niconeon-clock-" + [Guid]::NewGuid().ToString('N'))
$null = New-Item -ItemType Directory -Path $work
try {
    $null = New-Item -ItemType Directory -Path $OutputDirectory
    foreach ($name in $required) {
        Copy-Item -LiteralPath "$PSScriptRoot/$name" -Destination $work
        if ((Get-FileHash -LiteralPath "$work/$name").Hash -ine $hashes[$name]) { throw "Bad copy $name" }
    }
    Copy-Item -LiteralPath "$work/source.json","$PSScriptRoot/SHA256SUMS" -Destination $OutputDirectory
    $report = Invoke-Child $work 'offline.exe' ''
    if ($report.exit_code -or $report.watchdog) { throw 'Offline control failed' }
    $null = New-Item -ItemType Directory -Path "$OutputDirectory/digital"
    foreach ($case in @('clean','fault','low','low-fault','too-quiet','splice','blank','extra','swap')) {
        $target = New-Item -ItemType Directory -Path "$OutputDirectory/digital/$case"
        foreach ($file in 'anchors.json','numbered-calibration.json','numbered-signal.json') {
            Copy-Item -LiteralPath "$work/digital/$case/$file" -Destination $target.FullName
        }
    }
    Invoke-Check
    if (!$OfflineOnly) {
        foreach ($kind in 'clean','fault') {
            $dir = (New-Item -ItemType Directory -Path "$work/$kind").FullName
            $target = (New-Item -ItemType Directory -Path "$OutputDirectory/$kind").FullName
            $clip = Join-Path $dir $(if ($kind -eq 'clean') {'fixture-continuous.avi'} else {'fixture-gap.avi'})
            $fixture = "coded-$kind.avi"
            Copy-Item -LiteralPath "$work/$fixture" -Destination $clip
            if ((Get-FileHash -LiteralPath $clip).Hash -ine $hashes[$fixture]) { throw 'Stimulus copy mismatch' }
            $report = Invoke-Child $dir 'capture-process-tree.exe' $clip
            $report.fixture_sha256 = $hashes[$fixture]
            $report | ConvertTo-Json | Set-Content -LiteralPath "$target/launch.json" -Encoding utf8
            foreach ($file in 'capture.json','job-events-summary.json','job-events.csv','packets.csv',
                    'render-clock.json','capture-clock.json','numbered-calibration.json',
                    'numbered-signal.json','anchors.json','reference-render.log') {
                if (Test-Path -LiteralPath "$dir/$file") {
                    Copy-Item -LiteralPath "$dir/$file" -Destination $target
                }
            }
            if ($report.exit_code -or $report.watchdog) { throw "Capture failed for $kind. See private receipts." }
            & $Python -I -B "$work/verify_job.py" reference $target
            if ($LASTEXITCODE) { throw 'Unexpected private Job identity' }
        }
        Invoke-Check -Live
    }
} finally {
    Remove-Item -LiteralPath $work -Force -Recurse
}
