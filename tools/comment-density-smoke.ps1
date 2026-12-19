# local-comments-smoke.ps1 supplies the verified EXE, isolated profile,
# synthetic 16 s movie, picker and process-scoped loopback guest.
. "$PSScriptRoot/preset-smoke.ps1" -KeysOnly

function Resize-DensityPlayer([int]$Width) {
    $old = (Find-NamedElement $window '再生位置').Current.BoundingRectangle
    [TrialWindow]::Resize($app.Id, $handle, 32, 40, $Width, 500)
    Wait-ForControl {
        $r = (Find-NamedElement $window '再生位置').Current.BoundingRectangle
        if ($r.Width -gt 80 -and $r.Width -ne $old.Width -and $window.Current.BoundingRectangle.Contains($r)) { $true }
    } "seek bar after resize to $Width" 6 | Out-Null
}

function Test-DensityHelp([string]$Expected) {
    $line = Wait-ForControl {
        $text = (Find-NamedElement $window '再生位置').Current.HelpText
        if ($text -and $text.StartsWith($Expected) -and $text.Contains('Home・End')) { ($text -split "`n")[0] }
    } "seek description starting with $Expected" 4
    Write-Output "Seek description: $line"
}

# Inspect the actual control row, including the space where bars would
# have remained after turning the feature off. No desktop images leave memory.
function Test-DensityBars([string]$Expected, [int]$Peak = -1) {
    $samples = Wait-ForControl {
        $r = (Find-NamedElement $window '再生位置').Current.BoundingRectangle
        $thumb = (Find-NamedElement $window '音量').Current.BoundingRectangle.Height
        # Play stays alongside the timeline even when audio wraps below it.
        $play = Find-NamedElement $window '再生'
        if (!$play) { $play = Find-NamedElement $window '一時停止' }
        $row = $play.Current.BoundingRectangle
        if ($r.Width -le $thumb -or $row.Height -lt 20) { return }
        $image = [Drawing.Bitmap]::new([int]$r.Width, [int]$row.Height)
        $graphics = [Drawing.Graphics]::FromImage($image)
        try {
            $graphics.CopyFromScreen([int]$r.Left, [int]$row.Top, 0, 0, $image.Size)
            $heights = [int[]]::new(16)
            $present = foreach ($s in 0..15) {
                $x = [int]($thumb/2 + ($r.Width - $thumb)*($s + 0.5)/16)
                for ($y = [int]($image.Height/2); $y -lt $image.Height; $y++) {
                    $pixel = $image.GetPixel($x, $y)
                    if ($pixel.G -gt $pixel.R + 40 -and $pixel.B -gt $pixel.R + 40 -and
                        [Math]::Abs([int]$pixel.G - $pixel.B) -lt 25) { $heights[$s]++ }
                }
                if ($heights[$s] -ge 2) { $s }
            }
            if (($present -join ' ') -cne $Expected) { return }
            if ($Peak -ge 0 -and ($heights[$Peak] -le $heights[1] -or $heights[$Peak] -le $heights[10])) { return }
            "seek $r, teal heights by video second: $($heights -join ' ')"
        } finally {
            $graphics.Dispose()
            $image.Dispose()
        }
    } "bars at seconds [$Expected], peak $Peak" 4
    Write-Output $samples
}

function Switch-Density([string]$Expected) {
    Invoke-PlayerMenuItem '設定'
    Use-SettingsWindow {
        $box = Find-NamedElement $window 'コメント密度'
        $toggle = $box.GetCurrentPattern([Windows.Automation.TogglePattern]::Pattern)
        if ($toggle.Current.ToggleState -eq $Expected) { throw "Density already $Expected" }
        $toggle.Toggle()
        Wait-ForControl { if ($toggle.Current.ToggleState -eq $Expected) { $true } } "density $Expected" | Out-Null
    }
    Test-DanmakuState 'Off'
    if ((Get-PlayerRange '再生位置').Current.Value -ne 0) { throw 'Settings moved the paused movie' }
}

function Test-DensitySeek([bool]$Visible) {
    $r = (Find-NamedElement $window '再生位置').Current.BoundingRectangle
    $thumb = (Find-NamedElement $window '音量').Current.BoundingRectangle.Height
    $x = [int]($r.Left + $thumb/2 + ($r.Width - $thumb)*4.5/16)
    $dest = [int]($r.Left + $thumb/2 + ($r.Width - $thumb)*10.5/16)
    $y = if ($Visible) { [int]($r.Bottom - 3) } else { [int]($r.Top + $thumb/2) }
    $position = Get-PlayerRange '再生位置'
    [TrialDrop]::Move($app.Id, $x, $y)
    if ($Visible) { Test-DensityHelp '0:04～0:05　コメント 5 件（読み込み分）' } else { Test-DensityHelp '矢印' }
    if ($position.Current.Value -ne 0) { throw 'Hover moved media' }
    [TrialDrop]::Pointer($app.Id, $x, $y, $x, $y)
    $clicked = Wait-ForControl {
        if ([Math]::Abs($position.Current.Value - 4.5) -lt 0.15) { $position.Current.Value }
    } 'click at 4.5 s' 4
    [TrialDrop]::Pointer($app.Id, $x, $y, $dest, $y)
    $dragged = Wait-ForControl {
        if ([Math]::Abs($position.Current.Value - 10.5) -lt 0.15) { $position.Current.Value }
    } 'drag to 10.5 s' 4
    Wait-PresetFocus '再生位置'
    foreach ($step in @(@('Home',0), @('Right',5), @('Left',0))) {
        Send-PresetKey $step[0]
        Wait-ForControl {
            if ($position.Current.Value -eq $step[1] -and $app.MainWindowTitle.Contains('一時停止')) { $true }
        } "paused $($step[0]) to $($step[1])" 4 | Out-Null
    }
    Write-Output "Density=$Visible, seek $r, click=$clicked drag=$dragged Home=0 Right=5 Left=0, paused"
}

Wait-CommentText '保存済みコメント 1 件'
Resize-DensityPlayer 940
Test-DensityBars '0'
if ($Mode -eq 'densityRetry') {
    Invoke-PlayerMenuItem '再取得'
    Wait-ForControl { if (Test-Path -LiteralPath "$env:SSL_CERT_FILE.pending") { $true } } 'held reply' 6 | Out-Null
    Wait-CommentText '取得中…'
    Test-DensityHelp 'コメント取得中'
    Test-DensityBars ''
    Test-PlaybackSpeed 'Pending retry, old cached peak gone' 1
    [IO.File]::WriteAllText("$env:SSL_CERT_FILE.reply", '')
    Wait-CommentText '表示できるコメントはありません'
    Test-DensityHelp 'コメント 0 件（読み込み分）'
    Test-DensityBars ''
    Test-PlaybackSpeed 'Received explicit zero' 1
    Invoke-PlayerMenuItem 'オフラインモード'
    Wait-CommentText '保存済みコメント 0 件'
    Test-DensityHelp 'コメント 0 件（読み込み分）'
    Test-DensityBars ''
    return
}

Send-LocalDrop $replacement
Wait-ForSwitch $replacement
Test-DensityHelp 'コメント未取得'
Test-DensityBars ''
$movie = Join-Path $folder '密度 [sm9].mp4'
Copy-Item -LiteralPath $clip -Destination $movie
# Five scrolling rows enter in second 3 but all were recorded in second 4.
[IO.File]::WriteAllText([IO.Path]::ChangeExtension($movie, 'comments.json'), @'
[{"vposMs":1000,"body":"one","commands":["ue"]},
 {"vposMs":4000,"body":"same","postedAt":"2026-01-01T12:34:56+09:00"},
 {"vposMs":4000,"body":"same"},{"vposMs":4200,"body":"two"},
 {"vposMs":4700,"body":"three"},{"vposMs":4999,"body":"four"},
 {"vposMs":10000,"body":"ten","commands":["shita"]},{"vposMs":60000,"body":"outside"}]
'@)
Send-LocalDrop $movie
Wait-CommentText '同名ファイル 8 件（動画ID一致）'
Test-PlaybackSpeed 'Sidecar peaks' 1
Test-DensityBars '1 4 10' 4
Select-Speed '2×'
Test-PlaybackSpeed 'Sidecar peaks' 2
Test-DensityBars '1 4 10' 4
Pause-AtStart -Exact | Out-Null
Switch-Danmaku 'Off'
Test-DensityBars '1 4 10' 4
Test-DensitySeek $true
Resize-DensityPlayer 680
Test-DensityBars '1 4 10' 4
Test-DensitySeek $true
Switch-Density 'Off'
Test-DensityBars ''
Test-DensitySeek $false
Switch-Density 'On'
Test-DensityBars '1 4 10' 4
Open-CommentFile $known $verified
Test-DensityBars '0 4 10 15'
Invoke-PlayerMenuItem '保存分を表示'
Wait-CommentText '保存済みコメント 1 件'
Test-DensityBars '0'
Switch-Density 'Off'
Test-DensityBars ''
Invoke-PlayerButton '再生'
Test-PlaybackSpeed 'After toggles and manual file to cache' 2
