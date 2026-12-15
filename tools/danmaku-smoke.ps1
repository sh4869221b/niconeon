# Dot-sourced by comment-cache-smoke.ps1 for testdata/danmaku.json.
# Only the overlay has these five fills in the silent counter movie.
function Get-DanmakuBoxes([switch]$Crossing) {
    # Keep the slider's keyboard hint off the bottom captions.
    $toggle = Find-NamedElement $window '弾幕'
    $toggle.SetFocus()
    Wait-ForControl { if ($toggle.Current.HasKeyboardFocus) { $true } } 'overlay focus' | Out-Null
    $bounds = $window.Current.BoundingRectangle
    $top = (Find-NamedElement $window '開く').Current.BoundingRectangle.Bottom
    $bottom = (Find-NamedElement $window '再生位置').Current.BoundingRectangle.Top
    $w = [int]($bounds.Width * 0.9)
    $h = [int]($bottom - $top)
    $image = [Drawing.Bitmap]::new($w, $h)
    $graphics = [Drawing.Graphics]::FromImage($image)
    try {
        $graphics.CopyFromScreen([int]($bounds.X + ($bounds.Width-$w)/2), [int]$top, 0, 0, $image.Size)
        $boxes = @{}
        for ($y = 0; $y -lt $h; $y++) {
            $last = ''
            $run = 0
            for ($x = 0; $x -lt $w; $x++) {
                $p = $image.GetPixel($x, $y)
                if ($p.R -gt 210 -and $p.G -gt 210 -and $p.B -lt 40) { $color = 'yellow' }
                elseif ($p.R -gt 210 -and $p.G -lt 40 -and $p.B -lt 40) { $color = 'red' }
                elseif ($p.R -lt 40 -and $p.G -gt 210 -and $p.B -lt 40) { $color = 'green' }
                elseif ($p.R -gt 210 -and $p.G -lt 40 -and $p.B -gt 210) { $color = 'magenta' }
                elseif ($p.R -ge 35 -and $p.R -le 65 -and $p.G -ge 130 -and $p.G -le 170 -and $p.B -gt 220) { $color = 'marineblue' }
                else { $run = 0; continue }
                # ClearType can leave a red edge on the magenta label.
                # Measure horizontal runs of fill, never isolated subpixels.
                if ($color -ne $last) { $run = 0; $last = $color }
                $run++
                if ($run -lt 3) { continue }
                $fill = [Drawing.Rectangle]::new($x-2, $y, 3, 1)
                if ($boxes.ContainsKey($color)) { $fill = [Drawing.Rectangle]::Union($boxes[$color], $fill) }
                $boxes[$color] = $fill
            }
        }
        foreach ($name in $boxes.Keys) { Write-Host "$($position.Current.Value)s $name $($boxes[$name])" }
        foreach ($name in 'yellow','red','green','marineblue','magenta') {
            $box = $boxes[$name]
            if (!$box -or $box.Width -lt 20 -or $box.Height -lt 6) { throw "Missing $name caption" }
            if ($name -ne 'magenta' -and [Math]::Abs($box.X + $box.Width/2 - $w/2) -gt 10) {
                throw "Fixed $name caption not centered"
            }
        }
        # All five labels share the word TEST. The yellow one adds a second line.
        if ($boxes.yellow.Top -gt $h/6 -or $boxes.yellow.Bottom -ge $boxes.red.Top -or
            $boxes.green.Bottom -lt $h*5/6 -or $boxes.marineblue.Bottom -ge $boxes.green.Top -or
            $boxes.magenta.Top -le $boxes.red.Bottom -or $boxes.magenta.Bottom -ge $boxes.marineblue.Top) {
            throw 'Wrong fixed order or vertical overlap with moving text'
        }
        if ($Crossing) {
            if ($boxes.magenta.Left -ge $boxes.yellow.Right -or $boxes.magenta.Right -le $boxes.yellow.Left) {
                throw 'Did not capture the moving text crossing the fixed text'
            }
        } elseif ($boxes.magenta.Left -le $boxes.yellow.Right) {
            throw 'Wrong scrolling position at 5s'
        }
        foreach ($name in 'green','red','yellow','marineblue') {
            $size = if ($name -in 'green','red') { 15 } else { 38 }
            if ([Math]::Abs($boxes[$name].Width / $boxes.magenta.Width - $size/26) -gt 0.12) {
                throw "Unexpected $name font size"
            }
        }
        if ($boxes.yellow.Height -lt 2 * $boxes.marineblue.Height) { throw 'Missing second line' }
        return $boxes
    } finally {
        $graphics.Dispose()
        $image.Dispose()
    }
}

$position.SetValue(5)
Test-SeekPicture 5 'yellow'
$first = Get-DanmakuBoxes
$position.SetValue(10)
Test-SeekPicture 10 'cyan'
$position.SetValue(5)
Test-SeekPicture 5 'yellow'
$again = Get-DanmakuBoxes
foreach ($name in $first.Keys) {
    if (!$first[$name].Equals($again[$name])) { throw "Different $name bounds after backward seek" }
}
$position.SetValue(0)
Test-SeekPicture 0 'hidden'

# Run from zero through the crossing. The fixed labels must not move,
# and the scrolling label must keep the same measured band throughout.
Invoke-PlayerButton '再生'
if ($Mode -eq 'danmaku-2x') { Test-PlaybackSpeed 'Danmaku crossing' 2 }
Wait-ForControl { if ($position.Current.Value -ge 5.75) { $true } } 'moving caption near center' | Out-Null
Invoke-PlayerButton '一時停止'
Wait-ForControl { if ($app.MainWindowTitle.Contains('一時停止')) { $true } } 'paused crossing' | Out-Null
$crossing = Get-DanmakuBoxes -Crossing
foreach ($name in 'yellow','red','green','marineblue') {
    if (!$first[$name].Equals($crossing[$name])) { throw "Fixed $name moved during playback" }
}
if ([Math]::Abs($first.magenta.Top - $crossing.magenta.Top) -gt 1) { throw 'Moving caption jumped vertically' }
Wait-ForControl {
    if ($position.Current.Value -eq 0) { return $true }
    $position.SetValue(0)
} 'rewind after crossing' | Out-Null
Test-SeekPicture 0 'hidden'
