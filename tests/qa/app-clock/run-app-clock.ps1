#Requires -Version 7.0
# Fresh isolated child and two immutable, entirely synthetic inputs. No PID or arbitrary media.
[CmdletBinding(DefaultParameterSetName='Pair')]
param(
    [Parameter(Mandatory)] [string] $OutputDirectory,
    [Parameter(Mandatory)] [string] $ClockArchive,
    [Parameter(Mandatory,ParameterSetName='Pair')]
    [Parameter(Mandatory,ParameterSetName='Smoke')] [string] $RuntimeArchive,
    [Parameter(Mandatory,ParameterSetName='Offline')] [switch] $OfflineOnly,
    [Parameter(Mandatory,ParameterSetName='Smoke')] [switch] $PlayerSmoke
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$OutputDirectory = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutputDirectory)
if (Test-Path -LiteralPath $OutputDirectory) { throw 'Use a fresh results directory' }
$Python = 'python'

function Confirm-File([string]$File, [string]$Digest) {
    if ((Get-FileHash -Algorithm SHA256 -LiteralPath $File).Hash -ine $Digest) { throw "Hash mismatch: $File" }
}
function Confirm-Manifest([string]$Dir, [string]$Manifest) {
    $seen = @{}
    foreach ($line in Get-Content -LiteralPath $Manifest) {
        if ($line -notmatch '^([a-f0-9]{64}) [ *]([a-zA-Z0-9_.-]+)$') { throw 'Bad manifest' }
        $name = $Matches[2]
        if ($seen.ContainsKey($name)) { throw 'Duplicate manifest entry' }
        $seen[$name] = $Matches[1]
        Confirm-File "$Dir/$name" $seen[$name]
    }
    return $seen
}
function Invoke-Child([string]$Dir, [string]$Exe, [string]$Clip) {
    $start = [Diagnostics.ProcessStartInfo]::new()
    $start.FileName = $Exe
    $start.WorkingDirectory = $Dir
    $start.UseShellExecute = $false
    $start.CreateNoWindow = $true
    $start.Environment.Clear()
    foreach ($key in 'SystemRoot','WINDIR','SystemDrive','ProgramData','ProgramFiles','ProgramFiles(x86)','ComSpec',
                      'OS','ProgramW6432','CommonProgramFiles','CommonProgramFiles(x86)',
                      'NUMBER_OF_PROCESSORS','PROCESSOR_ARCHITECTURE','PATHEXT','PROCESSOR_LEVEL') {
        $value = [Environment]::GetEnvironmentVariable($key)
        if ($value) { $start.Environment[$key] = $value }
    }
    $start.Environment['PATH'] = "$env:SystemRoot\System32;$env:SystemRoot"
    foreach ($key in 'TMP','TEMP','USERPROFILE','LOCALAPPDATA','APPDATA','XDG_CONFIG_HOME','XDG_CACHE_HOME','XDG_DATA_HOME') {
        $start.Environment[$key] = $Dir
    }
    if ($Clip) {
        $start.Environment['NICONEON_AUDIO_QA_GUARD'] = 'synthetic-process-loopback-v1'
        $start.Environment['NICONEON_AUDIO_QA_PRIVATE'] = $Dir
        $start.Environment['NICONEON_AUTO_VIDEO_PATH'] = $Clip
        $start.Environment['NICONEON_AUTO_EXIT_MS'] = '18000'
        $start.Environment['NICONEON_MPV_AO'] = 'wasapi'
        $start.Environment['QT_DISABLE_SHADER_DISK_CACHE'] = '1'
        $start.Environment['QML_DISK_CACHE'] = 'aot'
        $start.Environment['QML_DISK_CACHE_PATH'] = $Dir
        $start.Environment['MESA_SHADER_CACHE_DISABLE'] = 'true'
        if ($PlayerSmoke) {
            # Same native backend selection as the live arm. Inspect only startup milestones.
            $start.Environment['QT_QPA_PLATFORM'] = 'windows'
            $start.Environment['QT_FORCE_STDERR_LOGGING'] = '1'
            $start.Environment['QSG_INFO'] = '1'
            $start.Environment['QT_LOGGING_RULES'] = 'qt.qpa.gl=true;qt.scenegraph.general=true'
            $start.RedirectStandardOutput = $true
            $start.RedirectStandardError = $true
        }
    }
    $child = [Diagnostics.Process]::Start($start)
    try {
        if ($start.RedirectStandardError) {
            $stdout = $child.StandardOutput.ReadToEndAsync()
            $stderr = $child.StandardError.ReadToEndAsync()
        }
        $done = $child.WaitForExit(36000)
        if (!$done) {
            $child.Kill()
            if (!$child.WaitForExit(3000)) { throw 'Child termination unconfirmed' }
        }
        if ($start.RedirectStandardError) {
            $text = $stdout.GetAwaiter().GetResult() + $stderr.GetAwaiter().GetResult()
            $milestones = @{}
            foreach ($pattern in 'Creating QRhi','Created QRhi','Failed to create','Failed to load','qrc:',
                     'OpenGL','wasapi','Qt platform plugin','Could not','Unable to','libmpv','opengl32sw',
                     'QSettings','QStandardPaths','mpv','render context','settings','llvmpipe') {
                $milestones[$pattern] = [regex]::Matches($text, $pattern, 'IgnoreCase').Count
            }
            Write-Host ("smoke startup counts " + ($milestones | ConvertTo-Json -Compress))
        }
        return @{ observer_pid = $child.Id; exit_code = $child.ExitCode; watchdog = !$done }
    } finally { $child.Dispose() }
}
function Invoke-Check([switch] $Live) {
    [string[]] $opts = @()
    if ($Live) { $opts = @('--live') }
    & $Python -I -B -c 'import sys,runpy; sys.path.insert(0,sys.argv.pop(1)); runpy.run_module("analyze_app",run_name="__main__")' $work $OutputDirectory @opts
    if ($LASTEXITCODE) { throw 'Evidence incomplete. See the private receipts.' }
}

$ClockArchive = (Resolve-Path -LiteralPath $ClockArchive).Path
Confirm-File $ClockArchive 'f3fc2a6afdc01193aa8f6719c3c20960c61571bfce435043e08513972ea54ebe'
if (!$OfflineOnly) {
    $RuntimeArchive = (Resolve-Path -LiteralPath $RuntimeArchive).Path
    Confirm-File $RuntimeArchive '2d618338dc2234b399932fb301949d31787eb7ae411557c82cd64c33805f1522'
}
$hashes = Confirm-Manifest $PSScriptRoot "$PSScriptRoot/SHA256SUMS"
$work = Join-Path ([IO.Path]::GetTempPath()) ("niconeon-app-clock-" + [Guid]::NewGuid().ToString('N'))
$null = New-Item -ItemType Directory -Path $work
try {
    $null = New-Item -ItemType Directory -Path $OutputDirectory
    Expand-Archive -LiteralPath $ClockArchive -DestinationPath "$work/clock"
    $clock = Confirm-Manifest "$work/clock" "$work/clock/SHA256SUMS"
    foreach ($file in 'analyze_clock.py','inspect_app_sequence.py','verify_job.py','sequence.py') {
        Copy-Item -LiteralPath "$work/clock/$file" -Destination $work
        Confirm-File "$work/$file" $clock[$file]
    }
    Copy-Item -LiteralPath "$PSScriptRoot/analyze_app.py" -Destination $work
    Confirm-File "$work/analyze_app.py" $hashes['analyze_app.py']
    Copy-Item -LiteralPath "$PSScriptRoot/source.json","$PSScriptRoot/SHA256SUMS" -Destination $OutputDirectory
    if (Test-Path "$PSScriptRoot/runner.json") { Copy-Item -LiteralPath "$PSScriptRoot/runner.json" -Destination $OutputDirectory }
    $proof = Invoke-Child "$work/clock" "$work/clock/offline.exe" ''
    if ($proof.exit_code -or $proof.watchdog) { throw 'Digital controls failed' }
    Move-Item -LiteralPath "$work/clock/digital" -Destination "$OutputDirectory/digital"
    Invoke-Check
    if ($OfflineOnly) { return }

    Expand-Archive -LiteralPath $RuntimeArchive -DestinationPath "$work/outer"
    Expand-Archive -LiteralPath "$work/outer/niconeon-windows-x86_64-binaries.zip" -DestinationPath "$work/runtime"
    $bundle = "$work/runtime/niconeon-windows-x86_64"
    $null = Confirm-Manifest $bundle "$PSScriptRoot/runtime-sha256.txt"
    foreach ($exe in 'niconeon-audio-qa.exe','capture-app-clock.exe') {
        Copy-Item -LiteralPath "$PSScriptRoot/$exe" -Destination $bundle
        Confirm-File "$bundle/$exe" $hashes[$exe]
    }
    foreach ($kind in 'clean','fault') {
        $private = (New-Item -ItemType Directory -Path "$work/$kind").FullName
        $target = (New-Item -ItemType Directory -Path "$OutputDirectory/$kind").FullName
        $clip = Join-Path $private $(if ($kind -eq 'clean') {'fixture-continuous.avi'} else {'fixture-gap.avi'})
        $fixture = "coded-$kind.avi"
        Copy-Item -LiteralPath "$work/clock/$fixture" -Destination $clip
        Confirm-File $clip $clock[$fixture]
        if ($PlayerSmoke) {
            # Hosted loader and media-path checks only. No capture session.
            $reject = Invoke-Child $private "$bundle/niconeon-audio-qa.exe" ''
            if ($reject.watchdog -or $reject.exit_code -ne 64) { throw 'Missing environment accepted or runtime failed' }
            $wrong = Join-Path $private 'fixture-gap.avi'
            Copy-Item -LiteralPath $clip -Destination $wrong
            $reject = Invoke-Child $private "$bundle/niconeon-audio-qa.exe" $wrong
            if ($reject.watchdog -or $reject.exit_code -ne 65) { throw 'Mislabelled fixture accepted' }
            Remove-Item -LiteralPath $wrong
            $smoke = Invoke-Child $private "$bundle/niconeon-audio-qa.exe" $clip
            $init = @()
            if (Test-Path "$private/audio-init.log") { $init = @(Get-Content "$private/audio-init.log") }
            $rows = @()
            if (Test-Path "$private/playback.log") { $rows = @(Get-Content "$private/playback.log") }
            $events = @($rows | ForEach-Object {
                $fields = $_ -split "\t"
                if ([int]$fields[0] -ne $smoke.observer_pid) { throw 'Wrong player PID' }
                [int]$fields[1]
            })
            $last = if ($events.Count) { ($events | Measure-Object -Maximum).Maximum } else { -1 }
            $ini = @(Get-ChildItem -LiteralPath $private -Recurse -Filter '*.ini').Count
            $db = @(Get-ChildItem -LiteralPath $private -Recurse -Filter '*.db').Count
            "Guard exits 64/65. Media events $($events.Count) max_ms=$last private_ini=$ini DB=$db. No audio assertion."
            "audio_init_count=$($init.Count) watchdog=$($smoke.watchdog) exit=$($smoke.exit_code)"
            if ($smoke.watchdog -or $smoke.exit_code -ne 0) { throw "Playback smoke exit $($smoke.exit_code)" }
            if ($last -lt 10863 -or !$ini -or $db) { throw 'Hosted media or private settings evidence missing' }
            return
        }
        $report = Invoke-Child $private "$bundle/capture-app-clock.exe" $clip
        $report.fixture_sha256 = $clock[$fixture]
        $report.private_ini_count = @(Get-ChildItem -LiteralPath $private -Recurse -Filter '*.ini').Count
        $report.private_db_count = @(Get-ChildItem -LiteralPath $private -Recurse -Filter '*.db').Count
        $report | ConvertTo-Json | Set-Content -LiteralPath "$target/launch.json" -Encoding utf8
        foreach ($file in 'capture.json','job-events-summary.json','job-events.csv','packets.csv',
                    'capture-clock.json','numbered-calibration.json','numbered-signal.json','anchors.json',
                    'playback.log','mpv-levels.tsv','audio-init.log') {
            if (Test-Path -LiteralPath "$private/$file") { Copy-Item -LiteralPath "$private/$file" -Destination $target }
        }
        if ($report.exit_code -or $report.watchdog -or !$report.private_ini_count -or $report.private_db_count) {
            throw "App observation failed for $kind. See private receipts."
        }
        & $Python -I -B "$work/verify_job.py" app $target
        if ($LASTEXITCODE) { throw 'Unexpected private Job identity' }
    }
    Invoke-Check -Live
} finally {
    Remove-Item -LiteralPath $work -Force -Recurse
}
