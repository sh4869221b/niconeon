# Only TestWindowsPackagedCommentCache/LocalHistory creates this profile.
. "$PSScriptRoot/smoke.ps1" -PrepareOnly
. "$PSScriptRoot/playing-rate-smoke.ps1"
if ($env:HTTPS_PROXY -notmatch '^http://127\.0\.0\.1:\d+$' -or !$env:SSL_CERT_FILE -or $env:NO_PROXY) {
    throw 'No loopback guest fixture'
}

function Measure-HistoryPlayback([int]$Count) {
    $position = Get-PlayerRange '再生位置'
    $open = (Find-NamedElement $window '開く').Current.BoundingRectangle
    $right = (Find-NamedElement $window 'メニュー').Current.BoundingRectangle.Right
    $bottom = (Find-NamedElement $window '再生位置').Current.BoundingRectangle.Top
    $image = [Drawing.Bitmap]::new([int]($right - $open.Left), [int]($bottom - $open.Bottom))
    $graphics = [Drawing.Graphics]::FromImage($image)
    try {
        Invoke-PlayerButton '再生'
        Wait-ForControl { if ($position.Current.Value -gt 0.25) { $true } } 'advancing playback' | Out-Null
        $timer = [Diagnostics.Stopwatch]::StartNew()
        $sample = Measure-RunningFile $null
        $app.Refresh()
        Write-Host ('HISTORY rows={0} workingSetMiB={1:F1} privateMiB={2:F1} clock={3:F3}x picture={4:F3}x' -f
            $Count, ($app.WorkingSet64/1MB), ($app.PrivateMemorySize64/1MB), $sample.ClockRate, $sample.PictureRate)
        if ([Math]::Abs($sample.ClockRate-2) -gt 0.2 -or [Math]::Abs($sample.PictureRate-2) -gt 0.2) {
            throw 'Expected the media clock and the rendered marker to advance at 2x'
        }
    } finally { $graphics.Dispose(); $image.Dispose() }
}

$sample = Join-Path $folder '履歴 [sm9].mp4'
Copy-Item -LiteralPath $clip -Destination $sample
$app = Start-Process -FilePath $exe -ArgumentList ('"{0}"' -f $sample) -WorkingDirectory $folder -PassThru
$watch = [TrialPicker]::Watch($app)
try {
    $handle = Wait-ForControl { if ($app.MainWindowHandle -ne 0) { $app.MainWindowHandle } } 'player'
    $window = [Windows.Automation.AutomationElement]::FromHandle($handle)
    Wait-ForControl { Find-NamedElement $window 'コメント 1 件' } 'guest comment' | Out-Null
    Pause-AtStart -Exact | Out-Null
    Select-Speed '2×'
    Measure-HistoryPlayback 1
    Pause-AtStart -Exact | Out-Null
    Use-CommentWindow {
        Invoke-PlayerButton '履歴に追加'
        Wait-ForControl { Find-NamedElement $window '新規 1 件を追加' } 'one new row' | Out-Null
        Invoke-PlayerButton '履歴を表示'
        Wait-ForControl {
            if (!(Find-NamedElement $window '新規 1 件を追加') -and (Find-NamedElement $window '差分更新')) {
                Find-NamedElement $window 'コメント履歴 15000 件'
            }
        } 'reloaded history' | Out-Null
    }
    if ((Get-PlayerRange '再生位置').Current.Value -ne 0) { throw 'History moved the paused movie' }
    Measure-HistoryPlayback 15000
    $path = Join-Path $env:LOCALAPPDATA 'NiconeonMyGo/comments/sm9.history.json'
    $before = (Get-FileHash -LiteralPath $path).Hash
    $mediaRange = Get-PlayerRange '再生位置'
    Use-CommentWindow {
        Invoke-PlayerButton '差分更新'
        Wait-ForControl { if (Test-Path -LiteralPath "$env:SSL_CERT_FILE.pending") { $true } } 'pending refresh' 6 | Out-Null
        $at = $mediaRange.Current.Value
        Wait-ForControl { if ($mediaRange.Current.Value -gt $at + 0.25) { $true } } 'playback during refresh' 3 | Out-Null
        Write-Host "HISTORY pending refresh, media $at -> $($mediaRange.Current.Value)"
        Invoke-PlayerButton '更新をキャンセル'
        Wait-ForControl { if (Test-Path -LiteralPath "$env:SSL_CERT_FILE.canceled") { $true } } 'request cancellation' 5 | Out-Null
        Wait-ForControl { Find-NamedElement $window '履歴の操作をキャンセルしました' } 'cancel feedback' | Out-Null
    }
    if ((Get-FileHash -LiteralPath $path).Hash -ne $before) { throw 'Cancellation changed history' }
    Write-Host 'HISTORY refresh canceled during 2x playback, connection closed, file unchanged'
    if (!$app.CloseMainWindow() -or !$app.WaitForExit(10000) -or $app.ExitCode -ne 0) { throw 'Player failed to exit' }
} finally {
    $watch.Dispose()
    if (!$app.HasExited) { $app.Kill(); [void]$app.WaitForExit(10000) }
    $app.Dispose()
}
