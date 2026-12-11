param(
    [Parameter(Mandatory)] [string] $OutputDirectory,
    [string] $Python = 'python'
)
$ErrorActionPreference = 'Stop'
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
if (Test-Path -LiteralPath $OutputDirectory) { throw 'Use a new output directory' }
foreach ($line in (Get-Content -LiteralPath (Join-Path $PSScriptRoot 'SHA256SUMS'))) {
    $expected, $name = $line -split ' +', 2
    $inputFile = Join-Path $PSScriptRoot $name.TrimStart([char]'*')
    if ((Get-FileHash -LiteralPath $inputFile -Algorithm SHA256).Hash -ine $expected) {
        throw "Hash mismatch: $name"
    }
}
$work = Join-Path ([IO.Path]::GetTempPath()) "niconeon-reference-loopback-$([Guid]::NewGuid())"
$null = New-Item -ItemType Directory -Path $work, $OutputDirectory
try {
    $start = [Diagnostics.ProcessStartInfo]::new()
    $start.FileName = Join-Path $PSScriptRoot 'capture-reference.exe'
    $start.WorkingDirectory = $work
    $start.UseShellExecute = $false
    $start.CreateNoWindow = $true
    $start.RedirectStandardOutput = $true
    $start.RedirectStandardError = $true
    $start.Environment['PATH'] = "$env:SystemRoot\System32;$env:SystemRoot"
    $start.Environment['TEMP'] = $work
    $start.Environment['TMP'] = $work
    $start.Environment['NICONEON_AUDIO_QA_GUARD'] = 'synthetic-process-loopback-reference'
    $start.Environment['NICONEON_AUDIO_QA_PRIVATE'] = $work
    $capture = [Diagnostics.Process]::Start($start)
    try {
        $stdout = $capture.StandardOutput.ReadToEndAsync()
        $stderr = $capture.StandardError.ReadToEndAsync()
        $finished = $capture.WaitForExit(36000)
        if (-not $finished) {
            # The private kill-on-close job contains only the harness children.
            $capture.Kill()
            $capture.WaitForExit()
        }
        [IO.File]::WriteAllText((Join-Path $OutputDirectory 'capture.stdout.log'), $stdout.GetAwaiter().GetResult())
        [IO.File]::WriteAllText((Join-Path $OutputDirectory 'capture.stderr.log'), $stderr.GetAwaiter().GetResult())
        $captureExit = $capture.ExitCode
    } finally {
        $capture.Dispose()
    }
    foreach ($name in @('reference-render.log','capture.json','packets.csv','bins.csv','job-events.csv','job-events-summary.json')) {
        $file = Join-Path $work $name
        if (Test-Path -LiteralPath $file) { Copy-Item -LiteralPath $file -Destination $OutputDirectory }
    }
    @{capture_exit=$captureExit; watchdog=(-not $finished); windows_build=[Environment]::OSVersion.Version.Build} |
        ConvertTo-Json -Compress | Set-Content -LiteralPath (Join-Path $OutputDirectory 'launch.json')
    $json = & $Python (Join-Path $PSScriptRoot 'inspect_reference.py') $OutputDirectory
    if ($LASTEXITCODE -ne 0) { throw 'Could not inspect the reference observations' }
    $json | Set-Content -LiteralPath (Join-Path $OutputDirectory 'summary.json')
    $json
    $report = $json | ConvertFrom-Json
    if (-not $finished -or $captureExit -ne 0 -or -not $report.reference_renderer_receipt_matches -or
        -not $report.reference_content_observed -or -not $report.os_qpc_checked -or -not $report.single_test_process_completed) {
        throw 'Reference observation did not finish with confirmed synthetic output, scoped capture and valid packet timing'
    }
} finally {
    Remove-Item -LiteralPath $work -Recurse -Force
}
if (Test-Path -LiteralPath $work) { throw 'Private reference work directory remains' }
