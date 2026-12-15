# smoke.ps1 supplies the verified ZIP, normal picker, isolated profile and
# input/measurement helpers. All files here live in the runner's test tree.
if ($env:GITHUB_ACTIONS -ne 'true' -or $env:RUNNER_ENVIRONMENT -ne 'github-hosted') {
    throw 'Use the Windows workflow for this packaged application test.'
}

. "$PSScriptRoot/file-selection-smoke.ps1"

function Enter-TestFolder([string]$Path, [switch]$Mouse) {
    $name = 'フォルダー ' + [IO.Path]::GetFileName($Path)
    # The row selects the folder. Only its arrow button enters it.
    $type = [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::ControlTypeProperty,
        [Windows.Automation.ControlType]::Button)
    $label = [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::NameProperty, $name)
    $match = [Windows.Automation.AndCondition]::new($type, $label)
    $button = Wait-ForControl {
        $window.FindFirst([Windows.Automation.TreeScope]::Descendants, $match)
    } $name 5
    if ($Mouse) {
        $r = $button.Current.BoundingRectangle
        $x = $r.Left + $r.Width / 2
        $y = $r.Top + $r.Height / 2
        [TrialDrop]::Pointer($app.Id, $x, $y, $x, $y)
    } else {
        $button.GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
    }
    Wait-ForControl { Find-NamedElement $window "現在のフォルダー $Path" } "exact folder $Path" 5 | Out-Null
}

function Test-FolderOrder([string]$By, [string]$Direction, [string[]]$Names) {
    $selector = Find-NamedElement $window '並べ替え'
    $value = $selector.GetCurrentPattern([Windows.Automation.ValuePattern]::Pattern)
    if ($value.Current.Value -ne $By) {
        $selector.GetCurrentPattern([Windows.Automation.ExpandCollapsePattern]::Pattern).Expand()
        $option = Wait-ForControl { Find-NamedElement $window $By } $By 5
        $option.GetCurrentPattern([Windows.Automation.SelectionItemPattern]::Pattern).Select()
        Wait-ForControl { if ($value.Current.Value -eq $By) { $true } } "sort by $By" 5 | Out-Null
    }
    if (!(Find-NamedElement $window $Direction)) {
        $other = if ($Direction -eq '昇順') { '降順' } else { '昇順' }
        Invoke-PlayerButton $other
    }
    Wait-ForControl {
        if (!(Find-NamedElement $window $Direction)) { return }
        $last = 0
        foreach ($name in $Names) {
            $r = (Find-NamedElement $window "ファイル $name").Current.BoundingRectangle
            if (!$r -or $r.Height -lt 10 -or $r.Top -le $last) { return }
            $last = $r.Top
        }
        $true
    } "$By $Direction in visible rows" 5 | Out-Null
    Write-Output "$By $Direction, visible rows: $($Names -join ' / ')"
}

function Test-FolderPlayback([string]$Stage) {
    $to = $position.Current.Value
    $elapsed = $clock.Elapsed.TotalSeconds
    $app.Refresh()
    if (!$app.MainWindowTitle.Contains('一覧確認.mp4') -or !$app.MainWindowTitle.Contains('再生中') -or
        $to -le $from -or [Math]::Abs($to - $from - $elapsed) -gt 0.4 -or
        (Get-PlayerRange '音量').Current.Value -ne 50 -or !(Find-NamedElement $window '消音') -or
        !(Find-NamedElement $window '同名ファイル 4 件（動画ID未照合）')) {
        throw "$Stage interrupted playback: $from to $to in $elapsed s, $($app.MainWindowTitle)"
    }
    Test-DanmakuState 'On'
    Write-Output ('{0}: {1:F3}s to {2:F3}s in {3:F3}s. Volume 50%, unmuted' -f $Stage, $from, $to, $elapsed)
}

function Test-PackagedFolders {
    $mode = 'folder navigation'
    $env:APPDATA = $env:LOCALAPPDATA = Join-Path $profileDir $mode
    $root = Join-Path $folder '一覧 テスト'
    $prefix = '長いフォルダー名' * 4
    $suffix = '末尾も同じです' * 4
    $small = Join-Path $root "$prefix A $suffix"
    $large = Join-Path $root "$prefix B $suffix"
    $gone = Join-Path $root '消える場所'
    foreach ($path in $env:APPDATA,$root,$small,$large,$gone) { [IO.Directory]::CreateDirectory($path) | Out-Null }
    $selectionDir = Join-Path $root '選択の確認'
    $fileLabels = New-SelectionFiles $selectionDir
    $movie = Join-Path $root '一覧確認.mp4'
    Copy-Item -LiteralPath $clip -Destination $movie
    Copy-Item -LiteralPath 'testdata/yt-dlp.comments.json' -Destination "$root/一覧確認.comments.json"
    $a = 'a 春.MP4'
    $b = 'B 夏.mov'
    $c = '秋 #01 ' + '長い動画タイトル' * 8 + '.m4v'
    foreach ($entry in @(@($a,12,3), @($b,300,1), @($c,2,2))) {
        $file = Join-Path $small $entry[0]
        [IO.File]::WriteAllBytes($file, [byte[]]::new($entry[1]))
        [IO.File]::SetLastWriteTimeUtc($file, [datetime]::new(2026,1,$entry[2],12,0,0,[DateTimeKind]::Utc))
    }
    # Keep setup outside the playback measurements. Give the largest and
    # smallest files unique sizes at opposite ends of the virtual list.
    for ($i = 0; $i -lt 10000; $i++) {
        $length = if ($i -eq 0) { 1024 } elseif ($i -eq 9999) { 0 } else { 1 + $i * 37 % 500 }
        [IO.File]::WriteAllBytes((Join-Path $large ('録画{0:D5}.mov' -f $i)), [byte[]]::new($length))
    }

    $app = Start-Process -FilePath $exe -WorkingDirectory $folder -PassThru
    $watch = [TrialPicker]::Watch($app)
    try {
        $handle = Wait-ForControl { if ($app.MainWindowHandle -ne 0) { $app.MainWindowHandle } } 'folder player'
        $window = [Windows.Automation.AutomationElement]::FromHandle($handle)
        Select-LocalSample '動画を開く' $movie
        Wait-ForControl { Find-NamedElement $window '同名ファイル 4 件（動画ID未照合）' } 'local comments' | Out-Null
        [TrialWindow]::Resize($app.Id, $handle, 24, 24, 940, 560)
        Invoke-PlayerMenuItem 'ファイルパネル'
        $panel = Get-FilePanel
        Wait-ForControl { Find-NamedElement $window "現在のフォルダー $root" } 'movie folder' 5 | Out-Null
        $position = Pause-AtStart -Exact
        Test-SeekPicture 0 'yellow' -Split
        Invoke-PlayerButton '再生'
        Test-SeekPicture 0 'yellow' -Split -Playing
        $from = $position.Current.Value
        $clock = [Diagnostics.Stopwatch]::StartNew()
        Enter-TestFolder $small -Mouse
        Test-FolderOrder 'ファイル名' '昇順' @($a,$b,$c)
        $r = (Find-NamedElement $window "ファイル $c").Current.BoundingRectangle
        [TrialDrop]::Move($app.Id, $r.Left + 12, $r.Top + $r.Height/2)
        $tip = Wait-ForControl {
            $item = Find-NamedElement $window $c
            if ($item.Current.ControlType -eq [Windows.Automation.ControlType]::ToolTip -and
                $window.Current.BoundingRectangle.Contains($item.Current.BoundingRectangle)) { $item.Current.BoundingRectangle }
        } 'full Japanese filename on hover' 4
        Write-Output "Player HWND $handle, panel $panel, full tooltip $tip $c"
        [TrialDrop]::Move($app.Id, $panel.Left + 6, $panel.Top + 6)
        Test-FolderOrder 'ファイル名' '降順' @($c,$b,$a)
        Test-FolderOrder '更新日時' '降順' @($a,$c,$b)
        Test-FolderOrder '更新日時' '昇順' @($b,$c,$a)
        Test-FolderOrder 'サイズ' '昇順' @($c,$a,$b)
        Test-FolderOrder 'サイズ' '降順' @($b,$a,$c)
        Invoke-PlayerButton '親フォルダーへ'
        Wait-ForControl { Find-NamedElement $window 'フォルダー 消える場所' } 'entry before removal' 5 | Out-Null
        [IO.Directory]::Delete($gone)
        Enter-TestFolder $gone
        Wait-ForControl { Find-NamedElement $window 'フォルダーが見つかりません' } 'missing folder reason' 5 | Out-Null
        [IO.Directory]::CreateDirectory($gone) | Out-Null
        Invoke-PlayerButton 'フォルダーを再読み込み'
        Wait-ForControl { Find-NamedElement $window 'このフォルダーは空です' } 'recovered empty folder' 5 | Out-Null
        Test-FolderPlayback 'Six orders, missing folder and retry'
        Invoke-PlayerButton '親フォルダーへ'
        $position = Pause-AtStart -Exact
        [TrialWindow]::Maximize($app.Id, $handle, $true)
        Wait-ForControl { if ([TrialWindow]::IsZoomed($handle)) { $true } } 'maximized player' 5 | Out-Null
        Invoke-PlayerButton '再生'
        Test-SeekPicture 0 'yellow' -Split -Playing
        $from = $position.Current.Value
        $clock.Restart()
        Enter-TestFolder $large
        Wait-ForControl { Find-NamedElement $window 'ファイル 録画00000.mov' } 'largest first' 5 | Out-Null
        if (!(Find-NamedElement $window '10000 件')) { throw 'Incomplete large folder' }
        $loadMs = $clock.ElapsedMilliseconds
        Invoke-PlayerButton '降順'
        Wait-ForControl { Find-NamedElement $window 'ファイル 録画09999.mov' } 'smallest first' 5 | Out-Null
        $sortMs = $clock.ElapsedMilliseconds - $loadMs
        Write-Output "10000 rows, UIA action through visible result including polling: load $loadMs ms, sort $sortMs ms"
        Invoke-PlayerButton '親フォルダーへ'
        Enter-TestFolder $large
        Invoke-PlayerButton '親フォルダーへ'
        Enter-TestFolder $small
        Test-FolderOrder 'サイズ' '昇順' @($c,$a,$b)
        Test-PlaybackSpeed 'Maximized after consecutive folder changes' 1
        Test-FolderPlayback 'Large folder, reverse sort and rapid navigation'
        if ((Find-NamedElement $window '10000 件') -or !(Find-NamedElement $window "現在のフォルダー $small") -or
            !(Find-NamedElement $window '3 件') -or !(Find-NamedElement $window "ファイル $a")) {
            throw 'Stale directory after consecutive navigation'
        }
        Test-PackagedSelection
        Select-LocalSample 'フォルダーを選ぶ' $gone -Directory
        Wait-ForControl { Find-NamedElement $window 'このフォルダーは空です' } 'native folder choice' 6 | Out-Null
        if (!(Find-NamedElement $window "現在のフォルダー $gone")) { throw 'Wrong native folder choice' }
        Write-Output 'Native folder picker reached the empty test directory'
        if (!$app.CloseMainWindow() -or !$app.WaitForExit(10000) -or $app.ExitCode -ne 0) { throw 'Folder player failed to exit' }
    } finally {
        $watch.Dispose()
        if (!$app.HasExited) { $app.Kill(); $app.WaitForExit(10000) | Out-Null }
        $app.Dispose()
    }
}

Test-PackagedFolders
