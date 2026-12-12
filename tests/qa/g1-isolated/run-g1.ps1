[CmdletBinding()]
param([switch]$Hosted)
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
$scratch = (New-Item -ItemType Directory -Path (Join-Path ([IO.Path]::GetTempPath()) ('niconeon-g1-' +
    [Guid]::NewGuid().ToString('N')))).FullName
$session = New-Item -ItemType Directory -Path "$scratch/session"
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
if ($Hosted) {
    $child.Environment['QT_FORCE_STDERR_LOGGING'] = '1'
    $child.RedirectStandardError = $true
    $child.Environment['NICONEON_G1_HOSTED'] = '1'
    $child.Environment['NICONEON_G1_PROOF'] = "$scratch/hosted-passed.txt"
}
$proc = $null
$seen = $false
try {
    $proc = [Diagnostics.Process]::Start($child)
    if ($Hosted) { $stderr = $proc.StandardError.ReadToEndAsync() }
    Write-Host "G1 QA PID $($proc.Id). Temporary workspace $scratch"
    $clock = [Diagnostics.Stopwatch]::StartNew()
    $limit = if ($Hosted) { 45 } else { 900 }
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
    $remaining = @(Get-ChildItem -LiteralPath $session.FullName -Force -Recurse).Count
    Write-Host "G1 QA app exit=$($proc.ExitCode) all_three_isolated_files_seen=$seen remaining_entries=$remaining"
    if ($proc.ExitCode -or !$seen -or $remaining) { throw 'G1 QA isolated profile or exit check failed' }
    if ($Hosted) {
        $marker = "$scratch/hosted-passed.txt"
        if (!(Test-Path -LiteralPath $marker -PathType Leaf) -or (Get-Content -Raw -LiteralPath $marker) -cne 'passed') {
            throw 'Missing hosted playback and About proof'
        }
        Remove-Item -LiteralPath $marker
    }
    Remove-Item -LiteralPath $session.FullName
    Remove-Item -LiteralPath $scratch
} finally {
    if ($proc) {
        if (!$proc.HasExited) {
            $proc.Kill($true)
            $proc.WaitForExit(5000) | Out-Null
        }
        $proc.Dispose()
    }
}
