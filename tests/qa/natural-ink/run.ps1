#requires -Version 7
[CmdletBinding()]
param([Parameter(Mandatory)][string]$RuntimeArchive,[switch]$Hosted,[switch]$Reverse)
$ErrorActionPreference = 'Stop'
$kit = $PSScriptRoot
if ((Get-FileHash -LiteralPath $RuntimeArchive).Hash -ine '98c4769418822036ace740e22b3354fa0dc4f4c31b84d2f7068bc976cd8bac43') {
    throw 'Expected official runtime artifact 16598159981 (outer archive)'
}
$paths = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
foreach ($line in Get-Content -LiteralPath "$kit/SHA256SUMS") {
    if ($line -cnotmatch '^([a-f0-9]{64}) [ *]([a-zA-Z0-9_./-]+)$') { throw 'Invalid manifest line' }
    $digest = $Matches[1]
    $relative = $Matches[2]
    if ($relative -match '(^|/)\.{1,2}(/|$)|^/|//' -or !$paths.Add($relative)) { throw 'Invalid manifest path' }
    $file = Get-Item -LiteralPath (Join-Path $kit $relative)
    if ($file.PSIsContainer -or $file.Attributes.HasFlag([IO.FileAttributes]::ReparsePoint) -or
        (Get-FileHash -LiteralPath $file.FullName).Hash -ine $digest) { throw 'Kit changed' }
}
foreach ($required in 'gui.exe','worker.exe','media/sm90001.mp4','run.ps1','child.ps1','natural.json','compare.py') {
    if (!$paths.Contains($required)) { throw 'Incomplete manifest' }
}
$clip = Join-Path $kit 'media/sm90001.mp4'
if ((Get-Item -LiteralPath "$kit/media").Attributes.HasFlag([IO.FileAttributes]::ReparsePoint)) { throw 'Unexpected media link' }
. "$kit/child.ps1"
$run = [guid]::NewGuid().ToString('N')
$results = (New-Item -ItemType Directory -Path "$kit/results-$run").FullName
$parent = [IO.Path]::TrimEndingDirectorySeparator([IO.Path]::GetFullPath([IO.Path]::GetTempPath()))
$bundle = Join-Path $parent "natural-$run"
$created = (New-Item -ItemType Directory -Path $bundle).FullName
try {
    Expand-Archive -LiteralPath $RuntimeArchive -DestinationPath "$bundle/project"
    Expand-Archive -LiteralPath "$bundle/project/niconeon-windows-x86_64-binaries.zip" -DestinationPath "$bundle/isolated"
    $bin = Join-Path $bundle 'isolated/niconeon-windows-x86_64'
    Remove-Item -LiteralPath "$bin/niconeon.exe"
    foreach ($exe in 'gui.exe','worker.exe') {
        [IO.File]::Copy("$kit/$exe","$bin/$exe")
        if ((Get-FileHash -LiteralPath "$kit/$exe").Hash -ne (Get-FileHash -LiteralPath "$bin/$exe").Hash) {
            throw 'Test executable copy changed'
        }
    }
    $arms = @('gui','early','confirmed')
    if ($Reverse) { [array]::Reverse($arms) }
    foreach ($sample in 'timing','pixels') {
        foreach ($scenario in 'fresh','late') {
            foreach ($arm in $arms) {
                Run-Arm $arm $scenario $sample
            }
        }
    }
} finally {
    $folder = Get-Item -LiteralPath $bundle -Force
    if (!$folder.PSIsContainer -or $created -ine $bundle -or $folder.FullName -ine $created -or
        $folder.Parent.FullName -ine $parent -or $folder.Attributes.HasFlag([IO.FileAttributes]::ReparsePoint) -or
        @(Get-ChildItem -LiteralPath $bundle -Force -Recurse | Where-Object { $_.Attributes.HasFlag([IO.FileAttributes]::ReparsePoint) }).Count) {
        throw 'Unexpected runtime redirection'
    }
    Remove-Item -LiteralPath $bundle -Force -Recurse
    if (Test-Path -LiteralPath $bundle) { throw 'Runtime cleanup failed' }
}
Write-Host "Natural observations $results. Run compare.py separately for qualification."
