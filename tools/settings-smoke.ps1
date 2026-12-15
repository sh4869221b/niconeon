# Exercise the packaged player's normal startup on a disposable Windows runner.
. "$PSScriptRoot/smoke.ps1" -PrepareOnly
$notice = '設定を読み込めません。既定値を使い、設定ファイルは上書きしません。'
foreach ($case in @(
    @{Name='missing'; Volume=50}
    @{Name='valid'; Volume=37; Body=' { "version": 1, "volumePercent": 37 } '}
    @{Name='corrupt'; Volume=50; Body='{"version":1,'; Warn=$true}
    @{Name='invalid visibility'; Volume=50; Body='{"version":1,"danmakuHidden":null}'; Warn=$true}
    @{Name='invalid size'; Volume=50; Body='{"version":1,"volumePercent":37,"danmakuFontSize":73}'; Warn=$true}
    @{Name='future'; Volume=50; Body='{"version":2,"volumePercent":92}'; Warn=$true}
    @{Name='locked'; Volume=50; Body='{"version":1,"volumePercent":12,"danmakuHidden":true}'; Warn=$true}
)) {
    $env:APPDATA = Join-Path $folder ("設定 " + $case.Name)
    $env:LOCALAPPDATA = Join-Path $env:APPDATA 'Local'
    New-Item -ItemType Directory -Path $env:LOCALAPPDATA -Force | Out-Null
    $path = Join-Path $env:APPDATA 'NiconeonMyGo/settings.json'
    $lock = $app = $null
    if ($case.Body) {
        New-Item -ItemType Directory -Path (Split-Path $path) | Out-Null
        [IO.File]::WriteAllText($path, $case.Body)
        [IO.File]::SetLastWriteTimeUtc($path, [DateTime]::UnixEpoch)
    }
    try {
        if ($case.Name -eq 'locked') { $lock = [IO.File]::Open($path, 'Open', 'Read', 'None') }
        $app = Start-Process -FilePath $exe -ArgumentList ('"{0}"' -f $clip) -WorkingDirectory $folder -PassThru
        $handle = Wait-ForControl { if ($app.MainWindowHandle -ne 0) { $app.MainWindowHandle } } 'startup'
        $window = [Windows.Automation.AutomationElement]::FromHandle($handle)
        $slider = Wait-ForControl { Find-NamedElement $window '音量' } 'volume'
        $range = $slider.GetCurrentPattern([Windows.Automation.RangeValuePattern]::Pattern)
        $volume = $range.Current.Value
        if ($volume -ne $case.Volume -or [bool](Find-NamedElement $window $notice) -ne [bool]$case.Warn) {
            throw "Unexpected volume or settings notice in $($case.Name)"
        }
        $overlay = (Find-NamedElement $window '弾幕').GetCurrentPattern([Windows.Automation.TogglePattern]::Pattern)
        if ($overlay.Current.ToggleState -ne 'On') { throw "Expected visible by default in $($case.Name)" }
        Test-PlayerMenuItem '文字サイズ 26'
        if ($case.Warn) {
            $overlay.Toggle()
            Wait-ForControl { if ($overlay.Current.ToggleState -eq 'Off') { $true } } 'session-only toggle' | Out-Null
            Invoke-PlayerMenuItem '文字サイズ 26'
            Use-SettingsWindow {
                if (!(Find-NamedElement $window $notice)) { throw 'Missing recovery notice in settings' }
                $field = Wait-ForControl { Find-NamedElement $window '標準文字サイズ' } 'font size editor'
                $value = $field.GetCurrentPattern([Windows.Automation.ValuePattern]::Pattern)
                $value.SetValue('39')
                Wait-ForControl { if ($value.Current.Value -eq '39') { $true } } 'typed size' | Out-Null
                (Find-NamedElement $window '適用').GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
            }
            Test-PlayerMenuItem '文字サイズ 39'
            if (!(Find-NamedElement $window $notice)) { throw 'Lost recovery notice' }
        }
        if ($case.Name -eq 'valid') {
            $range.SetValue(36)
            Wait-ForControl { if ($range.Current.Value -eq 36) { $true } } 'session volume change' | Out-Null
        }
        foreach ($label in @('一時停止', '再生')) {
            $button = Wait-ForControl { Find-NamedElement $window $label } $label
            $button.GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
        }
        $position = (Find-NamedElement $window '再生位置').GetCurrentPattern([Windows.Automation.RangeValuePattern]::Pattern)
        $before = $position.Current.Value
        $after = Wait-ForControl { if ($position.Current.Value -gt $before + 0.2) { $position.Current.Value } } 'resumed video'
        if (!$app.CloseMainWindow() -or !$app.WaitForExit(10000) -or $app.ExitCode -ne 0) { throw 'Player failed to exit' }
    } finally {
        if ($app) {
            if (!$app.HasExited) { $app.Kill(); $app.WaitForExit(10000) | Out-Null }
            $app.Dispose()
        }
        if ($lock) { $lock.Dispose() }
    }
    if ($case.Body) {
        if ([IO.File]::ReadAllText($path) -cne $case.Body -or [IO.File]::GetLastWriteTimeUtc($path) -ne [DateTime]::UnixEpoch) {
            throw 'Startup, playback or shutdown rewrote the settings'
        }
    } elseif (Test-Path -LiteralPath $path) {
        throw 'First run wrote a settings file'
    }
    Write-Output ('{0}: {1}%, notice={2}, visible at size 26 by default, resumed {3:F3}s -> {4:F3}s, no settings write' -f $case.Name, $volume, [bool]$case.Warn, $before, $after)
}

. "$PSScriptRoot/preset-smoke.ps1" -KeysOnly
. "$PSScriptRoot/settings-window-smoke.ps1"
