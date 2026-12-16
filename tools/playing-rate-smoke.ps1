# Read the actual 60 fps fixture from the maximized player's right pane.
# Neither the media clock nor the requested rate participates in decoding.
function Read-PlayingMarker($Image) {
    # The first lit cyan block starts at x=80 in the 480x270 source.
    # Locate it relative to the center to allow for letterboxing and DPI.
    $found = $false
    for ($y = [int]($Image.Height * 0.56); $y -lt $Image.Height * 0.85; $y += 2) {
        for ($x = 0; $x -lt $Image.Width/2; $x += 6) {
            $p = $Image.GetPixel($x, $y)
            # Scaling blends the white digits into a dark background.
            # They can meet all three channel limits, but lack cyan's contrast.
            if ($p.G - $p.R -gt 70 -and $p.G -gt 175 -and $p.B -gt 175) {
                $found = $true
                break
            }
        }
        if ($found) { break }
    }
    if (!$found) { throw "No lit seconds block in $($Image.Size)" }
    # An interpolated edge can cross the threshold at a later block
    # first. Find the leftmost block again on a line inside the strip.
    $inside = $y + 2
    $left = 0
    while ($left -lt $Image.Width/2 -and $Image.GetPixel($left, $inside).G -lt 160) { $left++ }
    $scale = ($Image.Width / 2 - $left) / 160
    if ($scale -lt 1) { throw "Missing seconds strip at ($left,$y) in $($Image.Size)" }
    $seconds = -1
    for ($i = 0; $i -lt 16; $i++) {
        $p = $Image.GetPixel([int]($left + (8 + 20*$i)*$scale), $inside)
        if ($p.R -lt 150 -and $p.G -gt 160 -and $p.B -gt 160) { $seconds = $i }
    }
    # The gold marker moves six source pixels per frame, from x=60 to
    # x=414. Its center (y=212) is 18 pixels below the strip's top.
    for ($i = 0; $i -lt 60; $i++) {
        $p = $Image.GetPixel([int]($left + (6*$i - 17)*$scale), [int]($y + 18*$scale))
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
    try { $marker = Read-PlayingMarker $image } catch {
        Write-Host "Marker read failed, media $media s, capture from $middle to $after s"
        throw
    }
    Write-Host ('clock={0:F3}s at {1:F3}s, marker={2:F3}s at {3:F3}s, read spans={4:F1}/{5:F1} ms' -f
        $media, (($before+$middle)/2), $marker, (($middle+$after)/2), (1000*($middle-$before)), (1000*($after-$middle)))
    return @{Media=$media; ClockTime=($before+$middle)/2; Marker=$marker; PictureTime=($middle+$after)/2}
}

# Media Foundation may hold a picture across several clock updates.
# A snapshot in the middle of that hold cannot date the picture. Take
# the first change we see, never selecting by clock, speed or closeness
# to the requested value. Log even the repeated pictures and bound the wait.
function Get-AdvancingFrame {
    $first = Get-PlayingSample
    do {
        Start-Sleep -Milliseconds 20
        $next = Get-PlayingSample
        if ($next.Marker -lt $first.Marker -or $next.Media -lt $first.Media) {
            throw 'Media clock or frame went backwards'
        }
        $wait = $next.PictureTime - $first.PictureTime
        if ($wait -gt 1) { throw "No new picture within a second, held $($first.Marker) s for $wait s" }
    } while ($next.Marker -eq $first.Marker)
    Write-Host ('New picture at {0:F3}s after {1:F0} ms, clock {2:F3}s at {3:F3}s, marker {4:F3}s' -f
        $next.PictureTime, ($wait*1000), $next.Media, $next.ClockTime, $next.Marker)
    return $next
}

function Measure-RunningFile($Previous) {
    $start = Get-AdvancingFrame
    if ($Previous -and ($start.Media -le $Previous.Media -or $start.Marker -le $Previous.Marker)) {
        throw 'Media clock or picture stopped or restarted on the live rate change'
    }
    $end = $start
    foreach ($interval in 1,2) {
        $delay = $start.ClockTime + 1.2*$interval - $timer.Elapsed.TotalSeconds
        if ($delay -gt 0) { Start-Sleep -Milliseconds (1000*$delay) }
        $sample = Get-AdvancingFrame
        if ($sample.Media -le $end.Media -or $sample.Marker -le $end.Marker) {
            throw 'Media clock or picture did not advance'
        }
        $end = $sample
    }
    return @{
        End = $end
        ClockRate = ($end.Media - $start.Media) / ($end.ClockTime - $start.ClockTime)
        PictureRate = ($end.Marker - $start.Marker) / ($end.PictureTime - $start.PictureTime)
    }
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
        $previous = $null
        foreach ($rate in 2, 1.5) {
            $label = $rate.ToString([CultureInfo]::InvariantCulture) + '×'
            if ($rate -eq 1.5) { Select-Speed $label }
            $initial = $position.Current.Value
            Wait-ForControl {
                if ($app.MainWindowTitle -ceq $title -and $title.Contains('再生中') -and
                    $selector.Current.Value -ceq $label -and $position.Current.Value -gt $initial + 0.2) { $true }
            } "advancing at selected $label" 3 | Out-Null
            $measurement = Measure-RunningFile $previous
            $previous = $measurement.End
            $clockRate = $measurement.ClockRate
            $pictureRate = $measurement.PictureRate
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
