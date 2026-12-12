param(
    [Parameter(Mandatory)] [string] $RuntimeArchive,
    [Parameter(Mandatory)] [string] $OutputDirectory,
    [ValidateSet('AB','BA')] [string] $Order = 'AB',
    [switch] $Smoke,
    [ValidateSet(0,4608,4609)] [int] $CapRows = 0,
    [switch] $Previous,
    [switch] $Manual
)
$ErrorActionPreference = 'Stop'
if ($Manual -and ($Smoke -or $CapRows)) { throw 'Manual mode requires a physical desktop and the sparse feed' }
$Clip = Join-Path $PSScriptRoot 'sm90001.mp4'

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

function Invoke-Trial([string] $Name, [string] $Arm, [int] $Cps, [int] $Seconds, [string] $Mode) {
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
    $start.Environment['NICONEON_AUTO_EXIT_MS'] = if ($Manual) {'180000'} else {'38000'}
    $start.Environment['NICONEON_DANMAKU_WORKER'] = 'on'
    $start.Environment['NICONEON_MPV_AO'] = if ($Smoke) {'null'} else {'wasapi'}
    $start.Environment['NICONEON_MOTION_AB_ROWS'] = [string]$CapRows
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
        $finished = $child.WaitForExit($(if ($Manual) {195000} else {48000}))
        if (-not $finished) {
            $child.Kill()
            $child.WaitForExit()
        }
        $clock.Stop()
        [IO.File]::WriteAllText((Join-Path $OutputDirectory "$Name.stdout.log"), $stdout.GetAwaiter().GetResult())
        [IO.File]::WriteAllText((Join-Path $OutputDirectory "$Name.stderr.log"), $stderr.GetAwaiter().GetResult())
        $launch = @{
            previous = [bool]$Previous; order = $Order; arm = $Arm; rate = $Cps; elapsed_ms = $clock.Elapsed.TotalMilliseconds
            outer_timeout = (-not $finished); process_exit = $child.ExitCode
            private_ini_count = @(Get-ChildItem -LiteralPath $private -Recurse -Filter '*.ini').Count
            private_db_count = @(Get-ChildItem -LiteralPath $private -Recurse -Filter '*.db').Count
        }
        $launch | ConvertTo-Json -Compress | Set-Content -LiteralPath (Join-Path $OutputDirectory "$Name.launch.json")
        if (-not $finished -or $child.ExitCode -ne 0 -or -not (Test-Path -LiteralPath $json)) {
            $lastStage = if (Test-Path -LiteralPath "$json.lifecycle.log") {
                Get-Content -LiteralPath "$json.lifecycle.log" -Tail 1
            } else { 'no lifecycle stage' }
            throw "$Name did not finish the playback trial ($lastStage)"
        }
        if (-not $Smoke) {
            $report = Get-Content -Raw -LiteralPath $json | ConvertFrom-Json
            $identity = "$($report.vendor) $($report.renderer)"
            if ($report.hosted -or $identity -match 'llvmpipe|softpipe|swiftshader|basic render|gdi generic|software|warp|virtualbox|vmware' -or $identity -notmatch 'AMD|ATI Technologies|Radeon|Intel|NVIDIA' -or $report.audio -ne 'wasapi') {
                throw "$Name has no eligible physical GPU/WASAPI path: $identity / $($report.audio)"
            }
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
Confirm-Hash $RuntimeArchive '98c4769418822036ace740e22b3354fa0dc4f4c31b84d2f7068bc976cd8bac43'
Confirm-Manifest $PSScriptRoot 'SHA256SUMS'
New-Item -ItemType Directory -Path $OutputDirectory | Out-Null
$work = Join-Path ([IO.Path]::GetTempPath()) "niconeon-motion-ab-$([Guid]::NewGuid())"
New-Item -ItemType Directory -Path $work | Out-Null
try {
    Expand-Archive -LiteralPath $RuntimeArchive -DestinationPath (Join-Path $work 'outer')
    Expand-Archive -LiteralPath (Join-Path $work 'outer/niconeon-windows-x86_64-binaries.zip') -DestinationPath (Join-Path $work 'runtime')
    $bundle = Join-Path $work 'runtime/niconeon-windows-x86_64'
    Confirm-Manifest $bundle 'runtime-sha256.txt'
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'baseline.exe') -Destination $bundle
    $binary = if ($Previous) {'previous.exe'} else {'candidate.exe'}
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot $binary) -Destination (Join-Path $bundle 'candidate.exe')
    $arms = if ($Order -eq 'AB') { @('baseline','candidate') } else { @('candidate','baseline') }
    $mode = if ($Manual) {'manual'} elseif ($CapRows -and $Smoke) {'cap-replay-hosted'} elseif ($CapRows) {'cap-replay'} elseif ($Smoke) {'hosted'} else { throw 'Select -CapRows 4608 or 4609 for physical performance trials' }
    $cps = if ($CapRows) {0} else {100}
    $seconds = if ($CapRows) {0} elseif ($Manual) {8} else {1}
    $failed = @()
    foreach ($arm in $arms) {
        Write-Host "$Order $arm ($mode, cap rows $CapRows)"
        try { Invoke-Trial "$Order-$CapRows-$arm" $arm $cps $seconds $mode }
        catch { $failed += $_.Exception.Message }
    }
    if ($failed.Count) { throw ($failed -join "`n") }
} finally {
    Remove-Item -LiteralPath $work -Recurse -Force
}
if (Test-Path -LiteralPath $work) { throw 'Private trial directory remains' }
