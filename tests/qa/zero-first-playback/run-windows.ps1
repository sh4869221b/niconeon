param(
    [Parameter(Mandatory)] [string] $RuntimeArchive,
    [Parameter(Mandatory)] [string] $Clip,
    [Parameter(Mandatory)] [string] $OutputDirectory,
    [ValidateRange(1, 10)] [int] $Repeats = 3,
    [switch] $SoftwareOpenGL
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

function Invoke-Arm([string] $Workspace, [string] $Bundle, [string] $Arm, [int] $Repeat) {
    $name = "$Repeat-$Arm"
    $private = Join-Path $Workspace $name
    New-Item -ItemType Directory -Path $private | Out-Null
    $start = [Diagnostics.ProcessStartInfo]::new()
    $start.FileName = Join-Path $Bundle "$Arm.exe"
    $start.WorkingDirectory = $private
    $start.UseShellExecute = $false
    $start.RedirectStandardOutput = $true
    $start.RedirectStandardError = $true
    foreach ($key in @($start.Environment.Keys)) {
        if ($key -match '^(NICONEON_|NICONICO_|QT_|QSG_|QML|LIBGL_|GALLIUM_|MESA_|MPV_)') {
            $null = $start.Environment.Remove($key)
        }
    }
    $start.Environment['PATH'] = "$env:SystemRoot\System32;$env:SystemRoot"
    foreach ($key in @('TEMP','TMP','XDG_CONFIG_HOME','XDG_CACHE_HOME','XDG_DATA_HOME')) {
        $start.Environment[$key] = $private
    }
    $start.Environment['NICONEON_ZERO_QA_CLIP'] = $Clip
    $start.Environment['QT_DISABLE_SHADER_DISK_CACHE'] = '1'
    $start.Environment['QML_DISK_CACHE'] = 'aot'
    $start.Environment['QT_FORCE_STDERR_LOGGING'] = '1'
    $start.Environment['QT_SCALE_FACTOR'] = '1'
    $start.Environment['QSG_INFO'] = '1'
    if ($SoftwareOpenGL) {
        $start.Environment['QT_OPENGL'] = 'software'
    }
    $log = Join-Path $OutputDirectory "$name.log"
    $junit = Join-Path $OutputDirectory "$name.xml"
    foreach ($arg in @('-o', "$log,txt", '-o', "$junit,junitxml")) {
        $start.ArgumentList.Add($arg)
    }
    $child = [Diagnostics.Process]::Start($start)
    try {
        $stdout = $child.StandardOutput.ReadToEndAsync()
        $stderr = $child.StandardError.ReadToEndAsync()
        if (-not $child.WaitForExit(65000)) {
            $child.Kill()
            $child.WaitForExit()
            throw "$name exceeded its watchdog"
        }
        [IO.File]::WriteAllText((Join-Path $OutputDirectory "$name.stdout.log"), $stdout.GetAwaiter().GetResult())
        [IO.File]::WriteAllText((Join-Path $OutputDirectory "$name.stderr.log"), $stderr.GetAwaiter().GetResult())
        $lines = @(Get-Content -LiteralPath $log)
        $failures = @($lines | Where-Object { $_ -match '^FAIL!' })
        $skips = @($lines | Where-Object { $_ -match '^SKIP' })
        $seekProofs = @($lines | Where-Object { $_ -match 'paused zero seek: empty source, snapshot and atlas GL' })
        if ($skips.Count -ne 0 -or $seekProofs.Count -ne 4) {
            throw "$name incomplete pause/seek coverage"
        }

        if ($Arm -eq 'baseline') {
            $correctFailures = @($failures | Where-Object {
                $_ -match '::firstAdvance\(preloaded-(single|dense)\).*opening IDs did not reach delivery, activation and GL submission'
            })
            if ($child.ExitCode -ne 2 -or $failures.Count -ne 2 -or $correctFailures.Count -ne 2) {
                throw "$name did not reproduce exactly the two preloaded failures; exit $($child.ExitCode)"
            }
        } elseif ($child.ExitCode -ne 0 -or $failures.Count -ne 0) {
            throw "$name exited $($child.ExitCode)"
        }
        $lines | Where-Object { $_ -match 'startup stage|paused zero seek|^FAIL!|^Totals:' }
    } finally {
        $child.Dispose()
    }
    if (@(Get-ChildItem -LiteralPath $private -Force).Count -ne 0) {
        throw "$name left files in its private process directory"
    }
}

$RuntimeArchive = (Resolve-Path -LiteralPath $RuntimeArchive).Path
$Clip = (Resolve-Path -LiteralPath $Clip).Path
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
if (Test-Path -LiteralPath $OutputDirectory) { throw 'Output directory already exists' }
Confirm-Hash $RuntimeArchive '2d618338dc2234b399932fb301949d31787eb7ae411557c82cd64c33805f1522'
Confirm-Hash $Clip '6515210c9021160ae19f65e3237d092bee684a9a9247b68f55a5a61965227af4'
if ((Split-Path -Leaf $Clip) -ne 'sm90001.mp4') { throw 'The fixture must be named sm90001.mp4' }
Confirm-Manifest $PSScriptRoot 'SHA256SUMS'
New-Item -ItemType Directory -Path $OutputDirectory | Out-Null
$workspace = Join-Path ([IO.Path]::GetTempPath()) "niconeon-zero-qa-$([Guid]::NewGuid())"
New-Item -ItemType Directory -Path $workspace | Out-Null
try {
    Expand-Archive -LiteralPath $RuntimeArchive -DestinationPath (Join-Path $workspace 'outer')
    Expand-Archive -LiteralPath (Join-Path $workspace 'outer/niconeon-windows-x86_64-binaries.zip') -DestinationPath (Join-Path $workspace 'runtime')
    $bundle = Join-Path $workspace 'runtime/niconeon-windows-x86_64'
    Confirm-Manifest $bundle 'runtime-sha256.txt'
    $qaFiles = @('baseline.exe', 'candidate.exe', 'Qt6Test.dll') | ForEach-Object { Join-Path $PSScriptRoot $_ }
    Copy-Item -LiteralPath $qaFiles -Destination $bundle
    $failures = @()
    foreach ($repeat in 1..$Repeats) {
        $arms = if ($repeat % 2) { @('baseline', 'candidate') } else { @('candidate', 'baseline') }
        foreach ($arm in $arms) {
            try { Invoke-Arm $workspace $bundle $arm $repeat }
            catch { $failures += "$repeat/$arm $($_.Exception.Message)" }
        }
    }
    if ($failures.Count) { throw ($failures -join "`n") }
} finally {
    Remove-Item -LiteralPath $workspace -Recurse -Force
}
