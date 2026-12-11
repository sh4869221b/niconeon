param(
    [Parameter(Mandatory)] [string] $RuntimeArchive,
    [Parameter(Mandatory)] [string] $Clip,
    [Parameter(Mandatory)] [string] $OutputDirectory,
    [ValidateSet('AB','BA')] [string] $Order = 'AB',
    [ValidateSet(100,200,400,600)] [int[]] $Rate = @(100,200,400,600),
    [switch] $Smoke,
    [switch] $CapReplay,
    [switch] $Cadence,
    [switch] $WorkerOff,
    [switch] $OverlayPacing,
    [ValidateSet('delay-4ms','next-event')] [string] $OverlayPacingMode = 'delay-4ms'
)
$ErrorActionPreference = 'Stop'
if ($OverlayPacing -and (-not $Cadence -or $WorkerOff -or $CapReplay -or (-not $Smoke -and ($Rate.Count -ne 1 -or $Rate[0] -ne 400)))) {
    throw 'Overlay pacing requires worker-on cadence at 400/s (or the hosted smoke)'
}
if ($PSBoundParameters.ContainsKey('OverlayPacingMode') -and -not $OverlayPacing) {
    throw 'OverlayPacingMode requires OverlayPacing'
}
if ($WorkerOff -and (-not $Cadence -or $CapReplay)) {
    throw 'Worker-off is an isolated cadence control and cannot test worker-cap recovery'
}
if ($Cadence -and -not $Smoke -and -not $CapReplay -and $Rate.Count -ne 1) {
    throw 'Choose exactly one rate for each physical cadence pair'
}
if ($WorkerOff -and -not $Smoke -and $Rate[0] -eq 600) {
    throw 'The 600/s case requires worker fallback and re-entry'
}

function Confirm-Hash([string] $File, [string] $Hash) {
    if ((Get-FileHash -LiteralPath $File -Algorithm SHA256).Hash -ine $Hash) {
        throw "Unexpected SHA-256: $File"
    }
}
function Confirm-Manifest([string] $Directory, [string] $Manifest) {
    foreach ($line in (Get-Content -LiteralPath (Join-Path $PSScriptRoot $Manifest))) {
        $hash, $name = $line -split ' +', 2
        Confirm-Hash (Join-Path $Directory $name.TrimStart([char]'*')) $hash
    }
}

function Invoke-Trial([string] $Name, [string] $Arm, [int] $Cps, [int] $Seconds, [string] $Mode, [string] $Pacing = '') {
    $private = Join-Path $work $Name
    New-Item -ItemType Directory -Path $private | Out-Null
    $video = Join-Path $private 'sm90001.mp4'
    Copy-Item -LiteralPath $Clip -Destination $video
    $json = Join-Path $OutputDirectory "$Name.json"
    $start = [Diagnostics.ProcessStartInfo]::new()
    $start.FileName = Join-Path $bundle "$Arm.exe"
    $start.WorkingDirectory = $private
    $start.UseShellExecute = $false
    $start.RedirectStandardError = $true
    $start.RedirectStandardOutput = $true
    foreach ($key in @($start.Environment.Keys)) {
        if ($key -match '^(NICONEON_|NICONICO_|QT_|QSG_|QML|LIBGL_|GALLIUM_|MESA_|MPV_)') {
            $null = $start.Environment.Remove($key)
        }
    }
    $start.Environment['PATH'] = "$env:SystemRoot\System32;$env:SystemRoot"
    foreach ($key in @('TEMP','TMP','XDG_CONFIG_HOME','XDG_CACHE_HOME','XDG_DATA_HOME')) {
        $start.Environment[$key] = $private
    }
    $start.Environment['NICONEON_MOTION_AB_GUARD'] = 'memory-profile-v1'
    $start.Environment['NICONEON_MOTION_AB_PRIVATE'] = $private
    $start.Environment['NICONEON_MOTION_AB_RESULT'] = $json
    $start.Environment['NICONEON_MOTION_AB_MODE'] = $Mode
    $start.Environment['NICONEON_MOTION_AB_RATE'] = [string]$Cps
    $start.Environment['NICONEON_MOTION_AB_SECONDS'] = [string]$Seconds
    $start.Environment['NICONEON_AUTO_VIDEO_PATH'] = $video
    $start.Environment['NICONEON_AUTO_EXIT_MS'] = if ($Smoke -and -not $CapReplay) {'30000'} else {'68000'}
    $start.Environment['NICONEON_DANMAKU_WORKER'] = if ($WorkerOff) { 'off' } else { 'on' }
    if ($Cadence) { $start.Environment['NICONEON_MOTION_CADENCE'] = '1' }
    if ($Pacing) { $start.Environment['NICONEON_MOTION_OVERLAY_PACING'] = $Pacing }
    $start.Environment['NICONEON_MPV_AO'] = 'null'
    $start.Environment['QT_DISABLE_SHADER_DISK_CACHE'] = '1'
    $start.Environment['QML_DISK_CACHE'] = 'aot'
    $start.Environment['QT_SCALE_FACTOR'] = '1'
    $start.Environment['QT_HASH_SEED'] = '0'
    $start.Environment['QT_FORCE_STDERR_LOGGING'] = '1'
    $start.Environment['QSG_INFO'] = '1'
    if ($Smoke) { $start.Environment['QT_OPENGL'] = 'software' }

    $clock = [Diagnostics.Stopwatch]::StartNew()
    $child = [Diagnostics.Process]::Start($start)
    try {
        $stdout = $child.StandardOutput.ReadToEndAsync()
        $stderr = $child.StandardError.ReadToEndAsync()
        $finished = $child.WaitForExit($(if ($Smoke -and -not $CapReplay) {40000} else {80000}))
        if (-not $finished) {
            $child.Kill()
            $child.WaitForExit()
        }
        $clock.Stop()
        [IO.File]::WriteAllText((Join-Path $OutputDirectory "$Name.stdout.log"), $stdout.GetAwaiter().GetResult())
        [IO.File]::WriteAllText((Join-Path $OutputDirectory "$Name.stderr.log"), $stderr.GetAwaiter().GetResult())
        $launch = @{
            order = $Order; arm = $Arm; rate = $Cps; elapsed_ms = $clock.Elapsed.TotalMilliseconds
            outer_timeout = (-not $finished); process_exit = $child.ExitCode
            private_ini_count = @(Get-ChildItem -LiteralPath $private -Recurse -Filter '*.ini').Count
            private_db_count = @(Get-ChildItem -LiteralPath $private -Recurse -Filter '*.db').Count
        }
        if ($Pacing) {
            $launch.pacing_mode = $Pacing
            $launch.executable_sha256 = $baselineHash
        }
        $launch | ConvertTo-Json -Compress | Set-Content -LiteralPath (Join-Path $OutputDirectory "$Name.launch.json")
        if (-not $finished -or $child.ExitCode -ne 0 -or -not (Test-Path -LiteralPath $json)) {
            $lastStage = if (Test-Path -LiteralPath "$json.lifecycle.log") {
                Get-Content -LiteralPath "$json.lifecycle.log" -Tail 1
            } else { 'no lifecycle stage' }
            throw "$Name did not finish the playback trial ($lastStage)"
        }
        if ($launch.private_ini_count -lt 1 -or $launch.private_db_count -ne 0) {
            throw "$Name did not use the guarded INI frame fixture with memory DB"
        }
    } finally {
        $child.Dispose()
    }
}

$RuntimeArchive = (Resolve-Path -LiteralPath $RuntimeArchive).Path
$Clip = (Resolve-Path -LiteralPath $Clip).Path
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
if (Test-Path -LiteralPath $OutputDirectory) { throw 'Output directory already exists' }
Confirm-Hash $RuntimeArchive '2d618338dc2234b399932fb301949d31787eb7ae411557c82cd64c33805f1522'
Confirm-Hash $Clip '6515210c9021160ae19f65e3237d092bee684a9a9247b68f55a5a61965227af4'
Confirm-Manifest $PSScriptRoot 'SHA256SUMS'
New-Item -ItemType Directory -Path $OutputDirectory | Out-Null
$work = Join-Path ([IO.Path]::GetTempPath()) "niconeon-motion-ab-$([Guid]::NewGuid())"
New-Item -ItemType Directory -Path $work | Out-Null
try {
    Expand-Archive -LiteralPath $RuntimeArchive -DestinationPath (Join-Path $work 'outer')
    Expand-Archive -LiteralPath (Join-Path $work 'outer/niconeon-windows-x86_64-binaries.zip') -DestinationPath (Join-Path $work 'runtime')
    $bundle = Join-Path $work 'runtime/niconeon-windows-x86_64'
    Confirm-Manifest $bundle 'runtime-sha256.txt'
    $executables = @('baseline.exe')
    if (-not $OverlayPacing) { $executables += 'candidate.exe' }
    foreach ($executable in $executables) {
        Copy-Item -LiteralPath (Join-Path $PSScriptRoot $executable) -Destination $bundle
    }
    if ($OverlayPacing) {
        $baselineHash = (Get-FileHash -LiteralPath (Join-Path $bundle 'baseline.exe') -Algorithm SHA256).Hash.ToLowerInvariant()
    }
    $arms = if ($Order -eq 'AB') { @('baseline','candidate') } else { @('candidate','baseline') }
    $rates = if ($CapReplay) { @(0) } elseif ($Smoke) { @(100) } else { $Rate }
    $mode = if ($CapReplay -and $Smoke) { 'cap-replay-hosted' } elseif ($CapReplay) { 'cap-replay' } elseif ($Smoke) { 'hosted' } else { 'physical' }
    $failed = @()
    foreach ($cps in $rates) {
        $seconds = if ($CapReplay) { 0 } elseif ($Smoke) { 1 } elseif ($cps -eq 600) { 9 } else { 30 }
        if ($OverlayPacing) {
            $policies = if ($Order -eq 'AB') { @('immediate',$OverlayPacingMode) } else { @($OverlayPacingMode,'immediate') }
            foreach ($pacing in $policies) {
                try { Invoke-Trial "$Order-$cps-$pacing" baseline $cps $seconds $mode $pacing }
                catch { $failed += $_.Exception.Message }
            }
        } else {
            foreach ($arm in $arms) {
                try { Invoke-Trial "$Order-$cps-$arm" $arm $cps $seconds $mode }
                catch { $failed += $_.Exception.Message }
            }
        }
    }
    if ($failed.Count) { throw ($failed -join "`n") }
} finally {
    Remove-Item -LiteralPath $work -Recurse -Force
}
if (Test-Path -LiteralPath $work) { throw 'Private trial directory remains' }
