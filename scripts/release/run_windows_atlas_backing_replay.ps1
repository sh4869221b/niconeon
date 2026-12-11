param(
    [Parameter(Mandatory)][string]$RuntimeDirectory,
    [Parameter(Mandatory)][string]$Replay,
    [Parameter(Mandatory)][string]$ResultDirectory,
    [switch]$DeltaFirst
)
$ErrorActionPreference = 'Stop'
$runtime = (Resolve-Path -LiteralPath $RuntimeDirectory).Path
$replayPath = (Resolve-Path -LiteralPath $Replay).Path
$result = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($ResultDirectory)
if (Test-Path -LiteralPath $result) { throw 'Choose a fresh output directory' }
$dlls = @{
    'Qt6Core.dll' = 'df38c27c5b866fa7601c9621a34fd0b446507c2b857060ab86e70fd5a84e7676'
    'libmpv-2.dll' = 'aac048168bca0c1b759eb079e27a117a944a6c4f460ae5e730705b5641b1db50'
}
foreach ($name in $dlls.Keys) {
    if ((Get-FileHash -LiteralPath (Join-Path $runtime $name) -Algorithm SHA256).Hash -ne $dlls[$name]) {
        throw "Unexpected runtime digest for $name"
    }
}
$runtimeReplay = Join-Path $runtime 'atlas_backing_replay.exe'
if (Test-Path -LiteralPath $runtimeReplay) { throw 'Use a fresh copy of the pinned runtime' }
Copy-Item -LiteralPath $replayPath -Destination $runtimeReplay
New-Item -ItemType Directory -Path $result | Out-Null
$failures = @()
try {
    [ordered]@{
        executable_sha256 = (Get-FileHash -LiteralPath $runtimeReplay -Algorithm SHA256).Hash.ToLowerInvariant()
        runtime_dll_sha256 = $dlls
        delta_first = $DeltaFirst.IsPresent
    } | ConvertTo-Json | Set-Content -Encoding utf8 -LiteralPath (Join-Path $result 'launch.json')
    foreach ($phase in @('pixels', 'timing')) {
        $order = if ($DeltaFirst) { @('delta-footprint', 'delta', 'full') } else { @('full', 'delta', 'delta-footprint') }
        foreach ($mode in $order) {
            $name = "$mode-$phase"
            $start = [System.Diagnostics.ProcessStartInfo]::new()
            $start.FileName = $runtimeReplay
            $start.WorkingDirectory = $runtime
            $start.UseShellExecute = $false
            $start.RedirectStandardOutput = $true
            $start.RedirectStandardError = $true
            $start.Environment['PATH'] = "$env:SystemRoot\System32;$env:SystemRoot"
            foreach ($variable in @('QT_PLUGIN_PATH', 'QT_QPA_PLATFORM_PLUGIN_PATH', 'QT_OPENGL', 'QT_OPENGL_DLL',
                'QT_QUICK_BACKEND', 'QSG_RHI_BACKEND', 'LIBGL_ALWAYS_SOFTWARE', 'GALLIUM_DRIVER', 'MESA_LOADER_DRIVER_OVERRIDE')) {
                $null = $start.Environment.Remove($variable)
            }
            $start.Environment['QT_QPA_PLATFORM'] = 'windows'
            $start.Environment['QT_SCALE_FACTOR'] = '1'
            $start.Environment['QT_FORCE_STDERR_LOGGING'] = '1'
            $start.Environment['QT_LOGGING_RULES'] = 'qt.qpa.gl=true;qt.scenegraph.general=true'
            $start.Environment['QT_HASH_SEED'] = '0'
            $start.ArgumentList.Add($mode)
            $start.ArgumentList.Add($phase)
            $start.ArgumentList.Add((Join-Path $result "$name.json"))
            $process = [System.Diagnostics.Process]::Start($start)
            try {
                $stdout = $process.StandardOutput.ReadToEndAsync()
                $stderr = $process.StandardError.ReadToEndAsync()
                if (-not $process.WaitForExit(90000)) {
                    $process.Kill()
                    $process.WaitForExit()
                    $failures += "$name timeout"
                } elseif ($process.ExitCode -ne 0) {
                    $failures += "$name exit $($process.ExitCode)"
                }
                $stdout.GetAwaiter().GetResult() | Set-Content -Encoding utf8 -LiteralPath (Join-Path $result "$name.stdout.log")
                $errors = $stderr.GetAwaiter().GetResult()
                $errors | Set-Content -Encoding utf8 -LiteralPath (Join-Path $result "$name.stderr.log")
                if ($process.ExitCode -ne 0) {
                    $errors -split '\r?\n' | Select-Object -Last 18 | Write-Host
                }
            } finally {
                $process.Dispose()
            }
        }
    }
    if ($failures.Count) { throw ($failures -join '; ') }
} finally {
    Remove-Item -LiteralPath $runtimeReplay
}
