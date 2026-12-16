param([ValidateSet(0,96,144)][int]$InputDPI = 0,[switch]$DropOnExe,[switch]$MovieKit,[switch]$LiveScale,[switch]$CompareEnter)
# Test Explorer's default Open action on the actual extracted executable,
# in a Japanese directory. Only the temporary GitHub runner's profile is used.
. "$PSScriptRoot/windows-input-smoke.ps1" -DefinitionsOnly

# Explorer is the parent, so a late Get-Process lookup cannot obtain
# an exit code. Keep this verified player process handle until it exits.
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class ExplorerPlayerStatus {
    [DllImport("kernel32.dll", SetLastError=true)]
    public static extern bool GetExitCodeProcess(IntPtr process, out uint code);
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll")] static extern bool IsChild(IntPtr parent, IntPtr child);
    [DllImport("user32.dll")] static extern bool GetGUIThreadInfo(uint thread, ref GuiThread info);
    [DllImport("user32.dll", CharSet=CharSet.Unicode, ExactSpelling=true)]
    static extern IntPtr SendMessageTimeoutW(IntPtr edit, uint message, IntPtr capacity,
        [Out] System.Text.StringBuilder value, uint flags, uint timeout, out IntPtr result);
    [StructLayout(LayoutKind.Sequential)]
    struct GuiThread {
        public int size,flags;
        public IntPtr active,focus,capture,menu,move,caret;
        public int left,top,right,bottom;
    }
    public static bool FocusedEdit(IntPtr dialog, IntPtr edit, uint pid) {
        var tid = GetWindowThreadProcessId(dialog, out var owner);
        if (tid == 0 || owner != pid || !IsChild(dialog,edit)) return false;
        var info = new GuiThread { size=Marshal.SizeOf<GuiThread>() };
        return GetGUIThreadInfo(tid,ref info) && info.active == dialog && info.focus == edit;
    }
    // Windows 11's native filename Edit can have focus but not expose
    // UIA ValuePattern. Compare only that child of our own picker.
    public static bool ExactFileName(IntPtr dialog,IntPtr edit,uint pid,string expected) {
        if (!FocusedEdit(dialog,edit,pid)) return false;
        var text = new System.Text.StringBuilder(expected.Length+2);
        const uint WM_GETTEXT = 13, SMTO_ABORTIFHUNG = 2;
        return SendMessageTimeoutW(edit,WM_GETTEXT,new IntPtr(text.Capacity),text,SMTO_ABORTIFHUNG,
            1000,out var length) != IntPtr.Zero && length.ToInt64() == expected.Length &&
            string.Equals(expected,text.ToString(),StringComparison.Ordinal);
    }
}
'@

function Wait-ExplorerAction([scriptblock]$Read,[string]$Description) {
    $watcher = [Diagnostics.Stopwatch]::StartNew()
    do {
        $result = & $Read
        if ($result) { return $result }
        Start-Sleep -Milliseconds 150
    } while ($watcher.Elapsed.TotalSeconds -lt 20)
    throw "Could not find $Description"
}

function Confirm-PlayerFile([string]$Path,[switch]$Cancel) {
    # Use the ordinary keyboard path while the native file dialog is
    # visible and foreground. Clipboard transfer here is for the filename
    # only. The later IME test still types individual virtual keys.
    $processCondition = [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::ProcessIdProperty, $app.Id)
    $pickerClass = [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::ClassNameProperty, '#32770')
    $match = [Windows.Automation.AndCondition]::new($processCondition, $pickerClass)
    $dialog = Wait-ForControl {
        $candidate = $window.FindFirst([Windows.Automation.TreeScope]::Descendants, $match)
        if (!$candidate) {
            $candidate = [Windows.Automation.AutomationElement]::RootElement.FindFirst([Windows.Automation.TreeScope]::Children, $match)
        }
        if ($candidate -and $candidate.Current.NativeWindowHandle -eq [TrialPlayerWindow]::GetForegroundWindow().ToInt64()) {
            return $candidate
        }
    } 'foreground native file picker' 10
    $dialogHandle = [IntPtr]$dialog.Current.NativeWindowHandle
    $edit = Wait-ForControl {
        $entry = Find-PickerControl $dialog '1148' 'Edit'
        if ($entry -and $entry.Current.ProcessId -eq $app.Id -and !$entry.Current.IsOffscreen -and
            $entry.Current.IsEnabled -and $entry.Current.NativeWindowHandle -ne 0) { $entry }
    } 'visible filename edit'
    $editHandle = [IntPtr]$edit.Current.NativeWindowHandle
    Start-Sleep -Milliseconds 550
    $focused = [ExplorerPlayerStatus]::FocusedEdit($dialogHandle,$editHandle,$app.Id)
    Write-Host "$dpi DPI Native filename focus=$focused, UIA focus=$($edit.Current.HasKeyboardFocus)"
    if (!$focused) {
        if ([TrialPlayerWindow]::GetForegroundWindow() -ne $dialogHandle) { throw 'Picker is no longer active' }
        $bounds = $edit.Current.BoundingRectangle
        $x = $bounds.Left + $bounds.Width/2
        $y = $bounds.Top + $bounds.Height/2
        Write-Host "$dpi DPI Clicking the visible file name box"
        [TrialDrop]::Pointer($app.Id,$x,$y,$x,$y)
    }
    Wait-ForControl { if ([ExplorerPlayerStatus]::FocusedEdit($dialogHandle,$editHandle,$app.Id)) { $true } } 'focused native filename field' 5 | Out-Null
    Set-Clipboard -Value $Path
    try {
        [InputDesktop]::Press($dialogHandle,$app.Id,65,17)
        [InputDesktop]::Press($dialogHandle,$app.Id,86,17)
        Wait-ForControl {
            if ([ExplorerPlayerStatus]::ExactFileName($dialogHandle,$editHandle,$app.Id,$Path)) { $true }
        } 'exact pasted Unicode movie path' 5 | Out-Null
        if ($Cancel) {
            Write-Host "$dpi DPI Ctrl+O, Ctrl+A, Ctrl+V matched exact alternative path, canceling via Esc"
            [InputDesktop]::Press($dialogHandle,$app.Id,27,0)
        } else {
            Write-Host "$dpi DPI Ctrl+O, Ctrl+A, Ctrl+V matched exact Japanese path in focused filename field, confirming via Enter"
            [InputDesktop]::Press($dialogHandle,$app.Id,13,0)
        }
    } finally { Set-Clipboard -Value '' }
}

function Test-LiveScale {
    if ([PlayerDisplay]::GetDpiForWindow($handle) -ne 96 -or [PlayerDisplay]::Scale() -ne 0) { throw 'Need 100% initial scale' }
    Wait-ForControl { if ($position.Current.Value -gt 3.3) { $true } } 'advance before pause' 6 | Out-Null
    Invoke-PlayerButton '一時停止'
    $title = Wait-ForControl { if ($app.MainWindowTitle.Contains('一時停止')) { $app.MainWindowTitle } } 'initial pause' 5
    Start-Sleep -Milliseconds 350
    $anchor = (Get-PlayerRange '再生位置').Current.Value
    Invoke-PlayerMenuItem '本文フィルター'
    Wait-InputText ''
    $draft = '表示倍率　日本語・🌸'
    Set-Clipboard -Value $draft
    $original = [PlayerDisplay]::Scale()
    try {
        Send-InputKey 86 17
        Wait-InputText $draft
        foreach ($name in 'initial','larger','restored') {
            $target = if ($name -eq 'larger') { 144 } else { 96 }
            if ($name -ne 'initial') {
                [PlayerDisplay]::SetScale($original+($target-96)/24)
            }
            Wait-ForControl { if ([PlayerDisplay]::GetDpiForWindow($handle) -eq $target) { $true } } "live $target DPI" 7 | Out-Null
            Start-Sleep -Milliseconds 1000
            Write-Host "$name $target DPI $(Get-InputState)"
            Wait-InputText $draft
            $editor = Find-NamedElement $window '正規表現'
            $fieldBox = $editor.Current.BoundingRectangle
            $buttonBox = (Find-NamedElement $window '追加').Current.BoundingRectangle
            $box = $window.Current.BoundingRectangle
            if ($fieldBox.Width -le 0 -or $fieldBox.Height -le 0 -or
                $fieldBox.Right -gt $buttonBox.Left -or $fieldBox.Left -lt $box.Left -or
                $buttonBox.Right -gt $box.Right -or $fieldBox.Top -lt $box.Top -or $fieldBox.Bottom -gt $box.Bottom) {
                throw 'Bad field or button placement'
            }
            $app.Refresh()
            if ($app.MainWindowTitle -cne $title -or (Test-Path -LiteralPath $filters) -or
                !(Find-NamedElement $window '0 / 32 件')) { throw 'Unexpected submission or playback change' }
            Write-Host "$name $target DPI player $box, field $fieldBox, add $buttonBox, exact pending clipboard text, no refocus"
            Save-InputView "live-$name"
            Send-InputKey 9
            Wait-PresetFocus '追加'
            Send-InputKey 9 16
            Wait-InputText $draft
            Write-Host "$name $target DPI Tab and Shift+Tab round trip"
        }
        Send-InputKey 27
        Wait-PresetFocus 'メニュー'
        $app.Refresh()
        if ((Get-PlayerRange '再生位置').Current.Value -ne $anchor -or $app.MainWindowTitle -cne $title -or
            (Test-Path -LiteralPath $filters)) { throw 'Changed playback or filter after the live scale test' }
        Write-Host "Live 96 -> 144 -> 96 DPI on player $($app.Id) retained the Unicode draft, Tab, Shift+Tab and Esc, no file, same paused position $anchor"
    } finally {
        Set-Clipboard -Value ''
        [PlayerDisplay]::SetScale($original)
    }
}

if (Get-Process -Name NiconeonMyGo -ErrorAction SilentlyContinue) { throw 'Unexpected pre-existing player' }
if ((Test-Path "$env:APPDATA/NiconeonMyGo") -or (Test-Path "$env:LOCALAPPDATA/NiconeonMyGo")) {
    throw 'Need a clean disposable VM profile'
}
$failures = [Collections.Generic.List[string]]::new()
$binaryHash = (Get-FileHash -LiteralPath $exe).Hash
Write-Host "Extracted x64 EXE SHA256 $binaryHash"
Test-DisplayScales {
    param($dpi)
    if ($InputDPI -and $dpi -ne $InputDPI) { return }
    # Only the 150% Esc control remains. Run it before the first
    # player launch on a fresh machine, with no earlier 100% profile.
    if ($MovieKit -and $dpi -ne 144) { return }
    $foreground = [TrialPlayerWindow]::GetForegroundWindow()
    $frontProcess = Get-Process -Id ([InputDesktop]::ForegroundPid()) -ErrorAction SilentlyContinue
    if ($frontProcess.ProcessName -eq 'WWAHost') {
        $front = [Windows.Automation.AutomationElement]::FromHandle($foreground)
        if ($front.Current.Name -eq 'Microsoft account' -and $front.Current.ClassName -eq 'Windows.UI.Core.CoreWindow' -and
            $front.Current.ProcessId -eq $frontProcess.Id) {
            [InputDesktop]::RequestClose($foreground, $frontProcess.Id)
            Start-Sleep -Milliseconds 2000
        }
    }
    $directory = "動画プレーヤー 試用 $dpi　＃１"
    $destination = Join-Path $folder $directory
    Expand-Archive -LiteralPath $zip -DestinationPath $destination
    $playerPath = Join-Path $destination 'NiconeonMyGo.exe'
    if ((Get-FileHash -LiteralPath $playerPath).Hash -ne $binaryHash) { throw 'Wrong extracted EXE' }
    if ($MovieKit -or $InputDPI) {
        $kit = Join-Path $PSScriptRoot '../docs/windows-input/test-movies.zip'
        if ((Get-FileHash -LiteralPath $kit).Hash -ne 'a3c87e7d9f046737c7e9381abe728ec3240a954370ca529c2293e05aa5caaa4d') { throw 'Wrong movie kit' }
        $kitDir = Join-Path $folder "試験用動画 $dpi"
        Expand-Archive -LiteralPath $kit -DestinationPath $kitDir
        $movieDir = Get-Item -LiteralPath (Join-Path $kitDir '自分の動画　その１')
        $movie = Join-Path $movieDir.FullName '夜の街　第一話 ＃１.mp4'
        $nextMovie = Join-Path $movieDir.FullName '春の庭 第二話.mp4'
        if (@(Get-ChildItem -LiteralPath $kitDir -Recurse -File).Count -ne 2) { throw 'Not two movies' }
        foreach ($name in $movie,$nextMovie) {
            if ((Get-FileHash -LiteralPath $name).Hash -ne (Get-FileHash -LiteralPath $clip).Hash) { throw 'Wrong movie bytes' }
        }
        Write-Host "$dpi DPI Movie kit expanded, both Japanese names and SHA256 match the samples"
    } else {
        $movieDir = if ($DropOnExe) { Get-Item -LiteralPath $destination } else {
            New-Item -ItemType Directory -Path (Join-Path $destination '自分の動画　その１')
        }
        $movie = Join-Path $movieDir.FullName '夜の街　第一話 ＃１.mp4'
        Copy-Item -LiteralPath $clip -Destination $movie
    }
    if ($InputDPI) {
        $videoDir = $movieDir
        $video = $movie
        $firstName = [IO.Path]::GetFileName($video)
        $secondName = [IO.Path]::GetFileName($nextMovie)
        $filters = Join-Path $env:LOCALAPPDATA 'NiconeonMyGo/comment-filters.json'
    }
    $cabinet = [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::ClassNameProperty, 'CabinetWClass')
    $itemType = [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::ControlTypeProperty,
        [Windows.Automation.ControlType]::ListItem)
    $root = $null
    $app = $null
    $pickerWatch = $null
    try {
        Start-Process explorer.exe -ArgumentList ('/select,"{0}"' -f $playerPath)
        $root = Wait-ExplorerAction {
            $windows = [Windows.Automation.AutomationElement]::RootElement.FindAll([Windows.Automation.TreeScope]::Children, $cabinet)
            foreach ($candidate in $windows) {
                if ($candidate.Current.Name.Contains($directory) -and
                    (Get-Process -Id $candidate.Current.ProcessId).ProcessName -eq 'explorer') { return $candidate }
            }
        } 'Japanese folder in Explorer'
        $source = [IntPtr]$root.Current.NativeWindowHandle
        $sourcePid = $root.Current.ProcessId
        [TrialWindow]::Resize($sourcePid,$source,30,40,1300,940)
        [InputDesktop]::Raise($source,$sourcePid,$true)
        Start-Sleep -Milliseconds 650
        $row = Wait-ExplorerAction {
            $items = $root.FindAll([Windows.Automation.TreeScope]::Descendants,$itemType)
            foreach ($item in $items) {
                if (!$item.Current.IsOffscreen -and $item.Current.Name -cin @('NiconeonMyGo','NiconeonMyGo.exe')) { return $item }
            }
        } 'the exact package executable'
        $selection = $row.GetCurrentPattern([Windows.Automation.SelectionItemPattern]::Pattern)
        if (!$selection.Current.IsSelected) { $selection.Select() }
        Wait-ExplorerAction { if ($selection.Current.IsSelected) { $true } } 'selected executable' | Out-Null
        Write-Host "$dpi DPI explorer.exe $sourcePid $directory, selected $($row.Current.Name)"
        $invoke = $null
        if ($DropOnExe) {
            # A shell drop onto an EXE should pass the movie as an argument.
            # This is separate from dropping onto an already open player.
            $movieRow = Wait-ExplorerAction {
                $items = $root.FindAll([Windows.Automation.TreeScope]::Descendants,$itemType)
                foreach ($item in $items) {
                    if (!$item.Current.IsOffscreen -and $item.Current.Name -cin @(
                        [IO.Path]::GetFileName($movie),[IO.Path]::GetFileNameWithoutExtension($movie))) { return $item }
                }
            } 'Japanese movie next to the packaged EXE'
            $selectedMovie = $movieRow.GetCurrentPattern([Windows.Automation.SelectionItemPattern]::Pattern)
            $selectedMovie.Select()
            Wait-ExplorerAction {
                if ($selectedMovie.Current.IsSelected -and !$selection.Current.IsSelected) { $true }
            } 'only the synthetic movie selected' | Out-Null
            $from = $movieRow.Current.BoundingRectangle
            $to = $row.Current.BoundingRectangle
            $x = $from.X + [Math]::Min(50, $from.Width/2)
            $y = $from.Y + $from.Height/2
            $tx = $to.X + [Math]::Min(40, $to.Width/2)
            $ty = $to.Y + $to.Height/2
            Write-Host "$dpi DPI Explorer drag $($movieRow.Current.Name) at $from onto $($row.Current.Name) at $to"
            [InputDesktop]::Drag($source,$sourcePid,$x,$y,$source,$sourcePid,$tx,$ty)
        } elseif ($row.TryGetCurrentPattern([Windows.Automation.InvokePattern]::Pattern,[ref]$invoke)) {
            Write-Host 'Invoking the selected EXE through Explorer'
            $invoke.Invoke()
        } else {
            $point = $row.Current.BoundingRectangle
            $x = $point.X + [Math]::Min(42, $point.Width/2)
            $y = $point.Y + $point.Height/2
            Write-Host "Double clicking the selected EXE in Explorer at $x,$y"
            [TrialDrop]::Pointer($sourcePid,$x,$y,$x,$y)
            [TrialDrop]::Pointer($sourcePid,$x,$y,$x,$y)
        }
        $app = Wait-ExplorerAction {
            foreach ($p in (Get-Process -Name NiconeonMyGo -ErrorAction SilentlyContinue)) {
                if ($p.Path -eq $playerPath) { return $p }
            }
        } 'player from the selected package'
        $info = Get-CimInstance Win32_Process -Filter "ProcessId=$($app.Id)"
        if ($info.ExecutablePath -ne $playerPath) { throw 'Different executable path' }
        if ($info.ParentProcessId -ne $sourcePid) { throw 'Player parent was not the selected Explorer process' }
        if ($DropOnExe) {
            if ($info.CommandLine.Trim() -ne ('"{0}" "{1}"' -f $playerPath,$movie)) {
                throw 'Command line did not match the exact EXE and single movie'
            }
            $argsDescription = 'one exact Japanese movie argument'
        } else {
            if ($info.CommandLine.Trim().Trim('"') -ne $playerPath) { throw 'Unexpected argument' }
            $argsDescription = 'zero arguments'
        }
        $processHandle = $app.Handle
        Write-Host "$dpi DPI packaged EXE path and $argsDescription verified, player PID $($app.Id), parent PID $($info.ParentProcessId)"
        $root.GetCurrentPattern([Windows.Automation.WindowPattern]::Pattern).Close()
        $root = $null
        $pickerWatch = [TrialPicker]::Watch($app)
        $handle = Wait-ForControl { if ($app.MainWindowHandle -ne 0) { $app.MainWindowHandle } } 'main window'
        $window = [Windows.Automation.AutomationElement]::FromHandle($handle)
        if ([PlayerDisplay]::GetDpiForWindow($handle) -ne $dpi) { throw 'Unexpected window DPI' }
        if (!$DropOnExe) {
            Wait-ForControl { Find-NamedElement $window '動画を開く' } 'empty player startup' 10 | Out-Null
        }
        [TrialWindow]::Resize($app.Id, $handle, 40, 40, 1040*$dpi/96, 610*$dpi/96)
        [InputDesktop]::Raise($handle,$app.Id,$true)
        Start-Sleep -Milliseconds 600
        if ([TrialPlayerWindow]::GetForegroundWindow() -ne $handle) {
            $bounds = $window.Current.BoundingRectangle
            $x = $bounds.Left + $bounds.Width/2
            $y = $bounds.Top + 54*$dpi/96
            [TrialDrop]::Pointer($app.Id,$x,$y,$x,$y)
        }
        if (!$DropOnExe) {
            Write-Host "Before Ctrl+O: $(Get-InputState)"
            [InputDesktop]::Press($handle, $app.Id, 79, 17)
            if ($InputDPI -or $MovieKit) { Confirm-PlayerFile $movie }
            else { Submit-LocalSample $movie }
        } else {
            Wait-ForControl {
                if ($app.MainWindowTitle.Contains('再生エラー')) { throw 'Argument playback failure' }
                if ($app.MainWindowTitle.Contains('再生中')) { $true }
            } 'first frame after shell drop' 30 | Out-Null
            if ((Get-FileHash -LiteralPath $movie).Hash -ne (Get-FileHash -LiteralPath $clip).Hash) {
                throw 'Shell drop modified the movie'
            }
        }
        if ($InputDPI -and !$LiveScale) {
            # The package's own deadline starts when the window is
            # visible. Do not label a harness timeout as a player error.
            $preparation = [Diagnostics.Stopwatch]::StartNew()
            $reason = '動画の準備がタイムアウトしました。別の動画を開いてください。'
            foreach ($turn in 1,2) {
                $outcome = Wait-ForControl {
                    if ($app.MainWindowTitle.StartsWith("$firstName  ・  再生中")) { return 'playing' }
                    if ($app.MainWindowTitle.Contains('再生エラー')) {
                        if (Find-NamedElement $window $reason) { return 'preparation timeout' }
                        throw "Different failure: $($app.MainWindowTitle)"
                    }
                } 'first frame or visible player timeout message' 35
                Write-Host "$dpi DPI keyboard picker $turn, same PID $($app.Id), $outcome after $($preparation.Elapsed.TotalSeconds)s"
                if ($outcome -eq 'playing') { break }
                $failures.Add("$dpi DPI keyboard picker $turn, $reason")
                if ($turn -eq 2) { throw 'Both picker attempts timed out' }
                $pickerWatch.Dispose()
                $pickerWatch = [TrialPicker]::Watch($app)
                Write-Warning "Recording first failure, reopening the same path via Ctrl+O"
                [InputDesktop]::Press($handle, $app.Id, 79, 17)
                Confirm-PlayerFile $movie
                $preparation.Restart()
            }
        }
        Wait-ForSwitch $movie
        $slider = Get-PlayerRange '再生位置'
        $first = $slider.Current.Value
        $last = Wait-ForControl { if ($slider.Current.Value -gt $first+0.5) { $slider.Current.Value } } 'moving clock' 6
        $method = if ($DropOnExe) { 'Dropped on EXE' } else { 'Ctrl+O' }
        Write-Host "$dpi DPI $method from the Explorer-launched player -> $($app.MainWindowTitle), $first -> $last seconds"
        if ($MovieKit) {
            Write-Host "After the first keyboard picker: $(Get-InputState)"
            $active = Get-Process -Id ([InputDesktop]::ForegroundPid()) -ErrorAction SilentlyContinue
            if ($active) {
                Write-Host "Foreground $($active.ProcessName) started $(($active.StartTime-$app.StartTime).TotalSeconds) seconds relative to the player"
            }
            Wait-ForControl { if ([TrialPlayerWindow]::GetForegroundWindow() -eq $handle) { $true } } 'foreground after opening' 5 | Out-Null
            Invoke-PlayerButton '一時停止'
            $title = Wait-ForControl { if ($app.MainWindowTitle.Contains('一時停止')) { $app.MainWindowTitle } } 'initial pause' 5
            Start-Sleep -Milliseconds 450
            $before = $slider.Current.Value
            [InputDesktop]::Press($handle,$app.Id,79,17)
            Confirm-PlayerFile $nextMovie -Cancel
            Wait-ForControl { if ([TrialPlayerWindow]::GetForegroundWindow() -eq $handle) { $true } } 'foreground after Esc' 5 | Out-Null
            Start-Sleep -Milliseconds 650
            $app.Refresh()
            if ($app.MainWindowTitle -cne $title -or $slider.Current.Value -ne $before) { throw 'Esc changed the paused video' }
            Write-Host "$dpi DPI Esc returned to the same player, $title at $before seconds, no reactivation"
            [InputDesktop]::Press($handle,$app.Id,79,17)
            Confirm-PlayerFile $nextMovie
            Wait-ForSwitch $nextMovie
            $slider = Get-PlayerRange '再生位置'
            $start = $slider.Current.Value
            $after = Wait-ForControl { if ($slider.Current.Value -gt $start+0.40) { $slider.Current.Value } } 'second movie clock' 6
            Wait-ForControl { if ([TrialPlayerWindow]::GetForegroundWindow() -eq $handle) { $true } } 'foreground after second movie' 5 | Out-Null
            Write-Host "$dpi DPI Enter opened the second sample, $($app.MainWindowTitle) $start -> $after seconds, no reactivation"
        }
        if ($InputDPI) {
            # The original watchdog covers one picker. Start a fresh
            # bounded interval for the separate IME and drag checks.
            $pickerWatch.Dispose()
            $pickerWatch = [TrialPicker]::Watch($app)
            Write-Host "After the file picker: $(Get-InputState)"
            if ([TrialPlayerWindow]::GetForegroundWindow() -ne $handle) {
                Start-Sleep -Milliseconds 1800
                Write-Host "After waiting for the file picker: $(Get-InputState)"
                if ([TrialPlayerWindow]::GetForegroundWindow() -ne $handle) {
                    # Record any focus loss independently, then continue
                    # the separate IME test only on the actual player.
                    Write-Warning "Activating the player before playback controls, prior to text input"
                    [InputDesktop]::Raise($handle,$app.Id,$true)
                    Start-Sleep -Milliseconds 300
                    if ([TrialPlayerWindow]::GetForegroundWindow() -ne $handle) {
                        $bounds = $window.Current.BoundingRectangle
                        $x = $bounds.Left + $bounds.Width/2
                        $y = $bounds.Top + 54*$dpi/96
                        [TrialDrop]::Pointer($app.Id,$x,$y,$x,$y)
                    }
                }
            }
            $position = $slider
            if ($LiveScale) { Test-LiveScale }
            elseif ($CompareEnter) {
                Write-Host 'Control without changing input profiles. First switch via Explorer drop, then compare both directions via one list Enter per choice.'
                Test-InputSequence -EnterControl
                foreach ($test in 2,3,4) {
                    $firstName,$secondName = $secondName,$firstName
                    $video = Join-Path $movieDir.FullName $firstName
                    [void]$pickerWatch.Change(60000, -1)
                    Write-Host "Choice $test of 4, next target $firstName"
                    Test-DeliberateEnter
                }
                Write-Host 'Four list Enter choices, two for each file, all clocks advanced.'
            }
            else { Test-InputSequence -JapaneseIME -EnterControl }
        }
        if (!$app.CloseMainWindow() -or !$app.WaitForExit(10000)) { throw 'Player did not close normally' }
        $code = [uint32]0
        if (![ExplorerPlayerStatus]::GetExitCodeProcess($processHandle,[ref]$code)) { throw 'Exit status not available' }
        Write-Host "$dpi DPI Explorer-launched player exit code $code"
        if ($code -ne 0) { throw "Unexpected exit code $code" }
    } catch {
        $activePid = [InputDesktop]::ForegroundPid()
        $activeName = (Get-Process -Id $activePid -ErrorAction SilentlyContinue).ProcessName
        Write-Host "Failure foreground $activeName ($activePid)"
        Write-Warning "$dpi DPI: $_ $($_.ScriptStackTrace)"
        $failures.Add($_.Exception.Message)
    } finally {
        if ($pickerWatch) { $pickerWatch.Dispose() }
        if ($app) {
            if (!$app.HasExited) { $app.Kill(); $app.WaitForExit(10000) | Out-Null }
            $app.Dispose()
        }
        if ($root) { $root.GetCurrentPattern([Windows.Automation.WindowPattern]::Pattern).Close() }
    }
}
if ($failures.Count) { throw ($failures -join [Environment]::NewLine) }
