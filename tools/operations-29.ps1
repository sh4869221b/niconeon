$ErrorActionPreference = 'Stop'
. ./tools/smoke.ps1 -PrepareOnly
. ./tools/player-display.ps1
$report = (New-Item -ItemType Directory dist/evidence).FullName
Start-Transcript -Path "$report/operations.txt"
$profile = Join-Path $folder '隔離した操作試験 29'
$store = (New-Item -ItemType Directory -Path "$profile/NiconeonMyGo" -Force).FullName
[IO.File]::WriteAllText("$store/settings.json",'{"version":1,"offline":true,"playbackRatePercent":100}')
$movies = '甲 A.mp4','乙 B.mp4','丙 C.mp4' | ForEach-Object { Join-Path $folder $_ }
$colors = @(@('yellow','cyan','yellow','cyan'),@('cyan','yellow','cyan','yellow'),@('hidden','hidden','hidden','hidden'))
foreach ($n in 0,1,2) {
    Copy-Item -LiteralPath $clip -Destination $movies[$n]
    if ($n -eq 2) { continue }
    $comments = foreach ($i in 0,1,2,3) {
        @{body="FILE $n at $($i*5)"; vposMs=$i*5000; commands=@('ue','big',$colors[$n][$i])}
    }
    [IO.File]::WriteAllText([IO.Path]::ChangeExtension($movies[$n], 'comments.json'),
        (ConvertTo-Json -InputObject $comments -Depth 4 -Compress))
}
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class View29 {
    [DllImport("user32.dll")] public static extern bool IsWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool IsIconic(IntPtr h);
    [DllImport("user32.dll")] static extern bool ShowWindowAsync(IntPtr h, int cmd);
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll")] static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] static extern bool SetWindowPos(IntPtr h, IntPtr z, int x, int y, int w, int t, uint flags);
    public static void Raise(IntPtr h, int process) {
        uint pid;
        if (GetWindowThreadProcessId(h, out pid)==0 || process != pid || !SetWindowPos(h, new IntPtr(-1),0,0,0,0,3))
            throw new InvalidOperationException("Cannot raise player window");
        SetForegroundWindow(h);
    }
    [DllImport("user32.dll")] static extern bool PostMessageW(IntPtr h, uint msg, IntPtr wParam, IntPtr lParam);
    [DllImport("user32.dll")] static extern IntPtr GetForegroundWindow();
    public static void DismissWelcome(IntPtr h, int process) {
        uint pid;
        if (GetWindowThreadProcessId(h, out pid)==0 || process != pid || GetForegroundWindow()!=h ||
            !PostMessageW(h,0x10,IntPtr.Zero,IntPtr.Zero))
            throw new InvalidOperationException("Cannot dismiss hosted welcome window");
    }
    public static void SetState(IntPtr h, int process, int cmd) {
        uint pid;
        if (GetWindowThreadProcessId(h, out pid)==0 || process != pid || !ShowWindowAsync(h, cmd))
            throw new InvalidOperationException("Cannot change player window state");
    }
}
'@
function Show-Player29 {
    # The hosted ARM shell can cover the initial player. Only touch our own
    # window, before the file dialog, and re-check the focus before sampling.
    $active = [Windows.Automation.AutomationElement]::FromHandle([TrialPlayerWindow]::GetForegroundWindow())
    Write-Host "Foreground process $((Get-Process -Id $active.Current.ProcessId -ErrorAction SilentlyContinue).ProcessName), class $($active.Current.ClassName), player $($window.Current.BoundingRectangle)"
    [View29]::Raise($handle,$app.Id)
    Start-Sleep -Milliseconds 550
    if ([TrialPlayerWindow]::GetForegroundWindow() -ne $handle) {
        $b = $window.Current.BoundingRectangle
        $y = $b.Top + 54
        foreach ($fraction in 0.5,0.25,0.74) {
            $x = $b.Left + $b.Width*$fraction
            try { [TrialDrop]::Move($app.Id,$x,$y) } catch { continue }
            [TrialDrop]::Pointer($app.Id,$x,$y,$x,$y)
            break
        }
    }
    Wait-ForControl { if ([TrialPlayerWindow]::GetForegroundWindow() -eq $handle) { $true } } 'foreground player' 6 | Out-Null
}
function Test-Restore29 {
    $before = $position.Current.Value
    [View29]::SetState($handle,$app.Id,6)
    Wait-ForControl { if ([View29]::IsIconic($handle)) { $true } } 'minimized' 5 | Out-Null
    Start-Sleep -Milliseconds 1600
    [View29]::SetState($handle,$app.Id,9)
    Wait-ForControl { if (![View29]::IsIconic($handle)) { $true } } 'restored' 5 | Out-Null
    Start-Sleep -Milliseconds 350
    $after = $position.Current.Value
    Write-Host "Minimize/restore (not sleep): media $before -> $after, $($app.MainWindowTitle)"
    if ([Math]::Abs($after-$before) -gt 0.02 -or !$app.MainWindowTitle.Contains('一時停止')) { throw 'Paused position changed' }
}
function Get-Picture29([string]$Name) {
    if (![View29]::IsWindow($handle) -or $app.HasExited -or [TrialPlayerWindow]::GetForegroundWindow() -ne $handle) { return }
    $b = $window.Current.BoundingRectangle
    if ($b.Width -lt 100 -or $b.Height -lt 100) { return }
    $img = [Drawing.Bitmap]::new([int]$b.Width,[int]$b.Height)
    $g = [Drawing.Graphics]::FromImage($img)
    try {
        $g.CopyFromScreen([int]$b.X,[int]$b.Y,0,0,$img.Size)
        $img.Save("$report/$Name.png",[Drawing.Imaging.ImageFormat]::Png)
    } finally { $g.Dispose(); $img.Dispose() }
}
function Confirm-Paused29([int]$Target,[string]$Expected) {
    $clock = [Diagnostics.Stopwatch]::StartNew()
    $reads = 0
    do {
        $app.Refresh()
        if ($app.HasExited) { throw 'Player exited' }
        $at = $position.Current.Value
        $p = Get-PictureSamples
        $valid = switch ($Expected) {
            'yellow' { $p.Yellow -ge 5 -and $p.Cyan -eq 0 }
            'cyan' { $p.Cyan -ge 5 -and $p.Yellow -eq 0 }
            'hidden' { $p.Cyan -eq 0 -and $p.Yellow -eq 0 }
        }
        # This probe checks cue turnover and stability. Preserve raw timing
        # separately, including misses outside smoke.ps1's 20 ms threshold.
        if ($valid -and $app.MainWindowTitle.Contains('一時停止') -and $at -ge $Target - 0.02 -and
            $at -lt $Target+1 -and $p.Counter -eq $Target -and $p.White -ge 30 -and $clock.Elapsed.TotalSeconds -ge 0.65) {
            $confirmed = $position.Current.Value
            if ([Math]::Abs($confirmed-$at) -gt 0.001) { continue }
            $offset = [Math]::Round(1000*($confirmed-$Target),4)
            Write-Host "Final clock $mode target=$Target actual=$confirmed offsetMs=$offset inside20ms=$([Math]::Abs($offset) -le 20)"

            Write-Host ("Demo seek ($mode, 一時停止) {0:F3}s {1}: counter={2:D2}, white={3}, yellow={4}, cyan={5}" -f $at,$Expected,$p.Counter,$p.White,$p.Yellow,$p.Cyan)
            return
        }
        $reads++
        if ($reads % 10 -eq 0) {
            $split = Get-PictureSamples -Split
            Write-Host "Pending $Target $Expected after $($clock.Elapsed.TotalSeconds)s, clock $at, title $($app.MainWindowTitle), normal $p, split $split"
        }
        Start-Sleep -Milliseconds 140
    } while ($clock.Elapsed.TotalSeconds -lt 10)
    throw "Unconfirmed pause at $Target ($Expected), actual $at, picture $p"
}
function Confirm-Playback29([int]$Movie) {
    $name = [IO.Path]::GetFileName($movies[$Movie])
    $notice = if ($Movie -eq 2) { 'ID なし・ローカル再生' } else { '同名ファイル 4 件（動画ID未照合）' }
    Wait-ForControl {
        if ($app.MainWindowTitle.StartsWith("$name  ・  再生中") -and (Find-NamedElement $window $notice)) { $true }
        foreach ($message in $mediaErrors) {
            if (Find-NamedElement $window $message) { throw "Player reported $message while opening $name" }
        }
    } "playing $name" 35 | Out-Null
    if ($app.MainWindowHandle -ne $handle) { throw 'Changed HWND' }
    if ($Movie -eq 2 -and (Find-NamedElement $window '同名ファイル 4 件（動画ID未照合）')) { throw 'Stale comment source' }
    if ([TrialPlayerWindow]::GetForegroundWindow() -ne $handle) { Show-Player29 }
    Test-SeekPicture 0 $colors[$Movie][0] -Playing
}
function Close-Player29 {
    if (!$app.CloseMainWindow() -or !$app.WaitForExit(15000) -or $app.ExitCode -ne 0) { throw 'Normal exit failed' }
    Start-Sleep -Milliseconds 1500
    if ([View29]::IsWindow($handle) -or (Get-Process -Name NiconeonMyGo -ErrorAction SilentlyContinue)) { throw 'Player remains' }
    foreach ($path in $movies+@($exe)) { [IO.File]::Open($path,'Open','Read','None').Dispose() }
    Write-Host "PID $($app.Id) exit 0; no process, former HWND or exclusive-open conflict"
}
Write-Host "Source $(Get-Content "$folder/SOURCE.txt"), EXE $((Get-FileHash $exe).Hash)"
$mode = 'repeat'
$startupTimeouts = 0
$dpiContext = [PlayerDisplay]::SetThreadDpiAwarenessContext([IntPtr](-4))
$initialDisplay = [PlayerDisplay]::Current()
$resizeDisplay = $initialDisplay.Width -lt 1500 -or $initialDisplay.Height -lt 950
try {
if ($resizeDisplay) {
    [PlayerDisplay]::Resize(1920,1080)
    Start-Sleep -Milliseconds 1100
}
Write-Host "Display $initialDisplay -> $([PlayerDisplay]::Current())"
$front = [TrialPlayerWindow]::GetForegroundWindow()
if ($front -ne [IntPtr]::Zero) {
    $element = [Windows.Automation.AutomationElement]::FromHandle($front)
    $hosting = Get-Process -Id $element.Current.ProcessId -ErrorAction SilentlyContinue
    Write-Host "Initial foreground process $($hosting.ProcessName), type $($element.Current.ClassName)"
    # Only the blank first-run overlay on a fresh hosted runner, no sign-in.
    if ($hosting.ProcessName -eq 'WWAHost' -and $element.Current.ClassName -eq 'Windows.UI.Core.CoreWindow' -and
        $element.Current.Name -eq 'Microsoft account') {
        [View29]::DismissWelcome($front,$hosting.Id)
        Start-Sleep -Milliseconds 2000
        Write-Host "Dismissed hosted welcome window, changed foreground=$([TrialPlayerWindow]::GetForegroundWindow() -ne $front)"
    }
}
foreach ($session in 1,2) {
    $app = Start-Process -FilePath $exe -WorkingDirectory $folder -PassThru -ArgumentList ('--profile-dir "{0}"' -f $profile)
    $handle = [IntPtr]::Zero
    try {
        $handle = Wait-ForControl { if ($app.MainWindowHandle -ne 0) { $app.MainWindowHandle } } 'player'
        $window = [Windows.Automation.AutomationElement]::FromHandle($handle)
        Wait-ForControl { Find-NamedElement $window '動画を開く' } 'empty player' | Out-Null
        [TrialWindow]::Resize($app.Id,$handle,40,40,1060,720)
        Write-Host "Session $session, PID $($app.Id), HWND $handle, foreground $([TrialPlayerWindow]::GetForegroundWindow())"
        Show-Player29
        if ($session -eq 2) {
            Select-LocalSample '動画を開く' $movies[2]
            Confirm-Playback29 2
            Test-PlaybackSpeed 'No comments after clean relaunch' 1
            Close-Player29
            continue
        }
        $order = @(0,1,2,0,2,1,0,1,2,1,0,2,0)
        foreach ($step in 0..($order.Length-1)) {
            $n = $order[$step]
            $previous = $app.MainWindowTitle
            $prior = if ($step -gt 0) { (Get-PlayerRange '再生位置').Current.Value } else { -1 }
            $watch = [Diagnostics.Stopwatch]::StartNew()
            if ($step -eq 0) { Select-LocalSample '動画を開く' $movies[$n] }
            elseif ($step % 3 -eq 0) { Select-LocalSample '開く' $movies[$n] }
            else { Send-LocalDrop $movies[$n] }
            try {
                Confirm-Playback29 $n
            } catch {
                if (!$_.Exception.Message.Contains('動画の準備がタイムアウトしました。') -or $app.HasExited -or $app.MainWindowHandle -ne $handle) { throw }
                $startupTimeouts++
                Write-Host "TIMEOUT attempt=$step target=$n seconds=$($watch.Elapsed.TotalSeconds) PID=$($app.Id) HWND=$handle before=$previous now=$($app.MainWindowTitle)"
                Get-Picture29 "timeout-$step"
                if ($step -gt 0) {
                    $old = [IO.Path]::GetFileName($movies[$order[$step-1]])
                    if (!$app.MainWindowTitle.StartsWith($old)) { throw 'Unexpected video after timeout' }
                    $oldClock = (Get-PlayerRange '再生位置').Current.Value
                    if ($previous.Contains('一時停止')) {
                        if ($previous -ne $app.MainWindowTitle -or [Math]::Abs($oldClock-$prior) -gt 0.05) { throw 'Lost paused state after timeout' }
                    }
                    if (!$app.MainWindowTitle.Contains('再生中')) { Invoke-PlayerButton '再生' }
                    Wait-ForControl { if ($app.MainWindowTitle.StartsWith("$old  ・  再生中")) { $true } } 'old player resumed' 8 | Out-Null
                    $moving=Get-PlayerRange '再生位置'
                    $from=$moving.Current.Value
                    Wait-ForControl { if ($moving.Current.Value -ge $from+0.6) { $true } } 'old movie advancing' 8 | Out-Null
                    Write-Host "RECOVERY old=$old prior=$prior retained=$oldClock from=$from to=$($moving.Current.Value) PID=$($app.Id) HWND=$($app.MainWindowHandle)"
                    Select-LocalSample '開く' $movies[$n]
                } else {
                    # The first launch has no previous player.
                    if (Find-NamedElement $window '動画を開く') { Select-LocalSample '動画を開く' $movies[$n] }
                    else { Select-LocalSample '開く' $movies[$n] }
                }
                Confirm-Playback29 $n
                Write-Host "RETRIED attempt=$step target=$n PID=$($app.Id) HWND=$($app.MainWindowHandle) title=$($app.MainWindowTitle)"
            }
            $mode = "session $session stage $step movie $n"
            Write-Host ("{0}: {1} -> {2} in {3:F2}s" -f $mode,$previous,$app.MainWindowTitle,$watch.Elapsed.TotalSeconds)
            $position = Pause-AtStart -Exact
            Write-Host "After rewind optimistic position $($position.Current.Value)"
            Confirm-Paused29 0 $colors[$n][0]
            foreach ($target in 5,10,15,10,5,0,5) {
                $position.SetValue($target)
                Confirm-Paused29 $target $colors[$n][$target/5]
            }
            $frozen = $position.Current.Value
            Start-Sleep -Milliseconds 550
            if ([Math]::Abs($position.Current.Value-$frozen) -gt 0.02) { throw 'Paused clock moved' }
            if ($step -lt 3) {
                Test-Restore29
                Confirm-Paused29 5 $colors[$n][1]
                Get-Picture29 "movie-$n"
            }
            Invoke-PlayerButton '再生'
            Wait-ForControl { if ($app.MainWindowTitle.Contains('再生中') -and $position.Current.Value -gt 5.25) { $true } } 'continued progress after pause' 8 | Out-Null
            $pre = $position.Current.Value
            $position.SetValue($pre+5)
            Wait-ForControl { if ($position.Current.Value -ge $pre+4.8) { $true } } 'live forward seek' 4 | Out-Null
            $post = $position.Current.Value
            $position.SetValue($post-5)
            Wait-ForControl { if ($position.Current.Value -le $post-4.1) { $true } } 'live backward seek' 4 | Out-Null
            Write-Host ("Live seek {0:F3} -> {1:F3} -> {2:F3}" -f $pre,$post,$position.Current.Value)
            Test-PlaybackSpeed 'After two live seeks' 1
            if ($step % 2 -eq 0) {
                Invoke-PlayerButton '一時停止'
                Wait-ForControl { if ($app.MainWindowTitle.Contains('一時停止')) { $true } } 'pause before switch' | Out-Null
            }
        }
        Close-Player29
    } catch {
        $app.Refresh()
        Write-Host "Failure at $mode, title $($app.MainWindowTitle), PID $($app.Id), foreground $([TrialPlayerWindow]::GetForegroundWindow()), HWND $handle, exited $($app.HasExited)"
        if (!$app.HasExited -and $handle -ne [IntPtr]::Zero) {
            Get-Picture29 'review'
            foreach ($msg in $mediaErrors) { if (Find-NamedElement $window $msg) { Write-Host "Player status $msg" } }
        }
        throw
    } finally {
        if (!$app.HasExited) { $app.Kill(); $app.WaitForExit(10000) | Out-Null }
        $app.Dispose()
    }
}
Write-Host 'All rounds completed; minimize/restore only. See powercfg /a for sleep capability.'
Write-Host "Startup timeouts $startupTimeouts"
if ($startupTimeouts) { throw "Retries succeeded after $startupTimeouts startup timeouts. Review the original failures." }
} finally {
    if ($resizeDisplay) { [PlayerDisplay]::Resize($initialDisplay.Width,$initialDisplay.Height) }
    [void][PlayerDisplay]::SetThreadDpiAwarenessContext($dpiContext)
    Stop-Transcript
}
