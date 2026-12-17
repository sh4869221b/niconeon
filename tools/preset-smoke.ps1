# The offline seek test also uses the process-scoped key helpers.
param([switch]$KeysOnly)
if ($env:GITHUB_ACTIONS -ne 'true' -or $env:RUNNER_ENVIRONMENT -ne 'github-hosted') {
    throw 'Use the Windows workflow for this packaged application test.'
}

# Deliver keyboard input only to this test's MyGo window. No global
# SendKeys, keyboard state, clipboard or changes to another process.
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;

public enum PresetKey { Tab = 9, Enter = 13, Escape = 27, Space = 32, PageUp = 33, PageDown = 34, End = 35, Home = 36, Left = 37, Up = 38, Right = 39, Down = 40, Delete = 46, A = 65, M = 77, Apps = 93, F11 = 122 }

public static class PresetKeys {
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    static extern IntPtr FindWindowExW(IntPtr parent, IntPtr after, string className, string title);
    [DllImport("user32.dll")]
    static extern uint GetWindowThreadProcessId(IntPtr window, out uint owner);
    [DllImport("user32.dll")]
    static extern IntPtr SendMessageTimeoutW(IntPtr window, uint message, IntPtr key, IntPtr detail,
        uint flags, uint timeout, out IntPtr result);

    public static void Press(uint playerId, IntPtr window, PresetKey key) {
        var child = FindWindowExW(window, IntPtr.Zero, "MyGoSurface", null);
        if (child == IntPtr.Zero || GetWindowThreadProcessId(child, out uint owner) == 0 || owner != playerId)
            throw new InvalidOperationException("Unexpected player keyboard target");
        const uint WM_KEYDOWN = 0x100, WM_KEYUP = 0x101, SMTO_ABORTIFHUNG = 2;
        foreach (var message in new[] { WM_KEYDOWN, WM_KEYUP }) {
            var detail = new IntPtr(message == WM_KEYDOWN ? 1 : 0xC0000001L);
            if (SendMessageTimeoutW(child, message, new IntPtr((int)key), detail, SMTO_ABORTIFHUNG, 3000, out _) == IntPtr.Zero)
                throw new InvalidOperationException("Key delivery failed: " + key);
        }
    }
}
'@

function Send-PresetKey([PresetKey]$Key) {
    [PresetKeys]::Press($app.Id, $handle, $Key)
}

function Wait-PresetFocus([string]$Name) {
    Wait-ForControl { if ((Find-NamedElement $window $Name).Current.HasKeyboardFocus) { $true } } "focus on $Name" | Out-Null
}

# Also used by the packaged restart checks with -KeysOnly.
function Wait-PresetValue([string]$Name, [string]$Expected) {
    Wait-ForControl {
        $item = Find-NamedElement $window $Name
        if ($item -and $item.GetCurrentPattern([Windows.Automation.ValuePattern]::Pattern).Current.Value -ceq $Expected) {
            return $item
        }
    } "$Name = $Expected"
}

if ($KeysOnly) { return }

# Win32 message delivery can finish before MyGo builds the next frame.
# Wait for the popup's selection, distinct from the committed trigger value.
$optionType = [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::ControlTypeProperty,
    [Windows.Automation.ControlType]::ListItem)
function Wait-PresetHighlight([string]$Label) {
    $name = [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::NameProperty, $Label)
    $match = [Windows.Automation.AndCondition]::new($optionType, $name)
    Wait-ForControl {
        $option = $window.FindFirst([Windows.Automation.TreeScope]::Descendants, $match)
        if ($option -and $option.GetCurrentPattern([Windows.Automation.SelectionItemPattern]::Pattern).Current.IsSelected) {
            return $true
        }
    } "highlight on $Label" | Out-Null
    Write-Output "Keyboard highlight $Label"
}

function Test-PresetMenu([string]$Current, [string]$Expected, [switch]$ChooseEnd) {
    $selector = Wait-PresetValue '再生速度' $Current
    $selector.SetFocus()
    Wait-PresetFocus '再生速度'
    Send-PresetKey Space
    $options = Wait-ForControl {
        $items = $window.FindAll([Windows.Automation.TreeScope]::Descendants, $optionType)
        if ($items.Count) { return ($items | ForEach-Object { $_.Current.Name }) -join ' ' }
    } 'speed options'
    Write-Output "Keyboard selector $Current, ordered options [$options]"
    if ($options -cne $Expected) { throw "Expected [$Expected]" }
    if ($ChooseEnd) {
        Send-PresetKey End
        Wait-PresetHighlight '2×'
        Wait-PresetValue '再生速度' $Current | Out-Null
        Send-PresetKey Enter
        Wait-PresetValue '再生速度' '2×' | Out-Null
    } else {
        Send-PresetKey Escape
    }
    Wait-ForControl {
        if ($selector.GetCurrentPattern([Windows.Automation.ExpandCollapsePattern]::Pattern).Current.ExpandCollapseState -eq 'Collapsed') { $true }
    } 'closed selector' | Out-Null
}

function Submit-Preset([string]$Text) {
    $field = Wait-ForControl { Find-NamedElement $window '追加する速度' } 'preset input'
    $field.GetCurrentPattern([Windows.Automation.ValuePattern]::Pattern).SetValue($Text)
    Wait-PresetValue '追加する速度' $Text | Out-Null
    Wait-PresetFocus '追加する速度'
    Send-PresetKey Enter
}

function Pause-PresetPlayer {
    Invoke-PlayerButton '一時停止'
    Wait-ForControl { if ($app.MainWindowTitle.Contains('一時停止')) { $true } } 'paused editor test' | Out-Null
    return (Get-PlayerRange '再生位置').Current.Value
}

function Resume-PresetPlayer([double]$Position) {
    $app.Refresh()
    $after = (Get-PlayerRange '再生位置').Current.Value
    if (!$app.MainWindowTitle.Contains('一時停止') -or [Math]::Abs($after - $Position) -gt 0.02) {
        throw "Edit moved or resumed the paused video: $Position to $after"
    }
    Write-Output "Paused edit retained media time $after"
    Invoke-PlayerButton '再生'
    Wait-ForControl { if ($app.MainWindowTitle.Contains('再生中')) { $true } } 'resume after editing' | Out-Null
}

function Test-PresetPlayer([scriptblock]$Exercise, [int]$ExitCode = 0) {
    $mode = 'presets'
    $app = Start-Process -FilePath $exe -ArgumentList ('"{0}"' -f $clip) -WorkingDirectory $folder -PassThru
    $watch = [TrialPicker]::Watch($app)
    try {
        $handle = Wait-ForControl { if ($app.MainWindowHandle -ne 0) { $app.MainWindowHandle } } 'main window'
        $window = [Windows.Automation.AutomationElement]::FromHandle($handle)
        Wait-ForSwitch $clip
        & $Exercise
        if (!$app.CloseMainWindow() -or !$app.WaitForExit(10000) -or $app.ExitCode -ne $ExitCode) {
            throw "Preset test exit $($app.ExitCode), expected $ExitCode"
        }
        Write-Output "Preset test PID $($app.Id) exited with $ExitCode"
    } finally {
        $watch.Dispose()
        if (!$app.HasExited) { $app.Kill(); $app.WaitForExit(10000) | Out-Null }
        $app.Dispose()
    }
    if (Get-ChildItem -Force -LiteralPath (Split-Path $path) -Filter '.settings-*.tmp') { throw 'Leftover settings file' }
}

function Test-SavedPresets([int]$Rate, [string]$Presets = '') {
    $saved = [IO.File]::ReadAllText($path) | ConvertFrom-Json
    $list = $saved.playbackRatePresetsPercent -join ','
    if ($saved.version -ne 1 -or $saved.volumePercent -ne 37 -or $saved.playbackRatePercent -ne $Rate -or $list -cne $Presets) {
        throw "Incorrect saved preferences: $($saved | ConvertTo-Json -Compress)"
    }
    Write-Output "Saved $Rate%, volume 37%, presets [$list] (omitted for factory defaults)"
}

$factory = '0.5× 0.75× 1× 1.25× 1.5× 1.75× 2×'
$added = '0.5× 0.75× 1× 1.15× 1.25× 1.5× 1.75× 2×'
$edited = '0.75× 1× 1.15× 1.25× 1.5× 1.75× 2×'
$old = '{"version":1,"volumePercent":37,"playbackRatePercent":200}'
$path = New-RateProfile 'プリセット' $old
Test-PresetPlayer {
    $at = Pause-PresetPlayer
    Test-PresetMenu '2×' $factory
    Send-PresetKey Apps
    Wait-PresetFocus '動画を開く'
    Send-PresetKey End
    Wait-PresetFocus '全画面'
    Send-PresetKey Up
    Wait-PresetFocus '速度を編集'
    Send-PresetKey Space
    Use-SettingsWindow {
        foreach ($bad in '1.50','NaN','1.234','1000') {
            Submit-Preset $bad
            $reason = if ($bad -eq '1.50') { 'この速度はすでにあります。' } else { '0.5～2 の数値を小数第2位までで入力してください。' }
            Wait-ForControl { Find-NamedElement $window $reason } "rejection of $bad" | Out-Null
            Write-Output "Rejected $bad ($reason)"
        }
        Send-PresetKey Escape
    } -Dismissed
    Test-PresetMenu '2×' $factory
    if ([IO.File]::ReadAllText($path) -cne $old) { throw 'Rejected edit changed the file' }
    Invoke-PlayerMenuItem '速度を編集'
    Use-SettingsWindow { Submit-Preset '1.15' }
    Test-PresetMenu '1.15×' $added
    Switch-Danmaku 'Off'
    Resume-PresetPlayer $at
    Test-PlaybackSpeed 'Custom after paused add' 1.15 0.08
    Send-LocalDrop $replacement
    Wait-ForSwitch $replacement
    Test-DanmakuState 'Off'
    Test-PlaybackSpeed 'Custom after drop' 1.15 0.08
}
Test-SavedPresets 115 '50,75,100,115,125,150,175,200'

Test-PresetPlayer {
    Test-DanmakuState 'Off'
    Test-PlaybackSpeed 'Custom after restart' 1.15 0.08
    Test-PresetMenu '1.15×' $added
    Invoke-PlayerMenuItem '速度を編集'
    Use-SettingsWindow {
        Wait-PresetFocus '追加する速度'
        Send-PresetKey Tab
        Wait-PresetFocus '追加して適用'
        Send-PresetKey Tab
        Wait-PresetFocus '削除する速度'
        Send-PresetKey Space
        Wait-PresetHighlight '1.15×'
        Send-PresetKey Home
        Wait-PresetHighlight '0.5×'
        Send-PresetKey Down
        Wait-PresetHighlight '0.75×'
        Send-PresetKey Up
        Wait-PresetHighlight '0.5×'
        Wait-PresetValue '削除する速度' '1.15×' | Out-Null
        Send-PresetKey Enter
        Wait-PresetValue '削除する速度' '0.5×' | Out-Null
        Send-PresetKey Tab
        Wait-PresetFocus '削除'
        Send-PresetKey Space
    }
    Test-PresetMenu '1.15×' $edited
    Test-PlaybackSpeed 'Deleted inactive choice' 1.15 0.08
    $at = Pause-PresetPlayer
    Test-PresetMenu '1.15×' $edited -ChooseEnd
    Resume-PresetPlayer $at
    Test-PlaybackSpeed 'Keyboard End after edit' 2
}
Test-SavedPresets 200 '75,100,115,125,150,175,200'

Test-PresetPlayer {
    Test-DanmakuState 'Off'
    Test-PresetMenu '2×' $edited
    Test-PlaybackSpeed '2× restart with edited choices' 2
    Select-LocalSample '開く' $replacement
    Wait-ForSwitch $replacement
    Test-DanmakuState 'Off'
    Switch-Danmaku 'On'
    Test-PlaybackSpeed '2× switch with edited choices' 2
    Invoke-PlayerMenuItem '速度を編集'
    Use-SettingsWindow { Invoke-PlayerButton '標準に戻す' }
    Test-PresetMenu '2×' $factory
    Test-PlaybackSpeed 'Playing reset kept 2×' 2
}
Test-SavedPresets 200

Test-PresetPlayer {
    Test-DanmakuState 'On'
    Test-PresetMenu '2×' $factory
    Invoke-PlayerMenuItem '速度を編集'
    Use-SettingsWindow { Invoke-PlayerButton '削除' }
    Test-PresetMenu '1×' '0.5× 0.75× 1× 1.25× 1.5× 1.75×'
    Test-PlaybackSpeed 'Deleted active 2×' 1
    Invoke-PlayerMenuItem '速度を編集'
    Use-SettingsWindow { Submit-Preset '1.63' }
    Wait-PresetValue '再生速度' '1.63×' | Out-Null
    Test-PlaybackSpeed 'Added while playing' 1.63 0.08
    $at = Pause-PresetPlayer
    Invoke-PlayerMenuItem '速度を編集'
    Use-SettingsWindow { Invoke-PlayerButton '標準に戻す' }
    Test-PresetMenu '1×' $factory
    Resume-PresetPlayer $at
    Test-PlaybackSpeed 'Paused reset from custom' 1
}
Test-SavedPresets 100

$path = New-RateProfile '最後の1件' '{"version":1,"volumePercent":37,"playbackRatePercent":200,"playbackRatePresetsPercent":[115,200]}'
Test-PresetPlayer {
    $at = Pause-PresetPlayer
    Invoke-PlayerMenuItem '速度を編集'
    Use-SettingsWindow { Invoke-PlayerButton '削除' }
    Test-PresetMenu '1.15×' '1.15×'
    Invoke-PlayerMenuItem '速度を編集'
    Use-SettingsWindow {
        $delete = Wait-ForControl { Find-NamedElement $window '削除' } 'last preset'
        if ($delete.Current.IsEnabled -or !(Find-NamedElement $window '最後の1件は削除できません。')) { throw 'Last preset can be deleted' }
    }
    Wait-PresetValue '再生速度' '1.15×' | Out-Null
    Resume-PresetPlayer $at
    Test-PlaybackSpeed 'Only remaining choice' 1.15 0.08
}
Test-SavedPresets 115 '115'

$original = [IO.File]::ReadAllText($path)
$lock = [IO.File]::Open($path, 'Open', 'Read', 'Read')
try {
    Test-PresetPlayer {
        Switch-Danmaku 'Off'
        Wait-ForControl { Find-NamedElement $window '設定を保存できませんでした。元の設定は変更していません。' } 'danmaku save refusal' | Out-Null
        Test-DanmakuState 'Off'
        Test-PlaybackSpeed 'Session after denied danmaku save' 1.15 0.08
    } -ExitCode 2
    Test-PresetPlayer {
        Test-DanmakuState 'On'
        Test-PresetMenu '1.15×' '1.15×'
        Invoke-PlayerMenuItem '速度を編集'
        Use-SettingsWindow { Submit-Preset '1.63' }
        Wait-ForControl { Find-NamedElement $window '設定を保存できませんでした。元の設定は変更していません。' } 'preset save refusal' | Out-Null
        Test-PresetMenu '1.63×' '1.15× 1.63×'
        Test-PlaybackSpeed 'Session after denied preset save' 1.63 0.08
    } -ExitCode 2
} finally { $lock.Dispose() }
if ([IO.File]::ReadAllText($path) -cne $original) { throw 'Denied replacement changed original presets' }

$lock = [IO.File]::Open($path, 'Open', 'Read', 'None')
try {
    Test-PresetPlayer {
        Wait-ForControl { Find-NamedElement $window '設定を読み込めません。既定値を使い、設定ファイルは上書きしません。' } 'locked profile' | Out-Null
        Test-PresetMenu '1×' $factory
        Invoke-PlayerMenuItem '速度を編集'
        Use-SettingsWindow { Submit-Preset '1.15' }
        Test-PresetMenu '1.15×' $added
        Test-PlaybackSpeed 'Session edit with locked settings' 1.15 0.08
    }
} finally { $lock.Dispose() }
if ([IO.File]::ReadAllText($path) -cne $original) { throw 'Recovery changed original presets' }

Test-PresetPlayer {
    Test-PresetMenu '1.15×' '1.15×'
    Test-PlaybackSpeed 'Restart after denied preset save' 1.15 0.08
    Invoke-PlayerMenuItem '速度を編集'
    Use-SettingsWindow { Invoke-PlayerButton '標準に戻す' }
    Test-PresetMenu '1×' $factory
    Test-PlaybackSpeed 'Playing reset from custom' 1
}
Test-SavedPresets 100
