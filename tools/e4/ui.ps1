# UI Automation and synthetic frame probes from v0.1.11/tools/smoke.ps1.
# No compiled helpers or build step required. Only the Windows inbox assemblies.
Add-Type -AssemblyName UIAutomationClient,UIAutomationTypes
Add-Type -AssemblyName System.Drawing

function Wait-ForControl([scriptblock]$Find, [string]$Description, [int]$Seconds = 20) {
    $clock = [Diagnostics.Stopwatch]::StartNew()
    do {
        $app.Refresh()
        if ($app.HasExited) { throw "Application exited with code $($app.ExitCode)." }
        $found = & $Find
        if ($null -ne $found) { return $found }
        Start-Sleep -Milliseconds 100
    } while ($clock.Elapsed.TotalSeconds -lt $Seconds)
    throw "No $Description. Title $($app.MainWindowTitle)"
}

function Find-NamedElement($Root, [string]$Name) {
    $condition = [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::NameProperty, $Name)
    try {
        return $Root.FindFirst([Windows.Automation.TreeScope]::Descendants, $condition)
    } catch {
        # Opening or dismissing an editor replaces the UIA subtree during
        # enumeration. Repeat only this read, never a click or a key press.
        $app.Refresh()
        if ($app.HasExited) { throw }
        Report "Repeat UIA lookup for $Name after $($_.Exception.GetBaseException().Message)"
        Start-Sleep -Milliseconds 100
        return $Root.FindFirst([Windows.Automation.TreeScope]::Descendants, $condition)
    }
}

function Invoke-PlayerButton([string]$Name) {
    $button = Wait-ForControl { Find-NamedElement $window $Name } $Name
    $button.GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
}

function Open-PlayerMenu {
    $button = Wait-ForControl { Find-NamedElement $window 'メニュー' } 'player menu button'
    $button.GetCurrentPattern([Windows.Automation.ExpandCollapsePattern]::Pattern).Expand()
    Wait-ForControl { Find-NamedElement $window 'プレーヤーメニュー' } 'open player menu' | Out-Null
}

function Wait-PlayerMenuClosed {
    Wait-ForControl { if (!(Find-NamedElement $window 'プレーヤーメニュー')) { $true } } 'closed player menu' | Out-Null
}

function Close-PlayerMenu {
    $button = Find-NamedElement $window 'メニュー'
    $button.GetCurrentPattern([Windows.Automation.ExpandCollapsePattern]::Pattern).Collapse()
    Wait-PlayerMenuClosed
}

function Invoke-PlayerMenuItem([string]$Name) {
    Open-PlayerMenu
    Invoke-PlayerButton $Name
    Wait-PlayerMenuClosed
}

function Get-OfflineState {
    Open-PlayerMenu
    $item = Find-NamedElement $window 'オフラインモード'
    $state = $item.GetCurrentPattern([Windows.Automation.TogglePattern]::Pattern).Current.ToggleState
    Close-PlayerMenu
    return $state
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

function Test-PlaybackSpeed([string]$Stage, [double]$Rate, [double]$Tolerance = 0.12) {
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
    Report ('{0} ({1}) selected {2}, measured {3:F2}× ({4:F3}s media / {5:F3}s elapsed)' -f $Stage, $mode, $value.Current.Value, $speed, $delta, $elapsed)
    if ($value.Current.Value -ne $label -or [Math]::Abs($speed - $Rate) -gt $Tolerance) { throw "Wrong rate at $Stage" }
}

function Get-PlayerRange([string]$Name) {
    $slider = Wait-ForControl { Find-NamedElement $window $Name } $Name
    return $slider.GetCurrentPattern([Windows.Automation.RangeValuePattern]::Pattern)
}

# Recognize the seek targets in generate_sample.py's seven-segment counter.
# Scan across the four vertical strokes above and below the middle. The
# middle stroke of the units digit distinguishes 00 from 08.
function Read-SeekCounter([Drawing.Bitmap]$Image) {
    $w = $Image.Width
    $rows = foreach ($line in 110, 154) {
        $y = [int]($Image.Height * $line / 270)
        $bars = 0, 0, 0, 0
        for ($x = 0; $x -lt $w; $x += 3) {
            $p = $Image.GetPixel($x, $y)
            if ($p.R -le 180 -or $p.G -le 180 -or $p.B -le 180) { continue }
            if ($x -lt $w/3) { $bars[0] = 1 }
            elseif ($x -lt $w/2) { $bars[1] = 1 }
            elseif ($x -lt $w*2/3) { $bars[2] = 1 }
            else { $bars[3] = 1 }
        }
        $bars -join ''
    }
    $middle = 0
    for ($y = [int]($Image.Height * 0.44); $y -lt $Image.Height * 0.54; $y += 3) {
        $p = $Image.GetPixel([int]($w*2/3), $y)
        if ($p.R -gt 180 -and $p.G -gt 180 -and $p.B -gt 180) { $middle = 1; break }
    }
    switch (($rows + $middle) -join ' ') {
        '1111 1111 0' { return 0 }
        '1110 1101 1' { return 5 }
        '0111 0111 0' { return 10 }
        '0110 0101 1' { return 15 }
        default { return -1 }
    }
}

# The fixture has a white counter and no yellow or cyan in the top strip.
# Sample only the player on the hosted runner, in memory.
function Get-PictureSamples([switch]$Split) {
    $bounds = $window.Current.BoundingRectangle
    $open = (Find-NamedElement $window '開く').Current.BoundingRectangle
    $top = $open.Bottom
    $bottom = (Find-NamedElement $window '再生位置').Current.BoundingRectangle.Top
    $width = [int]($bounds.Width / 3)
    $height = [int]($bottom - $top)
    $left = [int]($bounds.X + $width)
    if ($Split) {
        # Center on the right pane only. The two header controls are inset
        # equally, and the 16:9 movie may have bars on either axis.
        $right = (Find-NamedElement $window 'メニュー').Current.BoundingRectangle.Right
        $picture = [Math]::Min($right - $open.Left + 24, $height * 16 / 9)
        $width = [int]($picture / 3)
        $height = [int]($picture * 9 / 16)
        $left = [int](($open.Left + $right - $width) / 2)
        $top = ($top + $bottom - $height) / 2
    }
    if ($window.Current.ProcessId -ne $app.Id -or $width -lt 100 -or $height -lt 100) { throw 'Invalid player area' }
    $image = [Drawing.Bitmap]::new($width, $height)
    $graphics = [Drawing.Graphics]::FromImage($image)
    try {
        $graphics.CopyFromScreen($left, [int]$top, 0, 0, $image.Size)
        $yellow = $cyan = $white = 0
        $yellowPoint = $cyanPoint = $null
        for ($y = 0; $y -lt $height * 2/3; $y += 3) {
            for ($x = 0; $x -lt $width; $x += 3) {
                $p = $image.GetPixel($x, $y)
                if ($y -lt $height/4 -and $p.R -gt 190 -and $p.G -gt 190 -and $p.B -lt 65) {
                    if (!$yellow) { $yellowPoint = [Drawing.Point]::new($left + $x, [int]$top + $y) }
                    $yellow++
                }
                if ($y -lt $height/4 -and $p.B -gt 190 -and $p.G -gt 190 -and $p.R -lt 65) {
                    if (!$cyan) { $cyanPoint = [Drawing.Point]::new($left + $x, [int]$top + $y) }
                    $cyan++
                }
                if ($y -gt $height/3 -and $p.R -gt 180 -and $p.G -gt 180 -and $p.B -gt 180) { $white++ }
            }
        }
        return [pscustomobject]@{ White=$white; Yellow=$yellow; Cyan=$cyan; Counter=(Read-SeekCounter $image)
            YellowPoint=$yellowPoint; CyanPoint=$cyanPoint }
    } finally {
        $graphics.Dispose()
        $image.Dispose()
    }
}

function Test-SeekPicture([double]$Target, [string]$Cue, [switch]$Playing, [switch]$Split) {
    $position = Get-PlayerRange '再生位置'
    $state = if ($Playing) { '再生中' } else { '一時停止' }
    # The slider can report the requested position before Present. Wait for
    # the matching picture too, without sending another seek or redraw.
    $picture = Wait-ForControl {
        if (!$app.MainWindowTitle.Contains($state)) { return }
        $at = $position.Current.Value
        if ($Playing) {
            if ($at -lt $Target + 0.2) { return }
            $end = if ($Target -eq 5) { 7 } else { 3 }
            if ($at -ge $end) { throw "Missed the $Cue cue after resume" }
        } elseif ([Math]::Abs($at - $Target) -gt 0.02) { return }
        $p = Get-PictureSamples -Split:$Split
        if ($p.White -lt 30 -or (!$Playing -and $p.Counter -ne $Target)) { return }
        switch ($Cue) {
            'yellow' { if ($p.Yellow -lt 5 -or $p.Cyan -ne 0) { return } }
            'cyan'   { if ($p.Cyan -lt 5 -or $p.Yellow -ne 0) { return } }
            'hidden' { if ($p.Yellow -ne 0 -or $p.Cyan -ne 0) { return } }
            default  { throw "Unexpected cue $Cue" }
        }
        $p
    } "$state $Cue at ${Target}s" 6
    Report ("Frame ($mode, {0}) {1:F3}s {2}: counter={3:D2}, white={4}, yellow={5}, cyan={6}" -f
        $state, $position.Current.Value, $Cue, $picture.Counter, $picture.White, $picture.Yellow, $picture.Cyan)
}

function Pause-AtStart([switch]$Exact) {
    Invoke-PlayerButton '一時停止'
    Wait-ForControl { if ($app.MainWindowTitle.Contains('一時停止')) { $true } } 'pause' | Out-Null
    $position = Get-PlayerRange '再生位置'
    # MyGo's UIA SetValue moves one keyboard step towards the target.
    Wait-ForControl {
        if ($position.Current.Value -eq 0 -or (!$Exact -and $position.Current.Value -lt 0.05)) { return $true }
        $position.SetValue(0)
    } 'rewind' | Out-Null
    return $position
}

function Wait-Text([string]$Text) {
    Wait-ForControl { Find-NamedElement $window $Text } $Text 10 | Out-Null
}
function Find-Comments {
    $title = 'コメント一覧 | NiconeonMyGo'
    $list = Find-NamedElement $window $title
    if ($null -eq $list) {
        $pidTest = [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::ProcessIdProperty, $app.Id)
        $nameTest = [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::NameProperty, $title)
        $filter = [Windows.Automation.AndCondition]::new($pidTest, $nameTest)
        $list = [Windows.Automation.AutomationElement]::RootElement.FindFirst([Windows.Automation.TreeScope]::Children, $filter)
    }
    if ($list -and $list.Current.ProcessId -eq $app.Id) { return $list }
}
function Confirm-Comments([switch]$Register) {
    Invoke-PlayerMenuItem 'コメント一覧・NGユーザー'
    $parent = $window
    $window = Wait-ForControl { Find-Comments } 'separate comment window'
    Wait-Text '本文で非表示 1 件'
    Wait-Text 'VISIBLE'
    if (Find-NamedElement $window '予告31') { throw 'Filtered row visible' }
    if ($Register) {
        Wait-Text '表示 2 件'
        Wait-Text 'NEIGHBOR'
        Invoke-PlayerButton 'コメント 3 の投稿者を登録'
        Wait-Text 'NGユーザーを登録しました。'
    } else { Wait-Text '表示 1 件' }
    Wait-Text 'NG非表示 1 件'
    Wait-Text 'VISIBLE'
    if (Find-NamedElement $window 'NEIGHBOR') { throw 'Blocked row visible' }
    Invoke-PlayerButton '閉じる'
    $window = $parent
    Wait-ForControl { if (!(Find-Comments)) { $true } } 'closed comments' | Out-Null
    Wait-Text 'NG非表示 1 件'
    Report 'PASS 3 sidecar rows: Japanese regex hides one, NG hides another, VISIBLE remains in the real comments window'
}
function Confirm-Panel([bool]$Visible, [bool]$Descending = $true) {
    if (!$Visible) {
        if (Find-NamedElement $window 'ファイル一覧') { throw 'Panel unexpectedly visible' }
        return
    }
    Wait-Text 'ファイル一覧'
    Wait-Text "現在のフォルダー $media"
    Wait-Text 'ファイル 合成 動画.mp4'
    $direction = if ($Descending) { '降順' } else { '昇順' }
    Wait-Text $direction
    $panel = Find-NamedElement $window 'ファイル一覧'
    if ($panel.Current.IsOffscreen -or $panel.Current.BoundingRectangle.Width -lt 100) { throw 'Panel offscreen' }
    Report "PASS panel visible, saved folder $media, descending=$Descending, movie row present"
}
function Confirm-Filter([switch]$Create) {
    Invoke-PlayerMenuItem '本文フィルター'
    if ($Create) { Wait-Text '0 / 32 件' }
    else {
        Wait-Text '1 / 32 件'
        Invoke-PlayerButton '式 1 を編集'
    }
    $field = Wait-ForControl { Find-NamedElement $window '正規表現' } 'filter input'
    $value = $field.GetCurrentPattern([Windows.Automation.ValuePattern]::Pattern)
    if ($Create) { $value.SetValue($rule) }
    Wait-ForControl { if ($value.Current.Value -ceq $rule) { $true } } 'exact restored Japanese regex' | Out-Null
    if ($Create) {
        Invoke-PlayerButton '追加'
        Wait-Text '式を追加しました。'
    }
    Invoke-PlayerButton '閉じる'
    Wait-Text '本文で非表示 1 件'
    Report "PASS filter in application: $rule"
}
function Confirm-PlayerModules {
    $app.Refresh()
    $modules = @($app.Modules)
    $unexpected = @($modules | Where-Object {
        $_.FileName -notlike "$env:SystemRoot\*" -and $_.FileName -ine $app.Path
    })
    if ($unexpected.Count) { throw "Non-system dependencies $($unexpected.ModuleName -join ', ')" }
    foreach ($dll in 'd3d11.dll','mfplat.dll') {
        if ($modules.ModuleName -notcontains $dll) { throw "Missing media module $dll" }
    }
    Report "PASS $($modules.Count) modules at playback: only the installed EXE and Windows, including d3d11 and mfplat"
}
function Invoke-Player([string]$Phase, [string]$Version, [bool]$Panel, [switch]$Create, [switch]$SavePanel, [switch]$ShortcutTest, [switch]$HidePanel, [switch]$ReopenPanel,
    [bool]$Descending = $true, [switch]$InvertSort) {
    Confirm-User
    if (Get-Process -Name NiconeonMyGo -ErrorAction Ignore) { throw 'Unexpected running player' }
    $mode = "v$Version $Phase"
    $spec = $release[$Version]
    $app = $launcher = $null
    try {
        if ($ShortcutTest) {
            Report "LAUNCH $mode via Start menu shortcut, no arguments"
            $launcher = Start-Process -FilePath $shortcut -PassThru
        } else {
            Report "LAUNCH $mode via shim, synthetic MP4 only"
            $launcher = Start-Process -FilePath $shim -ArgumentList ('"{0}"' -f $movie) -PassThru
        }
        $clock = [Diagnostics.Stopwatch]::StartNew()
        do {
            $found = @(Get-Process -Name NiconeonMyGo -ErrorAction Ignore | Where-Object { $_.Path -like "$pkg\*" })
            if ($found.Count -eq 1) { $app = $found[0]; break }
            Start-Sleep -Milliseconds 100
        } while ($clock.Elapsed.TotalSeconds -lt 20)
        if (!$app) { throw "$mode failed to start the installed player" }
        $null = $app.SafeHandle
        $processInfo = Get-WmiObject -Class Win32_Process -Filter "ProcessId = $($app.Id)"
        if ($processInfo.GetOwnerSid().Sid -ne $ExpectedSid -or (Get-Digest $app.Path) -cne $spec.Binary -or
            $processInfo.CommandLine -match 'profile-dir') { throw 'Wrong running binary, owner or profile override' }
        $handle = Wait-ForControl { if ($app.MainWindowHandle -ne 0) { $app.MainWindowHandle } } 'player window'
        $window = [Windows.Automation.AutomationElement]::FromHandle($handle)
        if ($window.Current.ProcessId -ne $app.Id) { throw 'Player UI belongs to a different process' }
        Report "PID=$($app.Id) SID=$ExpectedSid installed EXE=$($spec.Binary) path=$($app.Path)"
        if ($ShortcutTest) {
            Wait-Text '動画を開く'
            Confirm-Panel $Panel $Descending
            if ((Get-OfflineState) -ne 'On') { throw 'Shortcut lost offline mode' }
            Invoke-PlayerMenuItem '同期デモ'
            Wait-Text '同期デモ（合成コメント・通信なし）'
        } else {
            Wait-Text '同名ファイル 3 件（動画ID未照合）'
            Confirm-Panel $Panel $Descending
        }
        Wait-ForControl { if ($app.MainWindowTitle.Contains('再生中')) { $true } } 'playback' | Out-Null
        if ($Create) {
            if ((Get-OfflineState) -ne 'Off' -or (Get-PlayerRange '音量').Current.Value -ne 50) { throw 'Unexpected defaults or imported prefs' }
            Test-PlaybackSpeed 'Fresh' 1
            Invoke-PlayerMenuItem 'オフラインモード'
            Select-Speed '1.5×'
        }
        if ((Get-OfflineState) -ne 'On') { throw 'Offline mode was not restored' }
        Confirm-PlayerModules
        Test-PlaybackSpeed 'Actual clock' 1.5
        $position = Pause-AtStart -Exact
        if ($ShortcutTest) {
            Test-SeekPicture 0 'yellow' -Split:$Panel
        } else {
            if ($Create) { Test-SeekPicture 0 'yellow' }
            Confirm-Filter -Create:$Create
            Test-SeekPicture 0 'hidden' -Split:$Panel
            (Get-PlayerRange '再生位置').SetValue(5)
            Test-SeekPicture 5 'cyan' -Split:$Panel
            Confirm-Comments -Register:$Create
            (Get-PlayerRange '再生位置').SetValue(10)
            Test-SeekPicture 10 'hidden' -Split:$Panel
            if ($SavePanel) {
                Invoke-PlayerMenuItem 'ファイルパネル'
                Wait-Text 'ファイル 合成 動画.mp4'
                Invoke-PlayerButton '昇順'
                Confirm-Panel $true
                if ($Case -ne 'timing') {
                    # The sort and the durable top row are published asynchronously.
                    Wait-ForControl {
                        if (![IO.File]::Exists("$local\file-panel.json")) { return }
                        $panelState = Read-Json "$local\file-panel.json"
                        if ($panelState.visible -and $panelState.descending -and $panelState.top.name -ceq [IO.Path]::GetFileName($movie) -and $panelState.folder -eq $media) { $true }
                    } 'sorted panel committed by the application' 10 | Out-Null
                }
            }
        }
        if ($HidePanel) {
            Invoke-PlayerButton 'ファイルパネルを隠す'
            Wait-ForControl { if (!(Find-NamedElement $window 'ファイル一覧')) { $true } } 'hidden panel' | Out-Null
        }
        if ($ReopenPanel) {
            Invoke-PlayerMenuItem 'ファイルパネル'
            Confirm-Panel $true
        }
        if ($InvertSort) {
            if ($Descending) { Invoke-PlayerButton '降順'; Wait-Text '昇順' }
            else { Invoke-PlayerButton '昇順'; Wait-Text '降順' }
        }
        if (!$app.CloseMainWindow() -or !$app.WaitForExit(10000) -or $null -eq $app.ExitCode -or $app.ExitCode -ne 0) {
            throw "Player did not close normally ($($app.ExitCode))"
        }
        Report "PASS $mode normal exit 0"
    } finally {
        if ($app) {
            if (!$app.HasExited) { $app.Kill(); $null = $app.WaitForExit(10000) }
            $app.Dispose()
        }
        if ($launcher) { $launcher.Dispose() }
    }
}
