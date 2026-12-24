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

$tags = 'mygo_noinspector'
$shared = 'github.com/sh4869221b/niconico-mygo-shared'
$engine = "$shared/mygo"
$expected = go list -mod=readonly -m -json $shared | ConvertFrom-Json
if ($LASTEXITCODE -or $expected.Replace -or !$expected.Sum -or $expected.Version -cnotmatch '^v[0-9]+\.[0-9]+\.[0-9]+
$modules = go list -mod=readonly -m all
if ($LASTEXITCODE -or ($modules -match ' => |^github\.com/(egoist/mygo|sh4869221b/niconico-desktop-mygo)(/| )') -or
    !($modules -cmatch ('^' + [regex]::Escape($shared) + ' v[0-9]+\.[0-9]+\.[0-9]+$'))) {
    throw 'Expected a tagged shared module without replacements'
}
$dependencies = go list -mod=readonly -deps -tags $tags .
if ($LASTEXITCODE -or $dependencies -cnotcontains "$engine/internal/webview2") {
    throw 'Expected the shared MyGo loader for optional WebView2 login'
}
if ($dependencies -cnotcontains $engine -or $dependencies -cnotcontains "$engine/ui" -or
    $dependencies -cnotcontains "$engine/ui/video" -or
    ($dependencies | Where-Object { $_ -cmatch '/mygo(/|$)' -and $_ -cne $engine -and $_ -cnotlike "$engine/*" })) {
    throw 'Expected one shared MyGo engine for the app, UI and video'
}
$flags = "-s -w -H windowsgui -X ${engine}.production=1 -X main.packageVersion=$version -X main.packageCommit=$source"
go test -mod=readonly -trimpath -buildvcs=false -tags "$tags,niconeon_production_test" -ldflags $flags -count=1 -run '^TestWindowsProduction$' .
if ($LASTEXITCODE) { throw 'MyGo production check failed' }
go build -mod=readonly -trimpath -buildvcs=false -tags $tags -ldflags $flags -o "$staging/NiconeonMyGo.exe" .
if ($LASTEXITCODE) { throw "Windows build failed" }
$info = go version -m -json "$staging/NiconeonMyGo.exe" | ConvertFrom-Json
if ($LASTEXITCODE -or ($info.Deps | Where-Object { $_.Replace })) { throw 'Unexpected build dependency replacement' }
$dependency = @($info.Deps | Where-Object { $_.Path -ceq $shared })
if ($dependency.Count -ne 1 -or $dependency[0].Version -cne $expected.Version -or $dependency[0].Sum -cne $expected.Sum) {
    throw 'Packaged executable does not use the pinned shared module'
}
Write-Output "Packaged shared module: $($dependency[0].Version) $($dependency[0].Sum)"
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
) {
    throw 'Expected a pinned shared module with a checksum'
}
$modules = go list -mod=readonly -m all
if ($LASTEXITCODE -or ($modules -match ' => |^github\.com/(egoist/mygo|sh4869221b/niconico-desktop-mygo)(/| )') -or
    !($modules -cmatch ('^' + [regex]::Escape($shared) + ' v[0-9]+\.[0-9]+\.[0-9]+$'))) {
    throw 'Expected a tagged shared module without replacements'
}
$dependencies = go list -mod=readonly -deps -tags $tags .
if ($LASTEXITCODE -or $dependencies -cnotcontains "$engine/internal/webview2") {
    throw 'Expected the shared MyGo loader for optional WebView2 login'
}
if ($dependencies -cnotcontains $engine -or $dependencies -cnotcontains "$engine/ui" -or
    $dependencies -cnotcontains "$engine/ui/video" -or
    ($dependencies | Where-Object { $_ -cmatch '/mygo(/|$)' -and $_ -cne $engine -and $_ -cnotlike "$engine/*" })) {
    throw 'Expected one shared MyGo engine for the app, UI and video'
}
$flags = "-s -w -H windowsgui -X ${engine}.production=1 -X main.packageVersion=$version -X main.packageCommit=$source"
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
