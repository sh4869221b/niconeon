# Dot-sourced by smoke.ps1 with the verified ZIP and the silent counter movie.
if ($env:GITHUB_ACTIONS -ne 'true' -or $env:RUNNER_ENVIRONMENT -ne 'github-hosted') {
    throw 'Use the Windows workflow for this packaged application test.'
}

function Set-CommentSize([int]$From, [string]$To, [switch]$Invalid) {
    Invoke-PlayerButton "文字サイズ $From"
    $field = Wait-ForControl { Find-NamedElement $window '標準文字サイズ' } 'font size input'
    $value = $field.GetCurrentPattern([Windows.Automation.ValuePattern]::Pattern)
    if ($value.Current.Value -cne "$From") { throw 'Wrong current size in editor' }
    if ($To -eq 'reset') {
        Invoke-PlayerButton '既定値に戻す（26）'
        $To = '26'
    } else {
        $value.SetValue($To)
        Wait-ForControl { if ($value.Current.Value -ceq $To) { $true } } 'typed size' | Out-Null
        Invoke-PlayerButton '適用'
        if ($Invalid) {
            Wait-ForControl { Find-NamedElement $window '範囲内の半角整数を入力してください。' } 'invalid size' | Out-Null
            Invoke-PlayerButton '閉じる'
            $To = "$From"
        }
    }
    Wait-ForControl { Find-NamedElement $window "文字サイズ $To" } "font size $To" | Out-Null
}

# The bottom quarter of the movie has no white pixels. Only the demo's
# bottom captions are white there. Exclude the padded control bar below.
function Get-CaptionBounds {
    $b = $window.Current.BoundingRectangle
    $play = (Find-NamedElement $window '再生').Current.BoundingRectangle
    $top = (Find-NamedElement $window '開く').Current.BoundingRectangle.Bottom
    $bottom = [int]($play.Top - $play.Width * 10/90)
    $w = [int]($b.Width * 0.9)
    $h = [int](($bottom - $top)/4)
    $image = [Drawing.Bitmap]::new($w, $h)
    $graphics = [Drawing.Graphics]::FromImage($image)
    try {
        $graphics.CopyFromScreen([int]($b.X + ($b.Width-$w)/2), $bottom-$h, 0, 0, $image.Size)
        $left = $w
        $first = $h
        $right = $last = -1
        for ($y = 0; $y -lt $h; $y++) {
            for ($x = 0; $x -lt $w; $x++) {
                $p = $image.GetPixel($x, $y)
                if ($p.R -le 200 -or $p.G -le 200 -or $p.B -le 200) { continue }
                if ($x -lt $left) { $left = $x }
                if ($x -gt $right) { $right = $x }
                if ($y -lt $first) { $first = $y }
                $last = $y
            }
        }
        if ($right -gt $left -and $last -gt $first) {
            return [pscustomobject]@{ Width=$right-$left+1; Height=$last-$first+1; Top=$bottom-$h+$first; Center=($left+$right-$w)/2 }
        }
    } finally {
        $graphics.Dispose()
        $image.Dispose()
    }
}

function Measure-Caption([int]$At, [int]$Size, $Reference, [double]$Ratio = 1, [switch]$Seek) {
    $position = Get-PlayerRange '再生位置'
    $kind = @{5='normal'; 10='big'; 15='small'}[$At]
    # Confirm the movie counter on each seek. Stay on that same paused
    # frame for edits: at size 39 a white scrolling cue can cover part of 05.
    if ($Seek) {
        $position.SetValue($At)
        Wait-ForControl { if ([Math]::Abs($position.Current.Value - $At) -le 0.02) { $true } } "seek to ${At}s" | Out-Null
    }
    # UIA SetValue focuses the seek slider. Its white keyboard hint sits
    # over the caption. Move focus to the checkbox without toggling it.
    $toggle = Wait-ForControl { Find-NamedElement $window '弾幕' } 'overlay checkbox'
    $toggle.SetFocus()
    Wait-ForControl { if ($toggle.Current.HasKeyboardFocus) { $true } } 'focus away from the slider' | Out-Null
    $sample = @{}
    try {
        $box = Wait-ForControl {
            $sample.Position = $position.Current.Value
            if (!$app.MainWindowTitle.Contains('一時停止') -or [Math]::Abs($sample.Position - $At) -gt 0.02) { return }
            $picture = $sample.Picture = Get-PictureSamples
            $caption = $sample.Caption = Get-CaptionBounds
            if (($Seek -and $picture.Counter -ne $At) -or $picture.White -lt 30 -or
                ($picture.Cyan -gt 0) -ne ($At -eq 5) -or ($picture.Yellow -gt 0) -ne ($At -eq 10)) { return }
            if (!$caption -or $caption.Width -lt 50 -or $caption.Height -lt 6 -or [Math]::Abs($caption.Center) -gt 12) { return }
            if ($Reference -and ([Math]::Abs($caption.Width/$Reference.Width - $Ratio) -gt 0.08 -or
                [Math]::Abs($caption.Height - $Reference.Height*$Ratio) -gt 4)) { return }
            $caption
        } "paused $kind caption at ${At}s size $Size, ratio $Ratio" 8
    } catch {
        Write-Host ("Last paused sample " + ($sample | ConvertTo-Json -Compress))
        throw
    }
    Write-Host ("PID {0} paused {1}s, size {2} {3}: {4}x{5} px, top={6}, offset from center={7}" -f
        $app.Id, $At, $Size, $kind, $box.Width, $box.Height, $box.Top, $box.Center)
    return $box
}

function Test-FontSession([scriptblock]$Exercise, [int]$ExitCode = 0) {
    $mode = 'font size'
    $app = Start-Process -FilePath $exe -ArgumentList ('--demo "{0}"' -f $clip) -WorkingDirectory $folder -PassThru
    $watch = [TrialPicker]::Watch($app)
    try {
        $handle = Wait-ForControl { if ($app.MainWindowHandle -ne 0) { $app.MainWindowHandle } } 'main window'
        $window = [Windows.Automation.AutomationElement]::FromHandle($handle)
        Wait-ForControl { Find-NamedElement $window '同期デモ（合成コメント・通信なし）' } 'offline demo' | Out-Null
        & $Exercise
        if (!$app.CloseMainWindow() -or !$app.WaitForExit(10000) -or $app.ExitCode -ne $ExitCode) {
            throw "Font test exit $($app.ExitCode), expected $ExitCode"
        }
        Write-Output "Font test PID $($app.Id) exited with $ExitCode"
    } finally {
        $watch.Dispose()
        if (!$app.HasExited) { $app.Kill(); $app.WaitForExit(10000) | Out-Null }
        $app.Dispose()
    }
}

$env:APPDATA = Join-Path $profileDir 'font size'
$env:LOCALAPPDATA = Join-Path $env:APPDATA 'Local'
New-Item -ItemType Directory -Path $env:LOCALAPPDATA, "$env:APPDATA/NiconeonMyGo" -Force | Out-Null
$path = Join-Path $env:APPDATA 'NiconeonMyGo/settings.json'
$legacy = '{"version":1,"volumePercent":37,"playbackRatePercent":100,"playbackRatePresetsPercent":[75,100,115,200]}'
[IO.File]::WriteAllText($path, $legacy)
$samples = @{}
Test-FontSession {
    Pause-AtStart -Exact | Out-Null
    Test-SeekPicture 0 'yellow'
    $samples.yellow = (Get-PictureSamples).Yellow
    $samples.normal = Measure-Caption 5 26 -Seek
    Set-CommentSize 26 '123' -Invalid
    Measure-Caption 5 26 $samples.normal | Out-Null
    if ([IO.File]::ReadAllText($path) -cne $legacy) { throw 'Invalid size changed the settings' }
    Set-CommentSize 26 '39'
    $samples.custom = Measure-Caption 5 39 $samples.normal 1.5
    if ($samples.custom.Top -ge $samples.normal.Top) { throw 'Larger bottom cue did not move up' }
    Measure-Caption 10 39 $samples.custom (38/26) -Seek | Out-Null
    Set-CommentSize 39 'reset'
    Measure-Caption 10 26 $samples.normal (38/26) | Out-Null
    Measure-Caption 15 26 $samples.normal (15/26) -Seek | Out-Null
    Set-CommentSize 26 '39'
    Measure-Caption 15 39 $samples.custom (15/26) | Out-Null
    Send-LocalDrop $replacement
    Wait-ForSwitch $replacement
    Wait-ForControl { Find-NamedElement $window '文字サイズ 39' } 'size after switch' | Out-Null
    Select-Speed '1.15×'
    Switch-Danmaku 'Off'
}
$saved = [IO.File]::ReadAllText($path) | ConvertFrom-Json
if ($saved.danmakuFontSize -ne 39 -or !$saved.danmakuHidden -or $saved.playbackRatePercent -ne 115 -or
    $saved.volumePercent -ne 37 -or ($saved.playbackRatePresetsPercent -join ',') -ne '75,100,115,200') { throw 'Lost a preference' }

Test-FontSession {
    Test-DanmakuState 'Off'
    $pos = Pause-AtStart -Exact
    $pos.SetValue(5)
    Test-SeekPicture 5 'hidden'
    Switch-Danmaku 'On'
    Measure-Caption 5 39 $samples.custom | Out-Null
    $pos.SetValue(0)
    Test-SeekPicture 0 'yellow'
    $large = (Get-PictureSamples).Yellow
    if ($large -le $samples.yellow) { throw 'Restored size did not enlarge the yellow cue' }
    Invoke-PlayerButton '再生'
    $before = Wait-ForControl { if ($pos.Current.Value -gt 0.2) { $pos.Current.Value } } 'resume'
    $timer = [Diagnostics.Stopwatch]::StartNew()
    Set-CommentSize 39 'reset'
    # The modal removes the player controls from the UIA tree. The old
    # slider pattern retains the value from before the editor opened.
    $pos = Get-PlayerRange '再生位置'
    $after = Wait-ForControl { if ($pos.Current.Value -gt $before + 0.5) { $pos.Current.Value } } 'playing reset' 4
    $elapsed = $timer.Elapsed.TotalSeconds
    if (!$app.MainWindowTitle.Contains('再生中') -or [Math]::Abs($after-$before-1.15*$elapsed) -gt 0.3) {
        throw 'Reset interrupted playback'
    }
    $reset = Wait-ForControl {
        if ($pos.Current.Value -ge 3) { throw 'Missed the playing yellow cue' }
        $picture = Get-PictureSamples
        if ([Math]::Abs($picture.Yellow - $samples.yellow) -le 4 -and !$picture.Cyan) { $picture }
    } 'original yellow cue during playback'
    Write-Output ('Playing reset 39 -> 26 at 1.15×, {0:F3}s -> {1:F3}s in {2:F3}s, yellow samples {3} -> {4} (default {5})' -f
        $before, $after, $elapsed, $large, $reset.Yellow, $samples.yellow)
    Test-PlaybackSpeed 'After font reset' 1.15 0.08
}
$original = [IO.File]::ReadAllText($path)
$saved = $original | ConvertFrom-Json
if ($null -ne $saved.danmakuFontSize -or $saved.danmakuHidden -or $saved.playbackRatePercent -ne 115 -or
    $saved.volumePercent -ne 37 -or ($saved.playbackRatePresetsPercent -join ',') -ne '75,100,115,200') { throw 'Bad font reset' }

$lock = [IO.File]::Open($path, 'Open', 'Read', 'Read')
try {
    Test-FontSession {
        Pause-AtStart -Exact | Out-Null
        Measure-Caption 5 26 $samples.normal -Seek | Out-Null
        Set-CommentSize 26 '39'
        Wait-ForControl { Find-NamedElement $window '設定を保存できませんでした。元の設定は変更していません。' } 'size save failure' | Out-Null
        # The save notice takes some of the video height.
        $session = Measure-Caption 5 39
        if ($session.Width -le $samples.normal.Width) { throw 'Failed save reverted the size' }
        Invoke-PlayerButton '再生'
        Test-PlaybackSpeed 'Session after denied font save' 1.15 0.08
    } -ExitCode 2
} finally { $lock.Dispose() }
if ([IO.File]::ReadAllText($path) -cne $original) { throw 'Failed font save changed the original' }
