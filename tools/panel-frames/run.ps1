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
$env:PANEL_ROOT = $root
$exe = Join-Path $root 'frame-observer.exe'
Push-Location target
try {
    if ((git rev-parse HEAD) -cne $env:SOURCE -or (git status --porcelain)) { throw 'Unexpected source' }
    Copy-Item (Join-Path $PSScriptRoot 'trace_windows_test.go') 'panel_frames_windows_test.go'
    go test -c -mod=readonly -tags 'mygo_nowebview,mygo_noinspector,panel_frames' -trimpath -buildvcs=false -ldflags '-s -w -H windowsgui -X github.com/egoist/mygo.production=1' -o $exe .
    if ($LASTEXITCODE) { throw 'Test binary compilation failed' }
    git diff --exit-code HEAD
    if ($LASTEXITCODE -or (git status --porcelain) -cne '?? panel_frames_windows_test.go') { throw 'Unexpected source changes' }
    Write-Host "Dedicated test build SOURCE=$env:SOURCE EXE=$((Get-FileHash $exe).Hash)"
} finally { Pop-Location }
$env:MYGO_FRAME_STATS = 'all'
if ((Get-FileHash 'testdata/silent.mp4').Hash -ne '00ef83586e440c59e7946d94490c2d5b64933dfbe795e82a87a314e24bf57ec1') { throw 'Wrong synthetic sample' }
Copy-Item 'testdata/silent.mp4' "$root/silent.mp4"
$fx = "$env:WINDIR\Microsoft.NET\Framework64\v4.0.30319"
& "$fx\csc.exe" /nologo /platform:x64 /codepage:65001 "/out:$root/probe.exe" "/lib:$fx\WPF" /r:WindowsBase.dll /r:UIAutomationTypes.dll /r:UIAutomationClient.dll /r:System.Drawing.dll /r:System.Web.Extensions.dll (Join-Path $PSScriptRoot '../panel-sort/Probe.cs')
if ($LASTEXITCODE) { throw 'Observer compilation failed' }
& "$root/probe.exe" $exe $root $env:PANEL_CASE (Resolve-Path dist/probe).Path
if ($LASTEXITCODE) { throw "Observer exited with $LASTEXITCODE" }
