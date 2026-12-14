# This test runs only on an isolated GitHub-hosted Windows runner.
$ErrorActionPreference = 'Stop'
if ($env:GITHUB_ACTIONS -ne 'true' -or $env:RUNNER_ENVIRONMENT -ne 'github-hosted') {
    throw 'Use the Windows workflow for this packaged application test.'
}
Add-Type -AssemblyName UIAutomationClient,UIAutomationTypes,System.Windows.Forms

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

function Select-Speed([string]$Label) {
    $selector = Wait-ForControl { Find-NamedElement $window '再生速度' } 'rate selector'
    $selector.GetCurrentPattern([Windows.Automation.ExpandCollapsePattern]::Pattern).Expand()
    $option = Wait-ForControl { Find-NamedElement $window $Label } "$Label option"
    $option.GetCurrentPattern([Windows.Automation.SelectionItemPattern]::Pattern).Select()
    Wait-ForControl {
        if ($selector.GetCurrentPattern([Windows.Automation.ValuePattern]::Pattern).Current.Value -eq $Label) { $true }
    } "$Label selection" | Out-Null
}

function Test-PlaybackSpeed([string]$Stage, [double]$Rate) {
    $selector = Wait-ForControl { Find-NamedElement $window '再生速度' } 'rate selector'
    $value = $selector.GetCurrentPattern([Windows.Automation.ValuePattern]::Pattern)
    $label = $Rate.ToString([CultureInfo]::InvariantCulture) + '×'
    if ($value.Current.Value -ne $label) { throw "$Stage first selector was $($value.Current.Value), expected $label" }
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
    $elapsed = $timer.Elapsed.TotalSeconds
    $speed = $delta / $elapsed
    Write-Output ('{0} ({1}) selected {2}, measured {3:F2}× ({4:F3}s media / {5:F3}s elapsed)' -f $Stage, $mode, $value.Current.Value, $speed, $delta, $elapsed)
    if ($value.Current.Value -ne $label -or [Math]::Abs($speed - $Rate) -gt 0.22) { throw "Wrong rate at $Stage" }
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
    [DllImport("user32.dll")]
    static extern bool GetCursorPos(out long point);
    [DllImport("user32.dll")]
    static extern IntPtr WindowFromPoint(long point);

    public static bool OverPlayer(uint appId) {
        return GetCursorPos(out long point) &&
            GetWindowThreadProcessId(WindowFromPoint(point), out uint owner) != 0 && owner == appId;
    }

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

function Send-LocalDrop([string]$Path) {
    # MyGo registers an OLE drop target. Send an actual FileDrop data
    # object, with copy as the only allowed effect, to our own EXE.
    $bounds = $window.Current.BoundingRectangle
    $data = [Windows.Forms.DataObject]::new()
    $data.SetData([Windows.Forms.DataFormats]::FileDrop, [string[]]@($Path))
    $source = [Windows.Forms.Control]::new()
    try {
        [Windows.Forms.Cursor]::Position = [Drawing.Point]::new($bounds.X + $bounds.Width/2, $bounds.Y + $bounds.Height/2)
        if (![TrialPicker]::OverPlayer($app.Id)) { throw 'Drop target is not this player' }
        # OLE asks QueryContinueDrag before DragEnter. Wait for the
        # player's Copy feedback before releasing the synthetic drag.
        $source.Tag = @{ Owner=$app.Id; Ready=$false; Timer=[Diagnostics.Stopwatch]::StartNew(); Checks=0; Feedback=0 }
        $source.add_GiveFeedback({
            param($sender, $eventArgs)
            $sender.Tag.Feedback++
            $sender.Tag.Ready = $eventArgs.Effect -eq [Windows.Forms.DragDropEffects]::Copy
            # This source has no physical mouse. Move one pixel within
            # the player to trigger the next OLE query.
            $point = [Windows.Forms.Cursor]::Position
            $point.X = $point.X -bxor 1
            [Windows.Forms.Cursor]::Position = $point
        })
        $source.add_QueryContinueDrag({
            param($sender, $eventArgs)
            $sender.Tag.Checks++
            $eventArgs.Action = if ($sender.Tag.Timer.Elapsed.TotalSeconds -gt 5 -or ![TrialPicker]::OverPlayer($sender.Tag.Owner)) {
                'Cancel'
            } elseif ($sender.Tag.Ready) {
                'Drop'
            } else {
                'Continue'
            }
        })
        $effect = $source.DoDragDrop($data, [Windows.Forms.DragDropEffects]::Copy)
        if ($effect -ne [Windows.Forms.DragDropEffects]::Copy) {
            throw "Drop failed ($effect, queries=$($source.Tag.Checks), feedback=$($source.Tag.Feedback), ready=$($source.Tag.Ready))"
        }
        Write-Output "OLE drop accepted: $([IO.Path]::GetFileName($Path))"
    } finally {
        $source.Dispose()
    }
}

function Wait-ForSwitch([string]$Path) {
    $name = [IO.Path]::GetFileName($Path)
    Wait-ForControl {
        if ($app.MainWindowTitle.Contains($name) -and $app.MainWindowTitle.Contains('再生中')) { $true }
    } "playing $name" | Out-Null
    Wait-ForControl { Find-NamedElement $window '動画ID' } 'ID input after switch' | Out-Null
    if (Find-NamedElement $window '同期デモ（合成コメント・通信なし）') { throw 'Demo state leaked into next file' }
}

function Resume-Player {
    Invoke-PlayerButton '一時停止'
    Wait-ForControl { if ($app.MainWindowTitle.Contains('一時停止')) { $true } } 'pause' | Out-Null
    Invoke-PlayerButton '再生'
    Wait-ForControl { if ($app.MainWindowTitle.Contains('再生中')) { $true } } 'resume' | Out-Null
}

$zip = 'dist/NiconeonMyGo-win-x64.zip'
$expected = ((Get-Content dist/SHA256SUMS.txt -Raw).Trim() -split '  ')[0]
if ((Get-FileHash $zip -Algorithm SHA256).Hash -ne $expected) { throw 'Bad checksum' }
$folder = Join-Path $env:RUNNER_TEMP ("Niconeon test " + [Guid]::NewGuid())
Expand-Archive -LiteralPath $zip -DestinationPath $folder
$exe = Join-Path $folder 'NiconeonMyGo.exe'
if ((Get-Content "$folder/SOURCE.txt" -Raw).Trim() -ne (git rev-parse HEAD)) { throw 'Wrong source revision' }
if ((Get-FileHash "$folder/sync.mp4").Hash -ne (Get-FileHash testdata/sync.mp4).Hash) { throw 'Wrong AV sample' }
foreach ($credit in Get-ChildItem -File -Path 'NOTICES.md','third_party/*') {
    $relative = Resolve-Path -Relative -LiteralPath $credit.FullName
    if ((Get-FileHash (Join-Path $folder $relative)).Hash -ne (Get-FileHash $credit.FullName).Hash) {
        throw "Missing or changed credit $relative"
    }
}
$clip = Join-Path $folder '動作確認 #01.mp4'
Copy-Item testdata/silent.mp4 $clip
$replacement = Join-Path $folder '切替先 02.mp4'
Copy-Item testdata/silent.mp4 $replacement
$avReplacement = Join-Path $folder '音声付き 02.mp4'
Copy-Item "$folder/sync.mp4" $avReplacement
$third = Join-Path $folder '切替先 03.mp4'
Copy-Item testdata/silent.mp4 $third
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
                Wait-ForSwitch $replacement
                Test-PlaybackSpeed 'Default after picker' 1
            }
            if ($mode -eq 'local') { Test-PlaybackSpeed 'New process' 1 }
            if ($mode -in @('picker', 'bundled')) {
                Select-Speed '2×'
                Resume-Player
                Test-PlaybackSpeed 'A after resume' 2
                if ($mode -eq 'picker') {
                    Select-LocalSample '開く' $replacement
                    Wait-ForSwitch $replacement
                } else {
                    Send-LocalDrop $avReplacement
                    Wait-ForSwitch $avReplacement
                }
                Test-PlaybackSpeed 'B after switch' 2
                Resume-Player
                Test-PlaybackSpeed 'B after resume' 2
                Select-Speed '1.5×'
                if ($mode -eq 'picker') { Send-LocalDrop $third } else { Select-LocalSample '開く' $third }
                Wait-ForSwitch $third
                Test-PlaybackSpeed 'C after switch' 1.5
            } else {
                Resume-Player
            }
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
