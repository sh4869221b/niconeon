# go test -run also exits successfully when no test matched. Require the
# requested top-level PASS so a missing, renamed or skipped test fails CI.
param([Parameter(Mandatory)][string[]]$Tests)

$ErrorActionPreference = 'Stop'
foreach ($test in $Tests) {
    $name = "TestWindowsPackaged$test"
    $pattern = [regex]::Escape($name)
    # Run from the repo root in a fresh process with go test's timeout.
    ./dist/package.test.exe '-test.count=1' '-test.v' '-test.timeout=10m' "-test.run=^$pattern`$" |
        Tee-Object -Variable log
    if ($LASTEXITCODE -or !($log -cmatch "^--- PASS: $pattern ")) {
        throw "$name did not pass"
    }
}
