# Based on da103837:tests/qa/g1-isolated/run-g1.ps1. Internal, no caller-selected EXE.
function Run-Arm([string]$Arm,[string]$Scenario,[string]$Sample) {
$exe = Join-Path $bin $(if ($Arm -eq 'gui') { 'gui.exe' } else { 'worker.exe' })
$OutputFile = Join-Path $results "$Scenario-$Arm-$Sample.json"
$hostTemp = [IO.Path]::TrimEndingDirectorySeparator([IO.Path]::GetFullPath([IO.Path]::GetTempPath()))
$tempRoot = [IO.Path]::Combine($hostTemp, ('niconeon-g1-' + [Guid]::NewGuid().ToString('N')))
$scratchPath = [IO.Path]::Combine($tempRoot, 'scratch')
$sessionPath = [IO.Path]::Combine($scratchPath, 'session')
$createdTemp = (New-Item -ItemType Directory -Path $tempRoot).FullName
$scratch = (New-Item -ItemType Directory -Path $scratchPath).FullName
$session = New-Item -ItemType Directory -Path $sessionPath

function Assert-OwnedWorkspace {
    $compare = [StringComparison]::OrdinalIgnoreCase
    $tempInfo = Get-Item -LiteralPath $tempRoot -Force
    $scratchInfo = Get-Item -LiteralPath $scratchPath -Force
    $sessionInfo = Get-Item -LiteralPath $sessionPath -Force
    if (!$tempInfo.PSIsContainer -or $tempInfo.Attributes.HasFlag([IO.FileAttributes]::ReparsePoint) -or
        !$scratchInfo.PSIsContainer -or !$sessionInfo.PSIsContainer -or
        $scratchInfo.Attributes.HasFlag([IO.FileAttributes]::ReparsePoint) -or
        $sessionInfo.Attributes.HasFlag([IO.FileAttributes]::ReparsePoint) -or
        ![string]::Equals($tempInfo.FullName, $createdTemp, $compare) -or
        ![string]::Equals($tempInfo.FullName, $tempRoot, $compare) -or
        ![string]::Equals($tempInfo.Parent.FullName, $hostTemp, $compare) -or
        ![string]::Equals($scratchInfo.FullName, $scratch, $compare) -or
        ![string]::Equals($sessionInfo.FullName, $session.FullName, $compare) -or
        ![string]::Equals($scratchInfo.FullName, $scratchPath, $compare) -or
        ![string]::Equals($sessionInfo.FullName, $sessionPath, $compare) -or
        ![string]::Equals($scratchInfo.Parent.FullName, $tempRoot, $compare) -or
        ![string]::Equals($sessionInfo.Parent.FullName, $scratchPath, $compare)) {
        throw 'Unsafe G1 workspace path'
    }
}
Assert-OwnedWorkspace
$child = New-Object Diagnostics.ProcessStartInfo
$child.FileName = $exe
$child.WorkingDirectory = $session.FullName
$child.UseShellExecute = $false
$child.Environment.Clear()
foreach ($key in 'SystemRoot','WINDIR','SystemDrive','ProgramData','ProgramFiles','ProgramFiles(x86)','ComSpec',
                  'OS','ProgramW6432','CommonProgramFiles','CommonProgramFiles(x86)',
                  'NUMBER_OF_PROCESSORS','PROCESSOR_ARCHITECTURE','PATHEXT','PROCESSOR_LEVEL') {
    $value = [Environment]::GetEnvironmentVariable($key)
    if ($value) { $child.Environment[$key] = $value }
}
$child.Environment['PATH'] = "$env:SystemRoot\System32;$env:SystemRoot"
foreach ($key in 'TEMP','TMP','APPDATA','LOCALAPPDATA','USERPROFILE','HOME','XDG_CACHE_HOME','XDG_CONFIG_HOME','XDG_DATA_HOME') {
    $child.Environment[$key] = $session.FullName
}
# Keep both the Qt cache paths and libmpv's optional user paths within the child sandbox.
$child.Environment['MPV_HOME'] = $session.FullName
$child.Environment['NICONEON_QA_PROFILE'] = 'temporary'
$child.Environment['NICONEON_QA_WORK'] = $session.FullName
$child.Environment['NICONEON_AUTO_VIDEO_PATH'] = $clip
$child.Environment['QT_QPA_PLATFORM'] = 'windows'
$child.Environment['NICONEON_CASE'] = $Scenario
$child.Environment['NICONEON_ARM'] = $Arm
$child.Environment['NICONEON_SAMPLE'] = $Sample
if ($Hosted) {
    $child.Environment['QT_OPENGL'] = 'software'
    $child.Environment['QT_FORCE_STDERR_LOGGING'] = '1'
    $child.RedirectStandardError = $true
}
$proc = $null
$seen = $false
try {
    $proc = [Diagnostics.Process]::Start($child)
    if ($Hosted) { $stderr = $proc.StandardError.ReadToEndAsync() }
    Write-Host "$Arm / $Scenario / $Sample PID $($proc.Id)"
    $clock = [Diagnostics.Stopwatch]::StartNew()
    $limit = 65
    while (!$proc.WaitForExit(150)) {
        if ($clock.Elapsed.TotalSeconds -gt $limit) { throw 'G1 QA did not exit within its time limit' }
        if (!$seen) {
            $profiles = @(Get-ChildItem -LiteralPath $session.FullName -Directory -Filter 'profile-*')
            if ($profiles.Count -eq 1) {
                $p = $profiles[0].FullName
                $seen = (Test-Path -LiteralPath "$p/settings.ini" -PathType Leaf) -and
                        (Test-Path -LiteralPath "$p/data.db" -PathType Leaf) -and
                        (Test-Path -LiteralPath "$p/comment-cache.db" -PathType Leaf)
            }
        }
    }
    if ($Hosted) {
        foreach ($line in $stderr.GetAwaiter().GetResult() -split "\r?\n") {
            if ($line -match '^(Natural |fixture mismatch|QA could not)') { Write-Host $line }
        }
    }
    Assert-OwnedWorkspace
    $report = Get-Item -LiteralPath (Join-Path $sessionPath 'natural.json')
    if ($report.Attributes.HasFlag([IO.FileAttributes]::ReparsePoint) -or $report.PSIsContainer -or
        $report.Length -gt 32MB -or $report.Length -lt 256) { throw 'Unexpected report' }
    [IO.File]::Move($report.FullName, $OutputFile)
    $entries = @(Get-ChildItem -LiteralPath $session.FullName -Force -Recurse)
    $profileResidue = @($entries | Where-Object { $_.Name -like 'profile-*' -or
        $_.Name -eq 'settings.ini' -or $_.Name -match '^(data|comment-cache)\.db(?:-.*)?$' }).Count
    Write-Host "G1 QA app exit=$($proc.ExitCode) all_three_isolated_files_seen=$seen profile_residue=$profileResidue isolated_entries_before_cleanup=$($entries.Count)"
    if ($proc.ExitCode -or !$seen -or $profileResidue) { throw 'G1 QA isolated profile or exit check failed' }
    if (@($entries | Where-Object { $_.Attributes.HasFlag([IO.FileAttributes]::ReparsePoint) }).Count) {
        throw 'Unexpected redirection within workspace'
    }
    Assert-OwnedWorkspace
    Remove-Item -LiteralPath $sessionPath -Force -Recurse
    [IO.Directory]::Delete($scratchPath, $false)
    [IO.Directory]::Delete($tempRoot, $false)
    $remaining = Test-Path -LiteralPath $tempRoot
    Write-Host "G1 QA workspace_remaining=$remaining"
    if ($remaining) { throw 'G1 QA workspace cleanup failed' }
} finally {
    if ($proc) {
        if (!$proc.HasExited) {
            $proc.Kill($true)
            $proc.WaitForExit(5000) | Out-Null
        }
        $proc.Dispose()
    }
}
}
