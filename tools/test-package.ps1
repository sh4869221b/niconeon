# go test -run also exits successfully when no test matched. Require the
# requested top-level PASS so a missing, renamed or skipped test fails CI.
param([Parameter(Mandatory)][string[]]$Tests)

$ErrorActionPreference = 'Stop'
$tags = 'mygo_nowebview,mygo_noinspector,niconeon_package_test'
foreach ($test in $Tests) {
    $name = "TestWindowsPackaged$test"
    $pattern = [regex]::Escape($name)
    go test -mod=readonly -tags $tags -count=1 -v -run "^$pattern`$" . | Tee-Object -Variable log
    if ($LASTEXITCODE -or !($log -cmatch "^--- PASS: $pattern ")) {
        throw "$name did not pass"
    }
}
