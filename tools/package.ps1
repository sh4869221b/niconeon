# Run from the repository root with PowerShell 7 on Windows.
$ErrorActionPreference = 'Stop'
$env:CGO_ENABLED = '0'
$env:GOARCH = 'amd64'
$env:GOOS = 'windows'
$env:GOWORK = 'off'
$source = git rev-parse --verify HEAD
if ($LASTEXITCODE -or $source -cnotmatch '^[0-9a-f]{40}$') { throw 'Cannot determine source commit' }
$changes = git status --porcelain --untracked-files=normal
if ($LASTEXITCODE -or $changes) { throw 'Build the distribution ZIP from a clean checkout' }
$version = [IO.File]::ReadAllText((Resolve-Path VERSION)).TrimEnd("`r", "`n")
if ($version -cnotmatch '^[0-9]{1,4}\.[0-9]{1,4}\.[0-9]{1,4}$') { throw 'Invalid package version' }
$name = 'NiconeonMyGo-win-x64'
$staging = Join-Path ([IO.Path]::GetTempPath()) ("Niconeon-package-" + [guid]::NewGuid())
New-Item -ItemType Directory -Path $staging | Out-Null
New-Item -ItemType Directory -Path dist -Force | Out-Null

$tags = 'mygo_nowebview,mygo_noinspector'
$dependencies = go list -mod=readonly -deps -tags $tags -f '{{.Name}} {{.ImportPath}}' .
if ($LASTEXITCODE -or ($dependencies -match '/webview2(/|$)')) {
    throw 'Expected a native-only Windows build'
}
# Use the import path, not the module download location, for -X.
$engines = @($dependencies -cmatch '^mygo ' -creplace '^mygo ', '')
if ($engines.Count -ne 1 -or $dependencies -cnotcontains "ui $($engines[0])/ui" -or
    $dependencies -cnotcontains "video $($engines[0])/ui/video") {
    throw 'Expected one MyGo engine for the app, UI and video'
}
$flags = "-s -w -H windowsgui -X $($engines[0]).production=1 -X main.packageVersion=$version -X main.packageCommit=$source"
go test -mod=readonly -trimpath -buildvcs=false -tags "$tags,niconeon_production_test" -ldflags $flags -count=1 -run '^TestWindowsProduction$' .
if ($LASTEXITCODE) { throw 'MyGo production check failed' }
go build -mod=readonly -trimpath -buildvcs=false -tags $tags -ldflags $flags -o "$staging/NiconeonMyGo.exe" .
if ($LASTEXITCODE) { throw "Windows build failed" }
if ((Get-AuthenticodeSignature -LiteralPath "$staging/NiconeonMyGo.exe").Status -ne 'NotSigned') {
    throw 'The package information expects an unsigned EXE'
}
Copy-Item README.md, NOTICES.md, testdata/sync.mp4 -Destination $staging
Copy-Item third_party -Destination $staging -Recurse
$source | Set-Content "$staging/SOURCE.txt" -Encoding ascii
Compress-Archive -Path "$staging/*" -DestinationPath "dist/$name.zip" -Force
$hash = (Get-FileHash "dist/$name.zip" -Algorithm SHA256).Hash.ToLowerInvariant()
"$hash  $name.zip" | Set-Content 'dist/SHA256SUMS.txt' -Encoding ascii
Write-Output "Package v$version / Source $source / Authenticode NotSigned"
Get-Content dist/SHA256SUMS.txt
