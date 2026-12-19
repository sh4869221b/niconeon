# Dot-sourced by smoke.ps1 after the packaged folder and playback tests.
# Only the verified EXE, its synthetic files and its own foreground window.
if (!$IsWindows -or $env:GITHUB_ACTIONS -ne 'true' -or $env:RUNNER_ENVIRONMENT -ne 'github-hosted' -or !$env:RUNNER_TEMP) {
    throw 'Use the isolated GitHub-hosted Windows workflow.'
}

function Invoke-PanelSession([string]$Stage, [scriptblock]$Exercise, [int]$ExpectedExit = 0) {
    $app = Start-Process -FilePath $exe -WorkingDirectory $folder -PassThru
    $watch = [TrialPicker]::Watch($app)
    try {
        $handle = Wait-ForControl { if ($app.MainWindowHandle -ne 0) { $app.MainWindowHandle } } 'player window'
        $window = [Windows.Automation.AutomationElement]::FromHandle($handle)
        Wait-ForControl { Find-NamedElement $window '動画を開く' } 'idle player' 6 | Out-Null
        [TrialWindow]::Maximize($app.Id, $handle, $true)
        Wait-ForControl { if ([TrialWindow]::IsZoomed($handle)) { $true } } 'maximized player' 5 | Out-Null
        & $Exercise
        if (!$app.CloseMainWindow() -or !$app.WaitForExit(10000) -or $app.ExitCode -ne $ExpectedExit) {
            throw "$Stage unexpected exit $($app.ExitCode)"
        }
        Write-Output "$Stage PID $($app.Id) closed normally, exit $($app.ExitCode)"
    } finally {
        $watch.Dispose()
        if (!$app.HasExited) { $app.Kill(); $app.WaitForExit(10000) | Out-Null }
        $app.Dispose()
    }
}

function Get-PanelTop {
    $list = Find-NamedElement $window 'フォルダーの内容'
    if (!$list) { return }
    $box = $list.Current.BoundingRectangle
    $type = [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::ControlTypeProperty,
        [Windows.Automation.ControlType]::ListItem)
    $y = $box.Bottom
    $name = $null
    foreach ($row in $list.FindAll([Windows.Automation.TreeScope]::Descendants, $type)) {
        $r = $row.Current.BoundingRectangle
        if (!$row.Current.IsOffscreen -and $r.Height -gt 0 -and $r.Bottom -gt $box.Top -and $r.Top -lt $y) {
            $name = $row.Current.Name
            $y = $r.Top
        }
    }
    return $name
}

function Save-PanelPicture([string]$Stage, $Rect) {
    if ($window.Current.ProcessId -ne $app.Id -or [TrialPlayerWindow]::GetForegroundWindow() -ne $handle -or
        !$window.Current.BoundingRectangle.Contains($Rect) -or $Rect.Width -lt 150 -or $Rect.Height -lt 200) {
        throw 'Unexpected synthetic panel capture area'
    }
    $image = [Drawing.Bitmap]::new([int]$Rect.Width, [int]$Rect.Height)
    $graphics = [Drawing.Graphics]::FromImage($image)
    try {
        $graphics.CopyFromScreen([int]$Rect.Left, [int]$Rect.Top, 0, 0, $image.Size)
        $image.Save((Join-Path $snapshots "$Stage.png"), [Drawing.Imaging.ImageFormat]::Png)
    } finally {
        $graphics.Dispose()
        $image.Dispose()
    }
}

function Read-PanelSettings([string]$Stage, [bool]$Visible) {
    $raw = [IO.File]::ReadAllText($path)
    $state = $raw | ConvertFrom-Json
    if ($state.version -ne 1 -or $state.visible -ne $Visible -or $state.folder -cne $dir -or
        $state.column -ne 2 -or !$state.descending -or [Math]::Abs($state.width - $observed.WidthDIP) -gt 1 -or
        $state.top.name -cne $observed.Top -or $state.selected.name -cne $names[0] -or
        !$state.top.id -or !$state.selected.id -or $state.top.id -eq $state.selected.id) {
        throw "$Stage wrong saved settings $raw"
    }
    [IO.File]::WriteAllText((Join-Path $snapshots "$Stage.json"), $raw)
    Write-Host "$Stage settings $raw"
    return $raw
}

function Test-RestoredRows([string]$Stage, [int]$Count, [int]$Selected = 1) {
    Wait-ForControl { Find-NamedElement $window "$Count 件" } 'all restored rows' 6 | Out-Null
    $panel = Get-FilePanel '動画を開く'
    Wait-PresetValue '並べ替え' 'サイズ' | Out-Null
    $top = Get-PanelTop
    $choice = Find-NamedElement $window $fileLabels[0]
    if ($app.MainWindowTitle -cne 'NiconeonMyGo' -or (Find-NamedElement $window '再生位置') -or
        !(Find-NamedElement $window "現在のフォルダー $dir") -or !(Find-NamedElement $window '降順') -or
        !(Find-NamedElement $window "選択 $Selected 件") -or ($choice -and !$choice.Current.IsOffscreen) -or
        $top -cne "ファイル $($observed.Top)" -or $panel.Width -ne $observed.Width) {
        throw "$Stage wrong viewport $panel, first row $top, title $($app.MainWindowTitle)"
    }
    Write-Output "$Stage maximized $panel, $Count rows, size descending, first $top, $Selected selected, idle"
    Save-PanelPicture $Stage $panel
}

function Test-PackagedPanelRestore {
    $mode = 'panel restore'
    $env:APPDATA = $env:LOCALAPPDATA = Join-Path $profileDir $mode
    $path = Join-Path $env:LOCALAPPDATA 'NiconeonMyGo/file-panel.json'
    $dir = Join-Path $folder '最後に表示した フォルダー'
    $snapshots = Join-Path (Get-Location) 'dist/panel-restore'
    foreach ($p in $dir,$env:APPDATA,$snapshots) { [IO.Directory]::CreateDirectory($p) | Out-Null }
    $names = foreach ($i in 0..239) {
        $name = ('第{0:D3}回 ' -f $i) + '雪の街と長い日本語タイトル' * 5 + ' 旅の記録.mp4'
        $movie = Join-Path $dir $name
        if ($i -eq 0) { [IO.File]::Copy($clip, $movie) }
        else { [IO.File]::WriteAllBytes($movie, [byte[]]::new($i)) }
        $name
    }
    $chosen = Join-Path $dir $names[0]
    $fileLabels = "ファイル $($names[0])", "ファイル $($names[239])"
    $observed = @{}
    Invoke-PanelSession 'visible' {
        if (Find-NamedElement $window 'ファイル一覧') { throw 'Not a fresh profile' }
        Select-LocalSample '動画を開く' $clip
        Wait-ForSwitch $clip
        Pause-AtStart -Exact | Out-Null
        Select-Speed '1.5×'
        Invoke-PlayerMenuItem 'ファイルパネル'
        $initial = Get-FilePanel
        # Exercise the native directory picker as well as the initial movie path.
        Select-LocalSample 'フォルダーを選ぶ' $dir -Directory
        Wait-ForControl { Find-NamedElement $window '240 件' } 'picker result' 6 | Out-Null
        Test-FolderOrder 'サイズ' '降順' @($names[0],$names[239],$names[238])
        Move-FileDivider 64
        $panel = Get-FilePanel
        $observed.Width = $panel.Width
        $observed.WidthDIP = 260 * $panel.Width / $initial.Width
        $rowHeight = (Find-NamedElement $window $fileLabels[0]).Current.BoundingRectangle.Height
        Click-FileRow 0
        Wait-FileSelection 0 1
        $r = (Find-NamedElement $window 'フォルダーの内容').Current.BoundingRectangle
        [TrialDrop]::Wheel($app.Id, $handle, $r.Left+40, $r.Top+90, -30)
        [TrialDrop]::Move($app.Id, $panel.Left+6, $panel.Top+6)
        $observed.Top = Wait-ForControl {
            if (![IO.File]::Exists($path)) { return }
            $saved = [IO.File]::ReadAllText($path) | ConvertFrom-Json
            if ($saved.selected.name -ceq $names[0] -and $saved.top.name -cne $names[0] -and
                (Get-PanelTop) -ceq "ファイル $($saved.top.name)") { $saved.top.name }
        } 'settled wheel scroll and saved independent top row' 8
        $index = [Array]::IndexOf($names, $observed.Top)
        if ($index -lt 20 -or $index -gt 227 -or !(Find-NamedElement $window '選択 1 件')) {
            throw "Expected a middle viewport, got $index"
        }
        Test-PanelLayout 'Before restart' '再生' '消音'
        Test-SeekPicture 0 'hidden' -Split
        Save-PanelPicture 'visible' $panel
    }
    $seed = Read-PanelSettings 'visible' $true
    foreach ($i in 1..4) {
        [IO.File]::WriteAllBytes((Join-Path $dir "上に挿入 $i.mov"), [byte[]]::new(1000+$i))
    }
    Invoke-PanelSession 'changed folder' {
        Test-RestoredRows 'changed' 244
        Invoke-PlayerButton 'ファイルパネルを隠す'
        Wait-ForControl { if (!(Find-NamedElement $window 'ファイル一覧')) { $true } } 'hidden panel' 5 | Out-Null
    }
    Read-PanelSettings 'hidden' $false | Out-Null
    Invoke-PanelSession 'hidden restart' {
        if (Find-NamedElement $window 'ファイル一覧') { throw 'Hidden state was lost' }
        Invoke-PlayerMenuItem 'ファイルパネル'
        Test-RestoredRows 'reopened' 244
        Select-LocalSample '動画を開く' $clip
        Wait-ForSwitch $clip
        Pause-AtStart -Exact | Out-Null
        Wait-PresetValue '再生速度' '1.5×' | Out-Null
        Test-SeekPicture 0 'hidden' -Split
        Send-PresetKey F11
        Wait-PanelFullScreen | Out-Null
        Send-PresetKey F11
        Wait-ForControl {
            if ([TrialWindow]::IsZoomed($handle) -and (Get-PanelTop) -ceq "ファイル $($observed.Top)") { $true }
        } 'unchanged scroll anchor after F11' 6 | Out-Null
        [TrialWindow]::Maximize($app.Id, $handle, $false)
        Wait-ForControl { if (![TrialWindow]::IsZoomed($handle)) { $true } } 'normal window' 5 | Out-Null
        [TrialWindow]::Resize($app.Id, $handle, 24, 24, 640, 400)
        Wait-ForControl { if ((Get-FilePanel).Width -lt $observed.Width) { $true } } 'width limited by window' 5 | Out-Null
        Test-PanelLayout 'Narrow before F11' '再生' '消音'
        Test-SeekPicture 0 'hidden' -Split
        Save-PanelPicture 'narrow' (Get-FilePanel)
        Send-PresetKey F11
        Wait-PanelFullScreen | Out-Null
    }
    Read-PanelSettings 'fullscreen-exit' $true | Out-Null
    Invoke-PanelSession 'fullscreen restart' {
        Test-RestoredRows 'fullscreen-restart' 244
        $r = (Find-NamedElement $window 'フォルダーの内容').Current.BoundingRectangle
        [TrialDrop]::Wheel($app.Id, $handle, $r.Left+40, $r.Top+90, 100)
        $rowHeight = Wait-ForControl {
            $first = Find-NamedElement $window $fileLabels[0]
            if ($first -and !$first.Current.IsOffscreen -and $first.Current.BoundingRectangle.Height -ge 30) {
                $first.Current.BoundingRectangle.Height
            }
        } 'original selected video now visible by mouse wheel' 5
        Wait-FileSelection 0 1 -IgnoreFocus
        Save-PanelPicture 'selection' (Get-FilePanel '動画を開く')
        Click-FileRow 0
        Click-FileRow 1 -Ctrl
        Wait-FileSelection 1 2
    }
    if (([IO.File]::ReadAllText($path) | ConvertFrom-Json).selected) { throw 'Saved multiple selection' }
    Invoke-PanelSession 'multiple selection restart' {
        Wait-ForControl { Find-NamedElement $window '選択 0 件' } 'no restored batch' 6 | Out-Null
    }

    # Replay the same actual saved position for independent failure cases.
    $moved = Join-Path $folder '退避したテスト動画.mp4'
    [IO.File]::Move($chosen, $moved)
    try {
        [IO.File]::WriteAllText($path, $seed)
        Invoke-PanelSession 'moved' { Test-RestoredRows 'moved' 243 0 }
        [IO.File]::Copy($moved, $chosen)
        [IO.File]::SetCreationTimeUtc($chosen, [IO.File]::GetCreationTimeUtc($moved))
        [IO.File]::SetLastWriteTimeUtc($chosen, [IO.File]::GetLastWriteTimeUtc($moved))
        [IO.File]::WriteAllText($path, $seed)
        Invoke-PanelSession 'same name and timestamps' { Test-RestoredRows 'replaced' 244 0 }
        [IO.File]::Delete($chosen)
        [IO.File]::WriteAllText($path, $seed)
        Invoke-PanelSession 'deleted' { Test-RestoredRows 'deleted' 243 0 }
    } finally {
        if (![IO.File]::Exists($chosen)) { [IO.File]::Move($moved, $chosen) }
    }
    [IO.File]::WriteAllText($path, $seed)
    $away = "$dir-away"
    [IO.Directory]::Move($dir, $away)
    try {
        Invoke-PanelSession 'missing directory' {
            Wait-ForControl { Find-NamedElement $window 'フォルダーが見つかりません' } 'missing folder reason' 6 | Out-Null
            if (Find-NamedElement $window 'フォルダーの内容') { throw 'Stale content for missing folder' }
            Send-LocalDrop $clip
            Wait-ForSwitch $clip
            Test-PanelLayout 'Still playing' '一時停止' '消音'
            Pause-AtStart -Exact | Out-Null
            Test-SeekPicture 0 'hidden' -Split
        }
    } finally { [IO.Directory]::Move($away, $dir) }

    $original = Get-Acl -LiteralPath $dir
    $restricted = Get-Acl -LiteralPath $dir
    $restricted.AddAccessRule([Security.AccessControl.FileSystemAccessRule]::new(
        [Security.Principal.WindowsIdentity]::GetCurrent().User, 'ListDirectory', 'Deny'))
    try {
        Set-Acl -LiteralPath $dir -AclObject $restricted
        Invoke-PanelSession 'unreadable directory' {
            Wait-ForControl { Find-NamedElement $window 'フォルダーへのアクセス権がありません' } 'access denied' 6 | Out-Null
            if (Find-NamedElement $window 'フォルダーの内容') { throw 'Stale content for unreadable folder' }
        }
    } finally { Set-Acl -LiteralPath $dir -AclObject $original }

    try {
        Invoke-PanelSession 'locked save' {
            Test-RestoredRows 'reconnected' 244
            $observed.Lock = [IO.File]::Open($path, 'Open', 'Read', 'None')
            Invoke-PlayerButton 'ファイルパネルを隠す'
            Wait-ForControl {
                Find-NamedElement $window 'ファイルパネルの設定を保存できませんでした。元の設定は変更していません。'
            } 'failed save notice' 6 | Out-Null
            Send-LocalDrop $clip
            Wait-ForSwitch $clip
            Wait-PresetValue '再生速度' '1.5×' | Out-Null
            Pause-AtStart -Exact | Out-Null
            Test-SeekPicture 0 'hidden'
        } 2
    } finally { if ($observed.Lock) { $observed.Lock.Dispose() } }
    if ([IO.File]::ReadAllText($path) -cne $seed) { throw 'Changed settings on save failure' }

    $damaged = '{"version":1,"width":'
    [IO.File]::WriteAllText($path, $damaged)
    Invoke-PanelSession 'damaged document' {
        if ((Find-NamedElement $window 'ファイル一覧') -or
            !(Find-NamedElement $window 'ファイルパネルの設定を読み込めません。初期状態で開き、元の設定は上書きしません。')) {
            throw 'Missing panel recovery notice or unsafe layout'
        }
        Send-LocalDrop $clip
        Wait-ForSwitch $clip
        Wait-PresetValue '再生速度' '1.5×' | Out-Null
        Invoke-PlayerMenuItem 'ファイルパネル'
        Test-PanelLayout 'Recovery' '一時停止' '消音'
    }
    if ([IO.File]::ReadAllText($path) -cne $damaged) { throw 'Replaced a damaged document' }
}

Test-PackagedPanelRestore

# Real header menu and EXE restart. All names and pictures are synthetic.
function Switch-PanelColumn([string]$Name) {
    $header = Wait-ForControl { Find-NamedElement $window 'ファイル一覧の列' } 'file header'
    $r = $header.Current.BoundingRectangle
    [TrialDrop]::RightClick($app.Id, $r.Left + 12, $r.Top + $r.Height/2)
    $menu = Wait-ForControl { Find-NamedElement $window '表示する列' } 'column menu'
    $item = Wait-ForControl { Find-NamedElement $menu $Name } $Name
    $r = $item.Current.BoundingRectangle
    $x = $r.Left + $r.Width/2
    $y = $r.Top + $r.Height/2
    [TrialDrop]::Pointer($app.Id, $x, $y, $x, $y)
    Wait-ForControl { if (!(Find-NamedElement $window '表示する列')) { $true } } 'closed column menu' | Out-Null
}

function Test-PackagedPanelColumns {
    $env:APPDATA = $env:LOCALAPPDATA = Join-Path $profileDir 'panel columns'
    $base = Join-Path $env:LOCALAPPDATA 'NiconeonMyGo'
    $dir = Join-Path $folder '架空の動画'
    $snapshots = Join-Path (Get-Location) 'dist/panel-restore'
    foreach ($p in $dir,"$base/thumbnails",$snapshots) { [IO.Directory]::CreateDirectory($p) | Out-Null }
    $names = @('20240229übsm987654321üb星空制作部übシリーズ名 とても長いサブタイトル Part 12üb1：07：25.mp4',
        '20250210übso56789üb青い旅人üb空と雲のとても長い旅の記録 第23話üb12：45.mov',
        '20250101übsm45üb名前üb区切りübあいまいüb1：30.mp4',
        '別名の動画 [sm987654321].mp4', 'シリーズ名 とても長いサブタイトル Part 12.mp4', '資料.txt')
    foreach ($name in $names) { [IO.File]::WriteAllText((Join-Path $dir $name), 'sample') }
    [IO.File]::WriteAllText("$base/settings.json", '{"version":1,"offline":true}')
    $path = "$base/file-panel.json"
    $state = @{version=1; visible=$true; width=510; column=0; descending=$false; folder=$dir}
    [IO.File]::WriteAllText($path, ($state | ConvertTo-Json -Compress))
    $image = [Drawing.Bitmap]::new(80,60)
    $g = [Drawing.Graphics]::FromImage($image)
    try {
        $g.Clear([Drawing.Color]::DarkCyan)
        $g.FillEllipse([Drawing.Brushes]::Gold, 25, 15, 30, 30)
        $image.Save("$base/thumbnails/sm987654321.img", [Drawing.Imaging.ImageFormat]::Png)
    } finally {
        $g.Dispose()
        $image.Dispose()
    }
    Invoke-PanelSession 'toggle columns' {
        Wait-ForControl { Find-NamedElement $window '6 件' } 'mixed folder' | Out-Null
        if ((Get-OfflineState) -ne 'On') { throw 'Expected offline profile' }
        Save-PanelPicture 'columns-default' (Get-FilePanel '動画を開く')
        Switch-PanelColumn '投稿日'
        Switch-PanelColumn '動画ID'
        Switch-PanelColumn 'サムネイル'
    }
    $saved = [IO.File]::ReadAllText($path) | ConvertFrom-Json
    if (!$saved.thumbnails -or $saved.columnToggles -ne 24) { throw 'Lost column preferences' }
    Invoke-PanelSession 'offline thumbnails' {
        Wait-ForControl { Find-NamedElement $window '6 件' } 'restored mixed folder' | Out-Null
        if ((Get-OfflineState) -ne 'On') { throw 'Lost offline profile' }
        Start-Sleep -Milliseconds 300
        Save-PanelPicture 'columns-offline' (Get-FilePanel '動画を開く')
        Switch-PanelColumn '投稿日'
        Switch-PanelColumn '動画ID'
        $panel = Get-FilePanel '動画を開く'
        [TrialDrop]::Pointer($app.Id, $panel.Right, $panel.Top + 120, $panel.Right - 250, $panel.Top + 120)
        $narrow = Wait-ForControl {
            $r = (Find-NamedElement $window 'ファイル一覧').Current.BoundingRectangle
            if ($r.Width -gt 150 -and $r.Width -lt $panel.Width - 100) { $r }
        } 'narrow panel'
        Save-PanelPicture 'columns-narrow' $narrow
        Switch-PanelColumn 'サムネイル'
    }
    if (([IO.File]::ReadAllText($path) | ConvertFrom-Json).thumbnails) { throw 'Thumbnail switch did not turn off' }
}

Test-PackagedPanelColumns
