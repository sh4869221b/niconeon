# Launched by TestWindowsPackagedCommentCache with a process-local fixture.
param([string]$Mode, [string]$VideoID, [string]$Notice, [string]$Cue)
. "$PSScriptRoot/smoke.ps1" -PrepareOnly
if ($env:HTTPS_PROXY -notmatch '^http://127\.0\.0\.1:\d+$' -or !$env:SSL_CERT_FILE -or $env:NO_PROXY) {
    throw 'No loopback guest fixture'
}
$sample = $clip
if ($Mode -ne 'manual') {
    $sample = Join-Path $folder "試験 [$($VideoID.ToUpperInvariant())].mp4"
    Copy-Item -LiteralPath $clip -Destination $sample
}
$arguments = '"{0}"' -f $sample
if ($Mode -eq 'demo') { $arguments = '--demo ' + $arguments }
$lock = $app = $watch = $null
try {
    if ($Mode -eq 'locked') {
        $path = Join-Path $env:LOCALAPPDATA "NiconeonMyGo/comments/$VideoID.json"
        $lock = [IO.File]::Open($path, 'Open', 'Read', 'None')
    }
    $app = Start-Process -FilePath $exe -ArgumentList $arguments -WorkingDirectory $folder -PassThru
    $watch = [TrialPicker]::Watch($app)
    $handle = Wait-ForControl { if ($app.MainWindowHandle -ne 0) { $app.MainWindowHandle } } 'player'
    $window = [Windows.Automation.AutomationElement]::FromHandle($handle)
    if ($Mode -eq 'manual') {
        $field = Wait-ForControl { Find-NamedElement $window '動画ID' } 'ID input'
        $value = $field.GetCurrentPattern([Windows.Automation.ValuePattern]::Pattern)
        $value.SetValue($VideoID.ToUpperInvariant())
        Wait-ForControl { if ($value.Current.Value -ceq $VideoID.ToUpperInvariant()) { $true } } 'entered ID' | Out-Null
        Invoke-PlayerButton 'コメント取得'
    }
    Wait-ForControl { Find-NamedElement $window $Notice } $Notice | Out-Null
    if ($Notice.StartsWith('保存済みコメント')) {
        Wait-ForControl { Find-NamedElement $window '再取得' } 'retry after fallback' | Out-Null
    }
    # Check that playback continued without asking the player to restart it.
    $position = Get-PlayerRange '再生位置'
    $before = $position.Current.Value
    Wait-ForControl {
        if ($app.MainWindowTitle.Contains('再生中') -and $position.Current.Value -gt $before + 0.25) { $true }
    } 'advancing video after comment request' | Out-Null
    Write-Output "PID $($app.Id) $Notice, uninterrupted video $before -> $($position.Current.Value)s"
    $position = Pause-AtStart -Exact
    Test-SeekPicture 0 $Cue
    if ($Mode -eq 'danmaku-2x') { Select-Speed '2×' }
    if ($Mode -in 'danmaku','danmaku-2x') { . "$PSScriptRoot/danmaku-smoke.ps1" }
    Invoke-PlayerButton '再生'
    Wait-ForControl { if ($position.Current.Value -gt 0.25) { $true } } 'continuing video' | Out-Null
    Write-Output "PID $($app.Id) $Notice, video advanced to $($position.Current.Value)s"
    if ($Mode -eq 'switch') {
        Send-LocalDrop $replacement
        Wait-ForSwitch $replacement
        $position = Get-PlayerRange '再生位置'
        Wait-ForControl { if ($position.Current.Value -gt 0.25) { $true } } 'replacement playing' | Out-Null
        if (Find-NamedElement $window $Notice) { throw 'Saved notice leaked across video switch' }
        $position = Pause-AtStart -Exact
        Test-SeekPicture 0 'hidden'
    }
    if (!$app.CloseMainWindow() -or !$app.WaitForExit(10000) -or $app.ExitCode -ne 0) { throw 'Player failed to exit' }
} finally {
    if ($watch) { $watch.Dispose() }
    if ($app) {
        if (!$app.HasExited) { $app.Kill(); $app.WaitForExit(10000) | Out-Null }
        $app.Dispose()
    }
    if ($lock) { $lock.Dispose() }
}
