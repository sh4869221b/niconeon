# Dot-sourced after menu-smoke.ps1 with the checksum- and source-verified
# EXE, its isolated profile, the sample and process-scoped input helpers.
if ($env:GITHUB_ACTIONS -ne 'true' -or $env:RUNNER_ENVIRONMENT -ne 'github-hosted') {
    throw 'Use the Windows workflow for this packaged application test.'
}

function Get-FilePanel([string]$Opener = '開く') {
    Wait-ForControl {
        $panel = (Find-NamedElement $window 'ファイル一覧').Current.BoundingRectangle
        $open = (Find-NamedElement $window $Opener).Current.BoundingRectangle
        $hide = (Find-NamedElement $window 'ファイルパネルを隠す').Current.BoundingRectangle
        if ($panel.Width -ge 150 -and $panel.Right -lt $open.Left -and $hide -and $panel.Contains($hide)) { $panel }
    } 'file panel to the left of the player' 6
}

function Test-PanelLayout([string]$Stage, [string]$Play, [string]$Mute) {
    $panel = Get-FilePanel
    $bounds = $window.Current.BoundingRectangle
    foreach ($name in '開く','弾幕','メニュー',$Play,'再生位置','再生速度',$Mute,'音量','全画面にする') {
        $item = Find-NamedElement $window $name
        $r = $item.Current.BoundingRectangle
        if (!$item.Current.IsEnabled -or !$bounds.Contains($r) -or $r.Left -le $panel.Right -or
            $r.Width -lt 36 -or $r.Height -lt 16) { throw "$Stage unusable $name at $r" }
    }
    $seek = (Find-NamedElement $window '再生位置').Current.BoundingRectangle
    if ($seek.Width -lt 90) { throw "Collapsed seek bar at $seek" }
    Write-Output "$Stage HWND $handle, player window $bounds, left panel $panel, seek $seek, $Play, $Mute"
}

function Move-FileDivider([int]$Delta) {
    $panel = Get-FilePanel
    $x = [int]$panel.Right
    $y = [int]($panel.Top + $panel.Height/2)
    [TrialDrop]::Pointer($app.Id, $x, $y, $x + $Delta, $y)
    $new = Wait-ForControl {
        $r = (Find-NamedElement $window 'ファイル一覧').Current.BoundingRectangle
        if ($r -and [Math]::Abs($r.Width - $panel.Width - $Delta) -le 2) { $r }
    } "dragged panel by $Delta px from $panel" 5
    Write-Output "Mouse drag ($x,$y) -> ($($x+$Delta),$y), panel $($panel.Width) -> $($new.Width) px"
}

function Switch-FilePanelByKey {
    Send-PresetKey Apps
    Wait-PresetFocus '動画を開く'
    foreach ($label in '再生終了','コメント一覧・NGユーザー','本文フィルター','ファイルパネル') {
        Send-PresetKey Down
        Wait-PresetFocus $label
    }
    Send-PresetKey Enter
    Wait-PlayerMenuClosed
}

function Wait-PanelFullScreen {
    # The native frame can resize before the new UIA tree is published.
    # Check both edges of the header and the absence of the split itself.
    $divider = [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::ControlTypeProperty,
        [Windows.Automation.ControlType]::Separator)
    Wait-ForControl {
        $r = $window.Current.BoundingRectangle
        if (![TrialWindow]::CoversScreen($r.Width, $r.Height)) { return }
        $stamp = '現在日時 ' + [DateTime]::Now.ToString('yyyy/MM/dd HH:mm', [Globalization.CultureInfo]::InvariantCulture)
        $localTime = (Find-NamedElement $window $stamp).Current.BoundingRectangle
        $open = (Find-NamedElement $window '開く').Current.BoundingRectangle
        $menu = (Find-NamedElement $window 'メニュー').Current.BoundingRectangle
        if ($localTime -and $localTime.Left -gt $r.Left + $r.Width/2 -and $localTime.Right -le $menu.Left -and
            $localTime.Top -lt $r.Top + 50 -and $open -and $menu -and $r.Contains($open) -and $r.Contains($menu) -and
            $open.Left - $r.Left -lt 32 -and $r.Right - $menu.Right -lt 32 -and
            !(Find-NamedElement $window 'ファイル一覧') -and
            !$window.FindFirst([Windows.Automation.TreeScope]::Descendants, $divider)) { $r }
    } 'full-width player without panel or divider' 5
}

function Test-PackagedFilePanel {
    $mode = 'file panel'
    $env:APPDATA = $env:LOCALAPPDATA = Join-Path $profileDir $mode
    New-Item -ItemType Directory -Path $env:APPDATA | Out-Null
    if ($panelClip -eq $clip) {
        # The bundled AV case already reported the missing render endpoint.
        $app = Start-Process -FilePath $exe -ArgumentList ('--demo "{0}"' -f $clip) -WorkingDirectory $folder -PassThru
    } else {
        $app = Start-Process -FilePath $exe -WorkingDirectory $folder -PassThru
    }
    $watch = [TrialPicker]::Watch($app)
    try {
        $handle = Wait-ForControl { if ($app.MainWindowHandle -ne 0) { $app.MainWindowHandle } } 'panel player'
        $window = [Windows.Automation.AutomationElement]::FromHandle($handle)
        if ($panelClip -ne $clip) {
            Wait-ForControl { Find-NamedElement $window '動画を開く' } 'start screen' | Out-Null
            if (Find-NamedElement $window 'ファイル一覧') { throw 'Panel shown at startup' }
            Invoke-PlayerMenuItem 'ファイルパネル'
            $initial = Get-FilePanel '動画を開く'
            Invoke-PlayerButton 'ファイルパネルを隠す'
            Wait-ForControl { if (!(Find-NamedElement $window 'ファイル一覧')) { $true } } 'hidden panel' | Out-Null
            Write-Output "Start screen HWND $handle, initial panel hidden, menu opened $initial, starting bundled demo"
            Invoke-PlayerMenuItem '同期デモ'
        }
        Wait-ForControl { Find-NamedElement $window '一時停止' } 'playing demo' | Out-Null
        if (Find-NamedElement $window 'ファイル一覧') { throw 'Unexpected panel on demo playback' }
        [TrialWindow]::Resize($app.Id, $handle, 24, 24, 940, 560)
        $original = Wait-ForControl {
            $r = (Find-NamedElement $window '再生位置').Current.BoundingRectangle
            $bounds = $window.Current.BoundingRectangle
            $full = (Find-NamedElement $window '全画面にする').Current.BoundingRectangle
            if ($bounds.Width -eq 940 -and $r.Width -gt 500 -and $full -and $bounds.Contains($full)) { $r }
        } 'normal player controls' 5

        # Keep the first yellow cue visible long enough on slower runners.
        Pause-AtStart -Exact | Out-Null
        Write-Output "Panel demo $([IO.Path]::GetFileName($panelClip)), checking playback and mixer controls only"
        Invoke-PlayerButton '再生'
        Test-SeekPicture 0 'yellow' -Playing
        $before = (Get-PlayerRange '再生位置').Current.Value
        $timer = [Diagnostics.Stopwatch]::StartNew()
        $bounds = $window.Current.BoundingRectangle
        [TrialDrop]::RightClick($app.Id, $bounds.X + $bounds.Width/2, $bounds.Y + $bounds.Height/2)
        $item = Wait-ForControl { Find-NamedElement $window 'ファイルパネル' } 'panel menu item'
        $r = $item.Current.BoundingRectangle
        [TrialDrop]::Pointer($app.Id, $r.X + $r.Width/2, $r.Y + $r.Height/2, $r.X + $r.Width/2, $r.Y + $r.Height/2)
        Wait-PlayerMenuClosed
        Test-PanelLayout 'Right click' '一時停止' '消音'
        Test-SeekPicture 0 'yellow' -Playing -Split
        Move-FileDivider 72
        $dragged = (Get-FilePanel).Width
        Send-PresetKey Left
        $width = Wait-ForControl {
            $w = (Find-NamedElement $window 'ファイル一覧').Current.BoundingRectangle.Width
            if ($w -gt 150 -and $w -lt $dragged) { $w }
        } 'Left arrow on focused divider' 5
        Test-PlaybackSpeed 'Playing after drag and Left' 1
        $after = (Get-PlayerRange '再生位置').Current.Value
        $elapsed = $timer.Elapsed.TotalSeconds
        Write-Output "Playing $before -> $after s in $elapsed s, keyboard width $dragged -> $width px"
        if ([Math]::Abs($after - $before - $elapsed) -gt 0.4) { throw 'Panel interrupted media clock' }

        $normal = Get-FilePanel
        $before = (Get-PlayerRange '再生位置').Current.Value
        $timer.Restart()
        Invoke-PlayerMenuItem '全画面'
        $screen = Wait-PanelFullScreen
        Test-PlaybackSpeed 'Full screen without panel or divider' 1
        Send-PresetKey F11
        Wait-ForControl {
            if ($bounds.Equals($window.Current.BoundingRectangle) -and $normal.Equals((Get-FilePanel))) { $true }
        } 'F11 restored the playing split' 5 | Out-Null
        $after = (Get-PlayerRange '再生位置').Current.Value
        $elapsed = $timer.Elapsed.TotalSeconds
        Write-Output "Menu to $screen, F11 restored $normal, playing $before -> $after s in $elapsed s"
        if ([Math]::Abs($after - $before - $elapsed) -gt 0.4) { throw 'Full screen interrupted media clock' }
        # No click or SetFocus between leaving full screen and opening the menu.
        Send-PresetKey Apps
        Wait-PresetFocus '動画を開く'
        Send-PresetKey Escape
        Wait-PlayerMenuClosed

        Pause-AtStart -Exact | Out-Null
        Test-SeekPicture 0 'yellow' -Split
        Select-Speed '2×'
        $volume = Get-PlayerRange '音量'
        Wait-ForControl {
            if ($volume.Current.Value -eq 37) { return $true }
            $volume.SetValue(37)
        } 'custom volume' | Out-Null
        Send-PresetKey M
        Wait-ForControl { Find-NamedElement $window '消音解除' } 'mute' | Out-Null
        Switch-Danmaku 'Off'
        (Find-NamedElement $window '再生位置').SetFocus()
        Wait-PresetFocus '再生位置'
        Send-PresetKey Right
        Test-SeekPicture 5 'hidden' -Split
        Switch-FilePanelByKey
        Wait-ForControl {
            if (!(Find-NamedElement $window 'ファイル一覧') -and
                $original.Equals((Find-NamedElement $window '再生位置').Current.BoundingRectangle)) { $true }
        } 'original full-width controls after hiding' 5 | Out-Null
        Switch-FilePanelByKey
        if ((Get-FilePanel).Width -ne $width) { throw 'Reopening lost the adjusted width' }
        (Find-NamedElement $window 'ファイルパネルを隠す').SetFocus()
        Wait-PresetFocus 'ファイルパネルを隠す'
        Send-PresetKey Tab
        Wait-ForControl {
            if (!(Find-NamedElement $window 'ファイルパネルを隠す').Current.HasKeyboardFocus) { $true }
        } 'Tab moved focus off Hide' 5 | Out-Null
        $focus = [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::HasKeyboardFocusProperty, $true)
        $focused = $window.FindAll([Windows.Automation.TreeScope]::Descendants, $focus)
        $names = $focused | ForEach-Object { "$($_.Current.Name) ($($_.Current.ControlType.ProgrammaticName))" }
        Write-Output "Tab from Hide focused $names"
        Send-PresetKey Right
        Wait-ForControl { if ((Get-FilePanel).Width -eq $dragged) { $true } } 'Right arrow expanded panel' 5 | Out-Null
        Send-PresetKey Left
        Wait-ForControl { if ((Get-FilePanel).Width -eq $width) { $true } } 'Left arrow narrowed panel' 5 | Out-Null
        Write-Output "Tab to divider, arrow keys $width -> $dragged -> $width px"
        Test-SeekPicture 5 'hidden' -Split
        [TrialWindow]::Resize($app.Id, $handle, 24, 24, 640, 400)
        Wait-ForControl {
            if ((Get-FilePanel).Width -lt $width) { $true }
        } 'narrower panel' 5 | Out-Null
        Test-PanelLayout 'Narrow' '再生' '消音解除'
        Test-SeekPicture 5 'hidden' -Split
        $small = $window.Current.BoundingRectangle
        $narrow = Get-FilePanel
        Send-PresetKey F11
        $screen = Wait-PanelFullScreen
        Test-SeekPicture 5 'hidden'
        Test-DanmakuState 'Off'
        if (!(Find-NamedElement $window '消音解除') -or (Get-PlayerRange '音量').Current.Value -ne 37) {
            throw 'Full screen changed mute or volume'
        }
        Send-PresetKey Apps
        Wait-PresetFocus '動画を開く'
        $item = Find-NamedElement $window 'ファイルパネル'
        if (!$item -or $item.Current.IsEnabled -or
            $item.GetCurrentPattern([Windows.Automation.TogglePattern]::Pattern).Current.ToggleState -ne 'Off') {
            throw 'Panel menu item should be disabled and unchecked in full screen'
        }
        Send-PresetKey Escape
        Wait-PlayerMenuClosed
        if (!$screen.Equals($window.Current.BoundingRectangle)) { throw 'Menu Escape also exited full screen' }
        Send-PresetKey Escape
        Wait-ForControl {
            if ($small.Equals($window.Current.BoundingRectangle) -and $narrow.Equals((Get-FilePanel))) { $true }
        } 'restored split after full screen' 5 | Out-Null
        Test-SeekPicture 5 'hidden' -Split
        Write-Output "F11 to $screen, panel disabled and unchecked. Menu key and Escape twice restored $small, panel $narrow"
        [TrialWindow]::Maximize($app.Id, $handle, $true)
        Wait-ForControl {
            if ([TrialWindow]::IsZoomed($handle) -and (Get-FilePanel).Width -eq $width) { $true }
        } 'maximized window and restored panel width' 5 | Out-Null
        Test-PanelLayout 'Maximized' '再生' '消音解除'
        Test-DanmakuState 'Off'
        Test-SeekPicture 5 'hidden' -Split
        if ((Get-PlayerRange '音量').Current.Value -ne 37) { throw 'Lost volume' }
        Write-Output 'Menu key toggle, narrow and maximize kept pause at 5s, muted 37%, danmaku off'
        Switch-Danmaku 'On'
        Test-SeekPicture 5 'cyan' -Split
        Send-PresetKey M
        Wait-ForControl { Find-NamedElement $window '消音' } 'unmute' | Out-Null
        if ((Get-PlayerRange '音量').Current.Value -ne 37) { throw 'Volume changed on unmute' }
        Invoke-PlayerButton '再生'
        Move-FileDivider -48
        Test-PlaybackSpeed 'Maximized after drag' 2
        Pause-AtStart -Exact | Out-Null
        Test-SeekPicture 0 'yellow' -Split
        $maxPanel = Get-FilePanel
        Send-PresetKey F11
        $screen = Wait-PanelFullScreen
        Test-SeekPicture 0 'yellow'
        Send-PresetKey Apps
        Wait-PresetFocus '動画を開く'
        Send-PresetKey End
        Wait-PresetFocus '全画面'
        Send-PresetKey Enter
        Wait-PlayerMenuClosed
        Wait-ForControl {
            if ([TrialWindow]::IsZoomed($handle) -and $maxPanel.Equals((Get-FilePanel))) { $true }
        } 'menu restored the maximized split' 5 | Out-Null
        Test-SeekPicture 0 'yellow' -Split
        Write-Output "F11 to $screen, keyboard menu restored maximized panel $maxPanel"
        [TrialWindow]::Maximize($app.Id, $handle, $false)
        Wait-ForControl {
            if (![TrialWindow]::IsZoomed($handle) -and (Get-FilePanel).Width -lt $width - 48) { $true }
        } 'restored narrow window' 5 | Out-Null
        Test-PanelLayout 'Restored' '再生' '消音'
        Test-SeekPicture 0 'yellow' -Split
        Invoke-PlayerButton 'ファイルパネルを隠す'
        Wait-ForControl { if (!(Find-NamedElement $window 'ファイル一覧')) { $true } } 'closed panel' | Out-Null
        Test-PrimaryControls '再生'
        $hidden = (Find-NamedElement $window '再生位置').Current.BoundingRectangle
        Invoke-PlayerMenuItem '全画面'
        $screen = Wait-PanelFullScreen
        Invoke-PlayerMenuItem '全画面'
        Wait-ForControl {
            if ($small.Equals($window.Current.BoundingRectangle) -and !(Find-NamedElement $window 'ファイル一覧') -and
                $hidden.Equals((Find-NamedElement $window '再生位置').Current.BoundingRectangle)) { $true }
        } 'menu left hidden panel hidden' 5 | Out-Null
        Write-Output "Menu to $screen and back to $small kept panel hidden, seek $hidden"
        Invoke-PlayerButton '再生'
        Test-PlaybackSpeed 'Hidden after restore' 2
        Invoke-PlayerMenuItem 'ファイルパネル'
        Send-LocalDrop $replacement
        Wait-ForSwitch $replacement
        Test-PanelLayout 'Drop with panel open' '一時停止' '消音'
        Select-LocalSample '開く' $clip
        Wait-ForSwitch $clip
        Test-PlaybackSpeed 'Picker with panel open' 2
        Test-PanelLayout 'Picker with panel open' '一時停止' '消音'
        if (!$app.CloseMainWindow() -or !$app.WaitForExit(10000) -or $app.ExitCode -ne 0) { throw 'Panel player failed to exit' }
    } finally {
        $watch.Dispose()
        if (!$app.HasExited) { $app.Kill(); $app.WaitForExit(10000) | Out-Null }
        $app.Dispose()
    }
}

function Test-AutomaticDisplay([bool]$Full) {
    $env:APPDATA = $env:LOCALAPPDATA = Join-Path $profileDir "automatic-display-$Full"
    $config = Join-Path $env:APPDATA 'NiconeonMyGo'
    [IO.Directory]::CreateDirectory($config) | Out-Null
    $settings = if ($Full) { '{"version":1,"playbackRatePercent":200,"autoFullScreen":true}' } else {
        '{"version":1,"playbackRatePercent":200,"closePanelOnStart":true,"openPanelOnEnd":true}'
    }
    [IO.File]::WriteAllText((Join-Path $config 'settings.json'), $settings)
    $app = Start-Process -FilePath $exe -WorkingDirectory $folder -PassThru
    $watch = [TrialPicker]::Watch($app)
    try {
        $handle = Wait-ForControl { if ($app.MainWindowHandle -ne 0) { $app.MainWindowHandle } } 'automatic display player'
        $window = [Windows.Automation.AutomationElement]::FromHandle($handle)
        Wait-ForControl { Find-NamedElement $window '動画を開く' } 'empty player' | Out-Null
        Invoke-PlayerMenuItem 'ファイルパネル'
        $before = Get-FilePanel '動画を開く'
        $bounds = $window.Current.BoundingRectangle
        Send-LocalDrop $clip
        Wait-ForSwitch $clip
        Wait-ForControl { if (!(Find-NamedElement $window 'ファイル一覧')) { $true } } 'hidden panel on start' 5 | Out-Null
        if ($Full) { Wait-PanelFullScreen | Out-Null }
        Invoke-PlayerButton '一時停止'
        Wait-ForControl { if ($app.MainWindowTitle.Contains('一時停止')) { $true } } 'pause' | Out-Null
        if ($Full) { Wait-PanelFullScreen | Out-Null }
        if (Find-NamedElement $window 'ファイル一覧') { throw 'Pause restored the panel' }
        # UIA SetValue advances one keyboard step, not directly to the target.
        # Let the entire 16-second fixture run at its saved 2x speed.
        Invoke-PlayerButton '再生'
        Wait-ForControl { if ($app.MainWindowTitle.Contains('再生終了')) { $true } } 'natural finish' 20 | Out-Null
        Wait-ForControl { if ($bounds.Equals($window.Current.BoundingRectangle)) { $true } } 'original window' 5 | Out-Null
        if ($before.Width -ne (Get-FilePanel).Width) { throw 'Panel width changed' }
        # The restored file list can contain this same minute as a modification date.
        $stamp = '現在日時 ' + [DateTime]::Now.ToString('yyyy/MM/dd HH:mm', [Globalization.CultureInfo]::InvariantCulture)
        if (Find-NamedElement $window $stamp) { throw 'Full-screen clock still present after exit' }
        if ($Full) {
            Send-LocalDrop $clip
            Wait-PanelFullScreen | Out-Null
            Invoke-PlayerMenuItem '再生終了'
            Get-FilePanel '動画を開く' | Out-Null
            if (!$bounds.Equals($window.Current.BoundingRectangle)) { throw 'Stop did not restore window' }
        }
        Write-Host "Automatic full screen=$Full, pause and restore at EOF verified"
        if (!$app.CloseMainWindow() -or !$app.WaitForExit(10000) -or $app.ExitCode -ne 0) { throw 'Player failed to exit' }
    } finally {
        $watch.Dispose()
        if (!$app.HasExited) { $app.Kill(); $app.WaitForExit(10000) | Out-Null }
        $app.Dispose()
    }
}
