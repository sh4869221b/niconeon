param([Parameter(Mandatory)][ValidateRange(30,36000)][int]$Seconds)
$ErrorActionPreference = 'Stop'
. ./tools/smoke.ps1 -PrepareOnly
$report = (New-Item -ItemType Directory dist/evidence).FullName
$profile = Join-Path $folder '繰り返し 29'
$store = (New-Item -ItemType Directory -Path "$profile/NiconeonMyGo" -Force).FullName
[IO.File]::WriteAllText("$store/settings.json",'{"version":1,"offline":true,"playbackRatePercent":100}')
$movie = Join-Path $folder '反復 16s.mp4'
Copy-Item -LiteralPath $clip -Destination $movie
$cues = @()
foreach ($second in 0,4,8,12) {
    $color = if ($second % 8 -eq 0) { 'yellow' } else { 'cyan' }
    $cues += @{body="REPLAY $second";vposMs=1000*$second;commands=@('ue','big',$color)}
    $cues += @{body="MOVING $second";vposMs=1000*($second+1);commands=@('green')}
}
[IO.File]::WriteAllText([IO.Path]::ChangeExtension($movie,'comments.json'),($cues | ConvertTo-Json -Compress))
$clockLog = "$report/clock.csv"
'utc,pid,elapsed,cycle,media,ended,privateBytes,workingSet,handles,threads' | Set-Content $clockLog
'utc,elapsed,cycle,media,yellow,cyan,white,visible,wrongColor' | Set-Content "$report/screen.csv"
$mode = 'replay'
$app = Start-Process -FilePath $exe -WorkingDirectory $folder -PassThru -ArgumentList ('--profile-dir "{0}" "{1}"' -f $profile,$movie)
try {
    $handle = Wait-ForControl { if ($app.MainWindowHandle -ne 0) { $app.MainWindowHandle } } 'player'
    $window = [Windows.Automation.AutomationElement]::FromHandle($handle)
    Wait-ForControl { if ($app.MainWindowTitle.Contains('反復 16s.mp4') -and $app.MainWindowTitle.Contains('再生中')) { $true } } 'playing movie' 35 | Out-Null
    Wait-ForControl { Find-NamedElement $window '同名ファイル 8 件（動画ID未照合）' } 'offline comments' | Out-Null
    $position = Get-PlayerRange '再生位置'
    if ([Math]::Abs($position.Current.Maximum - 16) -gt 0.1) { throw "Wrong duration $($position.Current.Maximum)" }
    $timer = [Diagnostics.Stopwatch]::StartNew()
    $last = $lastChange = $completed = $samples = $wrong = $valid = $maxHold = 0
    $observed = -1
    $title = $app.MainWindowTitle
    Write-Host "Start UTC $([DateTime]::UtcNow.ToString('o')), $title, PID $($app.Id), HWND $handle; $Seconds s uninterrupted; UIA Replay on each natural end"
    Write-Host "SOURCE $(Get-Content "$folder/SOURCE.txt") EXE $((Get-FileHash $exe).Hash)"
    do {
        $app.Refresh()
        $ended = $app.MainWindowTitle.Contains('再生終了')
        if ($app.HasExited -or $app.MainWindowHandle -ne $handle -or !$app.MainWindowTitle.Contains('反復 16s.mp4') -or
            (!$ended -and $app.MainWindowTitle -cne $title)) { throw "Interrupted: $($app.MainWindowTitle), exit $($app.ExitCode)" }
        $at = $position.Current.Value
        $elapsed = $timer.Elapsed.TotalSeconds
        $line = '{0:o},{1},{2:F3},{3},{4:F3},{5},{6},{7},{8},{9}' -f [DateTime]::UtcNow,$app.Id,$elapsed,$completed,$at,$ended,$app.PrivateMemorySize64,$app.WorkingSet64,$app.HandleCount,$app.Threads.Count
        Add-Content $clockLog $line
        if ($ended) {
            if ($last -lt 14 -and $at -lt 15.9) { throw "Early end of file at $at" }
            $completed++
            if ($completed -le 3 -or $completed % 20 -eq 0) { Write-Host "$line, visible=$valid/$samples, wrong=$wrong" }
            Invoke-PlayerButton '再生'
            Wait-ForControl {
                if ($app.MainWindowTitle -ceq $title -and $position.Current.Value -lt 5) { $true }
            } 'playing again after natural end' 20 | Out-Null
            $last = 0
            $lastChange = $timer.Elapsed.TotalSeconds
            $observed = -1
            continue
        }
        if ($at -lt $last-0.05) { throw "Backwards clock $last to $at" }
        $maxHold = [Math]::Max([double]$maxHold,[double]($elapsed-$lastChange))
        if ($at -gt $last) { $lastChange = $elapsed }
        if ($elapsed-$lastChange -gt 20) { throw "Stall at $at for more than 20 s" }
        $last = $at
        $band = [int][Math]::Floor($at/4)
        if ($band -ne $observed -and $at % 4 -ge 0.6 -and $at % 4 -lt 2.0) {
            $p = Get-PictureSamples
            $yellow = ($band % 2 -eq 0)
            $wrongColor = if ($yellow) { $p.Cyan -gt 2 } else { $p.Yellow -gt 2 }
            $visible = ($p.White -ge 20 -and !$wrongColor -and (($yellow -and $p.Yellow -ge 5) -or (!$yellow -and $p.Cyan -ge 5)))
            $row = '{0:o},{1:F3},{2},{3:F3},{4},{5},{6},{7},{8}' -f [DateTime]::UtcNow,$elapsed,$completed,$at,$p.Yellow,$p.Cyan,$p.White,$visible,$wrongColor
            Add-Content "$report/screen.csv" $row
            if ($wrongColor) { $wrong++; Write-Host "Review unexpected cue $row" }
            if ($visible) { $valid++ }
            $samples++
            $observed = $band
        }
        Start-Sleep -Milliseconds 450
    } while ($timer.Elapsed.TotalSeconds -lt $Seconds)
    if (!$app.CloseMainWindow() -or !$app.WaitForExit(15000) -or $app.ExitCode -ne 0) { throw 'Player failed to exit normally' }
    Start-Sleep -Seconds 2
    if (Get-Process -Name 'NiconeonMyGo' -ErrorAction SilentlyContinue) { throw 'A player remained' }
    foreach ($path in $movie,$exe) { [IO.File]::Open($path,'Open','Read','None').Dispose() }
    $end = "PID $($app.Id), duration target $Seconds s, last sample $elapsed s, $completed natural ends and UI replays, picture and overlay $valid/$samples, wrong color $wrong, max read interval without observed progress $maxHold s, exit $($app.ExitCode), no remaining player or file locks"
    Write-Host $end
    $end | Set-Content "$report/result.txt"
    if ($completed -lt 1 -or $wrong -or $valid -lt 0.95*$samples -or $samples -lt 3*$completed) { throw 'Review playback evidence' }
} finally {
    if (!$app.HasExited) { $app.Kill(); $app.WaitForExit(10000) | Out-Null }
    $app.Dispose()
}
