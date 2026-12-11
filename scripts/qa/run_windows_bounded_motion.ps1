param(
    [Parameter(Mandatory)] [string] $RuntimeArchive,
    [Parameter(Mandatory)] [string] $OutputDirectory
)
$ErrorActionPreference = 'Stop'

function Confirm-Hash([string] $File, [string] $Hash) {
    if ((Get-FileHash -LiteralPath $File -Algorithm SHA256).Hash -ine $Hash) {
        throw "Unexpected file hash: $File"
    }
}
function Confirm-Manifest([string] $Directory, [string] $Manifest) {
    foreach ($line in Get-Content -LiteralPath (Join-Path $PSScriptRoot $Manifest)) {
        $hash, $name = $line -split ' +', 2
        Confirm-Hash (Join-Path $Directory $name.TrimStart([char]'*')) $hash
    }
}

$RuntimeArchive = (Resolve-Path -LiteralPath $RuntimeArchive).Path
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
if (Test-Path -LiteralPath $OutputDirectory) { throw 'Output directory already exists' }
Confirm-Hash $RuntimeArchive '2d618338dc2234b399932fb301949d31787eb7ae411557c82cd64c33805f1522'
Confirm-Manifest $PSScriptRoot 'SHA256SUMS'
New-Item -ItemType Directory -Path $OutputDirectory | Out-Null
$work = Join-Path ([IO.Path]::GetTempPath()) "niconeon-motion-qa-$([Guid]::NewGuid())"
New-Item -ItemType Directory -Path $work | Out-Null
try {
    Expand-Archive -LiteralPath $RuntimeArchive -DestinationPath (Join-Path $work 'outer')
    Expand-Archive -LiteralPath (Join-Path $work 'outer/niconeon-windows-x86_64-binaries.zip') -DestinationPath (Join-Path $work 'runtime')
    $bundle = Join-Path $work 'runtime/niconeon-windows-x86_64'
    Confirm-Manifest $bundle 'runtime-sha256.txt'
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'Qt6Test.dll') -Destination $bundle
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'qoffscreen.dll') -Destination (Join-Path $bundle 'platforms/qoffscreen.dll')
    $failed = @()
    foreach ($name in @('danmaku_motion_queue_test', 'application_controller_test', 'danmaku_ng_drop_test')) {
        $exe = "$name.exe"
        Copy-Item -LiteralPath (Join-Path $PSScriptRoot $exe) -Destination $bundle
        $private = Join-Path $work $name
        New-Item -ItemType Directory -Path $private | Out-Null
        $start = [Diagnostics.ProcessStartInfo]::new()
        $start.FileName = Join-Path $bundle $exe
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
        $start.Environment['QT_QPA_PLATFORM'] = 'offscreen'
        $start.Environment['QT_QUICK_BACKEND'] = 'software'
        $start.Environment['QT_DISABLE_SHADER_DISK_CACHE'] = '1'
        $start.Environment['QML_DISK_CACHE'] = 'aot'
        foreach ($arg in @('-o', ((Join-Path $OutputDirectory "$name.xml") + ',junitxml'), '-o', '-,txt')) {
            $start.ArgumentList.Add($arg)
        }
        $child = [Diagnostics.Process]::Start($start)
        try {
            $stdout = $child.StandardOutput.ReadToEndAsync()
            $stderr = $child.StandardError.ReadToEndAsync()
            if (-not $child.WaitForExit(65000)) {
                $child.Kill()
                $child.WaitForExit()
                $failed += "$name timed out"
            } elseif ($child.ExitCode -ne 0) {
                $failed += "$name exited $($child.ExitCode)"
            }
            [IO.File]::WriteAllText((Join-Path $OutputDirectory "$name.stdout.log"), $stdout.GetAwaiter().GetResult())
            [IO.File]::WriteAllText((Join-Path $OutputDirectory "$name.stderr.log"), $stderr.GetAwaiter().GetResult())
        } finally {
            $child.Dispose()
        }
    }
    if ($failed.Count) { throw ($failed -join "`n") }
} finally {
    Remove-Item -LiteralPath $work -Recurse -Force
}
