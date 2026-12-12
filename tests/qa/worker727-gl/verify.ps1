param(
    [Parameter(Mandatory)] [string] $RuntimeArchive,
    [switch] $SoftwareOpenGL
)
$ErrorActionPreference = 'Stop'
$runtimeSha256 = '2d618338dc2234b399932fb301949d31787eb7ae411557c82cd64c33805f1522'
if ((Get-FileHash -LiteralPath $RuntimeArchive).Hash -ine $runtimeSha256) { throw 'Runtime archive hash mismatch' }

function Confirm-Manifest([string] $Directory, [string] $Manifest) {
    foreach ($line in (Get-Content -LiteralPath (Join-Path $PSScriptRoot $Manifest))) {
        $hash, $relative = $line -split ' +', 2
        $path = Join-Path $Directory $relative.TrimStart([char]'*')
        if ((Get-FileHash -LiteralPath $path).Hash -ine $hash) { throw "File hash mismatch: $relative" }
    }
}

function Invoke-Test([string] $Bundle, [string] $Temp, [string] $Name, [string] $Backend) {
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
    $junit = Join-Path $PSScriptRoot "$Name-$Backend.xml"
    $log = Join-Path $PSScriptRoot "$Name-$Backend.log"
    foreach ($arg in @('-o', "$log,txt", '-o', "$junit,junitxml")) { $start.ArgumentList.Add($arg) }
    $child = [Diagnostics.Process]::Start($start)
    try {
        if (-not $child.WaitForExit(90000)) { $child.Kill(); $child.WaitForExit(); throw "$Name timed out" }
        if (Test-Path $log) { Get-Content -LiteralPath $log | Where-Object { $_ -notmatch 'BACKLOG_JSON' } }
        if ($child.ExitCode -ne 0) { throw "$Name exited with $($child.ExitCode)" }
        [xml]$report = Get-Content -LiteralPath $junit -Raw
        if ([int]$report.testsuite.tests -lt 3 -or $report.testsuite.failures -ne '0' -or
            $report.testsuite.errors -ne '0' -or $report.testsuite.skipped -ne '0') {
            throw "$Name reported a failure, error, or skipped case"
        }
        $cases = @($report.testsuite.testcase | ForEach-Object { $_.name })
        $required = if ($Backend -eq 'CPU') {
            @('inFlightExitAndRebind','failedImageCanRetry','multipleExitsAndRebind','stopDoesNotWaitForPaint')
        } else {
            @('recreatedNodeRestoresActivePixels', 'rebindingControllerClearsRetainedPixels',
              'repackedSpritesMatchFrameImage(default worker)','repackedSpritesMatchFrameImage(no worker)')
        }
        foreach ($fixture in $required) {
            if ($fixture -notin $cases) { throw "Missing rehydration fixture: $fixture" }
        }
    } finally {
        $child.Dispose()
    }
}

Confirm-Manifest $PSScriptRoot 'SHA256SUMS'
$work = Join-Path ([IO.Path]::GetTempPath()) "nicon-node-rehydration-$([Guid]::NewGuid())"
New-Item -ItemType Directory -Path $work | Out-Null
try {
    Expand-Archive -LiteralPath $RuntimeArchive -DestinationPath (Join-Path $work 'outer')
    $inner = Join-Path $work 'outer/niconeon-windows-x86_64-binaries.zip'
    Expand-Archive -LiteralPath $inner -DestinationPath (Join-Path $work 'runtime')
    $bundle = Join-Path $work 'runtime/niconeon-windows-x86_64'
    Confirm-Manifest $bundle 'runtime-sha256.txt'
    Copy-Item -Path (Join-Path $PSScriptRoot '*.exe'), (Join-Path $PSScriptRoot 'Qt6Test.dll') -Destination $bundle
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'platforms/qoffscreen.dll') -Destination (Join-Path $bundle 'platforms')
    Invoke-Test $bundle $work 'danmaku_raster_slice_test' 'CPU'
    $baseline = @()
    foreach ($arm in @('gui','worker')) {
        Invoke-Test $bundle $work 'rendernode_alignment_e2e' $arm
        $path = Join-Path $PSScriptRoot "rendernode_alignment_e2e-$arm.log"
        $hashes = @(Get-Content $path | ForEach-Object {
            if ($_ -match 'READY_GL_SHA ([a-f0-9]{64})') { $Matches[1] }
            if ($_ -match 'before_sha256=\s+([a-f0-9]{64})') { $Matches[1] }
        })
        if ($hashes.Count -ne 5) { throw 'Missing GL hash' }
        if ($arm -eq 'gui') { $baseline = $hashes }
        elseif (($baseline -join ',') -ne ($hashes -join ',')) { throw 'GL pixels changed' }
    }
} finally {
    if ([IO.Path]::GetDirectoryName([IO.Path]::GetFullPath($work)) -ne [IO.Path]::GetFullPath([IO.Path]::GetTempPath()).TrimEnd('\') -or
        ((Get-Item -Force -LiteralPath $work).Attributes -band [IO.FileAttributes]::ReparsePoint) -or
        (Get-ChildItem -Force -Recurse -LiteralPath $work -Attributes ReparsePoint)) { throw 'Unexpected temporary root' }
    Remove-Item -LiteralPath $work -Force -Recurse
}
