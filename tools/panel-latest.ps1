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
$name = 'NiconeonMyGo-win-x64.zip'
Copy-Item "$env:RUNNER_TEMP/panel-package/$name","$env:RUNNER_TEMP/panel-package/SHA256SUMS.txt" -Destination $root
$hash = (Get-FileHash "$root/$name").Hash.ToLowerInvariant()
if ($hash -cne '09c839734a6ad1ad456e59cba367b666994ec268232e56c16efd787370f44fc1' -or
    [IO.File]::ReadAllText("$root/SHA256SUMS.txt").Trim() -cne "$hash  $name") { throw 'Wrong main ZIP' }
Expand-Archive -LiteralPath "$root/$name" -DestinationPath "$root/zip"
$source = [IO.File]::ReadAllText("$root/zip/SOURCE.txt").Trim()
$exe = "$root/zip/NiconeonMyGo.exe"
$binary = (Get-FileHash $exe).Hash.ToLowerInvariant()
if ($source -cne 'a7aaf4e4fc1a34167892dec56ff0d8dd3a64ad01' -or
    $binary -cne '6f42b1076c9f8b49fb0203bc6eaa3b9d3ad3b95769081ce1fb3537d086543487') { throw 'Wrong source or EXE' }
Write-Host "main ZIP=$hash SOURCE=$source EXE=$binary"
if ((Get-FileHash 'testdata/silent.mp4').Hash -ne '00ef83586e440c59e7946d94490c2d5b64933dfbe795e82a87a314e24bf57ec1') { throw 'Wrong synthetic sample' }
Copy-Item 'testdata/silent.mp4' "$root/silent.mp4"
$fx = "$env:WINDIR\Microsoft.NET\Framework64\v4.0.30319"
& "$fx\csc.exe" /nologo /platform:x64 /codepage:65001 "/out:$root/probe.exe" "/lib:$fx\WPF" /r:WindowsBase.dll /r:UIAutomationTypes.dll /r:UIAutomationClient.dll /r:System.Drawing.dll /r:System.Web.Extensions.dll (Join-Path $PSScriptRoot 'panel-sort/Probe.cs')
if ($LASTEXITCODE) { throw 'Observer compilation failed' }
& "$root/probe.exe" $exe $root $env:PANEL_CASE (Resolve-Path dist/probe).Path
if ($LASTEXITCODE) { throw "Observer exited with $LASTEXITCODE" }
