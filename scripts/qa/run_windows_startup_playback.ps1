param(
    [Parameter(Mandatory)] [string] $RuntimeArchive,
    [Parameter(Mandatory)] [string] $Clip,
    [Parameter(Mandatory)] [string] $OutputDirectory,
    [ValidateSet('AB', 'BA')] [string] $Order = 'AB',
    [switch] $Smoke
)
$ErrorActionPreference = 'Stop'

function Confirm-Hash([string] $File, [string] $Hash) {
    if ((Get-FileHash -LiteralPath $File -Algorithm SHA256).Hash -ine $Hash) {
        throw "Unexpected file hash: $File"
    }
}

function Confirm-Manifest([string] $Directory, [string] $Manifest) {
    foreach ($line in (Get-Content -LiteralPath (Join-Path $PSScriptRoot $Manifest))) {
        $hash, $relative = $line -split ' +', 2
        Confirm-Hash (Join-Path $Directory $relative.TrimStart([char]'*')) $hash
    }
}

function Invoke-Playback([string] $Work, [string] $Bin, [string] $Arm, [string] $Strategy, [string] $Case) {
    $name = "$Arm-$Strategy-$Case"
    $private = Join-Path $Work $name
    New-Item -ItemType Directory -Path $private | Out-Null
    $start = [Diagnostics.ProcessStartInfo]::new()
    $start.FileName = Join-Path $Bin "$Arm.exe"
    $start.WorkingDirectory = $private
    $start.UseShellExecute = $false
    $start.RedirectStandardError = $true
    $start.RedirectStandardOutput = $true
    foreach ($key in @($start.Environment.Keys)) {
        if ($key -match '^(NICONEON_|NICONICO_|QT_|QSG_|QML|LIBGL_|GALLIUM_|MESA_|MPV_)' -or $key -eq 'NICONICO_COOKIE') {
            $null = $start.Environment.Remove($key)
        }
    }
    $start.Environment['PATH'] = "$env:SystemRoot\System32;$env:SystemRoot"
    foreach ($key in @('TEMP','TMP','XDG_CONFIG_HOME','XDG_CACHE_HOME','XDG_DATA_HOME')) {
        $start.Environment[$key] = $private
    }
    $start.Environment['NICONEON_STARTUP_PLAYBACK_QA'] = 'isolated-v1'
    $start.Environment['QT_DISABLE_SHADER_DISK_CACHE'] = '1'
    $start.Environment['QML_DISK_CACHE'] = 'aot'
    $start.Environment['QT_FORCE_STDERR_LOGGING'] = '1'
    $start.Environment['QT_SCALE_FACTOR'] = '1'
    $start.Environment['QT_HASH_SEED'] = '0'
    $start.Environment['QSG_INFO'] = '1'
    $start.Environment['NICONEON_MPV_AO'] = 'wasapi'
    if ($Smoke) {
        $start.Environment['QT_OPENGL'] = 'software'
        $start.Environment['NICONEON_MPV_AO'] = 'null'
        $start.ArgumentList.Add('--smoke')
    }
    $json = Join-Path $OutputDirectory "$name.json"
    foreach ($arg in @('--clip', $Clip, '--output', $json, '--case', $Case, '--strategy', $Strategy)) {
        $start.ArgumentList.Add($arg)
    }
    $child = [Diagnostics.Process]::Start($start)
    try {
        $stderr = $child.StandardError.ReadToEndAsync()
        $stdout = $child.StandardOutput.ReadToEndAsync()
        if (-not $child.WaitForExit(40000)) {
            $child.Kill()
            $child.WaitForExit()
            throw "$name watchdog elapsed"
        }
        [IO.File]::WriteAllText((Join-Path $OutputDirectory "$name.stderr.log"), $stderr.GetAwaiter().GetResult())
        [IO.File]::WriteAllText((Join-Path $OutputDirectory "$name.stdout.log"), $stdout.GetAwaiter().GetResult())
        if ($child.ExitCode -ne 0) { throw "$name exited $($child.ExitCode)" }
        $record = Get-Content -LiteralPath $json -Raw | ConvertFrom-Json
        if (-not $record.profile_guard_ok -or -not $record.first_video_swap_us -or $record.trace_overflow) {
            throw "$name incomplete trace"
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
$work = Join-Path ([IO.Path]::GetTempPath()) "nicon-startup-playback-$([Guid]::NewGuid())"
New-Item -ItemType Directory -Path $work | Out-Null
try {
    Expand-Archive -LiteralPath $RuntimeArchive -DestinationPath (Join-Path $work 'outer')
    Expand-Archive -LiteralPath (Join-Path $work 'outer/niconeon-windows-x86_64-binaries.zip') -DestinationPath (Join-Path $work 'runtime')
    $bundle = Join-Path $work 'runtime/niconeon-windows-x86_64'
    Confirm-Manifest $bundle 'runtime-sha256.txt'
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'baseline.exe'), (Join-Path $PSScriptRoot 'candidate.exe') -Destination $bundle
    $cases = if ($Smoke) { @('none', 'zero') } else { @('none', 'zero', 'dense') }
    $arms = if ($Order -eq 'AB') { @('baseline:ordinary', 'candidate:ordinary', 'candidate:prepare') }
            else { @('candidate:prepare', 'candidate:ordinary', 'baseline:ordinary') }
    $failures = @()
    foreach ($case in $cases) {
        foreach ($entry in $arms) {
            $arm, $strategy = $entry -split ':'
            try { Invoke-Playback $work $bundle $arm $strategy $case }
            catch { $failures += "$entry/$case $($_.Exception.Message)" }
        }
    }
    if ($failures.Count) { throw ($failures -join "`n") }
} finally {
    Remove-Item -LiteralPath $work -Recurse -Force
}
