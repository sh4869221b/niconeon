# Uses the verified ZIP, isolated profiles and process-scoped input helpers
# from smoke.ps1, menu-smoke.ps1, file-panel-smoke.ps1 and folder-smoke.ps1.
if ($env:GITHUB_ACTIONS -ne 'true' -or $env:RUNNER_ENVIRONMENT -ne 'github-hosted') {
    throw 'Use the Windows workflow for this packaged application test.'
}
. "$PSScriptRoot/playing-rate-smoke.ps1"

function Invoke-ListedPlay([int]$Index, [switch]$Disabled) {
    $r = (Find-NamedElement $window $fileLabels[$Index]).Current.BoundingRectangle
    [TrialDrop]::RightClick($app.Id, $r.Left + $r.Width/2, $r.Top + $r.Height/2)
    $menu = Wait-ForControl { Find-NamedElement $window 'ファイルメニュー' } 'file context menu' 5
    # The paused player's button is also called 再生. Scope to this menu.
    $play = Wait-ForControl { Find-NamedElement $menu '再生' } 'play item in file menu' 5
    if ($play.Current.IsEnabled -eq [bool]$Disabled -or (Find-NamedElement $window 'プレーヤーメニュー')) {
        throw "Unexpected player menu or wrong enablement, disabled expected=$Disabled"
    }
    if ($Disabled) {
        Send-PresetKey Escape
    } else {
        $r = $play.Current.BoundingRectangle
        $x = $r.Left + $r.Width/2
        $y = $r.Top + $r.Height/2
        [TrialDrop]::Pointer($app.Id, $x, $y, $x, $y)
    }
    Wait-ForControl { if (!(Find-NamedElement $window 'ファイルメニュー')) { $true } } 'closed file menu' 5 | Out-Null
}

function Wait-ListedMovie([int]$Index, [string]$Overlay, [string]$Mute, [string]$Cue) {
    $name = $names[$Index]
    Wait-ForControl {
        if ($app.MainWindowTitle.StartsWith("$name  ・  再生中") -and
            (Find-NamedElement $window '同名ファイル 6 件（動画ID未照合）')) { $true }
    } "playing $name with its own comments" 10 | Out-Null
    if ($app.MainWindowHandle -ne $handle -or ![TrialWindow]::IsZoomed($handle) -or
        !(Find-NamedElement $window $Mute) -or (Get-PlayerRange '音量').Current.Value -ne 37) {
        throw "Player window or mixer changed for $name"
    }
    foreach ($errorText in $mediaErrors) {
        if (Find-NamedElement $window $errorText) { throw "Stale error on $name" }
    }
    Wait-FileSelection $Index 1
    Test-DanmakuState $Overlay
    Test-SeekPicture 0 $Cue -Split -Playing
    Test-PanelLayout 'Maximized list playback, volume 37%' '一時停止' $Mute
}

function Test-PackagedListPlayback {
    $mode = 'list playback'
    $env:APPDATA = $env:LOCALAPPDATA = Join-Path $profileDir $mode
    $root = Join-Path $folder '一覧から再生'
    foreach ($path in $env:APPDATA,$root) { [IO.Directory]::CreateDirectory($path) | Out-Null }
    $prefix = '同じ長い日本語タイトル' * 3
    $suffix = '同じ末尾の動画' * 4
    $names = "$prefix A #01 $suffix.MP4", "$prefix B #02 $suffix.MP4", '壊れた映像.mp4'
    $fileLabels = $names | ForEach-Object { "ファイル $_" }
    foreach ($i in 0,1) {
        $movie = Join-Path $root $names[$i]
        Copy-Item -LiteralPath $panelClip -Destination $movie
        $color = if ($i -eq 0) { 'yellow' } else { 'cyan' }
        $comments = foreach ($ms in 0,3000,6000,9000,12000,15000) {
            @{body="MOVIE $i"; vposMs=$ms; commands=@('ue','big',$color)}
        }
        [IO.File]::WriteAllText([IO.Path]::ChangeExtension($movie, 'comments.json'),
            (ConvertTo-Json -InputObject $comments -Depth 4 -Compress))
    }
    Copy-Item -LiteralPath $badFrames -Destination (Join-Path $root $names[2])
    $app = Start-Process -FilePath $exe -WorkingDirectory $folder -PassThru
    $watch = [TrialPicker]::Watch($app)
    try {
        $handle = Wait-ForControl { if ($app.MainWindowHandle -ne 0) { $app.MainWindowHandle } } 'list playback player'
        $window = [Windows.Automation.AutomationElement]::FromHandle($handle)
        Wait-ForControl { Find-NamedElement $window '動画を開く' } 'ordinary empty player' | Out-Null
        [TrialWindow]::Maximize($app.Id, $handle, $true)
        Wait-ForControl { if ([TrialWindow]::IsZoomed($handle)) { $true } } 'maximized player' 5 | Out-Null
        Write-Output "No arguments, PID $($app.Id), HWND $handle, maximized, native picker, source $([IO.Path]::GetFileName($panelClip))"
        Select-LocalSample '動画を開く' (Join-Path $root $names[0])
        Wait-ForControl { Find-NamedElement $window '同名ファイル 6 件（動画ID未照合）' } 'A comments' | Out-Null
        Pause-AtStart -Exact | Out-Null
        Invoke-PlayerMenuItem 'ファイルパネル'
        $panel = Get-FilePanel
        $first = Wait-ForControl { Find-NamedElement $window $fileLabels[0] } 'long Japanese A' 5
        $rowHeight = $first.Current.BoundingRectangle.Height
        Test-SeekPicture 0 'yellow' -Split
        $volume = Get-PlayerRange '音量'
        Wait-ForControl {
            if ($volume.Current.Value -eq 37) { return $true }
            $volume.SetValue(37)
        } 'session volume 37%' | Out-Null
        Invoke-PlayerButton '消音'
        Wait-ForControl { Find-NamedElement $window '消音解除' } 'mute' 5 | Out-Null
        Switch-Danmaku 'Off'
        Select-Speed '2×'
        Invoke-PlayerButton '再生'
        Test-SeekPicture 0 'hidden' -Split -Playing

        Click-FileRow 1
        Wait-FileSelection 1 1
        Click-FileRow 0 -Ctrl
        Wait-FileSelection 0 2
        Send-PresetKey Enter
        Invoke-ListedPlay 1 -Disabled
        Wait-FileSelection 0 2
        Wait-FileSelection 1 2 -IgnoreFocus
        Send-PresetKey Space
        Send-PresetKey M
        Test-PlaybackSpeed 'A after selection, multiple Enter and disabled right click' 2
        $app.Refresh()
        if (!$app.MainWindowTitle.StartsWith("$($names[0])  ・  再生中") -or
            !(Find-NamedElement $window '消音解除') -or (Find-NamedElement $window '次の動画を準備中…')) {
            throw "Multiple selection or list keys affected A: $($app.MainWindowTitle)"
        }

        Click-FileRow 1
        Wait-FileSelection 1 1
        Send-PresetKey Enter
        Wait-ListedMovie 1 Off '消音解除' hidden
        Test-PlaybackSpeed 'B via Enter with list focus' 2
        $position = Pause-AtStart -Exact
        Switch-Danmaku 'On'
        Test-SeekPicture 0 'cyan' -Split
        $position.SetValue(5)
        Test-SeekPicture 5 'cyan' -Split
        Click-FileRow 2
        Wait-FileSelection 2 1
        Send-PresetKey Enter
        Wait-ForControl { Find-NamedElement $window $frameError } 'corrupt listed video rejected' | Out-Null
        if (!$app.MainWindowTitle.StartsWith("$($names[1])  ・  一時停止") -or $position.Current.Value -ne 5) {
            throw 'Corrupt video replaced or moved B'
        }
        Test-SeekPicture 5 'cyan' -Split
        Write-Output "Invalid video: $frameError. B retained its 5s frame and cyan comments."

        Click-FileRow 0
        Wait-FileSelection 0 1
        Invoke-ListedPlay 0
        Wait-ListedMovie 0 On '消音解除' yellow
        Test-PlaybackSpeed 'A via right click with list focus' 2
        Invoke-PlayerButton '消音解除'
        Wait-ForControl { Find-NamedElement $window '消音' } 'unmuted player' 5 | Out-Null
        Click-FileRow 1
        Wait-FileSelection 1 1
        Invoke-ListedPlay 1
        Wait-ListedMovie 1 On '消音' cyan
        Test-PlaybackSpeed 'B via right click with visible comments' 2
        $r = (Find-NamedElement $window $fileLabels[0]).Current.BoundingRectangle
        $x = $r.Left + $r.Width/2
        $y = $r.Top + $r.Height/2
        [TrialDrop]::Pointer($app.Id, $x, $y, $x, $y)
        [TrialDrop]::Pointer($app.Id, $x, $y, $x, $y)
        Wait-ListedMovie 0 On '消音' yellow
        Test-PlaybackSpeed 'A via double click with visible comments' 2
        $bounds = $window.Current.BoundingRectangle
        [TrialDrop]::RightClick($app.Id, $bounds.X + $bounds.Width/2, $bounds.Y + $bounds.Height/2)
        Write-Output "Right click on video: $(Get-MenuLabels)"
        Send-PresetKey Escape
        Wait-PlayerMenuClosed

        $drop = if ($panelClip -eq $clip) { $third } else { $avReplacement }
        Send-LocalDrop $drop
        Wait-ForSwitch $drop
        Test-DanmakuState On
        Test-SeekPicture 0 'hidden' -Playing -Split
        if (![TrialWindow]::IsZoomed($handle) -or !(Find-NamedElement $window '消音') -or
            (Get-PlayerRange '音量').Current.Value -ne 37 -or !$panel.Equals((Get-FilePanel))) {
            throw 'OLE drop changed the split, volume or mute'
        }
        [TrialDrop]::Move($app.Id, $panel.Left + 6, $panel.Top + 6)
        Test-PlayingRateChange
        if (!$app.CloseMainWindow() -or !$app.WaitForExit(10000) -or $app.ExitCode -ne 0) { throw 'List player failed to exit' }
    } finally {
        $watch.Dispose()
        if (!$app.HasExited) { $app.Kill(); $app.WaitForExit(10000) | Out-Null }
        $app.Dispose()
    }
}

Test-PackagedListPlayback
