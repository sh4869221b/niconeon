# Only restore the exact fixture on a disposable runner. No empty/purge,
# no operations on other items and no replacement of an existing path.
param([Parameter(Mandatory)][string]$Original, [Parameter(Mandatory)][string]$Recycled)
$ErrorActionPreference = 'Stop'
if ($env:GITHUB_ACTIONS -ne 'true' -or $env:RUNNER_ENVIRONMENT -ne 'github-hosted' -or
    !$IsWindows -or !$env:RUNNER_TEMP -or
    !$Original.StartsWith("$env:RUNNER_TEMP\", [StringComparison]::OrdinalIgnoreCase) -or
    [IO.Path]::GetFullPath($Original) -cne $Original -or
    [IO.Path]::GetFileName($Original) -cnotmatch '^(MyGo-[A-Z2-7]{26}|MyGo-[A-Z]-[0-9a-f]{32}(\.mp4)?)$' -or
    (Test-Path -LiteralPath $Original)) { throw 'Unexpected restore target' }
$shell = New-Object -ComObject Shell.Application
$bin = $shell.Namespace(10)
$items = @($bin.Items() | Where-Object { $_.Path -ceq $Recycled })
if ($items.Count -ne 1 -or $items[0].Name -cnotin @([IO.Path]::GetFileName($Original),[IO.Path]::GetFileNameWithoutExtension($Original)) -or
    [IO.Path]::GetExtension($Recycled) -cne [IO.Path]::GetExtension($Original) -or
    $items[0].ExtendedProperty('System.Recycle.DeletedFrom') -cne [IO.Path]::GetDirectoryName($Original)) {
    throw "Cannot identify the synthetic item for restore ($($items.Count))"
}
$items[0].InvokeVerb('undelete')
for ($i = 0; $i -lt 50; $i++) {
    if (Test-Path -LiteralPath $Original) { return }
    Start-Sleep -Milliseconds 100
}
throw 'Fixture restore timed out'
