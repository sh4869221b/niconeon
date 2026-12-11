#requires -Version 7.0
[CmdletBinding(DefaultParameterSetName='Sample')]
param(
    [Parameter(Mandatory,ParameterSetName='Sample')][ValidateRange(1,2147483647)][int]$ChildPid,
    [Parameter(Mandatory,ParameterSetName='Sample')][ValidatePattern('^[a-fA-F0-9]{64}$')][string]$ExpectedExeSha256,
    [Parameter(Mandatory,ParameterSetName='Sample')][string]$Result,
    [Parameter(ParameterSetName='Sample')][string]$ReadyFile,
    [Parameter(Mandatory,ParameterSetName='Compile')][switch]$CompileOnly
)
$ErrorActionPreference = 'Stop'
if (-not $IsWindows -or [Threading.Thread]::CurrentThread.GetApartmentState() -ne 'MTA') {
    throw 'Use pwsh -MTA on Windows.'
}
Add-Type -Path (Join-Path $PSScriptRoot 'MailboxSessionPeak.cs')
if ($CompileOnly) { return }

$target = [Diagnostics.Process]::GetProcessById($ChildPid)
$meter = $null
try {
    # Keep the original process handle across hash validation and sampling.
    $null = $target.Handle
    $sha = (Get-FileHash -LiteralPath $target.MainModule.FileName -Algorithm SHA256).Hash.ToLowerInvariant()
    if ($sha -ne $ExpectedExeSha256 -or $target.HasExited) { throw 'Child executable identity verification failed.' }
    $frequency = [Diagnostics.Stopwatch]::Frequency
    $start = [Diagnostics.Stopwatch]::GetTimestamp()
    $samples = [Collections.Generic.List[object]]::new()
    $nominalMs = 50
    $interval = [long]($frequency * $nominalMs / 1000)
    $deadline = $start + 60L * $frequency
    $meter = [MailboxSessionPeak]::new([uint32]$ChildPid)
    if ($ReadyFile) {
        if (-not [IO.Path]::IsPathFullyQualified($ReadyFile)) { throw 'ReadyFile must be absolute.' }
        # CreateNew atomically publishes the readiness marker and rejects stale files.
        [IO.File]::Open($ReadyFile, [IO.FileMode]::CreateNew, [IO.FileAccess]::Write, [IO.FileShare]::Read).Dispose()
    }
    while ($samples.Count -lt 1200 -and -not $target.HasExited) {
        $before = [Diagnostics.Stopwatch]::GetTimestamp()
        if ($before -ge $deadline) { break }
        $peak = $meter.Read()
        $after = [Diagnostics.Stopwatch]::GetTimestamp()
        # A slow enumeration cannot certify an instantaneous peak at its midpoint.
        $value = if (-not $target.HasExited -and $after -le $deadline -and
            $after - $before -le $interval -and [float]::IsFinite($peak)) { $peak } else { $null }
        $samples.Add([ordered]@{ qpc = $after; peak = $value; read_start_qpc = $before })
        $delay = [Math]::Ceiling(1000.0 * ($before + $interval - $after) / $frequency)
        if ($delay -gt 0) { [Threading.Thread]::Sleep([int]$delay) }
    }
    $record = [ordered]@{
        schema = 1; child_pid = $ChildPid; executable_sha256 = $sha
        qpc_frequency = $frequency; nominal_sample_ms = $nominalMs; samples = $samples
        session_scans = $meter.Scans; session_identity_changes = $meter.IdentityChanges
        invalid_session_reads = $meter.InvalidReads; session_rescan_ms = 1000
        endpoint_role = 'default_render_multimedia'; child_exited = $target.HasExited
    }
    $path = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Result)
    $json = ConvertTo-Json -InputObject $record -Depth 5 -Compress
    [IO.File]::WriteAllText($path, $json, [Text.UTF8Encoding]::new($false))
} finally {
    if ($null -ne $meter) { $meter.Dispose() }
    $target.Dispose()
}
