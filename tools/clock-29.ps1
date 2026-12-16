# Paired control on the same hosted desktop. Keep the package and media
# clock untouched. Compare relative 5 s steps with a real Home key.
$ErrorActionPreference = 'Stop'
. ./tools/smoke.ps1 -PrepareOnly
. "$PSScriptRoot/desk-29.ps1"
$report = (New-Item -ItemType Directory dist/evidence).FullName
$profile = Join-Path $folder 'clock29'
$store = (New-Item -ItemType Directory -Path "$profile/NiconeonMyGo" -Force).FullName
[IO.File]::WriteAllText("$store/settings.json",'{"version":1,"offline":true,"playbackRatePercent":100}')
$copy = Join-Path $folder 'no-reorder.mp4'
Copy-Item "$PSScriptRoot/../testdata/29/no-reorder.mp4" $copy
# Copy the original H.264 packets without re-encoding. All 960 presentation
# timestamps match silent.mp4. This file uses signed MP4 composition offsets.
# ffmpeg -i testdata/silent.mp4 -map 0:v -c:v copy -movflags +negative_cts_offsets+faststart -map_metadata -1 signed-offsets.mp4
$signed = Join-Path $folder 'signed-offsets.mp4'
Copy-Item "$PSScriptRoot/../testdata/29/signed-offsets.mp4" $signed
foreach ($movie in $clip,$signed,$copy) {
    $cues=@(
        @{body='ONE MS'; vposMs=1; commands=@('ue','big','cyan')},
        @{body='FIVE'; vposMs=5000; commands=@('ue','big','yellow')},
        @{body='FIVE PLUS 1'; vposMs=5001; commands=@('ue','big','cyan')}
    )
    [IO.File]::WriteAllText([IO.Path]::ChangeExtension($movie,'comments.json'), (ConvertTo-Json -InputObject $cues -Depth 4 -Compress))
    Write-Host "Movie $([IO.Path]::GetFileName($movie)) SHA256 $((Get-FileHash $movie).Hash)"
}
Add-Type -AssemblyName System.Windows.Forms
. ./tools/playing-rate-smoke.ps1
function Read-Point29([string]$op) {
    $timer=[Diagnostics.Stopwatch]::StartNew()
    $initial=$p.Current.Value
    $observations = if ($op -eq 'center') { @(925,2025) } else { @(925,1275,1900,3250,6250) }
    foreach ($due in $observations) {
        $remaining=$due-$timer.ElapsedMilliseconds
        if ($remaining -gt 0) { Start-Sleep -Milliseconds $remaining }
        $app.Refresh()
        if (!$app.HasExited -and [TrialPlayerWindow]::GetForegroundWindow() -ne $handle) {
            Write-Host "Reacquiring player after the hosted desktop took focus at $kind $run $op $due"
            Show-Player29
        }
        if ($app.HasExited -or !$app.MainWindowTitle.Contains('一時停止') -or [TrialPlayerWindow]::GetForegroundWindow() -ne $handle) { throw 'Expected focused paused player' }
        $before = $p.Current.Value
        $screen=Get-PictureSamples
        $after=$p.Current.Value
        $focus=(Find-NamedElement $window '再生位置').Current.HasKeyboardFocus
        $open = (Find-NamedElement $window '開く').Current.BoundingRectangle
        $edge = (Find-NamedElement $window 'メニュー').Current.BoundingRectangle.Right
        $bottom = (Find-NamedElement $window '再生位置').Current.BoundingRectangle.Top
        $img = [Drawing.Bitmap]::new([int]($edge-$open.Left),[int]($bottom-$open.Bottom))
        $g = [Drawing.Graphics]::FromImage($img)
        try {
            $g.CopyFromScreen($open.Left,$open.Bottom,0,0,$img.Size)
            try { $marker = Read-PlayingMarker $img } catch { $marker=-1; Write-Host $_ }
            if ($run -eq 1 -and ($due -eq 925 -or $due -eq 6250)) {
                $img.Save("$report/$kind-$op-$due.png",[Drawing.Imaging.ImageFormat]::Png)
            }
        } finally { $g.Dispose(); $img.Dispose() }
        $msg = "$kind,$run,$op,$due,$($timer.ElapsedMilliseconds),$initial,$before,$after,$($screen.Counter),$($screen.Yellow),$($screen.Cyan),$focus,$marker"
        Write-Host $msg
        Add-Content -Path "$report/marker.csv" -Value $msg
    }
    if ($op -eq 'home' -and ($after -ne 0 -or $screen.Counter -ne 0 -or $screen.Cyan -gt 0)) { $issues.Add($msg) }
}
Set-Content -Path "$report/marker.csv" -Value 'clip,run,event,due,time,initial,before,steady,counter,yellow,cyan,sliderFocus,pictureTime'
$issues=[Collections.Generic.List[string]]::new()
$app = Start-Process -FilePath $exe -WorkingDirectory $folder -PassThru -ArgumentList ('--profile-dir "{0}"' -f $profile)
try {
    $handle=Wait-ForControl { if ($app.MainWindowHandle -ne 0) { $app.MainWindowHandle } } 'player'
    $window=[Windows.Automation.AutomationElement]::FromHandle($handle)
    Wait-ForControl { Find-NamedElement $window '動画を開く' } 'empty player' | Out-Null
    [TrialWindow]::Resize($app.Id,$handle,40,40,1060,720)
    Show-Player29
    $first=$true
    foreach ($movie in $clip,$signed,$copy) {
        $kind=if ($movie -eq $clip) {'original'}elseif ($movie -eq $signed) {'signed-offsets'}else{'no-reorder'}
        $name=[IO.Path]::GetFileName($movie)
        if ($first) { $first=$false; Select-LocalSample '動画を開く' $movie }
        else { Send-LocalDrop $movie }
        Wait-ForControl { if ($app.MainWindowTitle.StartsWith("$name  ・  再生中") -and (Find-NamedElement $window '同名ファイル 3 件（動画ID未照合）')) { $true } } 'playing' 50 | Out-Null
        $p=Pause-AtStart -Exact
        $run=0
        Read-Point29 'rewind'
        foreach ($run in 1..2) {
            $p.SetValue(5)
            Read-Point29 'right'
            $p.SetValue(0)
            Read-Point29 'left'
            # Click the center of the slider to give it keyboard focus.
            $bounds=(Find-NamedElement $window '再生位置').Current.BoundingRectangle
            $x=$bounds.Left+$bounds.Width*0.5
            $y=$bounds.Top+$bounds.Height*0.5
            [TrialDrop]::Pointer($app.Id,$x,$y,$x,$y)
            Read-Point29 'center'
            if ([TrialPlayerWindow]::GetForegroundWindow() -ne $handle -or !(Find-NamedElement $window '再生位置').Current.HasKeyboardFocus) { throw 'Seek bar lacks focus' }
            [Windows.Forms.SendKeys]::SendWait('{HOME}')
            Read-Point29 'home'
        }
        Invoke-PlayerButton '再生'
        Wait-ForControl { if ($app.MainWindowTitle.Contains('再生中') -and $p.Current.Value -gt 0.5) { $true } } 'resume' | Out-Null
        Test-PlaybackSpeed 'After Home' 1
    }
    if (!$app.CloseMainWindow() -or !$app.WaitForExit(15000) -or $app.ExitCode -ne 0) { throw 'Exit failed' }
    if (Get-Process -Name NiconeonMyGo -ErrorAction SilentlyContinue) { throw 'Player remains' }
    Write-Host "Exit 0, Home misses $($issues.Count)"
    if ($issues.Count) { throw ($issues -join '; ') }
} finally {
    if (!$app.HasExited) { $app.Kill(); $app.WaitForExit(10000) | Out-Null }
    $app.Dispose()
    Reset-Desktop29
}
