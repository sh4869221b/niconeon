param(
    [Parameter(Mandatory)] [string] $RuntimeArchive,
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
    foreach ($line in (Get-Content -LiteralPath (Join-Path $PSScriptRoot $Manifest))) {
        $digest, $name = $line -split ' +', 2
        Confirm-Hash (Join-Path $Directory $name.TrimStart([char]'*')) $digest
    }
}

function Invoke-Fixture([string] $Kind) {
    $private = Join-Path $work $Kind
    $temp = Join-Path $private 'temp'
    $result = Join-Path $OutputDirectory $Kind
    $null = New-Item -ItemType Directory -Path $private, $temp, $result
    $clip = Join-Path $private "fixture-$Kind.avi"
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot "fixture-$Kind.avi") -Destination $clip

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
        foreach ($file in @('capture.json', 'packets.csv', 'bins.csv', 'playback.log', 'audio-init.log')) {
            $receipt = Join-Path $private $file
            if (Test-Path -LiteralPath $receipt) { Copy-Item -LiteralPath $receipt -Destination $result }
        }
        $iniCount = @(Get-ChildItem -LiteralPath $private -Recurse -Filter '*.ini').Count
        $dbCount = @(Get-ChildItem -LiteralPath $private -Recurse -Filter '*.db').Count
        @{
            capture_exit = $capture.ExitCode; watchdog = (-not $finished); private_ini_count = $iniCount
            private_db_count = $dbCount; fixture_sha256 = (Get-FileHash -LiteralPath $clip -Algorithm SHA256).Hash
        } | ConvertTo-Json -Compress | Set-Content -LiteralPath (Join-Path $result 'launch.json')
        if (-not $finished -or $capture.ExitCode -ne 0) {
            $failure = Get-Content -LiteralPath (Join-Path $result 'capture.stderr.log') -Raw
            throw "$Kind capture did not qualify (exit $($capture.ExitCode), watchdog $(-not $finished)): $failure"
        }
        if ($dbCount -ne 0) { throw "$Kind unexpectedly persisted a database" }
        & $Python (Join-Path $PSScriptRoot 'analyze.py') $Kind $result | Tee-Object -FilePath (Join-Path $result 'summary.json')
        if ($LASTEXITCODE -ne 0) { throw "$Kind signal or continuity gate failed" }
    } finally {
        $capture.Dispose()
    }
}

$RuntimeArchive = (Resolve-Path -LiteralPath $RuntimeArchive).Path
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
if (Test-Path -LiteralPath $OutputDirectory) { throw 'Use a new output directory' }
Confirm-Hash $RuntimeArchive '2d618338dc2234b399932fb301949d31787eb7ae411557c82cd64c33805f1522'
Confirm-Manifest $PSScriptRoot 'SHA256SUMS'
$null = New-Item -ItemType Directory -Path $OutputDirectory
$work = Join-Path ([IO.Path]::GetTempPath()) "niconeon-process-loopback-$([Guid]::NewGuid())"
$null = New-Item -ItemType Directory -Path $work
try {
    Expand-Archive -LiteralPath $RuntimeArchive -DestinationPath (Join-Path $work 'outer')
    Expand-Archive -LiteralPath (Join-Path $work 'outer/niconeon-windows-x86_64-binaries.zip') -DestinationPath (Join-Path $work 'runtime')
    $bundle = Join-Path $work 'runtime/niconeon-windows-x86_64'
    Confirm-Manifest $bundle 'runtime-sha256.txt'
    foreach ($binary in @('capture-process-tree.exe', 'niconeon-audio-qa.exe')) {
        Copy-Item -LiteralPath (Join-Path $PSScriptRoot $binary) -Destination $bundle
    }
    $failures = @()
    foreach ($kind in @('continuous', 'gap')) {
        try { Invoke-Fixture $kind }
        catch { $failures += $_.Exception.Message }
    }
    if ($failures.Count) { throw ($failures -join "`n") }
} finally {
    Remove-Item -LiteralPath $work -Recurse -Force
}
if (Test-Path -LiteralPath $work) { throw 'Private work directory remains' }
