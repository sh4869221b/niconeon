$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
if (!$IsWindows -or $env:GITHUB_ACTIONS -ne 'true' -or $env:RUNNER_ENVIRONMENT -ne 'github-hosted' -or
    $env:GITHUB_REPOSITORY -cne 'sh4869221b/niconeon-mygo' -or !$env:RUNNER_TEMP -or $env:PANEL_CASE -notin 'two','middle') {
    throw 'For this repository on disposable Windows runners only.'
}
$root = Join-Path $env:RUNNER_TEMP ("panel84-" + [guid]::NewGuid())
$format = [IO.DriveInfo]::new([IO.Path]::GetPathRoot($root)).DriveFormat
if ($format -ne 'NTFS') { throw 'NTFS required' }
New-Item -ItemType Directory -Path $root,dist/probe | Out-Null
Write-Host "Windows $([Environment]::OSVersion.Version) x64 $([Environment]::Is64BitProcess) $format $env:PANEL_CASE"
$name = 'NiconeonMyGo-0.1.11-win-x64.zip'
$base = 'https://github.com/sh4869221b/niconeon-mygo/releases/download/v0.1.11'
foreach ($f in $name,'SHA256SUMS.txt') {
    Invoke-WebRequest -Uri "$base/$f" -OutFile "$root/$f" -MaximumRetryCount 2 -TimeoutSec 90
}
$hash = (Get-FileHash "$root/$name").Hash.ToLowerInvariant()
if ($hash -cne '1b569e5cbeb99ce5a71c3a1552a530e6b434c6406f238786d2483c7530fedc39' -or
    [IO.File]::ReadAllText("$root/SHA256SUMS.txt").Trim() -cne "$hash  $name") { throw 'Wrong release ZIP' }
Expand-Archive -LiteralPath "$root/$name" -DestinationPath "$root/zip"
$source = [IO.File]::ReadAllText("$root/zip/SOURCE.txt").Trim()
$exe = "$root/zip/NiconeonMyGo.exe"
$binary = (Get-FileHash $exe).Hash.ToLowerInvariant()
if ($source -cne 'a77ef5454b817385d71323b1987f60d13b1d27b7' -or
    $binary -cne '316ddba2e8f0c0cf9e79109092bc47c64e0bac4581b257f69516cf4096cba71a') { throw 'Wrong source or EXE' }
Write-Host "v0.1.11 ZIP=$hash SOURCE=$source EXE=$binary"
if ((Get-FileHash 'testdata/silent.mp4').Hash -ne '00ef83586e440c59e7946d94490c2d5b64933dfbe795e82a87a314e24bf57ec1') { throw 'Wrong synthetic sample' }
Copy-Item 'testdata/silent.mp4' "$root/silent.mp4"
$fx = "$env:WINDIR\Microsoft.NET\Framework64\v4.0.30319"
& "$fx\csc.exe" /nologo /platform:x64 /codepage:65001 "/out:$root/probe.exe" "/lib:$fx\WPF" /r:WindowsBase.dll /r:UIAutomationTypes.dll /r:UIAutomationClient.dll /r:System.Drawing.dll /r:System.Web.Extensions.dll (Join-Path $PSScriptRoot 'Probe.cs')
if ($LASTEXITCODE) { throw 'Observer compilation failed' }
& "$root/probe.exe" $exe $root $env:PANEL_CASE (Resolve-Path dist/probe).Path
if ($LASTEXITCODE) { throw "Observer exited with $LASTEXITCODE" }
