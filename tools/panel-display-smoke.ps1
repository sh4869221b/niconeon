# Reuse the isolated, source-verified EXE and the panel session helpers.
. "$PSScriptRoot/player-display.ps1"

function Select-PanelDisplay([string]$Name, [switch]$Size) {
    $header = Wait-ForControl { Find-NamedElement $window 'ファイル一覧の列' } 'file header'
    $r = $header.Current.BoundingRectangle
    [TrialDrop]::RightClick($app.Id, $r.Left + 12, $r.Top + $r.Height/2)
    $menu = Wait-ForControl { Find-NamedElement $window '表示する列' } 'column menu'
    if ($Size) {
        $entry = Wait-ForControl { Find-NamedElement $menu 'サムネイルとファイル名のサイズ' } 'size menu'
        $r = $entry.Current.BoundingRectangle
        [TrialDrop]::Move($app.Id, $r.Left + $r.Width/2, $r.Top + $r.Height/2)
    }
    $root = if ($Size) { $window } else { $menu }
    $item = Wait-ForControl { Find-NamedElement $root $Name } $Name 5
    if ($Size -and $Name -eq '中') { Save-PanelPicture "columns-$dpi-menu" $panel }
    $r = $item.Current.BoundingRectangle
    $x = $r.Left + $r.Width/2
    $y = $r.Top + $r.Height/2
    [TrialDrop]::Pointer($app.Id, $x, $y, $x, $y)
    Wait-ForControl { if (!(Find-NamedElement $window '表示する列')) { $true } } 'closed column menu' 5 | Out-Null
}

function Read-DisplayPanel {
    Wait-ForControl { Find-NamedElement $window "$($names.Count) 件" } 'mixed folder' 6 | Out-Null
    if ([PlayerDisplay]::GetDpiForWindow($handle) -ne $dpi -or (Get-OfflineState) -ne 'On') {
        throw 'Expected requested window DPI and offline profile'
    }
    $box = Get-FilePanel '動画を開く'
    [TrialDrop]::Move($app.Id, $box.Left + 6, $box.Top + 6)
    return $box
}

Test-DisplayScales {
    param($dpi)
    $env:APPDATA = $env:LOCALAPPDATA = Join-Path $profileDir "panel display $dpi"
    $base = Join-Path $env:LOCALAPPDATA 'NiconeonMyGo'
    $dir = Join-Path $folder "架空の動画 $dpi"
    $snapshots = Join-Path (Get-Location) 'dist/panel-restore'
    foreach ($p in $dir,"$base/thumbnails",$snapshots) { [IO.Directory]::CreateDirectory($p) | Out-Null }
    $names = @('20240301｜sm123｜星空制作部｜雲の旅｜14-58.mp4',
        '20240302 ｜ nm456 ｜ 波の会 ｜ 海辺の散歩 ｜ 7.mp4',
        '20240303übso789üb青い鳥üb山の朝üb1-04-02.mov',
        '20240304｜sm123｜作者｜区切り｜あいまい｜7.mp4',
        '夜空の観察 とても長いシリーズの副題と季節の星の記録 Part 12.mp4')
    foreach ($name in $names) { [IO.File]::WriteAllText((Join-Path $dir $name), 'sample') }
    [IO.File]::WriteAllText("$base/settings.json", '{"version":1,"offline":true}')
    $path = "$base/file-panel.json"
    $state = @{version=1; visible=$true; width=680; column=0; descending=$false; folder=$dir}
    [IO.File]::WriteAllText($path, ($state | ConvertTo-Json -Compress))
    $image = [Drawing.Bitmap]::new(160,90)
    $g = [Drawing.Graphics]::FromImage($image)
    try {
        $g.Clear([Drawing.Color]::DarkCyan)
        $g.FillEllipse([Drawing.Brushes]::Gold, 50, 15, 60, 60)
        $image.Save("$base/thumbnails/sm123.img", [Drawing.Imaging.ImageFormat]::Png)
    } finally {
        $g.Dispose()
        $image.Dispose()
    }
    $fileLabels = @("ファイル $($names[0])")
    Invoke-PanelSession "column display $dpi" {
        $panel = Read-DisplayPanel
        Save-PanelPicture "columns-$dpi-default" $panel
        $rowHeight = (Find-NamedElement $window $fileLabels[0]).Current.BoundingRectangle.Height
        Click-FileRow 0
        Wait-FileSelection 0 1
        Select-PanelDisplay '投稿日'
        Select-PanelDisplay '動画ID'
        Select-PanelDisplay 'サムネイル'
        Start-Sleep -Milliseconds 300
        Save-PanelPicture "columns-$dpi-small" $panel
        foreach ($label in '中','大') {
            Select-PanelDisplay $label -Size
            $next = Wait-ForControl {
                $h = (Find-NamedElement $window $fileLabels[0]).Current.BoundingRectangle.Height
                if ($h -gt $rowHeight) { $h }
            } "taller rows at $label" 5
            Write-Host "File display at $dpi DPI, $label row height $rowHeight to $next"
            $rowHeight = $next
            Save-PanelPicture "columns-$dpi-$label" $panel
        }
        Select-PanelDisplay '投稿者名'
        Wait-FileSelection 0 1 -IgnoreFocus
        Save-PanelPicture "columns-$dpi-hidden" $panel
    }
    $saved = [IO.File]::ReadAllText($path) | ConvertFrom-Json
    if (!$saved.thumbnails -or $saved.columnToggles -ne 26 -or $saved.displaySize -ne 2 -or
        $saved.selected.name -cne $names[0]) { throw 'Lost display settings or selection' }
    Invoke-PanelSession "restored display $dpi" {
        $panel = Read-DisplayPanel
        $rowHeight = 70 * $dpi / 96
        Wait-FileSelection 0 1 -IgnoreFocus
        Save-PanelPicture "columns-$dpi-restored" $panel
        Select-PanelDisplay '投稿者名'
        $y = $panel.Top + 120
        [TrialDrop]::Pointer($app.Id, $panel.Right, $y, $panel.Left + 260*$dpi/96, $y)
        $narrow = Wait-ForControl {
            $r = (Find-NamedElement $window 'ファイル一覧').Current.BoundingRectangle
            if ($r.Width -gt 150 -and $r.Width -lt $panel.Width - 100) { $r }
        } 'narrow panel' 5
        Save-PanelPicture "columns-$dpi-narrow" $narrow
        Select-PanelDisplay '投稿日'
        Select-PanelDisplay '動画ID'
        Save-PanelPicture "columns-$dpi-three" $narrow
        Select-PanelDisplay 'サムネイル'
        Save-PanelPicture "columns-$dpi-text" $narrow
    }
    $saved = [IO.File]::ReadAllText($path) | ConvertFrom-Json
    if ($saved.thumbnails -or $saved.columnToggles -or $saved.displaySize -ne 2) {
        throw 'Turning off thumbnails must preserve large filenames and the default columns'
    }
}
