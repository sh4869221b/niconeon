# This test runs only on an isolated GitHub-hosted Windows runner.
$ErrorActionPreference = 'Stop'
if ($env:GITHUB_ACTIONS -ne 'true' -or $env:RUNNER_ENVIRONMENT -ne 'github-hosted') {
    throw 'Use the Windows workflow for this packaged application test.'
}
Add-Type -AssemblyName UIAutomationClient,UIAutomationTypes

function Wait-ForControl([scriptblock]$Find, [string]$Description) {
    $clock = [Diagnostics.Stopwatch]::StartNew()
    do {
        $app.Refresh()
        if ($app.HasExited) { throw "Application exited with code $($app.ExitCode)." }
        $found = & $Find
        if ($null -ne $found) { return $found }
        Start-Sleep -Milliseconds 100
    } while ($clock.Elapsed.TotalSeconds -lt 20)
    throw "No $Description. Title $($app.MainWindowTitle)"
}

function Find-NamedElement($Root, [string]$Name) {
    $condition = [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::NameProperty, $Name)
    return $Root.FindFirst([Windows.Automation.TreeScope]::Descendants, $condition)
}

function Invoke-PlayerButton([string]$Name) {
    $button = Wait-ForControl { Find-NamedElement $window $Name } $Name
    $button.GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
}

function Select-DoubleSpeed {
    $selector = Wait-ForControl { Find-NamedElement $window '再生速度' } 'rate selector'
    $selector.GetCurrentPattern([Windows.Automation.ExpandCollapsePattern]::Pattern).Expand()
    $option = Wait-ForControl { Find-NamedElement $window '2×' } 'double speed option'
    $option.GetCurrentPattern([Windows.Automation.SelectionItemPattern]::Pattern).Select()
    Wait-ForControl {
        if ($selector.GetCurrentPattern([Windows.Automation.ValuePattern]::Pattern).Current.Value -eq '2×') { $true }
    } '2× selection' | Out-Null
}

function Test-ResumedSpeed {
    # The slider's numeric value is the media position in seconds, with
    # sub-second precision even though its visible label shows whole seconds.
    $slider = Wait-ForControl { Find-NamedElement $window '再生位置' } 'seek slider'
    $position = $slider.GetCurrentPattern([Windows.Automation.RangeValuePattern]::Pattern)
    $initial = $position.Current.Value
    Wait-ForControl { if ($position.Current.Value -gt $initial + 0.2) { $true } } 'advancing media' | Out-Null
    $from = $position.Current.Value
    $timer = [Diagnostics.Stopwatch]::StartNew()
    Start-Sleep -Milliseconds 1200
    $delta = $position.Current.Value - $from
    $speed = $delta / $timer.Elapsed.TotalSeconds
    $selector = Find-NamedElement $window '再生速度'
    $label = $selector.GetCurrentPattern([Windows.Automation.ValuePattern]::Pattern).Current.Value
    Write-Output ('After resume ({0}) selected {1}, measured {2:F2}×' -f $mode, $label, $speed)
    if ($label -ne '2×' -or [Math]::Abs($speed - 2) -gt 0.3) { throw 'Wrong rate after resume' }
}

# On Server runners the standard dialog exposes its edit and button as
# generic panes without UIA ValuePattern or InvokePattern. Use their native
# handles, checking both the parent dialog and this test's process first.
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;

public static class TrialPicker {
    [DllImport("user32.dll")]
    static extern bool IsChild(IntPtr parent, IntPtr child);
    [DllImport("user32.dll")]
    static extern uint GetWindowThreadProcessId(IntPtr hwnd, out uint processId);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    static extern IntPtr SendMessageTimeoutW(IntPtr hwnd, uint message, IntPtr wParam,
        string value, uint flags, uint timeoutMs, out IntPtr result);
    [DllImport("user32.dll")]
    static extern bool PostMessageW(IntPtr hwnd, uint message, IntPtr wParam, IntPtr lParam);

    public static void SelectFile(uint appId, IntPtr dialog, IntPtr edit, IntPtr button, string path) {
        foreach (var handle in new[] {edit, button}) {
            uint owner;
            GetWindowThreadProcessId(handle, out owner);
            if (owner != appId || !IsChild(dialog, handle)) {
                throw new InvalidOperationException("Unexpected file picker owner");
            }
        }
        const uint WM_SETTEXT = 0x000C, BM_CLICK = 0x00F5, SMTO_ABORTIFHUNG = 2;
        IntPtr result;
        if (SendMessageTimeoutW(edit, WM_SETTEXT, IntPtr.Zero, path, SMTO_ABORTIFHUNG, 3000, out result) == IntPtr.Zero ||
            result == IntPtr.Zero || !PostMessageW(button, BM_CLICK, IntPtr.Zero, IntPtr.Zero)) {
            throw new InvalidOperationException("The native file picker did not accept the sample");
        }
    }
}
'@

function Find-PickerControl($Root, [string]$Id, [string]$ClassName) {
    $byId = [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::AutomationIdProperty, $Id)
    $byClass = [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::ClassNameProperty, $ClassName)
    $match = [Windows.Automation.AndCondition]::new($byId, $byClass)
    return $Root.FindFirst([Windows.Automation.TreeScope]::Descendants, $match)
}

function Select-LocalSample([string]$Trigger, [string]$Path) {
    Invoke-PlayerButton $Trigger
    $sameProcess = [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::ProcessIdProperty, $app.Id)
    $class = [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::ClassNameProperty, '#32770')
    $match = [Windows.Automation.AndCondition]::new($sameProcess, $class)
    $dialog = Wait-ForControl {
        $child = $window.FindFirst([Windows.Automation.TreeScope]::Descendants, $match)
        if ($null -ne $child) { return $child }
        [Windows.Automation.AutomationElement]::RootElement.FindFirst([Windows.Automation.TreeScope]::Children, $match)
    } 'native file dialog'
    $edit = Wait-ForControl { Find-PickerControl $dialog '1148' 'Edit' } 'file name edit'
    $open = Wait-ForControl { Find-PickerControl $dialog '1' 'Button' } 'open button'
    [TrialPicker]::SelectFile($app.Id, $dialog.Current.NativeWindowHandle, $edit.Current.NativeWindowHandle, $open.Current.NativeWindowHandle, $Path)
}

$zip = 'dist/NiconeonMyGo-win-x64.zip'
$expected = ((Get-Content dist/SHA256SUMS.txt -Raw).Trim() -split '  ')[0]
if ((Get-FileHash $zip -Algorithm SHA256).Hash -ne $expected) { throw 'Bad checksum' }
$folder = Join-Path $env:RUNNER_TEMP ("Niconeon test " + [Guid]::NewGuid())
Expand-Archive -LiteralPath $zip -DestinationPath $folder
$exe = Join-Path $folder 'NiconeonMyGo.exe'
if ((Get-Content "$folder/SOURCE.txt" -Raw).Trim() -ne (git rev-parse HEAD)) { throw 'Wrong source revision' }
if ((Get-FileHash "$folder/sync.mp4").Hash -ne (Get-FileHash testdata/sync.mp4).Hash) { throw 'Wrong AV sample' }
if (!(Test-Path "$folder/third_party/mygo-LICENSE")) { throw 'Missing notices' }
$clip = Join-Path $folder '動作確認 #01.mp4'
Copy-Item testdata/silent.mp4 $clip
$replacement = Join-Path $folder '切替先 02.mp4'
Copy-Item testdata/silent.mp4 $replacement
$profileDir = Join-Path $folder 'profile'
New-Item -ItemType Directory $profileDir | Out-Null
$env:APPDATA = $env:LOCALAPPDATA = $profileDir

foreach ($mode in @('picker', 'local', 'demo', 'bundled')) {
    $start = @{FilePath=$exe; PassThru=$true; WorkingDirectory=$folder}
    if ($mode -eq 'local') { $start.ArgumentList = ('"{0}"' -f $clip) }
    if ($mode -eq 'demo') { $start.ArgumentList = ('--demo "{0}"' -f $clip) }
    $app = Start-Process @start
    try {
        $handle = Wait-ForControl { if ($app.MainWindowHandle -ne 0) { $app.MainWindowHandle } } 'main window'
        $window = [Windows.Automation.AutomationElement]::FromHandle($handle)
        if ($mode -eq 'picker') { Select-LocalSample '動画を開く' $clip }
        if ($mode -eq 'bundled') { Invoke-PlayerButton '同期デモ' }
        $state = Wait-ForControl {
            if ($app.MainWindowTitle.Contains('再生中')) { return 'playing' }
            if ($app.MainWindowTitle.Contains('再生エラー')) { return 'failed' }
        } 'presented first frame'
        if ($state -eq 'failed') {
            if ($mode -ne 'bundled') { throw "Playback failed in $mode" }
            Wait-ForControl { Find-NamedElement $window '音声出力先がありません。Windows の音声設定を確認してください（0xC00D36FA）' } 'specific audio endpoint error' | Out-Null
            Write-Warning 'No audio endpoint on the runner. Skipping only the bundled AV playback case.'
        } else {
            if ($mode -eq 'local' -or $mode -eq 'picker') {
                if (!$app.MainWindowTitle.Contains('動作確認 #01.mp4')) { throw 'Different file selected' }
                Wait-ForControl { Find-NamedElement $window '動画ID' } 'ID input' | Out-Null
            } else {
                Wait-ForControl { Find-NamedElement $window '同期デモ（合成コメント・通信なし）' } 'offline cues' | Out-Null
            }
            if ($mode -eq 'demo') {
                # Replace a live player through the same window. A second
                # process would not exercise disposal of the first session.
                Select-LocalSample '開く' $replacement
                Wait-ForControl {
                    if ($app.MainWindowTitle.Contains('切替先 02.mp4') -and $app.MainWindowTitle.Contains('再生中')) { $true }
                } 'playing replacement file' | Out-Null
                Wait-ForControl { Find-NamedElement $window '動画ID' } 'ID input after switch' | Out-Null
                if (Find-NamedElement $window '同期デモ（合成コメント・通信なし）') { throw 'Demo state leaked into next file' }
                Write-Output 'In-window switch from demo to local file passed'
            }
            $checkSpeed = $mode -in @('picker', 'bundled')
            if ($checkSpeed) { Select-DoubleSpeed }
            Invoke-PlayerButton '一時停止'
            Wait-ForControl { if ($app.MainWindowTitle.Contains('一時停止')) { $true } } 'pause' | Out-Null
            Invoke-PlayerButton '再生'
            Wait-ForControl { if ($app.MainWindowTitle.Contains('再生中')) { $true } } 'resume' | Out-Null
            if ($checkSpeed) { Test-ResumedSpeed }
            Write-Output "Packaged EXE passed ($mode) $($app.MainWindowTitle)"
        }
        if (!$app.CloseMainWindow() -or !$app.WaitForExit(10000) -or $app.ExitCode -ne 0) {
            throw 'Application did not close cleanly'
        }
    } finally {
        if (!$app.HasExited) { $app.Kill(); $app.WaitForExit() }
        $app.Dispose()
    }
}
if (Test-Path "$profileDir/NiconicoDesktopMyGo") { throw 'Unexpected legacy profile' }
