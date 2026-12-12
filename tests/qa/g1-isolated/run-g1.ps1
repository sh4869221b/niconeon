[CmdletBinding()]
param([ValidateSet('control','phase','direct','ready')][string]$Arm='control',[Parameter(Mandatory)][string]$OutputPath,[switch]$Hosted,[string]$LocalInput,[string]$ExpectedSha256)
$outFile = [IO.Path]::GetFullPath($OutputPath, $PWD.Path)
if ([IO.File]::Exists($outFile)) { throw "Select a new output file" }
$ErrorActionPreference = 'Stop'
$kit = $PSScriptRoot
$paths = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
foreach ($line in Get-Content -LiteralPath "$kit/SHA256SUMS") {
    if ($line -cnotmatch '^([a-f0-9]{64})  (.+)$') { throw 'Invalid manifest line' }
    $digest = $Matches[1]
    $relative = $Matches[2]
    if ($relative -match '(^|/)\.{1,2}(/|$)|^/|[\\:]|//' -or !$paths.Add($relative)) { throw 'Invalid manifest path' }
    $file = Get-Item -LiteralPath (Join-Path $kit $relative)
    if ($file.PSIsContainer -or $file.Attributes.HasFlag([IO.FileAttributes]::ReparsePoint) -or
        (Get-FileHash -LiteralPath $file.FullName).Hash -ine $digest) { throw 'Kit changed' }
}
foreach ($required in 'app/niconeon-g1-qa.exe','media/sm90001.mp4','run-g1.ps1','source.json') {
    if (!$paths.Contains($required)) { throw 'Incomplete manifest' }
}
$exe = Join-Path $kit 'app/niconeon-g1-qa.exe'
$clip = Join-Path $kit 'media/sm90001.mp4'
$hostTemp = [IO.Path]::TrimEndingDirectorySeparator([IO.Path]::GetFullPath([IO.Path]::GetTempPath()))
$localMode = $PSBoundParameters.ContainsKey('LocalInput')
if ($Hosted -and $localMode) { throw 'Local input is never allowed in hosted mode' }
if ($localMode) {
    if ($env:CI -or $env:GITHUB_ACTIONS) { throw 'Local input is unavailable on CI' }
    if ($ExpectedSha256 -notmatch '^[A-Fa-f0-9]{64}$' -or
        [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData([Convert]::FromHexString($ExpectedSha256))) -ine
        '0bc30d6410109e9d4402afe42fb5050069f3b467561f77b01578ca42bded23e1') { throw 'Unrecognized local digest' }
    if ($LocalInput -notmatch '^[A-Za-z]:\\[^:]+\.mp4$') { throw 'Provide an absolute local MP4 path' }
    $source = Get-Item -LiteralPath $LocalInput -Force
    if ($source.PSIsContainer -or $source.Length -ne 542416541 -or
        $source.Attributes.HasFlag([IO.FileAttributes]::ReparsePoint)) { throw 'Unexpected source' }
    foreach ($dir in @($hostTemp,$kit,[IO.Path]::GetDirectoryName($outFile))) {
        $node = Get-Item -LiteralPath $dir -Force
        while ($node) {
            if ($node.Name -ieq 'Downloads' -or $node.FullName -ieq $source.DirectoryName -or
                $node.Attributes.HasFlag([IO.FileAttributes]::ReparsePoint)) { throw 'Keep kit, TEMP and output outside the source tree and junctions' }
            $node = $node.Parent
        }
    }
    $clip = $source.FullName
} elseif ($ExpectedSha256) { throw 'Digest requires explicit local mode' }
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
$workingClip = Join-Path $sessionPath 'sm90001.mp4'
$child.Environment['NICONEON_AUTO_VIDEO_PATH'] = $workingClip
if ($localMode) { $child.Environment['NICONEON_G1_LOCAL'] = '1' }
$child.Environment['QT_QPA_PLATFORM'] = 'windows'
if ($Hosted) {
    $child.Environment['QT_FORCE_STDERR_LOGGING'] = '1'
    $child.RedirectStandardError = $true
    $child.Environment['NICONEON_G1_HOSTED'] = '1'
}
$child.Environment['NICONEON_G1_ARM'] = $Arm.ToLowerInvariant()
$child.Environment['NICONEON_G1_PROOF'] = "$scratch/cadence.json"
$proc = $null
$seen = $false
try {
    Assert-OwnedWorkspace
    $stream = [IO.File]::Open($clip,[IO.FileMode]::Open,[IO.FileAccess]::Read,[IO.FileShare]::Read)
    try {
        $digest = [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($stream))
        if ($localMode -and $digest -ine $ExpectedSha256) { throw 'Source hash mismatch' }
        $stream.Position = 0
        $dest = [IO.File]::Open($workingClip,[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,[IO.FileShare]::None)
        try { $stream.CopyTo($dest) } finally { $dest.Dispose() }
    } finally { $stream.Dispose() }
    if ((Get-FileHash -LiteralPath $workingClip).Hash -ine $digest) { throw 'Copy hash mismatch' }
    $proc = [Diagnostics.Process]::Start($child)
    if ($Hosted) { $stderr = $proc.StandardError.ReadToEndAsync() }
    Write-Host "G1 QA PID $($proc.Id). Temporary workspace $scratch"
    $clock = [Diagnostics.Stopwatch]::StartNew()
    $limit = 70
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
            if ($line -match '(G1_QA|^QA |[Ff]ailed|[Ee]rror)') { Write-Host $line }
        }
    }
    Assert-OwnedWorkspace
    [IO.File]::Delete($workingClip)
    $entries = @(Get-ChildItem -LiteralPath $session.FullName -Force -Recurse)
    foreach ($entry in $entries) {
        Write-Host "G1 QA isolated residue $([IO.Path]::GetRelativePath($session.FullName, $entry.FullName))"
    }
    $profileResidue = @($entries | Where-Object { $_.Name -like 'profile-*' -or
        $_.Name -eq 'settings.ini' -or $_.Name -match '^(data|comment-cache)\.db(?:-.*)?$' }).Count
    Write-Host "G1 QA app exit=$($proc.ExitCode) all_three_isolated_files_seen=$seen profile_residue=$profileResidue isolated_entries_before_cleanup=$($entries.Count)"
    if ($proc.ExitCode -or !$seen -or $profileResidue) { throw 'G1 QA isolated profile or exit check failed' }
    $marker = Get-Item -LiteralPath "$scratch/cadence.json"
    if ($marker.Attributes.HasFlag([IO.FileAttributes]::ReparsePoint) -or $marker.Length -gt 4194304) { throw 'Unexpected measurement file' }
    if ($localMode -and ((Get-Content -LiteralPath $marker.FullName -Raw | ConvertFrom-Json).input -ne 'local-pinned')) {
        throw 'Missing local proof'
    }
    [IO.File]::Copy($marker.FullName,$outFile,$false)
    [IO.File]::Delete($marker.FullName)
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
    if (Test-Path -LiteralPath $tempRoot) {
        Assert-OwnedWorkspace
        [IO.File]::Delete($workingClip)
    }
}

python -B "$kit/report.py" "$outFile"
if ($LASTEXITCODE) { throw 'Incomplete capture (not an FPS threshold)' }
