$ErrorActionPreference = 'Stop'
. ./tools/smoke.ps1 -PrepareOnly
. ./tools/playing-rate-smoke.ps1
$report = (New-Item -ItemType Directory dist/evidence).FullName
$movie = Join-Path $folder '通常視聴 2h.mp4'
Copy-Item dist/long.mp4 -Destination $movie
Copy-Item dist/long.comments.json -Destination ([IO.Path]::ChangeExtension($movie,'comments.json'))
$profile = Join-Path $folder '試用 29'
$store = (New-Item -ItemType Directory -Path "$profile/NiconeonMyGo" -Force).FullName
[IO.File]::WriteAllText("$store/settings.json",'{"version":1,"offline":true,"playbackRatePercent":100}')
$clockLog = "$report/clock.csv"
'utc,pid,elapsed,media,privateBytes,workingSet,handles,threads' | Set-Content $clockLog
'utc,elapsed,media,marker,yellow,white' | Set-Content "$report/screen.csv"
$mode = 'normal'
function Read-ScreenSample {
    $open = (Find-NamedElement $window '開く').Current.BoundingRectangle
    $right = (Find-NamedElement $window 'メニュー').Current.BoundingRectangle.Right
    $bottom = (Find-NamedElement $window '再生位置').Current.BoundingRectangle.Top
    $image = [Drawing.Bitmap]::new([int]($right - $open.Left), [int]($bottom - $open.Bottom))
    $graphics = [Drawing.Graphics]::FromImage($image)
    try {
        $graphics.CopyFromScreen($open.Left, $open.Bottom, 0, 0, $image.Size)
        $marker = -1
        try { $marker = Read-PlayingMarker $image } catch { Write-Host "Unresolved marker $_" }
        $p = Get-PictureSamples
        $row = '{0:o},{1:F3},{2:F3},{3:F3},{4},{5}' -f [DateTime]::UtcNow,$timer.Elapsed.TotalSeconds,$position.Current.Value,$marker,$p.Yellow,$p.White
        Add-Content "$report/screen.csv" $row
        Write-Host "$row, handles=$($app.HandleCount), private=$($app.PrivateMemorySize64)"
        if ($save) { $image.Save("$report/film-$sample.png",[Drawing.Imaging.ImageFormat]::Png) }
        return ($p.Yellow -ge 5 -and $p.White -ge 20)
    } finally { $graphics.Dispose(); $image.Dispose() }
}

$app = Start-Process -FilePath $exe -WorkingDirectory $folder -PassThru -ArgumentList ('--profile-dir "{0}" "{1}"' -f $profile,$movie)
try {
    $handle = Wait-ForControl { if ($app.MainWindowHandle -ne 0) { $app.MainWindowHandle } } 'player'
    $window = [Windows.Automation.AutomationElement]::FromHandle($handle)
    Wait-ForControl { if ($app.MainWindowTitle.Contains('通常視聴 2h.mp4') -and $app.MainWindowTitle.Contains('再生中')) { $true } } 'playing long movie' 35 | Out-Null
    Wait-ForControl { Find-NamedElement $window '同名ファイル 5812 件（動画ID未照合）' } 'offline comments' | Out-Null
    $position = Get-PlayerRange '再生位置'
    if ([Math]::Abs($position.Current.Maximum - 7264) -gt 0.1) { throw "Wrong duration $($position.Current.Maximum)" }
    $from = $position.Current.Value
    Wait-ForControl { if ($position.Current.Value -gt $from+0.2) { $true } } 'clock advancing' | Out-Null
    $from = $last = $position.Current.Value
    $timer = [Diagnostics.Stopwatch]::StartNew()
    $lastChange = $sample = $bad = $next = $valid = 0
    $title = $app.MainWindowTitle
    Write-Host "Start UTC $([DateTime]::UtcNow.ToString('o')), $title, PID $($app.Id), HWND $handle; first read $from s, duration $($position.Current.Maximum)"
    Write-Host "SOURCE $(Get-Content "$folder/SOURCE.txt") EXE $((Get-FileHash $exe).Hash)"
    do {
        $app.Refresh()
        if ($app.HasExited -or $app.MainWindowHandle -ne $handle -or $app.MainWindowTitle -cne $title) {
            throw "Interrupted, exit $($app.ExitCode) title $($app.MainWindowTitle)"
        }
        $at = $position.Current.Value
        $elapsed = $timer.Elapsed.TotalSeconds
        if ($at -lt $last-0.05) { throw "Backwards clock $last to $at" }
        if ($at -gt $last) { $lastChange = $elapsed }
        if ($elapsed-$lastChange -gt 20) { throw "Stall at $at for more than 20 s" }
        $last = $at
        $line = '{0:o},{1},{2:F3},{3:F3},{4},{5},{6},{7}' -f [DateTime]::UtcNow,$app.Id,$elapsed,$at,$app.PrivateMemorySize64,$app.WorkingSet64,$app.HandleCount,$app.Threads.Count
        Add-Content $clockLog $line
        if ($elapsed -ge $next) {
            $save = ($sample % 30 -eq 0 -or $elapsed -ge 7190)
            if (Read-ScreenSample) { $valid++; $bad=0 } else { $bad++; Write-Host "Unresolved picture sample $sample" }
            $sample++
            $next += 60
        }
        if ($elapsed -ge 7200 -and $at-$from -ge 7200) { break }
        Start-Sleep -Seconds 4
    } while ($true)
    $save=$true
    if (Read-ScreenSample) { $valid++; $bad=0 } else { $bad++ }
    $sample++
    if (!$app.CloseMainWindow() -or !$app.WaitForExit(15000) -or $app.ExitCode -ne 0) { throw 'Player failed to exit normally' }
    Start-Sleep -Seconds 2
    if (Get-Process -Name 'NiconeonMyGo' -ErrorAction SilentlyContinue) { throw 'A player remained' }
    foreach ($path in $movie,$exe) { [IO.File]::Open($path,'Open','Read','None').Dispose() }
    $end = "PID $($app.Id), elapsed $elapsed s, media advanced $($at-$from) s, picture and overlay $valid/$sample, exit $($app.ExitCode), no remaining player or file locks"
    Write-Host $end
    $end | Set-Content "$report/result.txt"
    if ($bad -gt 0 -or $valid -lt 0.95*$sample) { throw 'Insufficient visible pictures; inspect separate clock log' }
} finally {
    if (!$app.HasExited) { $app.Kill(); $app.WaitForExit(10000) | Out-Null }
    $app.Dispose()
}
