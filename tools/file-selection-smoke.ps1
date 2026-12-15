# Called by folder-smoke.ps1 in its maximized, normally launched player.
# Nothing in this folder is opened by the decoder.
function New-SelectionFiles([string]$Directory) {
    [IO.Directory]::CreateDirectory($Directory) | Out-Null
    for ($i = 0; $i -lt 2048; $i++) {
        $name = '同じ長い日本語名' * 4 + ('{0:D4}' -f $i) + '末尾も同じです' * 4 + '.mp4'
        [IO.File]::WriteAllBytes((Join-Path $Directory $name), [byte[]]::new($i + 1))
        "ファイル $name"
    }
}

function Click-FileRow([int]$Index, [switch]$Ctrl, [switch]$Shift) {
    $r = Wait-ForControl {
        $row = Find-NamedElement $window $fileLabels[$Index]
        if ($row -and !$row.Current.IsOffscreen -and $row.Current.BoundingRectangle.Height -ge $rowHeight - 1) {
            $row.Current.BoundingRectangle
        }
    } "visible file row $Index" 5
    $x = $r.Left + $r.Width/2
    $y = $r.Top + $r.Height/2
    if ($Ctrl -or $Shift) {
        [TrialDrop]::Move($app.Id, $x, $y)
        [TrialDrop]::Chord($app.Id, $handle, [bool]$Ctrl, 0)
    } else {
        [TrialDrop]::Pointer($app.Id, $x, $y, $x, $y)
    }
}

function Wait-FileSelection([int]$Index, [int]$Count, [switch]$Removed, [switch]$IgnoreFocus) {
    Wait-ForControl {
        if (!(Find-NamedElement $window "選択 $Count 件")) { return }
        $row = Find-NamedElement $window $fileLabels[$Index]
        if (!$row -or $row.Current.IsOffscreen -or (!$IgnoreFocus -and !$row.Current.HasKeyboardFocus) -or
            $row.Current.BoundingRectangle.Height -lt $rowHeight - 1) { return }
        $item = $row.GetCurrentPattern([Windows.Automation.SelectionItemPattern]::Pattern)
        if ($item.Current.IsSelected -ne [bool]$Removed) { $true }
    } "row $Index, removed=$Removed, total selected $Count" 5 | Out-Null
}

function Wait-FilePage([int]$From, [int]$Direction, [int]$Anchor = -1) {
    # Read the real page size from the focused item. The available height
    # depends on DPI, window chrome, font metrics and the taskbar.
    $focus = [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::HasKeyboardFocusProperty, $true)
    $type = [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::ControlTypeProperty,
        [Windows.Automation.ControlType]::ListItem)
    $match = [Windows.Automation.AndCondition]::new($type, $focus)
    try {
        $index = Wait-ForControl {
            $row = $window.FindFirst([Windows.Automation.TreeScope]::Descendants, $match)
            if (!$row) { return }
            $i = [Array]::IndexOf($fileLabels, $row.Current.Name)
            if ($i -ge 0 -and ($i - $From) * $Direction -gt 1) { $i }
        } "page move from $From in direction $Direction" 5
    } catch {
        foreach ($item in $window.FindAll([Windows.Automation.TreeScope]::Descendants, $type)) {
            $number = [Array]::IndexOf($fileLabels, $item.Current.Name)
            Write-Host "Row $number, focus=$($item.Current.HasKeyboardFocus), bounds=$($item.Current.BoundingRectangle)"
        }
        throw
    }
    $count = if ($Anchor -ge 0) { [Math]::Abs($index - $Anchor) + 1 } else { 1 }
    Wait-FileSelection $index $count
    Write-Host "Page from $From to $index, anchor $Anchor, selected $count"
    return $index
}

function Test-PackagedSelection {
    Invoke-PlayerButton '親フォルダーへ'
    Enter-TestFolder $selectionDir -Mouse
    Wait-ForControl { Find-NamedElement $window '2048 件' } 'all selection files' 5 | Out-Null
    $panel = Get-FilePanel
    $bounds = $window.Current.BoundingRectangle
    if (![TrialWindow]::IsZoomed($handle) -or !(Find-NamedElement $window '選択 0 件')) { throw 'Expected a maximized, fresh list' }
    $rowHeight = (Find-NamedElement $window $fileLabels[0]).Current.BoundingRectangle.Height
    if ($rowHeight -lt 24) { throw 'First row missing or clipped' }
    $position = Pause-AtStart -Exact
    Invoke-PlayerButton '再生'
    Test-SeekPicture 0 'yellow' -Split -Playing
    $from = $position.Current.Value
    $clock = [Diagnostics.Stopwatch]::StartNew()
    (Find-NamedElement $window '再生位置').SetFocus()
    Wait-PresetFocus '再生位置'
    Click-FileRow 0
    Wait-FileSelection 0 1
    Click-FileRow 2 -Ctrl
    Wait-FileSelection 2 2
    Wait-FileSelection 0 2 -IgnoreFocus
    Click-FileRow 0 -Ctrl
    Wait-FileSelection 0 1 -Removed
    Wait-FileSelection 2 1 -IgnoreFocus
    Click-FileRow 4 -Shift
    Wait-FileSelection 4 5
    [TrialDrop]::Chord($app.Id, $handle, $false, [PresetKey]::Up)
    Wait-FileSelection 3 4
    [TrialDrop]::Chord($app.Id, $handle, $false, [PresetKey]::Down)
    Wait-FileSelection 4 5
    [TrialDrop]::Chord($app.Id, $handle, $true, [PresetKey]::A)
    Wait-FileSelection 4 2048
    Write-Output "Maximized $bounds, row height $rowHeight, Ctrl+click +/-, Shift+click, Shift+Up/Down and Ctrl+A: $($fileLabels[0]) / $($fileLabels[2])"
    Send-PresetKey Home
    Wait-FileSelection 0 1
    Send-PresetKey Up
    Send-PresetKey PageUp
    Send-PresetKey Space
    Send-PresetKey M
    Send-PresetKey Enter
    Send-PresetKey Right
    # A check for the same selection can see the previous frame. Require
    # a round trip through the next row before starting the page moves.
    Send-PresetKey Down
    Wait-FileSelection 1 1
    Send-PresetKey Up
    Wait-FileSelection 0 1
    Send-PresetKey PageDown
    $first = Wait-FilePage 0 1
    [TrialDrop]::Chord($app.Id, $handle, $false, [PresetKey]::PageDown)
    $second = Wait-FilePage $first 1 $first
    [TrialDrop]::Chord($app.Id, $handle, $false, [PresetKey]::PageUp)
    $back = Wait-FilePage $second -1 $first
    Send-PresetKey PageUp
    $top = Wait-FilePage $back -1
    Send-PresetKey End
    Wait-FileSelection 2047 1
    Send-PresetKey Down
    Send-PresetKey PageDown
    foreach ($i in 2046..2040) {
        Send-PresetKey Up
        Wait-FileSelection $i 1
    }
    Send-PresetKey Down
    Wait-FileSelection 2041 1
    Test-FolderPlayback 'Selection, both page boundaries and repeated movement'

    # On shorter screens the step to 2040 can scroll the last row out.
    Send-PresetKey End
    Wait-FileSelection 2047 1
    Click-FileRow 2043
    Wait-FileSelection 2043 1
    Click-FileRow 2047 -Ctrl
    Wait-FileSelection 2047 2
    # The last row can overlap the next test player's seek bar on screen.
    # Move off it so a hover hint cannot cover the caption measurement.
    [TrialDrop]::Move($app.Id, $panel.Left + 6, $panel.Top + 6)
    Invoke-PlayerButton '昇順'
    Wait-ForControl {
        $first = (Find-NamedElement $window $fileLabels[2047]).Current.BoundingRectangle
        $later = (Find-NamedElement $window $fileLabels[2043]).Current.BoundingRectangle
        if ($first -and $later -and $first.Top -lt $later.Top -and (Find-NamedElement $window '降順')) { $true }
    } 'reversed order with both original files' 5 | Out-Null
    Wait-FileSelection 2047 2 -IgnoreFocus
    Wait-FileSelection 2043 2 -IgnoreFocus
    (Find-NamedElement $window '再生位置').SetFocus()
    Wait-PresetFocus '再生位置'
    Send-PresetKey M
    Wait-ForControl { Find-NamedElement $window '消音解除' } 'M back on player' 5 | Out-Null
    Send-PresetKey M
    Wait-ForControl { Find-NamedElement $window '消音' } 'player unmuted' 5 | Out-Null
    (Find-NamedElement $window 'フォルダーの内容').SetFocus()
    Wait-FileSelection 2047 2
    Send-PresetKey F11
    $screen = Wait-PanelFullScreen
    Send-PresetKey F11
    Wait-ForControl {
        if ([TrialWindow]::IsZoomed($handle) -and $bounds.Equals($window.Current.BoundingRectangle) -and
            $panel.Equals((Get-FilePanel))) { $true }
    } 'F11 restored maximized player and panel' 5 | Out-Null
    $position = Get-PlayerRange '再生位置'
    Wait-FileSelection 2047 2
    Wait-FileSelection 2043 2 -IgnoreFocus
    [TrialDrop]::Chord($app.Id, $handle, $false, [PresetKey]::Down)
    Wait-FileSelection 2046 2
    Wait-FileSelection 2047 2 -IgnoreFocus
    Wait-FileSelection 2043 2 -Removed -IgnoreFocus
    Write-Output "Selected 2047 and 2043 through sort, focus transfer and F11 to $screen and back to $bounds. Shift+Down selected 2047 and 2046"
    Test-FolderPlayback 'Selection through sort, focus and F11'
    # End the continuity measurement before deliberately rewinding. Verify
    # actual overlay pixels again in the restored split, not just the toggle.
    Pause-AtStart -Exact | Out-Null
    Test-SeekPicture 0 'yellow' -Split
    Invoke-PlayerButton '再生'
    Test-SeekPicture 0 'yellow' -Split -Playing
    Invoke-PlayerButton '親フォルダーへ'
    Wait-ForControl { Find-NamedElement $window '選択 0 件' } 'no selection in parent folder' 5 | Out-Null
}
