# Exercise the packaged player's normal startup on a disposable Windows runner.
$ErrorActionPreference = 'Stop'
if ($env:GITHUB_ACTIONS -ne 'true' -or $env:RUNNER_ENVIRONMENT -ne 'github-hosted') {
    throw 'Use the Windows workflow for this packaged application test.'
}
Add-Type -AssemblyName UIAutomationClient,UIAutomationTypes

function Wait-ForPlayer([scriptblock]$Check, [string]$Stage) {
    $clock = [Diagnostics.Stopwatch]::StartNew()
    do {
        $app.Refresh()
        if ($app.HasExited) { throw "Player exited during $Stage" }
        $result = & $Check
        if ($null -ne $result) { return $result }
        Start-Sleep -Milliseconds 100
    } while ($clock.Elapsed.TotalSeconds -lt 20)
    throw "Timed out during $Stage"
}

function Find-Control([string]$Name) {
    $condition = [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::NameProperty, $Name)
    return $window.FindFirst([Windows.Automation.TreeScope]::Descendants, $condition)
}

$zip = 'dist/NiconeonMyGo-win-x64.zip'
$expected = ((Get-Content dist/SHA256SUMS.txt -Raw).Trim() -split '  ')[0]
if ((Get-FileHash $zip -Algorithm SHA256).Hash -ne $expected) { throw 'Bad checksum' }
$folder = Join-Path $env:RUNNER_TEMP ("Niconeon settings " + [Guid]::NewGuid())
Expand-Archive -LiteralPath $zip -DestinationPath $folder
if ((Get-Content "$folder/SOURCE.txt" -Raw).Trim() -ne (git rev-parse HEAD)) { throw 'Wrong source revision' }
$exe = Join-Path $folder 'NiconeonMyGo.exe'
$clip = Join-Path $folder '合成 動画.mp4'
Copy-Item testdata/silent.mp4 $clip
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
        $handle = Wait-ForPlayer { if ($app.MainWindowHandle -ne 0) { $app.MainWindowHandle } } 'startup'
        $window = [Windows.Automation.AutomationElement]::FromHandle($handle)
        $slider = Wait-ForPlayer { Find-Control '音量' } 'volume'
        $range = $slider.GetCurrentPattern([Windows.Automation.RangeValuePattern]::Pattern)
        $volume = $range.Current.Value
        if ($volume -ne $case.Volume -or [bool](Find-Control $notice) -ne [bool]$case.Warn) {
            throw "Unexpected volume or settings notice in $($case.Name)"
        }
        $overlay = (Find-Control '弾幕').GetCurrentPattern([Windows.Automation.TogglePattern]::Pattern)
        if ($overlay.Current.ToggleState -ne 'On') { throw "Expected visible by default in $($case.Name)" }
        $size = Wait-ForPlayer { Find-Control '文字サイズ 26' } 'default font size'
        if ($case.Warn) {
            $overlay.Toggle()
            Wait-ForPlayer { if ($overlay.Current.ToggleState -eq 'Off') { $true } } 'session-only toggle' | Out-Null
            $size.GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
            $field = Wait-ForPlayer { Find-Control '標準文字サイズ' } 'font size editor'
            $value = $field.GetCurrentPattern([Windows.Automation.ValuePattern]::Pattern)
            $value.SetValue('39')
            Wait-ForPlayer { if ($value.Current.Value -eq '39') { $true } } 'typed size' | Out-Null
            (Find-Control '適用').GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
            Wait-ForPlayer { Find-Control '文字サイズ 39' } 'session-only size change' | Out-Null
            if (!(Find-Control $notice)) { throw 'Lost recovery notice' }
        }
        if ($case.Name -eq 'valid') {
            $range.SetValue(36)
            Wait-ForPlayer { if ($range.Current.Value -eq 36) { $true } } 'session volume change' | Out-Null
        }
        foreach ($label in @('一時停止', '再生')) {
            $button = Wait-ForPlayer { Find-Control $label } $label
            $button.GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
        }
        $position = (Find-Control '再生位置').GetCurrentPattern([Windows.Automation.RangeValuePattern]::Pattern)
        $before = $position.Current.Value
        $after = Wait-ForPlayer { if ($position.Current.Value -gt $before + 0.2) { $position.Current.Value } } 'resumed video'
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
