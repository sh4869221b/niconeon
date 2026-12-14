# Only TestWindowsPackagedOffline supplies the isolated profile and fixture.
param([ValidateSet('enable','restart','resume','cancelWatch','cancelThreads')][string]$Mode)
. "$PSScriptRoot/smoke.ps1" -PrepareOnly
if ($env:HTTPS_PROXY -notmatch '^http://127\.0\.0\.1:\d+$' -or $env:HTTP_PROXY -ne $env:HTTPS_PROXY -or
    !$env:SSL_CERT_FILE -or $env:NO_PROXY) {
    throw 'No loopback guest fixture'
}

function Wait-ForLabel([string]$Text) {
    Wait-ForControl { Find-NamedElement $window $Text } $Text | Out-Null
}

function Get-OfflineToggle {
    $box = Wait-ForControl { Find-NamedElement $window 'オフラインモード' } 'offline checkbox'
    return $box.GetCurrentPattern([Windows.Automation.TogglePattern]::Pattern)
}

function Switch-Offline([string]$Expected) {
    $toggle = Get-OfflineToggle
    if ($toggle.Current.ToggleState -eq $Expected) { throw "Offline already $Expected" }
    $toggle.Toggle()
    Wait-ForControl { if ($toggle.Current.ToggleState -eq $Expected) { $true } } "offline $Expected" | Out-Null
    Write-Output "PID $($app.Id) offline $Expected"
}

function Test-OfflineSource([string]$ID, [string]$Notice) {
    Wait-ForLabel $ID
    Wait-ForLabel $Notice
    Wait-ForLabel '再読み込み'
    if ($Notice.StartsWith('保存済みコメント')) { Wait-ForLabel 'オフライン' }
    if ((Get-OfflineToggle).Current.ToggleState -ne 'On' -or (Find-NamedElement $window '再取得')) {
        throw "Unexpected source for $ID"
    }
    Write-Output "PID $($app.Id) offline $ID $Notice"
}

function Set-OfflineID([string]$ID, [string]$Notice, [string]$Cue) {
    if (Find-NamedElement $window 'ID 変更') { Invoke-PlayerButton 'ID 変更' }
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

$first = Join-Path $folder 'オフライン [SM9].mp4'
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
            Invoke-PlayerButton '再読み込み'
            Test-OfflineSource 'sm9' $invalid
            Test-SeekPicture 0 'hidden'
        } finally { $lock.Dispose() }
        Invoke-PlayerButton '再読み込み'
        Test-OfflineSource 'sm9' $two
        Test-SeekPicture 0 'yellow'
        Set-OfflineID 'sm10' $missing 'hidden'
        Set-OfflineID 'sm11' $invalid 'hidden'
        Set-OfflineID 'sm12' $invalid 'hidden'
        Set-OfflineID 'so9' '保存済みコメント 0 件' 'hidden'
        Invoke-PlayerButton '再生'
        Test-PlaybackSpeed 'Video alone' 1.5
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
