param([switch]$JapaneseIME, [switch]$EnterControl, [switch]$DefinitionsOnly)
. "$PSScriptRoot/smoke.ps1" -PrepareOnly
. "$PSScriptRoot/player-display.ps1"

. "$PSScriptRoot/preset-smoke.ps1" -KeysOnly
. "$PSScriptRoot/file-selection-smoke.ps1"
. "$PSScriptRoot/windows-input-desktop.ps1"

$captures = New-Item -ItemType Directory -Force -Path 'dist/windows-input'
function Save-InputView([string]$Name) {
    # Allow the compositor to present after an observed UIA update.
    Start-Sleep -Milliseconds 350
    if ($window.Current.ProcessId -ne $app.Id -or [TrialPlayerWindow]::GetForegroundWindow() -ne $handle) {
        throw 'Expected foreground test window'
    }
    $r = [PlayerDisplay]::Client($handle, $app.Id)
    $bitmap = [Drawing.Bitmap]::new($r.Width, $r.Height)
    $graphics = [Drawing.Graphics]::FromImage($bitmap)
    try {
        $graphics.CopyFromScreen($r.X, $r.Y, 0, 0, $bitmap.Size)
        $bitmap.Save((Join-Path $captures.FullName "$dpi-$Name.png"), [Drawing.Imaging.ImageFormat]::Png)
    } finally {
        $graphics.Dispose()
        $bitmap.Dispose()
    }
}

function Send-InputKey([int]$Key, [int]$Modifier = 0) {
    [InputDesktop]::Press($handle, $app.Id, $Key, $Modifier)
}

function Wait-InputText([string]$Expected) {
    Wait-ForControl {
        $field = Find-NamedElement $window '正規表現'
        if (!$field -or !$field.Current.HasKeyboardFocus) { return }
        $value = $field.GetCurrentPattern([Windows.Automation.ValuePattern]::Pattern).Current.Value
        if ([string]::Equals($value, $Expected, [StringComparison]::Ordinal)) { $true }
    } "focused input matching [$Expected]" 5 | Out-Null
}

function Assert-OriginalVideo {
    $app.Refresh()
    if (!$app.MainWindowTitle.StartsWith("$firstName  ・  一時停止") -or
        (Get-PlayerRange '再生位置').Current.Value -ne $pausedAt -or !(Find-NamedElement $window '消音') -or
        (Find-NamedElement $window '次の動画を準備中…')) { throw 'Editing changed the file, position, play state or mute' }
    Wait-FileSelection 0 1 -IgnoreFocus
}

function Get-InputState {
    $front = [TrialPlayerWindow]::GetForegroundWindow()
    $active = [InputDesktop]::ForegroundPid()
    $name = (Get-Process -Id $active -ErrorAction SilentlyContinue).ProcessName
    $field = Find-NamedElement $window '正規表現'
    $keyboard = [InputDesktop]::Language($handle, $app.Id)
    return ('foreground={0} ({1}), player={2}, target={3}, field focus={4}, keyboard={5:x4}' -f
        $active,$name,$app.Id,($front -eq $handle),$field.Current.HasKeyboardFocus,$keyboard)
}

function Select-InputLanguage([int]$Language) {
    $current = [InputDesktop]::Language($handle, $app.Id)
    Write-Host ('Keyboard language {0:x4} -> {1:x4}, {2}' -f $current,$Language,(Get-InputState))
    if ($current -eq $Language) { return }
    Send-InputKey 32 91 # Win+Space switches the two configured input profiles.
    # The shell may own the foreground while the language picker opens.
    # Do not send text to it. Record any loss of focus before starting IME.
    $until = [DateTime]::UtcNow.AddSeconds(7)
    $last = ''
    do {
        Start-Sleep -Milliseconds 300
        $state = Get-InputState
        if ($state -ne $last) { Write-Host "Input switch: $state"; $last = $state }
        if ([InputDesktop]::Language($handle, $app.Id) -eq $Language -and
            [TrialPlayerWindow]::GetForegroundWindow() -eq $handle -and
            (Find-NamedElement $window '正規表現').Current.HasKeyboardFocus) {
            Start-Sleep -Milliseconds 1200
            if ([TrialPlayerWindow]::GetForegroundWindow() -eq $handle -and
                (Find-NamedElement $window '正規表現').Current.HasKeyboardFocus) { break }
        }
    } while ([DateTime]::UtcNow -lt $until)
    if ([TrialPlayerWindow]::GetForegroundWindow() -ne $handle) {
        # Never refocus during composition or after Enter. This is only
        # the input-profile switch before typing or after successful save.
        Write-Host "Before text input, returning from the shell to the player: $(Get-InputState)"
        $field = Find-NamedElement $window '正規表現'
        if (!$field -or $field.Current.IsOffscreen -or $field.Current.ProcessId -ne $app.Id) {
            throw 'No player field on return from the shell'
        }
        [InputDesktop]::Raise($handle, $app.Id, $true)
        Start-Sleep -Milliseconds 300
        $bounds = $field.Current.BoundingRectangle
        $x = $bounds.X + $bounds.Width/2
        $y = $bounds.Y + $bounds.Height/2
        [TrialDrop]::Pointer($app.Id,$x,$y,$x,$y)
        Start-Sleep -Milliseconds 500
    }
    if ([InputDesktop]::Language($handle, $app.Id) -ne $Language -and
        [TrialPlayerWindow]::GetForegroundWindow() -eq $handle) {
        Write-Host "Shell shortcut did not change the profile. Requesting the installed keyboard on the player HWND."
        [InputDesktop]::RequestLanguage($handle, $app.Id, $Language)
        Start-Sleep -Milliseconds 1200
    }
    Write-Host "Input switch ended: $(Get-InputState)"
    if ([InputDesktop]::Language($handle, $app.Id) -ne $Language -or
        [TrialPlayerWindow]::GetForegroundWindow() -ne $handle -or
        !(Find-NamedElement $window '正規表現').Current.HasKeyboardFocus) { throw 'Input switch did not reach the focused editor' }
}

function Test-JapaneseInput {
    Invoke-PlayerMenuItem '本文フィルター'
    Wait-InputText ''
    Select-InputLanguage 0x0411
    Send-InputKey 0x16 # IME On
    Start-Sleep -Milliseconds 700
    Wait-InputText ''
    foreach ($attempt in 1,2) {
        foreach ($letter in 'NIHONGO'.ToCharArray()) {
            Send-InputKey ([int]$letter)
            Start-Sleep -Milliseconds 150
        }
        Start-Sleep -Milliseconds 700
        $field = Find-NamedElement $window '正規表現'
        $value = $field.GetCurrentPattern([Windows.Automation.ValuePattern]::Pattern).Current.Value
        Write-Host "NIHONGO attempt $attempt language $([InputDesktop]::Language($handle, $app.Id)), UIA [$value]"
        if ($value -cne 'nihongo' -or $attempt -eq 2) { break }
        # A 101-key keyboard can start in alphanumeric mode. Remove only
        # the observed ASCII test text, then use the US IME toggle.
        Send-InputKey 65 17
        Send-InputKey 8
        Wait-InputText ''
        Send-InputKey 192 18 # Alt + backtick
        Start-Sleep -Milliseconds 700
    }
    Save-InputView '1-preedit'
    $app.Refresh()
    if (!$app.MainWindowTitle.StartsWith("$firstName  ・  一時停止") -or !(Find-NamedElement $window '0 / 32 件') -or
        (Test-Path -LiteralPath $filters)) { throw 'Preedit changed playback or added a rule' }
    Wait-InputText '' # MyGo exposes only committed text through UIA Value.
    Send-InputKey 32 # conversion
    Start-Sleep -Milliseconds 700
    Save-InputView '2-conversion'
    Wait-InputText ''
    $app.Refresh()
    if (!$app.MainWindowTitle.StartsWith("$firstName  ・  一時停止") -or !(Find-NamedElement $window '0 / 32 件') -or
        (Test-Path -LiteralPath $filters)) { throw 'Conversion changed playback or added a rule' }
    Send-InputKey 13 # accept the IME candidate, keep the modal open
    Wait-InputText '日本語'
    Start-Sleep -Milliseconds 350
    Save-InputView '3-commit'
    Wait-InputText '日本語'
    $app.Refresh()
    if (!$app.MainWindowTitle.StartsWith("$firstName  ・  一時停止") -or !(Find-NamedElement $window '0 / 32 件') -or
        (Test-Path -LiteralPath $filters)) { throw 'IME confirmation leaked into an action' }
    Write-Host "$dpi DPI Microsoft IME via virtual keys NIHONGO and Space: UIA empty during composition, Enter -> 日本語, zero rules, same paused movie"
    Send-InputKey 13 # now, and only now, register the filter
    Wait-ForControl { Find-NamedElement $window '式を追加しました。' } 'added exactly one rule' 5 | Out-Null
    $rules = (Get-Content -LiteralPath $filters -Raw | ConvertFrom-Json).patterns
    if ($rules.Count -ne 1 -or $rules[0] -cne '日本語' -or !(Find-NamedElement $window '1 / 32 件')) {
        throw 'Expected one committed Japanese rule'
    }
    Save-InputView '4-submitted'
    Select-InputLanguage 0x0409
    Send-InputKey 27
    Wait-PresetFocus 'メニュー'
    Assert-OriginalVideo
    Write-Host "$dpi DPI second Enter -> exactly one 日本語 filter, Esc returned focus to menu, original clip paused at ${pausedAt}s"
}

function Test-ClipboardInput {
    $before = if (Test-Path -LiteralPath $filters) { (Get-FileHash -LiteralPath $filters).Hash }
    Invoke-PlayerMenuItem '本文フィルター'
    Wait-InputText ''
    $expression = '^予告　春の空・🌸[0-9]+$'
    Set-Clipboard -Value $expression
    try {
        Send-InputKey 86 17 # Ctrl+V
        Wait-InputText $expression
        Send-InputKey 65 17 # Ctrl+A
        Set-Clipboard -Value 'copy control'
        Send-InputKey 67 17 # Ctrl+C
        Wait-ForControl {
            if ([string]::Equals((Get-Clipboard -Raw), $expression, [StringComparison]::Ordinal)) { $true }
        } 'Unicode clipboard copy' 5 | Out-Null
        Set-Clipboard -Value 'cut control'
        Send-InputKey 88 17 # Ctrl+X
        Wait-InputText ''
        if (![string]::Equals((Get-Clipboard -Raw), $expression, [StringComparison]::Ordinal)) { throw 'Wrong cut text' }
        Send-InputKey 86 17
        Wait-InputText $expression
        Send-InputKey 9 # Tab
        Wait-PresetFocus '追加'
        Send-InputKey 9 16 # Shift+Tab
        Wait-InputText $expression
        Send-InputKey 35 # End
        Send-InputKey 32 # Space
        Send-InputKey 77 # M
        Wait-InputText "$expression m"
        Save-InputView 'clipboard'
        Send-InputKey 27 # Esc, discard
        Wait-PresetFocus 'メニュー'
        Assert-OriginalVideo
        $after = if (Test-Path -LiteralPath $filters) { (Get-FileHash -LiteralPath $filters).Hash }
        if ($after -ne $before) { throw 'Canceled edit was persisted' }
        Write-Host "$dpi DPI Ctrl+V/A/C/X/V exact Unicode, Tab, Shift+Tab, End, Space, M, Esc: paused at ${pausedAt}s, unmuted, selection retained"
    } finally { Set-Clipboard -Value '' }
}

function Test-ExplorerDrop {
    Assert-OriginalVideo
    [TrialWindow]::Resize($app.Id, $handle, 835, 55, 1040, 820)
    $target = Join-Path $videoDir.FullName $secondName
    $cabinet = [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::ClassNameProperty, 'CabinetWClass')
    $itemType = [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::ControlTypeProperty,
        [Windows.Automation.ControlType]::ListItem)
    Start-Process explorer.exe -ArgumentList ('"{0}"' -f $videoDir.FullName)
    $root = Wait-ForControl {
        $windows = [Windows.Automation.AutomationElement]::RootElement.FindAll([Windows.Automation.TreeScope]::Children, $cabinet)
        foreach ($candidate in $windows) {
            if ($candidate.Current.Name.Contains($videoDir.Name) -and
                (Get-Process -Id $candidate.Current.ProcessId).ProcessName -eq 'explorer') { return $candidate }
        }
    } 'synthetic folder open in File Explorer' 12
    try {
        $source = [IntPtr]$root.Current.NativeWindowHandle
        $ownerId = $root.Current.ProcessId
        Write-Host "Windows Explorer $($root.Current.Name) PID $ownerId"
        [TrialWindow]::Resize($ownerId, $source, 10, 55, 805, 820)
        [InputDesktop]::Raise($source, $ownerId, $true)
        Start-Sleep -Milliseconds 600
        $row = Wait-ForControl {
            $items = $root.FindAll([Windows.Automation.TreeScope]::Descendants, $itemType)
            foreach ($item in $items) {
                if (!$item.Current.IsOffscreen -and $item.Current.Name -cin @($secondName, [IO.Path]::GetFileNameWithoutExtension($secondName))) {
                    return $item
                }
            }
        } 'visible synthetic movie in Explorer' 8
        $selection = $row.GetCurrentPattern([Windows.Automation.SelectionItemPattern]::Pattern)
        $selection.Select()
        Wait-ForControl { if ($selection.Current.IsSelected) { $true } } 'selected movie in Explorer' 5 | Out-Null
        $from = $row.Current.BoundingRectangle
        $dest = $window.Current.BoundingRectangle
        $x = $from.X + [Math]::Min(52, $from.Width/2)
        $y = $from.Y + $from.Height/2
        Write-Host "$dpi DPI explorer.exe PID $ownerId, $($root.Current.ClassName) selected $($row.Current.Name) at $from, player $dest"
        [InputDesktop]::Drag($source, $ownerId, $x, $y, $handle, $app.Id, $dest.X+$dest.Width*0.75, $dest.Y+$dest.Height*0.45)
        Wait-ForSwitch $target
        $slider = Get-PlayerRange '再生位置'
        $start = $slider.Current.Value
        $after = Wait-ForControl { if ($slider.Current.Value -gt $start + 0.35) { $slider.Current.Value } } 'new movie advancing' 5
        if (!(Test-Path -LiteralPath $target) -or (Get-FileHash -LiteralPath $target).Hash -ne (Get-FileHash $clip).Hash) {
            throw 'Drag modified the source'
        }
        Write-Host "$dpi DPI Explorer mouse drop -> $($app.MainWindowTitle) $start to $after seconds, source unchanged"
    } finally { $root.GetCurrentPattern([Windows.Automation.WindowPattern]::Pattern).Close() }
}

function Test-DeliberateEnter {
    # Control for the modal test. The same Enter must switch files when
    # it is expressly directed to the selected row in the file panel.
    [InputDesktop]::Raise($handle, $app.Id, $true)
    Start-Sleep -Milliseconds 500
    $fileLabels = @("ファイル $firstName")
    $first = Wait-ForControl { Find-NamedElement $window $fileLabels[0] } 'original row after Explorer drop'
    $rowHeight = $first.Current.BoundingRectangle.Height
    Click-FileRow 0
    Wait-FileSelection 0 1
    $app.Refresh()
    if (!$app.MainWindowTitle.StartsWith("$secondName  ・  再生中")) { throw 'Selection unexpectedly started playback' }
    # Snapshot the actual foreground and selected row on either side
    # of one key press. Do not steal focus back or retry Enter here.
    $row = Find-NamedElement $window $fileLabels[0]
    Write-Host "$dpi DPI before list Enter, foreground=$([InputDesktop]::ForegroundPid()), player=$($app.Id), selected=$($row.Current.Name), focus=$($row.Current.HasKeyboardFocus)"
    if (!$row.Current.HasKeyboardFocus) { throw 'The selected row lost focus before Enter' }
    $elapsed = [Diagnostics.Stopwatch]::StartNew()
    Send-InputKey 13
    Write-Host "$dpi DPI just sent list Enter, foreground=$([InputDesktop]::ForegroundPid())"
    $history = [Collections.Generic.List[string]]::new()
    Wait-ForControl {
        $focusId = [InputDesktop]::ForegroundPid()
        $inPlayer = [TrialPlayerWindow]::GetForegroundWindow() -eq $handle
        $requested = [bool](Find-NamedElement $window '次の動画を準備中…')
        $row = Find-NamedElement $window $fileLabels[0]
        $observed = "foreground=$focusId, player active=$inPlayer, focused row=$($row.Current.HasKeyboardFocus), pending=$requested, title=$($app.MainWindowTitle)"
        if ($history.Count -eq 0 -or $observed -cne $history[$history.Count-1]) {
            $history.Add($observed)
            $owner = Get-Process -Id $focusId -ErrorAction SilentlyContinue
            Write-Host "$dpi DPI list Enter +$($elapsed.ElapsedMilliseconds)ms ($($owner.ProcessName)) $observed"
        }
        if ($app.MainWindowTitle.StartsWith("$firstName  ・  再生中")) { return $true }
        foreach ($reason in $mediaErrors) {
            if (Find-NamedElement $window $reason) { throw "Media error after list Enter: $reason" }
        }
    } 'first movie after pressing list Enter once' 33 | Out-Null
    Wait-ForSwitch $video
    $slider = Get-PlayerRange '再生位置'
    $started = $slider.Current.Value
    $advanced = Wait-ForControl { if ($slider.Current.Value -gt $started + 0.35) { $slider.Current.Value } } 'deliberate Enter playback' 5
    Write-Host "$dpi DPI deliberate Enter on focused list row -> $($app.MainWindowTitle) $started to $advanced seconds"
    Save-InputView 'deliberate-enter'
}

function Test-InputSequence([switch]$JapaneseIME,[switch]$EnterControl) {
    Wait-ForControl { if ([TrialPlayerWindow]::GetForegroundWindow() -eq $handle) { $true } } 'foreground player' 5 | Out-Null
    Wait-ForControl { if ($position.Current.Value -ge 5.35) { $true } } 'five seconds of playback' 10 | Out-Null
    Invoke-PlayerButton '一時停止'
    Wait-ForControl { if ($app.MainWindowTitle.Contains('一時停止')) { $true } } 'paused' 5 | Out-Null
    Start-Sleep -Milliseconds 300
    $pausedAt = (Get-PlayerRange '再生位置').Current.Value
    $picture = Get-PictureSamples -Split
    Write-Host "Paused at $pausedAt, counter=$($picture.Counter), white=$($picture.White)"
    Save-InputView 'paused'
    Invoke-PlayerMenuItem 'ファイルパネル'
    $fileLabels = @("ファイル $secondName")
    $second = Wait-ForControl { Find-NamedElement $window $fileLabels[0] } 'second movie row'
    $rowHeight = $second.Current.BoundingRectangle.Height
    Click-FileRow 0
    Wait-FileSelection 0 1
    Assert-OriginalVideo
    Write-Host "Selected a different target, first movie paused at $pausedAt"
    Save-InputView 'selected'
    try {
        if ($JapaneseIME) { Test-JapaneseInput }
        Test-ClipboardInput
    } catch {
        Write-Warning "Input stopped: $_ $($_.ScriptStackTrace), $(Get-InputState)"
        $field = Find-NamedElement $window '正規表現'
        if ($field) {
            $value = $field.GetCurrentPattern([Windows.Automation.ValuePattern]::Pattern).Current.Value
            Write-Host "Field value [$value], focus=$($field.Current.HasKeyboardFocus)"
            if ([TrialPlayerWindow]::GetForegroundWindow() -eq $handle) {
                try { Save-InputView 'input-failure' } catch { Write-Warning "No failure view: $_" }
            }
        }
        throw
    }
    Write-Host "Ready for Explorer"
    Test-ExplorerDrop
    if ($EnterControl) {
        if ($pickerWatch) { [void]$pickerWatch.Change(60000, -1) }
        Test-DeliberateEnter
    }
    [InputDesktop]::Raise($handle, $app.Id, $false)
}

if ($DefinitionsOnly) { return }

Write-Host "Extracted x64 EXE SHA256 $((Get-FileHash -LiteralPath $exe).Hash)"
$failures = [Collections.Generic.List[string]]::new()
Test-DisplayScales {
    param($dpi)
    $foreground = [TrialPlayerWindow]::GetForegroundWindow()
    $frontProcess = Get-Process -Id ([InputDesktop]::ForegroundPid()) -ErrorAction SilentlyContinue
    if ($frontProcess.ProcessName -eq 'WWAHost') {
        $front = [Windows.Automation.AutomationElement]::FromHandle($foreground)
        Write-Host "Hosted welcome window $($front.Current.ClassName), $($front.Current.Name), $($front.Current.BoundingRectangle)"
        if ($front.Current.Name -eq 'Microsoft account' -and $front.Current.ClassName -eq 'Windows.UI.Core.CoreWindow' -and
            $front.Current.ProcessId -eq $frontProcess.Id) {
            [InputDesktop]::RequestClose($foreground, $frontProcess.Id)
            Start-Sleep -Milliseconds 2000
            Write-Host "Welcome window close requested, changed foreground: $([TrialPlayerWindow]::GetForegroundWindow() -ne $foreground)"
        }
    }
    $trial = Join-Path $folder "試用 $dpi"
    $videoDir = New-Item -ItemType Directory -Path (Join-Path $folder "日本語の動画 $dpi")
    $firstName = '夜の街　第一話 ＃１.mp4'
    $secondName = '春の庭 第二話.mp4'
    $filters = Join-Path $trial 'NiconeonMyGo/comment-filters.json'
    $video = Join-Path $videoDir.FullName $firstName
    Copy-Item -LiteralPath $clip -Destination (Join-Path $videoDir.FullName $secondName)
    Copy-Item -LiteralPath $clip -Destination $video
    New-Item -ItemType Directory -Path $trial | Out-Null
    $app = Start-Process -FilePath $exe -WorkingDirectory $folder -Environment @{APPDATA=$trial; LOCALAPPDATA=$trial} -PassThru
    $watch = [TrialPicker]::Watch($app)
    try {
        $handle = Wait-ForControl { if ($app.MainWindowHandle -ne 0) { $app.MainWindowHandle } } 'main window'
        $window = [Windows.Automation.AutomationElement]::FromHandle($handle)
        $actual = [PlayerDisplay]::GetDpiForWindow($handle)
        if ($actual -ne $dpi) { throw "Expected $dpi DPI, window got $actual" }
        Wait-ForControl { Find-NamedElement $window '動画を開く' } 'normal startup' 10 | Out-Null
        # The VM can still have its shell in front of the new player. Put
        # the window on this display before opening a native dialog.
        [TrialWindow]::Resize($app.Id, $handle, 40, 40, 1040*$dpi/96, 610*$dpi/96)
        [InputDesktop]::Raise($handle, $app.Id, $true)
        Start-Sleep -Milliseconds 700
        if ([TrialPlayerWindow]::GetForegroundWindow() -ne $handle) {
            $bounds = $window.Current.BoundingRectangle
            $y = $bounds.Top + 54*$dpi/96
            $clicked = $false
            foreach ($fraction in 0.50,0.25,0.74) {
                $x = $bounds.Left + $bounds.Width*$fraction
                try { [TrialDrop]::Move($app.Id,$x,$y) } catch { continue }
                [TrialDrop]::Pointer($app.Id,$x,$y,$x,$y)
                $clicked = $true
                break
            }
            if (!$clicked) { throw 'No accessible player header point' }
        }
        Wait-ForControl { if ([TrialPlayerWindow]::GetForegroundWindow() -eq $handle) { $true } } 'foreground before file picker' 5 | Out-Null
        Write-Host "No arguments, focused player, native open dialog, folder $($videoDir.Name)"
        Select-LocalSample '動画を開く' $video
        $timeoutText = '動画の準備がタイムアウトしました。別の動画を開いてください。'
        $outcome = Wait-ForControl {
            if ($app.MainWindowTitle.StartsWith("$firstName  ・  再生中")) { 'playing' }
            elseif ($app.MainWindowTitle.StartsWith("$firstName  ・  再生エラー") -and (Find-NamedElement $window $timeoutText)) { 'timeout' }
        } 'playing or player timeout' 30
        if ($outcome -eq 'timeout') {
            $failures.Add("$dpi DPI timeout on initial picker")
            Write-Warning "$dpi DPI $timeoutText Trying Ctrl+O with the same file and PID, keeping the failure recorded"
            Send-InputKey 79 17
            Submit-LocalSample $video
        }
        Wait-ForSwitch $video
        $position = Get-PlayerRange '再生位置'
        $at = Wait-ForControl { if ($position.Current.Value -gt 0.25) { $position.Current.Value } } 'moving clock'
        Write-Host "$actual DPI, $($app.MainWindowTitle), position $at, first open $outcome"
        Test-InputSequence -JapaneseIME:$JapaneseIME -EnterControl:$EnterControl
        if (!$app.CloseMainWindow() -or !$app.WaitForExit(10000) -or $app.ExitCode -ne 0) {
            throw "Exit code $($app.ExitCode)"
        }
    } catch {
        if (!$app.HasExited -and $window) {
            foreach ($errorText in $mediaErrors) {
                if (Find-NamedElement $window $errorText) { Write-Host "Media: $errorText" }
            }
        }
        Write-Warning "$dpi DPI: $_ $($_.ScriptStackTrace)"
        $failures.Add($_.Exception.Message)
    } finally {
        $watch.Dispose()
        if (!$app.HasExited) { $app.Kill(); $app.WaitForExit(10000) | Out-Null }
        $app.Dispose()
    }
}
if ($failures.Count) { throw ($failures -join [Environment]::NewLine) }
