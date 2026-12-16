# Diagnostic build for #28 only. Read the public player state after a real
# preparation timeout. Do not change the baseline checkout or its dependencies.
$ErrorActionPreference = 'Stop'
if (!$IsWindows -or $env:GITHUB_ACTIONS -ne 'true' -or $env:RUNNER_ENVIRONMENT -ne 'github-hosted' -or !$env:RUNNER_TEMP) {
    throw 'Require a disposable GitHub-hosted Windows desktop'
}
$traceDir = Join-Path $env:RUNNER_TEMP ('input-observer-' + [guid]::NewGuid())
New-Item -ItemType Directory -Path $traceDir | Out-Null
$original = (Resolve-Path 'app.go').Path
$copy = Join-Path $traceDir 'observer.go'
$overlay = Join-Path $traceDir 'overlay.json'
$diagnostic = Join-Path $traceDir 'NiconeonMyGo.exe'
$source = Get-Content $original -Raw
$needle = 'if p.startExpired(c) {'
if ([regex]::Matches($source,[regex]::Escape($needle)).Count -ne 1) { throw 'Unexpected app.go revision' }
$observer = @'
if p.startExpired(c) {
            if os.Getenv("NICON_W28_TEST") == "1" {
                v := p.stream
                w, h := v.Size()
                elapsed, hidden := c.WindowVisibleTime()
                state := fmt.Sprintf("ready=%v preparing=%v size=%dx%d error=%v buffering=%v paused=%v ended=%v position=%v duration=%v windowHidden=%v visibleTime=%v active=%v",
                    v.Ready(), v.Preparing(), w, h, v.Err() != nil, v.Buffering(), v.Paused(), v.Ended(), v.Position(), v.Duration(), hidden, elapsed, c.WindowActive())
                _ = os.WriteFile(filepath.Join(os.Getenv("LOCALAPPDATA"), "player-state.txt"), []byte(state), 0600)
            }
'@
$source.Replace($needle,$observer) | Set-Content $copy -Encoding utf8NoBOM -NoNewline
@{Replace=@{$original=$copy}} | ConvertTo-Json | Set-Content $overlay -Encoding utf8NoBOM
$env:CGO_ENABLED = '0'
$env:GOOS = 'windows'
$env:GOARCH = 'amd64'
go version | Out-Host
go mod download | Out-Host
if ($LASTEXITCODE) { throw 'Could not obtain baseline dependencies' }
go mod verify | Out-Host
if ($LASTEXITCODE) { throw 'Dependency verification failed' }
go build -mod=readonly -trimpath -buildvcs=false -overlay $overlay -tags 'mygo_nowebview,mygo_noinspector' -ldflags '-s -w -H windowsgui -X github.com/egoist/mygo.production=1' -o $diagnostic . | Out-Host
if ($LASTEXITCODE) { throw 'Diagnostic build failed' }
git diff --exit-code -- app.go go.mod go.sum | Out-Host
if ($LASTEXITCODE) { throw 'Baseline files were changed' }
Copy-Item -LiteralPath 'testdata/sync.mp4' -Destination $traceDir
Write-Host "Diagnostic build only, SHA256 $((Get-FileHash $diagnostic).Hash)"
return $diagnostic
