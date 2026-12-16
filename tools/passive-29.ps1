# Paired control on the same hosted desktop. Keep the package and media
# clock untouched. Compare relative 5 s steps with a real Home key.
$ErrorActionPreference = 'Stop'
. ./tools/smoke.ps1 -PrepareOnly
. "$PSScriptRoot/desk-29.ps1"
$report = (New-Item -ItemType Directory dist/evidence).FullName
$profile = Join-Path $folder 'untouched29'
$store = (New-Item -ItemType Directory -Path "$profile/NiconeonMyGo" -Force).FullName
[IO.File]::WriteAllText("$store/settings.json",'{"version":1,"offline":true,"playbackRatePercent":100}')
$copy = Join-Path $folder 'no-reorder.mp4'
Copy-Item "$PSScriptRoot/../testdata/29/no-reorder.mp4" $copy
foreach ($movie in $clip,$copy) {
    $cues=@(
        @{body='START'; vposMs=0; commands=@('ue','big','cyan')},
        @{body='FIVE'; vposMs=5000; commands=@('ue','big','yellow')},
        @{body='TEN'; vposMs=10000; commands=@('ue','big','cyan')}
    )
    [IO.File]::WriteAllText([IO.Path]::ChangeExtension($movie,'comments.json'), (ConvertTo-Json -InputObject $cues -Depth 4 -Compress))
    Write-Host "Movie $([IO.Path]::GetFileName($movie)) SHA256 $((Get-FileHash $movie).Hash)"
}
Add-Type -AssemblyName System.Windows.Forms
. ./tools/playing-rate-smoke.ps1

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class Watch29 {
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
    public static string Count(byte[] rgba,int width,int height) {
        int cyan=0,yellow=0;
        for(int y=0;y<height/4;y+=2) for(int x=0;x<width;x+=2) {
            int p=4*(width*y+x), blue=rgba[p],green=rgba[p+1],red=rgba[p+2];
            if(red>195 && green>195 && blue<60) yellow++;
            if(red<60 && green>195 && blue>195) cyan++;
        }
        return yellow+","+cyan;
    }
}
'@
function Screen29([int]$due,[string]$phase) {
    $left=$due-$timer.ElapsedMilliseconds
    if ($left -gt 0) { Start-Sleep -Milliseconds $left }
    if ([TrialPlayerWindow]::GetForegroundWindow() -ne $handle -or ![Watch29]::Owned($app.Id,$x,$y,$w,$h)) { throw 'Player obscured' }
    $g.CopyFromScreen($x,$y,0,0,$img.Size)
    $ms=$timer.ElapsedMilliseconds
    $data=$img.LockBits($rect,[Drawing.Imaging.ImageLockMode]::ReadOnly,[Drawing.Imaging.PixelFormat]::Format32bppRgb)
    try { [Runtime.InteropServices.Marshal]::Copy($data.Scan0,$pixels,0,$pixels.Length) }
    finally { $img.UnlockBits($data) }
    $colors=[Watch29]::Count($pixels,$w,$h)
    $marker=Read-PlayingMarker $img
    if ($due -eq 6250 -or $phase -eq 'after') {
        $img.Save("$report/$kind-$i-$phase.png",[Drawing.Imaging.ImageFormat]::Png)
    }
    $line="$kind,$i,$op,$phase,$due,$ms,$target,$marker,$colors,$read"
    Write-Host $line
    Add-Content -Path "$report/passive.csv" -Value $line
}
Set-Content -Path "$report/passive.csv" -Value 'clip,step,key,phase,due,elapsed,target,picture,yellow,cyan,media'
$app = Start-Process -FilePath $exe -WorkingDirectory $folder -PassThru -ArgumentList ('--profile-dir "{0}"' -f $profile)
try {
    $handle=Wait-ForControl { if ($app.MainWindowHandle -ne 0) { $app.MainWindowHandle } } 'player'
    $window=[Windows.Automation.AutomationElement]::FromHandle($handle)
    Wait-ForControl { Find-NamedElement $window '動画を開く' } 'empty player' | Out-Null
    [TrialWindow]::Resize($app.Id,$handle,40,40,1060,720)
    Show-Player29
    $first=$true
    foreach ($movie in @($clip)) {
        $kind=if ($movie -eq $clip) {'original'}else{'no-reorder'}
        $name=[IO.Path]::GetFileName($movie)
        if ($first) { $first=$false; Select-LocalSample '動画を開く' $movie }
        else { Send-LocalDrop $movie }
        Wait-ForControl { if ($app.MainWindowTitle.StartsWith("$name  ・  再生中") -and (Find-NamedElement $window '同名ファイル 3 件（動画ID未照合）')) { $true } } 'playing' 50 | Out-Null
        $p=Pause-AtStart -Exact
        Test-SeekPicture 0 'cyan'
        $open=(Find-NamedElement $window '開く').Current.BoundingRectangle
        $x=[int]$open.Left
        $y=[int]$open.Bottom
        $w=[int]((Find-NamedElement $window 'メニュー').Current.BoundingRectangle.Right-$x)
        $h=[int]((Find-NamedElement $window '再生位置').Current.BoundingRectangle.Top-$y)
        $img=[Drawing.Bitmap]::new($w,$h,[Drawing.Imaging.PixelFormat]::Format32bppRgb)
        $g=[Drawing.Graphics]::FromImage($img)
        $rect=[Drawing.Rectangle]::new(0,0,$w,$h)
        $pixels=[byte[]]::new(4*$w*$h)
        try {
            $i=0
            foreach ($op in 'RIGHT','LEFT','RIGHT','RIGHT','HOME','RIGHT','HOME') {
                $target=@(5,0,5,10,0,5,0)[$i]
                $i++
                if ([TrialPlayerWindow]::GetForegroundWindow() -ne $handle -or !(Find-NamedElement $window '再生位置').Current.HasKeyboardFocus) { throw 'Seek bar lacks focus' }
                $read=''
                [Windows.Forms.SendKeys]::SendWait('{'+$op+'}')
                $timer=[Diagnostics.Stopwatch]::StartNew()
                # No UIA, title queries, redraws, pointer movement, or player input here.
                foreach ($due in 250,750,1500,3200,5000,6250) { Screen29 $due 'passive' }
                $read=$p.Current.Value
                $app.Refresh()
                if (!$app.MainWindowTitle.Contains('一時停止')) { throw 'Unexpected resume' }
                Screen29 ($timer.ElapsedMilliseconds+750) 'after'
            }
        } finally { $g.Dispose(); $img.Dispose() }
        Invoke-PlayerButton '再生'
        Wait-ForControl { if ($app.MainWindowTitle.Contains('再生中') -and $p.Current.Value -gt 0.5) { $true } } 'resume' | Out-Null
        Test-PlaybackSpeed 'After Home' 1
    }
    if (!$app.CloseMainWindow() -or !$app.WaitForExit(15000) -or $app.ExitCode -ne 0) { throw 'Exit failed' }
    if (Get-Process -Name NiconeonMyGo -ErrorAction SilentlyContinue) { throw 'Player remains' }
    Write-Host 'Normal exit 0, review all passive pictures against post-query pictures'
} finally {
    if (!$app.HasExited) { $app.Kill(); $app.WaitForExit(10000) | Out-Null }
    $app.Dispose()
    Reset-Desktop29
}
