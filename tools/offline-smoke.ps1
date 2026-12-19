# Only TestWindowsPackagedOffline supplies the isolated profile and fixture.
param([ValidateSet('enable','restart','rewind','resume','cancelWatch','cancelThreads')][string]$Mode)
. "$PSScriptRoot/smoke.ps1" -PrepareOnly
if ($env:HTTPS_PROXY -notmatch '^http://127\.0\.0\.1:\d+$' -or $env:HTTP_PROXY -ne $env:HTTPS_PROXY -or
    !$env:SSL_CERT_FILE -or $env:NO_PROXY) {
    throw 'No loopback guest fixture'
}

function Wait-ForLabel([string]$Text) {
    Wait-ForControl { Find-NamedElement $window $Text } $Text | Out-Null
}

function Switch-Offline([string]$Expected) {
    if ((Get-OfflineState) -eq $Expected) { throw "Offline already $Expected" }
    Invoke-PlayerMenuItem 'オフラインモード'
    if ((Get-OfflineState) -ne $Expected) { throw "Expected offline $Expected" }
    Write-Output "PID $($app.Id) offline $Expected"
}

function Test-OfflineSource([string]$ID, [string]$Notice) {
    Wait-ForLabel $ID
    Wait-ForLabel $Notice
    Test-PlayerMenuItem '再読み込み'
    if ($Notice.StartsWith('保存済みコメント')) { Wait-ForLabel 'オフライン' }
    Test-PlayerMenuItem '再取得' $false
    if ((Get-OfflineState) -ne 'On') {
        throw "Unexpected source for $ID"
    }
    Write-Output "PID $($app.Id) offline $ID $Notice"
}

function Set-OfflineID([string]$ID, [string]$Notice, [string]$Cue) {
    Invoke-PlayerMenuItem '動画IDを指定'
    $field = Wait-ForControl { Find-NamedElement $window '動画ID' } 'ID field'
    $value = $field.GetCurrentPattern([Windows.Automation.ValuePattern]::Pattern)
    $value.SetValue($ID.ToUpperInvariant())
    Wait-ForControl { if ($value.Current.Value -ceq $ID.ToUpperInvariant()) { $true } } 'manual ID' | Out-Null
    Invoke-PlayerButton '保存分を表示'
    Test-OfflineSource $ID $Notice
    Test-SeekPicture 0 $Cue
}

function Test-PausedState([string]$Visible, [string]$Cue) {
    Test-DanmakuState $Visible
    $selector = Wait-ForControl { Find-NamedElement $window '再生速度' } 'rate selector'
    if ($selector.GetCurrentPattern([Windows.Automation.ValuePattern]::Pattern).Current.Value -ne '1.5×') {
        throw 'Rate changed during toggle'
    }
    Test-SeekPicture 5 $Cue
}

# A pointer release can land between keyboard steps. Find a pixel just
# beyond a 5 s boundary in the 16 s sample, then step back into frame 0.
# Use the measured media position, since the track bounds round to pixels.
function Set-FirstFramePosition([switch]$Buttons) {
    $bounds = (Find-NamedElement $window '再生位置').Current.BoundingRectangle
    $frame = $window.Current.BoundingRectangle
    # At some widths (e.g. a 480 px track for 16 seconds), every 5 s
    # boundary lands on an integer pixel and the next pixel is 33 ms
    # later. Change only the window width to reach the original interval.
    foreach ($delta in 0..4) {
        if ($delta) {
            $beforeWidth = $bounds.Width
            [TrialWindow]::Resize($app.Id, $handle, $frame.X, $frame.Y, $frame.Width - $delta, $frame.Height)
            $bounds = Wait-ForControl {
                $next = (Find-NamedElement $window '再生位置').Current.BoundingRectangle
                if ($next.Width -gt 0 -and $next.Width -lt $beforeWidth) { $next }
            } 'resized seek slider' 4
            Write-Output "Adjusted seek slider to $bounds for a position in frame zero"
        }
        # Both MyGo sliders use the same thumb. The seek slider can
        # include a comment histogram below its native track.
        $thumb = (Find-NamedElement $window '音量').Current.BoundingRectangle.Height
        $left = $bounds.Left + $thumb/2
        $track = $bounds.Width - $thumb
        $y = [int]($bounds.Top + $thumb/2)
        foreach ($base in 5, 10, 15) {
            $x = [Math]::Ceiling($left + $track*$base/16)
            [TrialDrop]::Pointer($app.Id, $x, $y, $x, $y)
            $at = Wait-ForControl {
                $sample = $position.Current.Value
                if ([Math]::Abs($sample - $base) -lt 0.1) { $sample }
            } "pointer near ${base}s" 4
            if ($at -lt $base + 0.001 -or $at -ge $base + 0.0166) { continue }
            while ($at -gt 5) {
                $at -= 5
                if ($Buttons) { Invoke-PlayerButton '5秒戻る' } else { $position.SetValue(0) }
                Wait-ForControl { if ([Math]::Abs($position.Current.Value - $at) -lt 0.00001) { $true } } 'five-second step' 4 | Out-Null
            }
            Test-SeekPicture 0 'cyan'
            return
        }
    }
    throw "No seek pixel within the first frame after a five-second boundary: $bounds"
}

function Test-RewindHome([switch]$Playing, [switch]$FirstFrame) {
    $slider = Find-NamedElement $window '再生位置'
    $slider.SetFocus()
    Wait-PresetFocus '再生位置'
    $from = $position.Current.Value
    if ($FirstFrame) {
        if ($from -lt 0.001 -or $from -ge 0.0166) { throw "Expected a visible cue in frame zero, got ${from}s" }
    } elseif ($from -le 5) { throw "Expected Home from beyond five seconds, got ${from}s" }
    Send-PresetKey Home
    if (!$Playing) {
        Wait-ForControl { if ($position.Current.Value -eq 0) { $true } } 'one Home to exact zero' 4 | Out-Null
        Test-SeekPicture 0 'hidden'
        if ((Get-PlayerRange '再生位置').Current.Value -ne 0) { throw 'Rewind did not stay at zero' }
    } else {
        Wait-ForControl { if ($position.Current.Value -lt 1) { $true } } 'rewind while playing' 4 | Out-Null
        Test-SeekPicture 0 'cyan' -Playing
    }
    Write-Output "Home from $from to $($position.Current.Value), playing=$Playing"
}

$first = Join-Path $folder 'オフライン [SM9].mp4'
if ($Mode -eq 'rewind') {
    . "$PSScriptRoot/preset-smoke.ps1" -KeysOnly
    $first = Join-Path $folder '先頭 [sm13].mp4'
}
$second = Join-Path $folder '切替 [nm9].mp4'
Copy-Item -LiteralPath $clip -Destination $first
Copy-Item -LiteralPath $clip -Destination $second
$two = '保存済みコメント 2 件'
$one = '保存済みコメント 1 件'
$missing = 'オフライン・動画のみ（保存分なし）'
$invalid = 'オフライン・動画のみ（保存分を使えません）'

$start = @{FilePath=$exe; PassThru=$true; WorkingDirectory=$folder}
if ($Mode -ne 'enable') { $start.ArgumentList = ('"{0}"' -f $first) }
$app = Start-Process @start
$watch = [TrialPicker]::Watch($app)
try {
    $handle = Wait-ForControl { if ($app.MainWindowHandle -ne 0) { $app.MainWindowHandle } } 'player'
    $window = [Windows.Automation.AutomationElement]::FromHandle($handle)
    if ($Mode -eq 'enable') {
        Wait-ForLabel '動画を開く'
        Switch-Offline 'On'
        Send-LocalDrop $first
        Test-OfflineSource 'sm9' $two
        Select-Speed '1.5×'
        Test-PlaybackSpeed 'First offline drop' 1.5
        $position = Pause-AtStart -Exact
        Test-SeekPicture 0 'yellow'
        $position.SetValue(5)
        Test-PausedState 'On' 'yellow'
        Switch-Danmaku 'Off'
        Test-PausedState 'Off' 'hidden'
    } elseif ($Mode -eq 'restart') {
        Test-OfflineSource 'sm9' $two
        Test-DanmakuState 'Off'
        Test-PlaybackSpeed 'Offline restart' 1.5
        $position = Pause-AtStart -Exact
        Test-SeekPicture 0 'hidden'
        Switch-Danmaku 'On'
        Test-SeekPicture 0 'yellow'
        Send-LocalDrop $second
        Test-OfflineSource 'nm9' $two
        Test-PlaybackSpeed 'Offline switch' 1.5
        $position = Pause-AtStart -Exact
        Test-SeekPicture 0 'cyan'
        Send-LocalDrop $replacement
        Wait-ForSwitch $replacement
        $position = Pause-AtStart -Exact
        Test-SeekPicture 0 'hidden'
        Set-OfflineID 'sm9' $two 'yellow'
        # Make the same file unreadable, then release it. The retry button
        # has to read again in both directions, even on the paused frame.
        $path = Join-Path $env:LOCALAPPDATA 'NiconeonMyGo/comments/sm9.json'
        $lock = [IO.File]::Open($path, 'Open', 'Read', 'None')
        try {
            Invoke-PlayerMenuItem '再読み込み'
            Test-OfflineSource 'sm9' $invalid
            Test-SeekPicture 0 'hidden'
        } finally { $lock.Dispose() }
        Invoke-PlayerMenuItem '再読み込み'
        Test-OfflineSource 'sm9' $two
        Test-SeekPicture 0 'yellow'
        Set-OfflineID 'sm10' $missing 'hidden'
        Set-OfflineID 'sm11' $invalid 'hidden'
        Set-OfflineID 'sm12' $invalid 'hidden'
        Set-OfflineID 'so9' '保存済みコメント 0 件' 'hidden'
        Invoke-PlayerButton '再生'
        Test-PlaybackSpeed 'Video alone' 1.5
    } elseif ($Mode -eq 'rewind') {
        Test-OfflineSource 'sm13' $one
        $position = Pause-AtStart -Exact
        foreach ($speed in 1, 2) {
            Select-Speed "${speed}×"
            $position.SetValue(5)
            Test-SeekPicture 5 'hidden'
            $position.SetValue(10)
            Test-SeekPicture 10 'hidden'
            Test-RewindHome
            Set-FirstFramePosition
            Test-RewindHome -FirstFrame
            Invoke-PlayerButton '再生'
            Test-SeekPicture 0 'cyan' -Playing
            Test-PlaybackSpeed 'Resume after Home' $speed
            $position = Pause-AtStart -Exact
            Set-FirstFramePosition -Buttons
            $from = $position.Current.Value
            if ($from -lt 0.001 -or $from -ge 0.0166) { throw "Not in frame zero at $from" }
            Invoke-PlayerButton '先頭へ戻る'
            Wait-ForControl {
                if ($position.Current.Value -eq 0 -and $app.MainWindowTitle.Contains('一時停止')) { $true }
            } 'paused button rewind to zero' 4 | Out-Null
            Test-SeekPicture 0 'hidden'
            if ($position.Current.Value -ne 0) { throw 'Button rewind did not stay at zero' }
            Write-Output "Button rewind $from to exact zero, paused at ${speed}×"
            Invoke-PlayerButton '再生'
            Test-SeekPicture 0 'cyan' -Playing
            Test-PlaybackSpeed 'Resume after button rewind' $speed
            $position.SetValue(10)
            Wait-ForControl { if ($position.Current.Value -gt 5) { $true } } 'past five seconds' | Out-Null
            Test-RewindHome -Playing
            Test-PlaybackSpeed 'Home while playing' $speed
            $position = Pause-AtStart -Exact
        }
        Select-Speed '1.5×'
    } elseif ($Mode -eq 'resume') {
        Test-OfflineSource 'sm9' $two
        $position = Pause-AtStart -Exact
        Test-SeekPicture 0 'yellow'
        $position.SetValue(5)
        Test-PausedState 'On' 'yellow'
        Switch-Danmaku 'Off'
        Switch-Offline 'Off'
        Test-PausedState 'Off' 'hidden'
        Switch-Danmaku 'On'
        Wait-ForLabel 'コメント 1 件'
        Test-PausedState 'On' 'cyan'
        Invoke-PlayerButton '再生'
        Test-PlaybackSpeed 'Back online' 1.5
    } else {
        if ($Mode -eq 'cancelThreads') {
            Test-OfflineSource 'sm9' $one
            $position = Pause-AtStart -Exact
            Test-SeekPicture 0 'hidden'
            $position.SetValue(5)
            Test-PausedState 'On' 'cyan'
            Switch-Offline 'Off'
        }
        Wait-ForControl { if (Test-Path -LiteralPath "$env:SSL_CERT_FILE.pending") { $true } } 'pending request' 6 | Out-Null
        Wait-ForLabel '取得中…'
        if ($Mode -eq 'cancelWatch') {
            Test-PlaybackSpeed 'Pending watch' 1.5
            $position = Get-PlayerRange '再生位置'
            $before = $position.Current.Value
        } else { Test-PausedState 'On' 'hidden' }
        Switch-Offline 'On'
        Wait-ForControl { if (Test-Path -LiteralPath "$env:SSL_CERT_FILE.canceled") { $true } } 'request cancellation' 5 | Out-Null
        Test-OfflineSource 'sm9' $one
        if ($Mode -eq 'cancelWatch') {
            $after = $position.Current.Value
            if ($after -lt $before -or !$app.MainWindowTitle.Contains('再生中')) { throw 'Reopened or stopped the playing video' }
            Write-Output "Canceled watch while playing, position $before -> $after"
            Test-PlaybackSpeed 'After cancellation' 1.5
            $position = Pause-AtStart -Exact
            Test-SeekPicture 0 'hidden'
            $position.SetValue(5)
        }
        Test-PausedState 'On' 'cyan'
    }
    if (!$app.CloseMainWindow() -or !$app.WaitForExit(10000) -or $app.ExitCode -ne 0) { throw 'Player failed to exit' }
} finally {
    $watch.Dispose()
    if (!$app.HasExited) { $app.Kill(); $app.WaitForExit(10000) | Out-Null }
    $app.Dispose()
}
