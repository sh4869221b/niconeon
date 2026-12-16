# Only the hosted VM provisions the disposable local account. No product runs here.
param([Parameter(Mandatory)][ValidateSet('clean','upgrade','recovery')][string]$Case)
$ErrorActionPreference = 'Stop'
if ($env:RUNNER_ENVIRONMENT -ne 'github-hosted' -or $env:RUNNER_OS -ne 'Windows' -or
    $env:GITHUB_REPOSITORY_ID -ne '1496335049' -or $env:GITHUB_REF -ne 'refs/heads/verify/31-scoop-lifecycle-20261216') {
    throw 'Restricted to the dedicated E4 branch on a GitHub-hosted Windows VM.'
}
$account = 'E4' + [Guid]::NewGuid().ToString('N').Substring(0, 10)
$secret = ConvertTo-SecureString ('E4!' + [Guid]::NewGuid().ToString('N') + 'x') -AsPlainText -Force
$local = New-LocalUser -Name $account -Password $secret -Description 'Disposable E4 Scoop test'
try {
    $members = Get-LocalGroupMember -SID 'S-1-5-32-545'
    if ($local.SID.Value -notin $members.SID.Value) { Add-LocalGroupMember -SID 'S-1-5-32-545' -Member $local }
    if ($local.SID.Value -in (Get-LocalGroupMember -SID 'S-1-5-32-544').SID.Value) { throw 'Admin membership' }
    $stage = Join-Path $env:ProgramData $account
    New-Item -ItemType Directory -Path $stage, "$stage\result" | Out-Null
    Copy-Item -LiteralPath "$PSScriptRoot\check.ps1", "$PSScriptRoot\scoop-command.ps1", "$PSScriptRoot\packages.ps1", "$PSScriptRoot\ui.ps1", "$PSScriptRoot\..\..\testdata\silent.mp4" -Destination $stage
    & icacls.exe $stage /grant ("*{0}:(OI)(CI)RX" -f $local.SID.Value) | Out-Null
    if ($LASTEXITCODE) { throw 'Staging inputs failed' }
    & icacls.exe "$stage\result" /grant ("*{0}:(OI)(CI)M" -f $local.SID.Value) | Out-Null
    if ($LASTEXITCODE) { throw 'Staging result folder failed' }
    # Let Windows build an environment for this account. Start-Process with
    # -Credential can still forward the runner's USERPROFILE and PATH.
    $params = [Diagnostics.ProcessStartInfo]::new()
    $params.FileName = "$env:SystemRoot\System32\WindowsPowerShell\v1.0\powershell.exe"
    $params.Domain = $env:COMPUTERNAME
    $params.UserName = $account
    $params.Password = $secret
    $params.LoadUserProfile = $true
    $params.WorkingDirectory = $stage
    $params.UseShellExecute = $false
    $params.RedirectStandardOutput = $true
    $params.RedirectStandardError = $true
    $params.Arguments = "-NoProfile -NonInteractive -ExecutionPolicy RemoteSigned -File `"$stage\check.ps1`" $($local.SID.Value) $Case"
    Write-Host "Hosted runner $env:ImageOS $env:ImageVersion, $env:RUNNER_ARCH. Launching $account in a new profile."
    $worker = [Diagnostics.Process]::Start($params)
    $stdout = $worker.StandardOutput.ReadToEndAsync()
    $stderr = $worker.StandardError.ReadToEndAsync()
    $report = "$stage\result\check.log"
    $count = 0
    do {
        $done = $worker.WaitForExit(2000)
        if (Test-Path -LiteralPath $report) {
            $lines = @(Get-Content -Encoding utf8 -LiteralPath $report)
            while ($count -lt $lines.Count) { Write-Host $lines[$count]; $count++ }
        }
    } until ($done)
    $worker.WaitForExit()
    if ($worker.ExitCode -ne 0 -or $lines[-1] -cne 'PASS end of standard-user checks') {
        Write-Host $stderr.Result
        throw "Standard-user check did not pass (exit $($worker.ExitCode))"
    }
} finally {
    # The VM is also discarded by the hosted runner after this job.
    Remove-LocalUser -SID $local.SID
    $secret.Dispose()
}
