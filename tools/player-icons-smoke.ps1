# Run only on the isolated runner with the source-verified, extracted ZIP.
param([switch]$CompareRelease)
. "$PSScriptRoot/smoke.ps1" -PrepareOnly
. "$PSScriptRoot/preset-smoke.ps1" -KeysOnly
. "$PSScriptRoot/player-display.ps1"

Add-Type @'
using System;
using System.Runtime.InteropServices;

public static class TrialAppIcon {
    [DllImport("user32.dll", EntryPoint="SendMessageTimeoutW")]
    public static extern IntPtr SendMessageTimeout(IntPtr hwnd, uint message, UIntPtr kind,
        IntPtr lParam, uint flags, uint timeout, out UIntPtr result);
}
'@

function Assert-NiconeonAppIcon([Drawing.Icon]$Icon, [string]$Source) {
    if (!$Icon) { throw "$Source has no icon" }
    $bitmap = $Icon.ToBitmap()
    try {
        $orange = 0
        $white = 0
        for ($y = 0; $y -lt $bitmap.Height; $y++) {
            for ($x = 0; $x -lt $bitmap.Width; $x++) {
                $p = $bitmap.GetPixel($x, $y)
                if ($p.A -gt 224 -and $p.R -gt 215 -and $p.G -gt 65 -and $p.G -lt 155 -and $p.B -lt 80) { $orange++ }
                if ($p.A -gt 224 -and $p.R -gt 225 -and $p.G -gt 225 -and $p.B -gt 225) { $white++ }
            }
        }
        if ($orange -lt $bitmap.Width*$bitmap.Height/4 -or $white -lt 4) { throw "$Source did not have the Niconeon artwork" }
    } finally {
        $bitmap.Dispose()
    }
}

function Test-AppIcons([string]$Path, [IntPtr]$Window) {
    $extracted = [Drawing.Icon]::ExtractAssociatedIcon($Path)
    try {
        Assert-NiconeonAppIcon $extracted 'Packaged EXE'
    } finally {
        if ($extracted) { $extracted.Dispose() }
    }
    # WM_GETICON: 0 = small (title bar), 1 = large (taskbar/Alt+Tab).
    foreach ($kind in 0,1) {
        $native = [UIntPtr]::Zero
        if ([TrialAppIcon]::SendMessageTimeout($Window, 0x007F, [UIntPtr]::new([uint32]$kind),
                [IntPtr]::Zero, 2, 5000, [ref]$native) -eq [IntPtr]::Zero -or $native -eq [UIntPtr]::Zero) {
            throw "Player did not expose window icon $kind"
        }
        # Windows owns this HICON; Icon.FromHandle does not take ownership.
        $icon = [Drawing.Icon]::FromHandle([IntPtr]::new([long]$native.ToUInt64()))
        try { Assert-NiconeonAppIcon $icon "Player window ($kind)" } finally { $icon.Dispose() }
    }
    Write-Host 'Verified EXE artwork and both live Windows icon sizes'
}

# Only synthetic files should appear in either version's panel.
$demoDir = New-Item -ItemType Directory -Path (Join-Path $env:RUNNER_TEMP '合成映像')
foreach ($movie in '動作確認 01.mp4','動作確認 02.mp4','動作確認 03.mp4') {
    Copy-Item -LiteralPath $clip -Destination (Join-Path $demoDir.FullName $movie)
}
$demo = Join-Path $demoDir.FullName '動作確認 01.mp4'
$tooltip = [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::ControlTypeProperty,
    [Windows.Automation.ControlType]::ToolTip)
$captures = New-Item -ItemType Directory -Path 'dist/player-controls' -Force
if ($CompareRelease) {
    $old = Join-Path $folder 'baseline'
    $url = 'https://github.com/sh4869221b/niconeon-mygo/releases/download/v0.1.11/NiconeonMyGo-0.1.11-win-x64.zip'
    Invoke-WebRequest -Uri $url -OutFile "$old.zip"
    if ((Get-FileHash "$old.zip").Hash -ne '1b569e5cbeb99ce5a71c3a1552a530e6b434c6406f238786d2483c7530fedc39') {
        throw 'Unexpected v0.1.11 package'
    }
    Expand-Archive -LiteralPath "$old.zip" -DestinationPath $old
}

function Get-PlayerControl([string]$Name) {
    Wait-ForControl { Find-NamedElement $window $Name } $Name 5
}

function Click-PlayerControl([string]$Name, [double]$At = 0.5) {
    $r = (Get-PlayerControl $Name).Current.BoundingRectangle
    $x = $r.X + $r.Width*$At
    $y = $r.Y + $r.Height/2
    [TrialDrop]::Pointer($app.Id, $x, $y, $x, $y)
}

function Save-PlayerView([string]$Layout) {
    if ($window.Current.ProcessId -ne $app.Id -or [TrialPlayerWindow]::GetForegroundWindow() -ne $handle) {
        throw 'Expected active demo window'
    }
    $r = [PlayerDisplay]::Client($handle, $app.Id)
    $image = [Drawing.Bitmap]::new($r.Width, $r.Height)
    $graphics = [Drawing.Graphics]::FromImage($image)
    try {
        $graphics.CopyFromScreen($r.X, $r.Y, 0, 0, $image.Size)
        $image.Save((Join-Path $captures.FullName "$mode-$dpi-$Layout.png"), [Drawing.Imaging.ImageFormat]::Png)
    } finally {
        $graphics.Dispose()
        $image.Dispose()
    }
}

function Resize-PlayerView([int]$Width, [int]$Height) {
    [TrialWindow]::Resize($app.Id, $handle, 24, 24, $Width*$scale, $Height*$scale)
    Wait-ForControl {
        $bounds = $window.Current.BoundingRectangle
        $menu = (Find-NamedElement $window 'メニュー').Current.BoundingRectangle
        if ($bounds.Width -eq $Width*$scale -and $menu -and $bounds.Contains($menu) -and
            $bounds.Right - $menu.Right -lt 32*$scale) { $true }
    } "resized $Width x $Height" 5 | Out-Null
}

function Test-PlayerView([string]$Layout, [switch]$Split, [switch]$Full) {
    $fullAction = if ($Full) { '全画面を終了' } else { '全画面にする' }
    Get-PlayerControl '再生' | Out-Null
    Wait-PresetValue '再生速度' '2×' | Out-Null
    Get-PlayerControl '0:00 / 0:16' | Out-Null
    $bounds = $window.Current.BoundingRectangle
    $panel = Find-NamedElement $window 'ファイル一覧'
    if ([bool]$panel -ne [bool]$Split -or [TrialWindow]::CoversScreen($bounds.Width, $bounds.Height) -ne [bool]$Full) {
        throw "Wrong window or file panel in $Layout"
    }
    $left = if ($Split) { $panel.Current.BoundingRectangle.Right } else { $bounds.Left }
    $names = '開く','弾幕','メニュー','再生','再生位置','0:00 / 0:16','再生速度','消音','音量'
    if (!$Baseline) { $names += '先頭へ戻る','5秒戻る','5秒進む',$fullAction }
    $keys = @{ '開く'='Ctrl+O'; 'メニュー'='Shift+F10'; '再生'='Space'; '消音'='M'; $fullAction='F11' }
    $rects = @{}
    foreach ($name in $names) {
        $item = (Get-PlayerControl $name).Current
        $r = $item.BoundingRectangle
        if (!$bounds.Contains($r) -or $r.Left -lt $left -or $r.Width -lt 30*$scale -or $r.Height -lt 12*$scale -or
            $item.IsOffscreen -or !$item.IsEnabled) { throw "Clipped $name at $r" }
        if (!$Baseline -and $name -ne '0:00 / 0:16') {
            if (!$item.IsKeyboardFocusable -or ($name -ne '再生位置' -and !$item.HelpText.Contains($name))) {
                throw "Missing focus or help for $name ($($item.HelpText))"
            }
            if ($keys[$name] -and $item.AcceleratorKey -ne $keys[$name]) {
                throw "Wrong shortcut for $name ($($item.AcceleratorKey))"
            }
        }
        foreach ($other in $rects.Keys) {
            if ($r.IntersectsWith($rects[$other])) { throw "$name overlaps $other" }
        }
        $rects[$name] = $r
    }
    foreach ($other in 'コメント一覧・NGユーザー','設定') {
        if (Find-NamedElement $window $other) { throw "$other permanently visible" }
    }
    $seek = $rects['再生位置']
    $width = $rects['再生'].Width + $rects['消音'].Width
    if (!$Baseline) { $width += $rects[$fullAction].Width }
    if (!$Baseline -and ($width -gt 120*$scale -or $seek.Width -lt 90*$scale)) { throw 'Buttons or seek width' }
    if ((Get-PlayerRange '再生位置').Current.Value -ne 0 -or (Get-PlayerRange '音量').Current.Value -ne 50) {
        throw 'Expected paused demo at 0s and 50% volume'
    }
    # Use the same neutral pointer position in both packages. A keyboard
    # tooltip over a wrapped row can otherwise cover another button.
    Click-PlayerControl '同期デモ（合成コメント・通信なし）'
    Wait-ForControl {
        if (!$window.FindFirst([Windows.Automation.TreeScope]::Descendants, $tooltip)) { $true }
    } 'unobstructed player' 5 | Out-Null
    Start-Sleep -Milliseconds 250
    Write-Host "$mode $dpi DPI $Layout $bounds, buttons $width px, seek $seek, clock $($rects['0:00 / 0:16']), 2x"
    Save-PlayerView $Layout
}

function Test-PlayerHint([string]$Name) {
    $help = (Get-PlayerControl $Name).Current.HelpText
    $top = (Get-PlayerControl '再生').Current.BoundingRectangle.Top
    $rect = Wait-ForControl {
        $tip = $window.FindFirst([Windows.Automation.TreeScope]::Descendants, $tooltip)
        if ($tip -and $tip.Current.Name -eq $help) { $tip.Current.BoundingRectangle }
    } "keyboard tooltip $help" 5
    if (!$window.Current.BoundingRectangle.Contains($rect) -or $rect.Bottom -gt $top) {
        throw "Tooltip for $Name at $rect clipped or covering playback controls at $top"
    }
}

# The sync demo has three recorded comments between 4 and 5 seconds.
# Stay in the same wrapped layout from hover through the decoded frame.
function Test-WrappedDensity {
    $slider = Get-PlayerControl '再生位置'
    $r = $slider.Current.BoundingRectangle
    $thumb = (Get-PlayerControl '音量').Current.BoundingRectangle.Height
    if ($r.Height -le $thumb -or (Get-PlayerControl '再生速度').Current.BoundingRectangle.Top -lt $r.Bottom) {
        throw 'Expected density track above wrapped speed selector'
    }
    $position = Get-PlayerRange '再生位置'
    $x = [int]($r.Left + $thumb/2 + ($r.Width - $thumb)*4.5/16)
    $y = [int]($r.Bottom - 3*$scale)
    $hint = '0:04～0:05　コメント 3 件（読み込み分）'
    [TrialDrop]::Move($app.Id, $x, $y)
    $tip = Wait-ForControl {
        $item = $window.FindFirst([Windows.Automation.TreeScope]::Descendants, $tooltip)
        if ($item -and $item.Current.Name -eq $hint -and $slider.Current.HelpText.StartsWith($hint)) {
            $item.Current.BoundingRectangle
        }
    } "visible density hint $hint" 5
    if (!$window.Current.BoundingRectangle.Contains($tip) -or $tip.Bottom -gt $r.Top -or
        $position.Current.Value -ne 0 -or !$app.MainWindowTitle.Contains('一時停止')) { throw 'Obscured seek or hover moved media' }
    Save-PlayerView 'split-density'
    [TrialDrop]::Pointer($app.Id, $x, $y, $x, $y)
    Wait-PresetFocus '再生位置'
    # Off the slider the same interval must now come from playback time.
    [TrialDrop]::Move($app.Id, $r.Left, $r.Top - 40*$scale)
    $clicked = Wait-ForControl {
        $at = $position.Current.Value
        if ([Math]::Abs($at-4.5) -gt 0.15 -or !$app.MainWindowTitle.Contains('一時停止') -or
            !$slider.Current.BoundingRectangle.Equals($r) -or !$slider.Current.HelpText.StartsWith($hint) -or
            !(Find-NamedElement $window '0:04 / 0:16')) { return }
        $frame = Get-PictureSamples -Split
        if ($frame.Cyan -ge 5 -and $frame.Yellow -eq 0) { $at }
    } 'same density interval, paused clock and cyan cue' 5
    Save-PlayerView 'split-density-seek'
    Write-Host "$dpi DPI wrapped seek $r, tooltip $tip $hint, paused click at $clicked s, cyan cue visible"
    Send-PresetKey Home
    Wait-ForControl { if ($position.Current.Value -eq 0) { $true } } 'Home after density click' 5 | Out-Null
}

function Test-IconInput([string]$Layout) {
    if ($Layout -in 'normal','full') {
        foreach ($speed in '1.5×','2×') {
            Click-PlayerControl '再生速度'
            Click-PlayerControl $speed
            Wait-PresetValue '再生速度' $speed | Out-Null
            if (!$app.MainWindowTitle.Contains('一時停止')) { throw 'Speed change resumed the movie' }
        }
    }
    $position = Get-PlayerRange '再生位置'
    foreach ($step in @(@('5秒進む',5),@('5秒進む',10),@('5秒戻る',5),@('先頭へ戻る',0),@('5秒戻る',0))) {
        Click-PlayerControl $step[0]
        Wait-ForControl {
            if ($position.Current.Value -eq $step[1] -and $app.MainWindowTitle.Contains('一時停止')) { $true }
        } "paused $($step[0]) to $($step[1])" 5 | Out-Null
    }
    Wait-PresetValue '再生速度' '2×' | Out-Null
    Write-Host "$Layout paused seek buttons and selected rate verified"
    Click-PlayerControl 'メニュー'
    Get-PlayerControl 'プレーヤーメニュー' | Out-Null
    Send-PresetKey Escape
    Wait-PlayerMenuClosed
    Wait-PresetFocus 'メニュー'
    Click-PlayerControl '再生'
    Wait-ForControl {
        if ((Find-NamedElement $window '一時停止').Current.HelpText -eq '一時停止（Space）' -and
            (Get-PlayerRange '再生位置').Current.Value -gt 0) { $true }
    } 'playing with pause action' 4 | Out-Null
    Click-PlayerControl '消音'
    Wait-PresetFocus '消音解除'
    if ((Get-PlayerControl '消音解除').Current.HelpText -ne '消音解除（M）') { throw 'Stale mute help' }
    Click-PlayerControl '弾幕'
    Wait-ForControl { if ((Get-DanmakuToggle).Current.ToggleState -eq 'Off') { $true } } 'comments off' 5 | Out-Null
    if ((Get-PlayerControl '弾幕').Current.HelpText -ne '弾幕を表示する') { throw 'Stale danmaku help' }
    if ($Layout -eq 'normal') { Save-PlayerView 'playing-muted' }
    Send-PresetKey Space
    Wait-ForControl { if ((Get-DanmakuToggle).Current.ToggleState -eq 'On') { $true } } 'comments on' 5 | Out-Null
    Click-PlayerControl '一時停止'
    Wait-PresetFocus '再生'
    Click-PlayerControl '消音解除'
    Click-PlayerControl '音量' 0.3
    $volume = Get-PlayerRange '音量'
    Wait-ForControl {
        if ($volume.Current.Value -lt 40 -and $volume.Current.Value -gt 0) { $true }
    } 'low volume' 5 | Out-Null
    if ($Layout -eq 'normal') {
        Save-PlayerView 'volume-low'
        Click-PlayerControl '音量' 0.02
        Wait-ForControl { if ($volume.Current.Value -eq 0) { $true } } 'zero volume' 5 | Out-Null
        Get-PlayerControl '消音' | Out-Null
        Save-PlayerView 'volume-zero'
    }
    Click-PlayerControl '音量'
    Wait-ForControl {
        if ($volume.Current.Value -eq 50) { return $true }
        $volume.SetValue(50)
    } 'volume back to 50%' 5 | Out-Null
    Click-PlayerControl '再生位置'
    Wait-PresetFocus '再生位置'
    $position = Get-PlayerRange '再生位置'
    Wait-ForControl { if ([Math]::Abs($position.Current.Value - 8) -lt 0.2) { $true } } 'seek midpoint' 5 | Out-Null
    Send-PresetKey Home
    Wait-ForControl { if ($position.Current.Value -eq 0) { $true } } 'Home' 5 | Out-Null
    foreach ($name in '先頭へ戻る','5秒戻る','5秒進む','再生速度','消音','音量') {
        Send-PresetKey Tab
        Wait-PresetFocus $name
        if ($Layout -eq 'split') {
            Test-PlayerHint $name
            if ($name -eq '再生速度') { Save-PlayerView 'split-focus' }
        }
        if ($name -eq '消音') {
            Send-PresetKey Space
            Wait-PresetFocus '消音解除'
            Send-PresetKey Enter
            Wait-PresetFocus '消音'
        }
    }
    Send-PresetKey M
    Get-PlayerControl '消音解除' | Out-Null
    Send-PresetKey M
    Get-PlayerControl '消音' | Out-Null
    if ($position.Current.Value -ne 0 -or !$app.MainWindowTitle.Contains('一時停止')) { throw 'Key leaked to player' }
    Send-PresetKey Tab
    $action = if ($Layout -eq 'full') { '全画面を終了' } else { '全画面にする' }
    Wait-PresetFocus $action
    Test-PlayerHint $action
    Write-Host "$Layout mouse, Space, Enter, M, Home and Tab to $action passed"
}

function Test-PlayerWindows {
    foreach ($name in '設定','コメント一覧') {
        $bounds = $window.Current.BoundingRectangle
        [TrialDrop]::RightClick($app.Id, $bounds.X+$bounds.Width*0.65, $bounds.Y+$bounds.Height/2)
        $command = if ($name -eq '設定') { $name } else { 'コメント一覧・NGユーザー' }
        Click-PlayerControl $command
        Wait-PlayerMenuClosed
        $child = Wait-PlayerWindow $name
        Write-Host "Right-click $name in separate window $child, owner $handle"
        [PresetKeys]::Press($app.Id, $child, 'Escape')
        Wait-PlayerWindowClosed $name
    }
}

function Test-PlayerPackage([string]$Path, [string]$Mode, [switch]$Baseline) {
    $env:APPDATA = $env:LOCALAPPDATA = Join-Path $folder "$mode-$dpi"
    New-Item -ItemType Directory -Path $env:APPDATA | Out-Null
    $app = Start-Process -FilePath $Path -WorkingDirectory $folder -ArgumentList ('--demo "{0}"' -f $demo) -PassThru
    $watch = [TrialPicker]::Watch($app)
    try {
        $handle = Wait-ForControl { if ($app.MainWindowHandle -ne 0) { $app.MainWindowHandle } } 'demo player'
        if (!$Baseline) { Test-AppIcons (Resolve-Path -LiteralPath $Path).Path $handle }
        $window = [Windows.Automation.AutomationElement]::FromHandle($handle)
        $actual = [PlayerDisplay]::GetDpiForWindow($handle)
        if ($actual -ne $dpi) { throw "Expected $dpi DPI, window got $actual" }
        Pause-AtStart -Exact | Out-Null
        Resize-PlayerView 940 560
        Select-Speed '2×'
        Test-PlayerView 'normal'
        if (!$Baseline) {
            Test-IconInput 'normal'
            Save-PlayerView 'focus'
            Test-PlayerWindows
        }
        Resize-PlayerView 640 400
        Test-PlayerView 'narrow'
        if (!$Baseline) { Test-IconInput 'narrow' }
        Invoke-PlayerMenuItem 'ファイルパネル'
        Get-PlayerControl 'ファイル 動作確認 02.mp4' | Out-Null
        Test-PlayerView 'split' -Split
        if (!$Baseline) {
            Test-WrappedDensity
            Test-IconInput 'split'
            Click-PlayerControl '全画面にする'
            Wait-PresetFocus '全画面を終了'
        } else { Send-PresetKey F11 }
        Wait-ForControl {
            $r = $window.Current.BoundingRectangle
            if ([TrialWindow]::CoversScreen($r.Width, $r.Height) -and !(Find-NamedElement $window 'ファイル一覧')) { $true }
        } 'full screen without panel' 5 | Out-Null
        Test-PlayerView 'full' -Full
        if (!$Baseline) {
            Test-IconInput 'full'
            Send-PresetKey Enter
            Wait-PresetFocus '全画面にする'
            Get-PlayerControl 'ファイル一覧' | Out-Null
            Send-PresetKey Space
            Wait-PresetFocus '全画面を終了'
            Send-PresetKey F11
            Wait-PresetFocus '全画面にする'
            Send-PresetKey F11
            Wait-PresetFocus '全画面を終了'
            Click-PlayerControl '全画面を終了'
            Get-PlayerControl 'ファイル一覧' | Out-Null
            Test-PlayerView 'restored' -Split
            $next = Join-Path $demoDir.FullName '動作確認 02.mp4'
            Click-PlayerControl '開く'
            Submit-LocalSample $next
            Wait-ForSwitch $next
            Wait-PresetValue '再生速度' '2×' | Out-Null
            Write-Host "$dpi DPI focus across fullscreen and file selection through the folder icon passed"
        }
        if (!$app.CloseMainWindow() -or !$app.WaitForExit(10000) -or $app.ExitCode -ne 0) { throw "Bad exit for $Mode" }
    } finally {
        $watch.Dispose()
        if (!$app.HasExited) { $app.Kill(); $app.WaitForExit(10000) | Out-Null }
        $app.Dispose()
    }
}

Test-DisplayScales {
    param($dpi)
    $scale = $dpi/96.0
    if ($CompareRelease) { Test-PlayerPackage "$old/NiconeonMyGo.exe" 'v0.1.11' -Baseline }
    Test-PlayerPackage $exe 'icons'
}
