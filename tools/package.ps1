# Run from the repository root with PowerShell 7 on Windows.
$ErrorActionPreference = 'Stop'
$env:CGO_ENABLED = '0'
$env:GOARCH = 'amd64'
$env:GOOS = 'windows'
$name = 'NiconeonMyGo-win-x64'
$staging = Join-Path ([IO.Path]::GetTempPath()) ("Niconeon-package-" + [guid]::NewGuid())
New-Item -ItemType Directory -Path $staging | Out-Null
New-Item -ItemType Directory -Path dist -Force | Out-Null

$tags = 'mygo_nowebview,mygo_noinspector'
$dependencies = go list -mod=readonly -deps -tags $tags .
if ($LASTEXITCODE -or $dependencies -contains 'github.com/egoist/mygo/internal/webview2') {
    throw 'Expected a native-only Windows build'
}
go build -mod=readonly -trimpath -buildvcs=false -tags $tags -ldflags '-s -w -H windowsgui -X github.com/egoist/mygo.production=1' -o "$staging/NiconeonMyGo.exe" .
if ($LASTEXITCODE) { throw "Windows build failed" }
Copy-Item README.md, NOTICES.md, testdata/sync.mp4 -Destination $staging
Copy-Item third_party -Destination $staging -Recurse
$source = git rev-parse HEAD
if ($LASTEXITCODE) { throw "Cannot determine source commit" }
$source | Set-Content "$staging/SOURCE.txt" -Encoding ascii
Compress-Archive -Path "$staging/*" -DestinationPath "dist/$name.zip" -Force
$hash = (Get-FileHash "dist/$name.zip" -Algorithm SHA256).Hash.ToLowerInvariant()
"$hash  $name.zip" | Set-Content 'dist/SHA256SUMS.txt' -Encoding ascii
Write-Output "Source $source"
Get-Content dist/SHA256SUMS.txt
