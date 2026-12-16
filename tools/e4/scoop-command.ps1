# Preserve the Scoop subcommand status. Running powershell -File bin/scoop.ps1
# alone may exit 0 even if a nested Scoop command explicitly exited 1.
$ErrorActionPreference = 'Stop'
$global:LASTEXITCODE = 0
& "$env:SCOOP\apps\scoop\current\bin\scoop.ps1" @args
$status = $LASTEXITCODE
Write-Host "Scoop LASTEXITCODE=$status"
exit $status
