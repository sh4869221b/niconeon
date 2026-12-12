param(
    [Parameter(Mandatory)] [string] $RuntimeArchive,
    [switch] $SoftwareOpenGL
)
$ErrorActionPreference = 'Stop'
$runtimeSha256 = '98c4769418822036ace740e22b3354fa0dc4f4c31b84d2f7068bc976cd8bac43'
if ((Get-FileHash -LiteralPath $RuntimeArchive).Hash -ine $runtimeSha256) { throw 'Runtime archive hash mismatch' }

function Confirm-Manifest([string] $Directory, [string] $Manifest) {
    foreach ($line in (Get-Content -LiteralPath (Join-Path $PSScriptRoot $Manifest))) {
        $hash, $relative = $line -split ' +', 2
        $path = Join-Path $Directory $relative.TrimStart([char]'*')
        if ((Get-FileHash -LiteralPath $path).Hash -ine $hash) { throw "File hash mismatch: $relative" }
    }
}

function Invoke-Test([string] $Bundle, [string] $Temp, [string] $Name, [string] $Backend, [string] $Fixture = 'firstInk') {
    $start = [Diagnostics.ProcessStartInfo]::new()
    $start.FileName = Join-Path $Bundle "$Name.exe"
    $start.WorkingDirectory = $Temp
    $start.UseShellExecute = $false
    foreach ($envKey in @($start.Environment.Keys)) {
        if ($envKey -match '^(NICONEON_|NICONICO_|QT_|QSG_|QML|LIBGL_|GALLIUM_|MESA_)') {
            $null = $start.Environment.Remove($envKey)
        }
    }
    $start.Environment['PATH'] = "$env:SystemRoot\System32;$env:SystemRoot"
    $start.Environment['TEMP'] = $Temp
    $start.Environment['TMP'] = $Temp
    $start.Environment['QML_DISK_CACHE'] = 'aot'
    $start.Environment['QT_DISABLE_SHADER_DISK_CACHE'] = '1'
    $start.Environment['QT_FORCE_STDERR_LOGGING'] = '1'
    $start.Environment['QT_SCALE_FACTOR'] = '1'
    $start.Environment['QT_HASH_SEED'] = '0'
    $start.Environment['NICONEON_QA_RASTER'] = $Backend
    $start.Environment['QSG_RHI_DISABLE_SHADER_DISK_CACHE'] = '1'
    if ($Backend -eq 'CPU') {
        $start.Environment['QT_QPA_PLATFORM'] = 'offscreen'
        $start.Environment['QT_QUICK_BACKEND'] = 'software'
    } else {
        $start.Environment['NICONEON_REQUIRE_OPENGL'] = '1'
        $start.Environment['QSG_INFO'] = '1'
        if ($SoftwareOpenGL) { $start.Environment['QT_OPENGL'] = 'software' }
    }
    if ($Backend -ne 'CPU') {
        $start.Environment['QSG_RHI_BACKEND'] = 'opengl'
        $start.ArgumentList.Add($Fixture)
    }
    $prefix = if ($Fixture -eq 'windowInk') { 'timeline-' } else { '' }
    $junit = Join-Path $results "$prefix$Backend.xml"
    $log = Join-Path $results "$prefix$Backend.log"
    foreach ($arg in @('-o', "$log,txt", '-o', "$junit,junitxml")) { $start.ArgumentList.Add($arg) }
    $child = [Diagnostics.Process]::Start($start)
    try {
        if (-not $child.WaitForExit(90000)) { $child.Kill(); $child.WaitForExit(); throw "$Name timed out" }
        if (Test-Path $log) { Get-Content -LiteralPath $log | Where-Object { $_ -match 'FAIL!|SKIP|Totals:|raster_slice comments' } }
        if ($child.ExitCode -ne 0) { throw "$Name exited with $($child.ExitCode)" }
        [xml]$report = Get-Content -LiteralPath $junit -Raw
        if ([int]$report.testsuite.tests -lt 3 -or $report.testsuite.failures -ne '0' -or
            $report.testsuite.errors -ne '0' -or $report.testsuite.skipped -ne '0') {
            throw "$Name reported a failure, error, or skipped case"
        }
        $cases = @($report.testsuite.testcase | ForEach-Object { $_.name })
        $required = if ($Backend -eq 'CPU') {
            @('inFlightExitAndRebind','failedImageCanRetry','multipleExitsAndRebind','stopDoesNotWaitForPaint',
              'previewOnlyOnAdmission','previewByteLimitAndPriority','previewInvalidation(seek)',
              'interruptedPreviewStillDispatches','rebindBetweenHitAndMiss','rebindDuringPreview',
              'boundedBurstPreservesIdsAndPixels','restartsGeneration(seek-retains-key)',
              'restartsGeneration(source-new-ids)','restartsGeneration(dpr-new-ids)')
        } elseif ($Fixture -eq 'windowInk') {
            @('windowInk(known-1-0)','windowInk(off-2-0)','windowInk(beyond-3-3)','windowInk(late-3-3)')
        } else {
            @('firstInk(ready-0-0-0)', 'firstInk(held-0-1-0)', 'firstInk(free-0-1-7)', 'firstInk(free-16-0-7)')
        }
        foreach ($fixture in $required) {
            if ($fixture -notin $cases) { throw "Missing rehydration fixture: $fixture" }
        }
    } finally {
        $child.Dispose()
    }
}

Confirm-Manifest $PSScriptRoot 'SHA256SUMS'
$results = Join-Path $PSScriptRoot "observations-$([Guid]::NewGuid())"
New-Item -ItemType Directory -Path $results | Out-Null
Write-Host "Observations: $results"
$work = Join-Path ([IO.Path]::GetTempPath()) "nicon-node-rehydration-$([Guid]::NewGuid())"
New-Item -ItemType Directory -Path $work | Out-Null
try {
    Expand-Archive -LiteralPath $RuntimeArchive -DestinationPath (Join-Path $work 'outer')
    $inner = Join-Path $work 'outer/niconeon-windows-x86_64-binaries.zip'
    Expand-Archive -LiteralPath $inner -DestinationPath (Join-Path $work 'runtime')
    $bundle = Join-Path $work 'runtime/niconeon-windows-x86_64'
    Confirm-Manifest $bundle 'runtime-sha256.txt'
    foreach ($file in @('gui.exe','worker.exe','danmaku_raster_slice_test.exe','Qt6Test.dll')) {
        Copy-Item -LiteralPath (Join-Path $PSScriptRoot $file) -Destination $bundle
    }
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'platforms/qoffscreen.dll') -Destination (Join-Path $bundle 'platforms')
    Invoke-Test $bundle $work 'danmaku_raster_slice_test' 'CPU'
    $problems = @()
    foreach ($arm in @('gui','worker')) {
        try { Invoke-Test $bundle $work $arm $arm }
        catch { $problems += $_.Exception.Message }
    }
    foreach ($arm in @('gui','worker')) {
        try { Invoke-Test $bundle $work $arm $arm 'windowInk' }
        catch { $problems += $_.Exception.Message }
    }
    if ($problems.Count) { throw ($problems -join ', ') }
    Write-Host 'Collected both arms. Analyze timeline logs via window.py and the unchanged cold oracle via check.py.'
} finally {
    if ([IO.Path]::GetDirectoryName([IO.Path]::GetFullPath($work)) -ne [IO.Path]::GetFullPath([IO.Path]::GetTempPath()).TrimEnd('\') -or
        ((Get-Item -Force -LiteralPath $work).Attributes -band [IO.FileAttributes]::ReparsePoint) -or
        (Get-ChildItem -Force -Recurse -LiteralPath $work -Attributes ReparsePoint)) { throw 'Unexpected temporary root' }
    Remove-Item -LiteralPath $work -Force -Recurse
}
