# Dot-sourced by settings-smoke.ps1 against the verified, extracted EXE.
function Test-SettingsWindow {
    $mode = 'settings window'
    $env:APPDATA = $env:LOCALAPPDATA = Join-Path $folder $mode
    $path = Join-Path $env:APPDATA 'NiconeonMyGo/settings.json'
    New-Item -ItemType Directory -Path (Split-Path $path) | Out-Null
    $body = '{"version":1,"volumePercent":37,"playbackRatePercent":200,"playbackRatePresetsPercent":[75,100,115,200]}'
    [IO.File]::WriteAllText($path, $body)
    [IO.File]::SetLastWriteTimeUtc($path, [DateTime]::UnixEpoch)
    foreach ($restart in $false,$true) {
        $app = Start-Process -FilePath $exe -ArgumentList ('--demo "{0}"' -f $clip) -WorkingDirectory $folder -PassThru
        $watch = [TrialPicker]::Watch($app)
        try {
            $handle = Wait-ForControl { if ($app.MainWindowHandle -ne 0) { $app.MainWindowHandle } } 'player HWND'
            $window = [Windows.Automation.AutomationElement]::FromHandle($handle)
            Wait-ForControl { Find-NamedElement $window '同期デモ（合成コメント・通信なし）' } 'demo' | Out-Null
            $loginState = Wait-ForControl { Find-NamedElement $window '未ログイン' } 'passive login state'
            if ($loginState.Current.IsKeyboardFocusable -or (Find-NamedElement $window 'ニコニコ公式ログイン')) {
                throw 'Login must not be actionable in the player'
            }
            $playerBounds = $window.Current.BoundingRectangle
            if (!$restart) {
                # Use the actual pointer on the video and on the menu item.
                [TrialDrop]::RightClick($app.Id, $playerBounds.X + $playerBounds.Width/2, $playerBounds.Y + $playerBounds.Height/2)
                $item = Wait-ForControl { Find-NamedElement $window '設定' } 'settings menu item'
                $r = $item.Current.BoundingRectangle
                [TrialDrop]::Pointer($app.Id, $r.X + $r.Width/2, $r.Y + $r.Height/2, $r.X + $r.Width/2, $r.Y + $r.Height/2)
                Wait-PlayerMenuClosed
                $first = Wait-PlayerWindow '設定'
                $editor = [Windows.Automation.AutomationElement]::FromHandle($first)
                Wait-ForControl { if ((Find-NamedElement $editor '弾幕を表示').Current.HasKeyboardFocus) { $true } } 'initial focus' | Out-Null
                Wait-ForControl { Find-NamedElement $editor 'ニコニコ公式ログイン' } 'login action in settings only' | Out-Null
                [PresetKeys]::Press($app.Id, $first, 'M')
                [PresetKeys]::Press($app.Id, $first, 'F11')
                $field = (Find-NamedElement $editor '標準文字サイズ').GetCurrentPattern([Windows.Automation.ValuePattern]::Pattern)
                $field.SetValue('39')
                Wait-ForControl { if ($field.Current.Value -ceq '39') { $true } } 'unapplied size' | Out-Null
                Test-PlaybackSpeed 'Right click, editing with settings open' 2
                if (!(Find-NamedElement $window '消音') -or !$playerBounds.Equals($window.Current.BoundingRectangle)) {
                    throw 'Settings shortcuts changed the player'
                }
                [TrialPlayerWindow]::Command($app.Id, $handle, '設定', $true)
                Wait-ForControl { if ([TrialPlayerWindow]::IsIconic($first)) { $true } } 'minimized settings' | Out-Null
                Pause-AtStart -Exact | Out-Null
                Test-SeekPicture 0 'yellow'
                Send-PresetKey Apps
                Wait-PresetFocus '動画を開く'
                Send-PresetKey End
                Wait-PresetFocus '全画面'
                foreach ($name in '速度を編集','文字サイズ 26','設定','オフラインモード') {
                    Send-PresetKey Up
                    Wait-PresetFocus $name
                }
                Send-PresetKey Down
                Wait-PresetFocus '設定'
                Send-PresetKey Enter
                if ((Wait-PlayerWindow '設定') -ne $first -or $field.Current.Value -cne '39') {
                    throw 'Reopening settings duplicated the window or reset an uncommitted edit'
                }
                # The still visible editor must not block the player. The
                # speed shortcut must target it without losing the size draft.
                $button = (Find-NamedElement $window 'メニュー').Current.BoundingRectangle
                $x = $button.X + $button.Width/2
                $y = $button.Y + $button.Height/2
                [TrialDrop]::Pointer($app.Id, $x, $y, $x, $y)
                Wait-ForControl {
                    if ([TrialPlayerWindow]::GetForegroundWindow() -eq $handle) {
                        Find-NamedElement $window 'プレーヤーメニュー'
                    }
                } "menu on first click at ($x, $y) in player $handle with settings $first open" 6 | Out-Null
                Invoke-PlayerButton '速度を編集'
                Wait-PlayerMenuClosed
                if ((Wait-PlayerWindow '設定') -ne $first -or $field.Current.Value -cne '39') {
                    throw 'Speed shortcut replaced the open settings window or lost the font draft'
                }
                Wait-ForControl { if ((Find-NamedElement $editor '追加する速度').Current.HasKeyboardFocus) { $true } } 'speed shortcut focus' | Out-Null
                [PresetKeys]::Press($app.Id, $first, 'Escape')
                Wait-PlayerWindowClosed '設定'
                Test-SeekPicture 0 'yellow'
                Test-PlayerMenuItem '文字サイズ 26'
                if ([IO.File]::ReadAllText($path) -cne $body -or [IO.File]::GetLastWriteTimeUtc($path) -ne [DateTime]::UnixEpoch) {
                    throw 'Opening, restoring, editing or canceling wrote settings'
                }
                Write-Output "Player HWND $handle, right-click settings HWND $first restored by Menu key and reused by speed shortcut with draft 39. Esc restored focus, size 26 unchanged, no write."

                Invoke-PlayerMenuItem '設定'
                $toggle = Get-DanmakuToggle
                Use-SettingsWindow {
                    Wait-PresetFocus '弾幕を表示'
                    Send-PresetKey Space
                    Wait-ForControl { if ($toggle.Current.ToggleState -eq 'Off') { $true } } 'settings to player visibility' | Out-Null
                    $toggle.Toggle()
                    $box = (Find-NamedElement $window '弾幕を表示').GetCurrentPattern([Windows.Automation.TogglePattern]::Pattern)
                    Wait-ForControl { if ($box.Current.ToggleState -eq 'On') { $true } } 'player to settings visibility' | Out-Null
                    $offline = (Find-NamedElement $window 'オフラインモード').GetCurrentPattern([Windows.Automation.TogglePattern]::Pattern)
                    $offline.Toggle()
                    Wait-ForControl { if ($offline.Current.ToggleState -eq 'On') { $true } } 'offline' | Out-Null
                    $field = (Find-NamedElement $window '標準文字サイズ').GetCurrentPattern([Windows.Automation.ValuePattern]::Pattern)
                    $field.SetValue('39')
                    Wait-ForControl { if ($field.Current.Value -ceq '39') { $true } } 'new size' | Out-Null
                    Invoke-PlayerButton '適用'
                }
                Test-SeekPicture 0 'yellow'
                Test-PlayerMenuItem '文字サイズ 39'
                if ((Get-OfflineState) -ne 'On') { throw 'Settings did not turn on offline mode' }
                Invoke-PlayerMenuItem '設定'
                $again = Wait-PlayerWindow '設定'
                $editor = [Windows.Automation.AutomationElement]::FromHandle($again)
                $goal = Wait-ForControl { Find-NamedElement $editor '過去コメントを指定件数まで自動取得' } 'past comment goal'
                $value = $goal.GetCurrentPattern([Windows.Automation.ValuePattern]::Pattern)
                if ($value.Current.Value -ne 'オフ') { throw 'Past comments must be off by default' }
                $goal.SetFocus()
                $goal.GetCurrentPattern([Windows.Automation.ExpandCollapsePattern]::Pattern).Expand()
                $choice = Wait-ForControl { Find-NamedElement $editor '300 件' } 'bounded past comment choice'
                $choice.GetCurrentPattern([Windows.Automation.SelectionItemPattern]::Pattern).Select()
                Wait-ForControl { if ($value.Current.Value -eq '300 件') { $true } } 'selected past comment goal' | Out-Null
                $field = Wait-ForControl { Find-NamedElement $editor '過去コメントの目標件数' } 'editable goal'
                $field.SetFocus()
                $entry = $field.GetCurrentPattern([Windows.Automation.ValuePattern]::Pattern)
                Wait-ForControl { if ($entry.Current.Value -eq '300') { $true } } 'preset to editable goal' | Out-Null
                $entry.SetValue('1200')
                Wait-ForControl { if ($entry.Current.Value -eq '1200') { $true } } 'entered past comment goal' | Out-Null
                $apply = Wait-ForControl { Find-NamedElement $editor '件数を適用' } 'apply entered goal'
                $apply.GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
                Wait-ForControl { if ($value.Current.Value -eq '1200 件') { $true } } 'applied custom goal' | Out-Null
                if (Find-NamedElement $editor 'ニコニコ公式ログイン') { throw 'Login offered while offline' }
                [TrialPlayerWindow]::Command($app.Id, $handle, '設定', $false)
                Wait-PlayerWindowClosed '設定'
                Write-Output "Two-way visibility, offline and size 39 applied while paused. Close button and Windows close command on HWND $again returned to menu."
            } else {
                Invoke-PlayerMenuItem '設定'
                $again = Wait-PlayerWindow '設定'
                $editor = [Windows.Automation.AutomationElement]::FromHandle($again)
                $size = Wait-ForControl { Find-NamedElement $editor '標準文字サイズ' } 'restored size'
                $offline = (Find-NamedElement $editor 'オフラインモード').GetCurrentPattern([Windows.Automation.TogglePattern]::Pattern)
                $goal = Wait-ForControl { Find-NamedElement $editor '過去コメントを指定件数まで自動取得' } 'restored past comment goal'
                if ($goal.GetCurrentPattern([Windows.Automation.ValuePattern]::Pattern).Current.Value -ne '1200 件' -or
                    $size.GetCurrentPattern([Windows.Automation.ValuePattern]::Pattern).Current.Value -cne '39' -or
                    $offline.Current.ToggleState -ne 'On' -or (Get-PlayerRange '音量').Current.Value -ne 37) {
                    throw 'Reopened settings lost preferences'
                }
                Test-PlaybackSpeed 'Restarted, settings still open' 2
                Write-Output "Restarted at 37% volume, offline, size 39. Closing player HWND $handle with settings HWND $again open."
            }
            if (!$app.CloseMainWindow() -or !$app.WaitForExit(10000) -or $app.ExitCode -ne 0) {
                throw 'Player and settings did not exit together'
            }
        } finally {
            $watch.Dispose()
            if (!$app.HasExited) { $app.Kill(); $app.WaitForExit(10000) | Out-Null }
            $app.Dispose()
        }
        $saved = [IO.File]::ReadAllText($path) | ConvertFrom-Json
        if ($saved.version -ne 1 -or $saved.volumePercent -ne 37 -or !$saved.offline -or $saved.danmakuHidden -or
            $saved.pastCommentGoal -ne 1200 -or $saved.danmakuFontSize -ne 39 -or $saved.playbackRatePercent -ne 200 -or
            ($saved.playbackRatePresetsPercent -join ',') -cne '75,100,115,200') { throw 'Unexpected saved profile' }
    }
}
Test-SettingsWindow
