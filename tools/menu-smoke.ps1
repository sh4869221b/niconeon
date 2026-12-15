# Dot-sourced by smoke.ps1 on the isolated Windows runner, using its
# checksum- and source-verified player, native picker and OLE source.
. "$PSScriptRoot/preset-smoke.ps1" -KeysOnly

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class TrialWindow {
    [DllImport("user32.dll")]
    static extern uint GetWindowThreadProcessId(IntPtr window, out uint owner);
    [DllImport("user32.dll")]
    static extern bool SetWindowPos(IntPtr window, IntPtr after, int x, int y, int w, int h, uint flags);
    [DllImport("user32.dll")]
    static extern int GetSystemMetrics(int index);

    public static void Compact(uint playerId, IntPtr window) {
        // Centering the original 1060-wide window on a 1024-wide runner can
        // put its left edge offscreen. Use a fully visible restore target.
        const uint SWP_NOZORDER = 4;
        if (GetWindowThreadProcessId(window, out uint owner) == 0 || owner != playerId ||
            !SetWindowPos(window, IntPtr.Zero, 32, 40, 680, 458, SWP_NOZORDER))
            throw new InvalidOperationException("Could not resize the test player");
    }

    public static bool CoversScreen(int width, int height) {
        return width == GetSystemMetrics(0) && height == GetSystemMetrics(1);
    }
}
'@

function Test-PrimaryControls([string]$PlayLabel) {
    $bounds = $window.Current.BoundingRectangle
    foreach ($name in '開く',$PlayLabel,'再生位置','再生速度','音量','消音','弾幕','メニュー') {
        # Native window bounds can update before MyGo commits the new layout.
        Wait-ForControl {
            $item = Find-NamedElement $window $name
            $r = $item.Current.BoundingRectangle
            if ($item.Current.IsEnabled -and $r.Width -ge 10 -and $r.Height -ge 10 -and $bounds.Contains($r)) { $true }
        } "usable $name in $bounds" 5 | Out-Null
    }
    foreach ($name in '動画ID','コメントを開く','文字サイズ 26','速度を編集','本文フィルター','コメント一覧・NGユーザー','オフラインモード') {
        if (Find-NamedElement $window $name) { throw "Auxiliary control outside menu: $name" }
    }
    Write-Output "Main controls inside $bounds, auxiliary commands hidden"
}

function Get-MenuLabels {
    $panel = Wait-ForControl { Find-NamedElement $window 'プレーヤーメニュー' } 'menu'
    $type = [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::ControlTypeProperty,
        [Windows.Automation.ControlType]::MenuItem)
    $items = $panel.FindAll([Windows.Automation.TreeScope]::Descendants, $type)
    $names = $items | ForEach-Object { $_.Current.Name }
    foreach ($name in '動画を開く','コメントを開く','動画IDを指定','コメント一覧・NGユーザー','本文フィルター','オフラインモード','文字サイズ 26','速度を編集','全画面') {
        if ($name -notin $names) { throw "Missing $name in $names" }
    }
    return $names -join ' / '
}

function Test-PackagedMenu {
    $mode = 'menu'
    $env:APPDATA = $env:LOCALAPPDATA = Join-Path $profileDir $mode
    New-Item -ItemType Directory -Path $env:APPDATA | Out-Null
    $sample = Join-Path $folder 'メニュー確認.mp4'
    Copy-Item -LiteralPath $clip -Destination $sample
    Copy-Item -LiteralPath 'testdata/yt-dlp.comments.json' -Destination "$folder/メニュー確認.comments.json"
    $app = Start-Process -FilePath $exe -WorkingDirectory $folder -PassThru
    $watch = [TrialPicker]::Watch($app)
    try {
        $handle = Wait-ForControl { if ($app.MainWindowHandle -ne 0) { $app.MainWindowHandle } } 'menu player'
        $window = [Windows.Automation.AutomationElement]::FromHandle($handle)
        Select-LocalSample '動画を開く' $sample
        Wait-ForControl { Find-NamedElement $window '同名ファイル 4 件（動画ID未照合）' } 'automatic comments' | Out-Null
        Test-PrimaryControls '一時停止'
        $seek = Find-NamedElement $window '再生位置'
        $seek.SetFocus()
        Wait-PresetFocus '再生位置'
        $bounds = $window.Current.BoundingRectangle
        $x = [int]($bounds.X + $bounds.Width/2)
        $y = [int]($bounds.Y + $bounds.Height/2)
        [TrialDrop]::RightClick($app.Id, $x, $y)
        $labels = Get-MenuLabels
        Send-PresetKey M
        Test-PlaybackSpeed 'Right-click menu left open' 1
        if (!(Find-NamedElement $window '消音') -or (Get-MenuLabels) -cne $labels) { throw 'Menu leaked M to the player' }
        Send-PresetKey Escape
        Wait-PlayerMenuClosed
        Wait-PresetFocus '再生位置'
        Send-PresetKey Apps
        Wait-PresetFocus '動画を開く'
        if ((Get-MenuLabels) -cne $labels) { throw 'Different keyboard menu' }
        Write-Output "Right click and Menu key from the seek slider: $labels"
        Send-PresetKey Down
        Wait-PresetFocus 'コメントを開く'
        Send-PresetKey Down
        Wait-PresetFocus '動画IDを指定'
        Send-PresetKey Enter
        Wait-PresetFocus '動画ID'
        Send-PresetKey Escape
        try {
            Wait-ForControl { if (!(Find-NamedElement $window '動画ID')) { $true } } 'dismissed ID editor' 4 | Out-Null
            Wait-ForControl { if ((Find-NamedElement $window 'メニュー').Current.HasKeyboardFocus) { $true } } 'focus on menu' 4 | Out-Null
        } catch {
            $focused = [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::HasKeyboardFocusProperty, $true)
            $target = $window.FindFirst([Windows.Automation.TreeScope]::Descendants, $focused)
            $controls = $window.FindAll([Windows.Automation.TreeScope]::Descendants, [Windows.Automation.Condition]::TrueCondition)
            $names = ($controls | ForEach-Object { $_.Current.Name }) -join ' / '
            throw "$_ Focus '$($target.Current.Name)' ($($target.Current.ControlType.ProgrammaticName)), controls $names"
        }
        Write-Output 'Escape restored focus to the seek slider from the menu and to the menu button from the ID editor'
        Test-PlaybackSpeed 'After canceling ID input' 1

        Pause-AtStart -Exact | Out-Null
        Test-SeekPicture 0 'yellow'
        [TrialDrop]::RightClick($app.Id, $x, $y)
        $panel = Wait-ForControl { Find-NamedElement $window 'プレーヤーメニュー' } 'paused menu'
        $outside = [int]($bounds.X + $bounds.Width/5)
        if ($panel.Current.BoundingRectangle.Contains($outside, $y)) { throw 'Expected a point outside menu' }
        [TrialDrop]::Pointer($app.Id, $outside, $y, $outside, $y)
        Wait-PlayerMenuClosed
        Test-SeekPicture 0 'yellow'
        [TrialWindow]::Compact($app.Id, $handle)
        $small = Wait-ForControl {
            $r = $window.Current.BoundingRectangle
            if ($r.Width -lt $bounds.Width -and $r.Height -lt $bounds.Height -and $r.Width -gt 0) { $r }
        } 'compact player'
        Test-PrimaryControls '再生'
        Send-PresetKey Apps
        Wait-PresetFocus '動画を開く'
        Send-PresetKey End
        Wait-PresetFocus '全画面'
        $item = (Find-NamedElement $window '全画面').Current.BoundingRectangle
        if (!$small.Contains($item) -or $item.Height -lt 10) { throw 'Last item not reachable' }
        Send-PresetKey Enter
        $screen = Wait-ForControl {
            $r = $window.Current.BoundingRectangle
            if ([TrialWindow]::CoversScreen($r.Width, $r.Height)) { $r }
        } 'full screen'
        Test-PrimaryControls '再生'
        Send-PresetKey Apps
        Wait-PresetFocus '動画を開く'
        $full = Find-NamedElement $window '全画面'
        if ($full.GetCurrentPattern([Windows.Automation.TogglePattern]::Pattern).Current.ToggleState -ne 'On') {
            throw 'Full-screen check mark missing'
        }
        Send-PresetKey Escape
        Wait-PlayerMenuClosed
        if (!$screen.Equals($window.Current.BoundingRectangle)) { throw 'Menu Escape also exited full screen' }
        Send-PresetKey Escape
        Wait-ForControl { if ($small.Equals($window.Current.BoundingRectangle)) { $true } } 'restored window' | Out-Null
        Send-PresetKey F11
        Wait-ForControl { if ($screen.Equals($window.Current.BoundingRectangle)) { $true } } 'F11 full screen' | Out-Null
        Send-PresetKey F11
        Wait-ForControl { if ($small.Equals($window.Current.BoundingRectangle)) { $true } } 'F11 restore' | Out-Null
        Test-PrimaryControls '再生'
        Write-Output "Outside click kept pause. Menu, Escape and F11 restored $small from $screen"
        if ((Get-PlayerRange '再生位置').Current.Value -ne 0 -or !$app.MainWindowTitle.Contains('一時停止')) {
            throw 'Menu or window transitions changed the paused position'
        }
        Send-LocalDrop $replacement
        Wait-ForSwitch $replacement
        Test-PlaybackSpeed 'Drop after full-screen restore' 1
        if (!$app.CloseMainWindow() -or !$app.WaitForExit(10000) -or $app.ExitCode -ne 0) { throw 'Menu player failed to exit' }
    } finally {
        $watch.Dispose()
        if (!$app.HasExited) { $app.Kill(); $app.WaitForExit(10000) | Out-Null }
        $app.Dispose()
    }
}

Test-PackagedMenu
