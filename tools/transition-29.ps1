# Independent transition observation on the disposable Windows desktop.
$ErrorActionPreference = 'Stop'
. ./tools/smoke.ps1 -PrepareOnly
. "$PSScriptRoot/desk-29.ps1"
$report = (New-Item -ItemType Directory dist/evidence).FullName
$profile = Join-Path $folder 'trial'
$store = (New-Item -ItemType Directory -Path "$profile/NiconeonMyGo" -Force).FullName
[IO.File]::WriteAllText("$store/settings.json",'{"version":1,"offline":true,"playbackRatePercent":100}')
foreach ($name in 'A','B','C') {
    Copy-Item "$PSScriptRoot/../testdata/29/$name.mp4" -Destination "$folder/$name.mp4"
    if ($name -eq 'C') { continue }
    $color = if ($name -eq 'A') { 'yellow' } else { 'cyan' }
    $cues = foreach ($ms in 0..9) {
        @{body="FILE $name";vposMs=$ms*3000;commands=@('ue','big',$color)}
    }
    [IO.File]::WriteAllText("$folder/$name.comments.json", (ConvertTo-Json -InputObject $cues -Depth 4 -Compress))
}
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class Frame29 {
    [DllImport("user32.dll")] static extern IntPtr WindowFromPoint(long point);
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    public static bool Owned(int pid,int x,int y,int w,int h) {
        foreach(int i in new[]{0,w/2,w-1}) foreach(int j in new[]{0,h/2,h-1}) {
            uint owner;
            if (GetWindowThreadProcessId(WindowFromPoint(((long)(y+j)<<32)|(uint)(x+i)),out owner)==0 || owner!=pid)
                return false;
        }
        return true;
    }
    // Return the background and overlay read independently from one capture.
    // The moving white bar is below the sampled region.
    public static string Read(byte[] pixels, int width, int height) {
        int r=0,b=0,k=0,yellow=0,cyan=0;
        for(int y=0;y<height;y+=2) for(int x=0;x<width;x+=2) {
            int p=4*(width*y+x), blue=pixels[p],green=pixels[p+1],red=pixels[p+2];
            if(y>height*2/3) {
                if(red>100 && green<65 && blue<65) r++;
                if(blue>100 && green<75 && red<60) b++;
                if(red>45 && red<90 && Math.Abs(red-green)<10 && Math.Abs(red-blue)<10) k++;
            } else {
                if(red>195 && green>195 && blue<60) yellow++;
                if(red<60 && green>195 && blue>195) cyan++;
            }
        }
        int majority=width*height/16;
        string background = r>majority?"A":b>majority?"B":k>majority?"C":"?";
        string label = yellow>15?(cyan>15?"mixed":"A"):(cyan>15?"B":"-");
        return background+","+label+","+yellow+","+cyan;
    }
}
'@
$observe = {
    param($state,$appId,$x,$y,$w,$h,$out)
    $ErrorActionPreference='Stop'
    $bitmap=[Drawing.Bitmap]::new($w,$h,[Drawing.Imaging.PixelFormat]::Format32bppRgb)
    $g=[Drawing.Graphics]::FromImage($bitmap)
    $bytes=[byte[]]::new(4*$w*$h)
    $rect=[Drawing.Rectangle]::new(0,0,$w,$h)
    $log=[IO.StreamWriter]::new((Join-Path $out 'transitions.csv'))
    $log.WriteLine('elapsedMs,step,source,overlay,yellow,cyan')
    $timer=[Diagnostics.Stopwatch]::StartNew()
    try {
        while (!$state.stop -and $timer.Elapsed.TotalSeconds -lt 420) {
            if (![Frame29]::Owned($appId,$x,$y,$w,$h)) {
                $state.unavailable++
                Start-Sleep -Milliseconds 16
                continue
            }
            $g.CopyFromScreen($x,$y,0,0,$bitmap.Size)
            $data=$bitmap.LockBits($rect,[Drawing.Imaging.ImageLockMode]::ReadOnly,[Drawing.Imaging.PixelFormat]::Format32bppRgb)
            try { [Runtime.InteropServices.Marshal]::Copy($data.Scan0,$bytes,0,$bytes.Length) }
            finally { $bitmap.UnlockBits($data) }
            $row=[Frame29]::Read($bytes,$w,$h)
            $log.WriteLine("$($timer.ElapsedMilliseconds),$($state.stage),$row")
            $state.count++
            $bg,$caption=$row.Split(',')[0,1]
            if ($bg -eq '?') { $state.unknown++ }
            elseif ($caption -ne '-' -and $caption -ne $bg) {
                $state.wrong++
                if ($state.wrong -le 5) { $bitmap.Save("$out/review-$($state.wrong).png",[Drawing.Imaging.ImageFormat]::Png) }
            }
            $pair = "$bg,$caption"
            if ($pair -in 'A,A','B,B','C,-' -and !$state.ContainsKey($pair)) {
                $bitmap.Save("$out/$bg.png",[Drawing.Imaging.ImageFormat]::Png)
                $state[$pair]=$true
            }
            $state.last = $pair
            Start-Sleep -Milliseconds 16
        }
    } catch { $state.fault="$($_.Exception.Message) $($_.ScriptStackTrace)" }
    finally { $log.Dispose(); $g.Dispose(); $bitmap.Dispose() }
}
$state = [hashtable]::Synchronized(@{count=0;wrong=0;stage=0;unknown=0;unavailable=0;last='';stop=$false;fault=''})
$worker = $null
$timeouts=0
$timeoutMessage='動画の準備がタイムアウトしました。別の動画を開いてください。'
$locks=Join-Path $report 'exits.csv'
'session,pid,hwnd,exitCode,requestedMs,readAtMs,observedMs,exe,A,B,C,window,player' | Set-Content $locks
function Close-AndObserve29([int]$Index) {
    if (!$app.CloseMainWindow() -or !$app.WaitForExit(15000) -or $app.ExitCode -ne 0) { throw 'Exit failed' }
    $closing=[Diagnostics.Stopwatch]::StartNew()
    $unavailable=0
    foreach ($ms in 0,20,50,100,200,350,500,750,1000,1500,2000,3000,5000,10000) {
        $remaining=$ms-$closing.ElapsedMilliseconds
        if ($remaining -gt 0) { Start-Sleep -Milliseconds $remaining }
        $readAt=$closing.ElapsedMilliseconds
        $codes=foreach ($path in $exe,"$folder/A.mp4","$folder/B.mp4","$folder/C.mp4") {
            try { [IO.File]::Open($path,'Open','Read','None').Dispose(); 0 }
            catch { $_.Exception.GetBaseException().HResult -band 65535 }
        }
        $observed=$closing.ElapsedMilliseconds
        $exists=[View29]::IsWindow($handle)
        $another=[bool](Get-Process -Name NiconeonMyGo -ErrorAction SilentlyContinue)
        $row="$Index,$($app.Id),$handle,$($app.ExitCode),$ms,$readAt,$observed,$($codes -join ','),$exists,$another"
        Add-Content $locks $row
        if ($exists -or $another) { throw "Player or its window remains $row" }
        if (@($codes | Where-Object { $_ -ne 0 }).Count) {
            $unavailable++
            Write-Host "LOCK $row"
        }
    }
    Write-Host "EXIT-MEASURE session=$Index PID=$($app.Id) HWND=$handle exit=0 unavailable=$unavailable of 14 checks at 0 to 10000ms"
    if (@($codes | Where-Object { $_ -ne 0 }).Count) { throw "Sustained sharing failure $row" }
}
function Wait-Scene29 {
    Wait-ForControl {
        if ($state.fault) { throw $state.fault }
        if ($app.MainWindowTitle.StartsWith("$to.mp4  ・  再生中") -and $state.last -eq $expected) { $true }
        foreach ($errorText in $mediaErrors) { if (Find-NamedElement $window $errorText) { throw $errorText } }
    } "new movie $expected" 35 | Out-Null
}
$app=Start-Process $exe -PassThru -WorkingDirectory $folder -ArgumentList ('--profile-dir "{0}" "{1}\A.mp4"' -f $profile,$folder)
try {
    $handle=Wait-ForControl { if ($app.MainWindowHandle -ne 0) { $app.MainWindowHandle } } 'player'
    $window=[Windows.Automation.AutomationElement]::FromHandle($handle)
    [TrialWindow]::Resize($app.Id,$handle,40,40,1060,720)
    Show-Player29
    try {
        Wait-ForControl {
            if (Find-NamedElement $window $timeoutMessage) { throw $timeoutMessage }
            Find-NamedElement $window '同名ファイル 10 件（動画ID未照合）'
        } 'A file' 35 | Out-Null
    } catch {
        if (!$_.Exception.Message.Contains($timeoutMessage) -or $app.HasExited) { throw }
        $timeouts++
        Write-Host "TIMEOUT initial A.mp4 PID=$($app.Id) HWND=$handle, retrying before observation"
        Send-LocalDrop (Join-Path $folder 'A.mp4')
        Wait-ForControl { Find-NamedElement $window '同名ファイル 10 件（動画ID未照合）' } 'first file retry' 35 | Out-Null
    }
    $b=$window.Current.BoundingRectangle
    $top=[int](Find-NamedElement $window '開く').Current.BoundingRectangle.Bottom
    $bottom=[int](Find-NamedElement $window '再生位置').Current.BoundingRectangle.Top
    $h=[int](($bottom-$top)/2)
    $x=[int]($b.Left+$b.Width/2-180)
    $worker=[PowerShell]::Create()
    [void]$worker.AddScript($observe.ToString()).AddArgument($state).AddArgument($app.Id).AddArgument($x).AddArgument($top).AddArgument(360).AddArgument($h).AddArgument($report)
    $async=$worker.BeginInvoke()
    Write-Host "Source $(Get-Content "$folder/SOURCE.txt") PID $($app.Id), HWND $handle, center strip $x,$top (360 x $h)"
    Wait-ForControl { if ($state.fault) { throw $state.fault }; if ($state.last -eq 'A,A') { $true } } 'first picture' 8 | Out-Null
    $targets = @('B','C','A','C','B','A') * 7
    $i=0
    foreach ($to in $targets) {
        if (++$i % 2 -eq 0) {
            Invoke-PlayerButton '一時停止'
            Wait-ForControl { if ($app.MainWindowTitle.Contains('一時停止')) { $true } } 'paused' 6 | Out-Null
        }
        $expected=if($to -eq 'C'){'C,-'}else{"$to,$to"}
        $state.stage=$i
        $before=$state.count
        $previous=$state.last
        $priorTitle=$app.MainWindowTitle
        $priorPosition=(Get-PlayerRange '再生位置').Current.Value
        Send-LocalDrop (Join-Path $folder "$to.mp4")
        try { Wait-Scene29 } catch {
            if (!$_.Exception.Message.Contains($timeoutMessage) -or $app.HasExited -or $app.MainWindowHandle -ne $handle) { throw }
            $timeouts++
            $afterPosition=(Get-PlayerRange '再生位置').Current.Value
            Write-Host "TIMEOUT step=$i target=$to previous=$previous now=$($state.last) oldPosition=$priorPosition newPosition=$afterPosition HWND=$handle PID=$($app.Id)"
            if ($priorTitle -ne $app.MainWindowTitle -or $state.last -ne $previous) { throw 'Previous picture or player changed' }
            if ($priorTitle.Contains('一時停止')) {
                if ([Math]::Abs($afterPosition-$priorPosition) -gt 0.05) { throw 'Lost pause across timeout' }
            } elseif ($afterPosition -lt $priorPosition+1) { throw 'No progress in previous movie during timeout' }
            Send-LocalDrop (Join-Path $folder "$to.mp4")
            Wait-Scene29
            Write-Host "RETRIED step=$i target=$to picture=$($state.last) PID=$($app.Id) HWND=$($app.MainWindowHandle)"
        }
        $range=Get-PlayerRange '再生位置'
        $from=$range.Current.Value
        Wait-ForControl { if ($range.Current.Value -gt $from+0.4) { $true } } 'progress' 6 | Out-Null
        if ($state.last -ne $expected -or $state.count-$before -lt 3) { throw "Lost target $expected" }
        Write-Host "Transition $i $previous -> $expected, samples $($state.count-$before), mismatches $($state.wrong)"
    }
    $state.stop=$true
    [void]$worker.EndInvoke($async)
    $worker.Dispose(); $worker=$null
    Close-AndObserve29 1
    Write-Host "Normal exit 0, $i changes, $($state.count) observations, $($state.unknown) unknown, $($state.unavailable) unavailable, $($state.wrong) mismatches"
    if ($state.fault -or $state.wrong) { throw "Review transitions: $($state.fault)" }
    foreach ($index in 2,3,4,5) {
        $app.Dispose()
        $app=Start-Process $exe -PassThru -WorkingDirectory $folder -ArgumentList ('--profile-dir "{0}"' -f $profile)
        $handle=Wait-ForControl { if ($app.MainWindowHandle -ne 0) { $app.MainWindowHandle } } 'new player'
        $window=[Windows.Automation.AutomationElement]::FromHandle($handle)
        Wait-ForControl { Find-NamedElement $window '動画を開く' } 'empty player on relaunch' 30 | Out-Null
        [TrialWindow]::Resize($app.Id,$handle,40,40,1060,720)
        Show-Player29
        if ($index -ge 3) {
            $to=@('C','A','B')[$index-3]
            $localMovie=(Resolve-Path -LiteralPath (Join-Path $folder "$to.mp4")).ProviderPath
            if ($localMovie.Contains('/')) { throw 'Expected native Windows file picker path' }
            Write-Host "PICKER session=$index native=$([IO.Path]::GetFileName($localMovie))"
            Select-LocalSample '動画を開く' $localMovie
            $dialogFilter=[Windows.Automation.AndCondition]::new(
                [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::ProcessIdProperty,$app.Id),
                [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::ClassNameProperty,'#32770'))
            Wait-ForControl {
                if (!$window.FindFirst([Windows.Automation.TreeScope]::Descendants,$dialogFilter) -and
                    ![Windows.Automation.AutomationElement]::RootElement.FindFirst([Windows.Automation.TreeScope]::Children,$dialogFilter)) { $true }
            } 'native picker dismissed' 10 | Out-Null
            Wait-ForControl {
                if ($app.MainWindowTitle.StartsWith("$to.mp4  ・  再生中")) { $true }
                foreach ($errorText in $mediaErrors) { if (Find-NamedElement $window $errorText) { throw $errorText } }
            } 'new film after clean exit' 35 | Out-Null
            Wait-ForControl { if ((Get-PlayerRange '再生位置').Current.Value -gt 0.5) { $true } } 'media advancing' 10 | Out-Null
            if ($index -eq 4) {
                Invoke-PlayerButton '一時停止'
                Wait-ForControl { if ($app.MainWindowTitle.Contains('一時停止')) { $true } } 'pause before close' 8 | Out-Null
            }
        }
        Write-Host "RELAUNCH session=$index title=$($app.MainWindowTitle) PID=$($app.Id) HWND=$handle"
        Close-AndObserve29 $index
    }
    if ($timeouts) { throw "Recovered after $timeouts timeouts, review observations and retry" }
} finally {
    $state.stop=$true
    if ($worker) { $worker.Stop(); $worker.Dispose() }
    if (!$app.HasExited) { $app.Kill(); $app.WaitForExit(10000) | Out-Null }
    $app.Dispose()
    Reset-Desktop29
}
