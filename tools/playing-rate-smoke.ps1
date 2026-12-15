# Read the actual 60 fps fixture from the maximized player's right pane.
# Neither the media clock nor the requested rate participates in decoding.
function Read-PlayingMarker($Image) {
    # The first lit cyan block starts at x=80 in the 480x270 source.
    # Locate it relative to the center to allow for letterboxing and DPI.
    $left = -1
    for ($y = [int]($Image.Height * 0.56); $y -lt $Image.Height * 0.85; $y += 2) {
        for ($x = 0; $x -lt $Image.Width/2; $x += 6) {
            $p = $Image.GetPixel($x, $y)
            if ($p.R -lt 150 -and $p.G -gt 160 -and $p.B -gt 160) {
                $left = $x
                while ($left -gt 0 -and $Image.GetPixel($left - 1, $y).G -gt 150) { $left-- }
                break
            }
        }
        if ($left -ge 0) { break }
    }
    if ($left -lt 0) { throw "No lit seconds block in $($Image.Size)" }
    $scale = ($Image.Width / 2 - $left) / 160
    $seconds = -1
    for ($i = 0; $i -lt 16; $i++) {
        $p = $Image.GetPixel([int]($left + (8 + 20*$i)*$scale), $y)
        if ($p.R -lt 150 -and $p.G -gt 160 -and $p.B -gt 160) { $seconds = $i }
    }
    # The gold marker moves six source pixels per frame, from x=60 to
    # x=414. Its center is 16 pixels below the cyan block centers.
    for ($i = 0; $i -lt 60; $i++) {
        $p = $Image.GetPixel([int]($left + (6*$i - 17)*$scale), [int]($y + 17*$scale))
        if ($seconds -ge 0 -and $p.R -gt 205 -and $p.G -gt 150 -and $p.B -lt 145) {
            return $seconds + $i/60
        }
    }
    throw "No frame marker at seconds=$seconds in $($Image.Size), block=($left,$y), scale=$scale"
}

function Get-PlayingSample {
    # Timestamp each observation in its own interval. In particular, the
    # time taken by a UIA read must not be charged to just the movie.
    $before = $timer.Elapsed.TotalSeconds
    $media = $position.Current.Value
    $middle = $timer.Elapsed.TotalSeconds
    $graphics.CopyFromScreen($open.Left, $open.Bottom, 0, 0, $image.Size)
    $after = $timer.Elapsed.TotalSeconds
    $marker = Read-PlayingMarker $image
    Write-Host ('clock={0:F3}s at {1:F3}s, marker={2:F3}s at {3:F3}s, read spans={4:F1}/{5:F1} ms' -f
        $media, (($before+$middle)/2), $marker, (($middle+$after)/2), (1000*($middle-$before)), (1000*($after-$middle)))
    return @{Media=$media; ClockTime=($before+$middle)/2; Marker=$marker; PictureTime=($middle+$after)/2}
}

function Test-PlayingRateChange {
    # Same running file, same UIA objects. No pause, seek or reopen.
    $app.Refresh()
    $title = $app.MainWindowTitle
    $position = Get-PlayerRange '再生位置'
    $selector = (Find-NamedElement $window '再生速度').GetCurrentPattern([Windows.Automation.ValuePattern]::Pattern)
    $open = (Find-NamedElement $window '開く').Current.BoundingRectangle
    $right = (Find-NamedElement $window 'メニュー').Current.BoundingRectangle.Right
    $bottom = (Find-NamedElement $window '再生位置').Current.BoundingRectangle.Top
    $image = [Drawing.Bitmap]::new([int]($right - $open.Left), [int]($bottom - $open.Bottom))
    $graphics = [Drawing.Graphics]::FromImage($image)
    $timer = [Diagnostics.Stopwatch]::StartNew()
    try {
        Write-Output "Live rate change on one playing file, HWND $handle, $title"
        foreach ($rate in 2, 1.5) {
            $label = $rate.ToString([CultureInfo]::InvariantCulture) + '×'
            if ($rate -eq 1.5) { Select-Speed $label }
            $initial = $position.Current.Value
            Wait-ForControl {
                if ($app.MainWindowTitle -ceq $title -and $title.Contains('再生中') -and
                    $selector.Current.Value -ceq $label -and $position.Current.Value -gt $initial + 0.2) { $true }
            } "advancing at selected $label" 3 | Out-Null
            $start = Get-PlayingSample
            Start-Sleep -Milliseconds 1200
            $end = Get-PlayingSample
            $clockRate = ($end.Media - $start.Media) / ($end.ClockTime - $start.ClockTime)
            $pictureRate = ($end.Marker - $start.Marker) / ($end.PictureTime - $start.PictureTime)
            Write-Output ('Same playing file, selected {0}, measured {1:F3}×, rendered {2:F3}×' -f $label, $clockRate, $pictureRate)
            $app.Refresh()
            if ($app.MainWindowTitle -cne $title -or $selector.Current.Value -cne $label -or
                [Math]::Abs($clockRate - $rate) -gt 0.2 -or [Math]::Abs($pictureRate - $rate) -gt 0.2) {
                throw "Wrong media or picture speed on the same playing file at $label"
            }
        }
    } finally {
        $graphics.Dispose()
        $image.Dispose()
    }
}
