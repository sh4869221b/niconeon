$ErrorActionPreference = 'Stop'
. ./tools/smoke.ps1 -PrepareOnly
$report = (New-Item -ItemType Directory dist/evidence).FullName
Start-Transcript -Path "$report/recovery.txt"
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
function Read-Diagnostic29([int]$Step, [string]$Code) {
    if ([TrialPlayerWindow]::GetForegroundWindow() -ne $handle) { Show-Player29 }
    Invoke-PlayerMenuItem 'バージョン情報'
    $owner=$handle
    $original=$window
    $handle=Wait-ForControl {
        $info=[TrialPlayerWindow]::Find($app.Id,$owner,'バージョン情報')
        if ($info -ne [IntPtr]::Zero -and ![TrialPlayerWindow]::IsIconic($info)) { $info }
    } 'unique owned package window' 8
    $window=[Windows.Automation.AutomationElement]::FromHandle($handle)
    try {
        if ([TrialPlayerWindow]::GetForegroundWindow() -ne $handle) {
            Write-Host "Reading the owned package window by UI Automation, foreground=$([TrialPlayerWindow]::GetForegroundWindow()) owned=$handle"
        }
        Invoke-PlayerButton '診断情報を表示'
        Wait-ForControl { Find-NamedElement $window "エラー分類　$Code" } 'packaged status preview' 6 | Out-Null
        $items=$window.FindAll([Windows.Automation.TreeScope]::Descendants,[Windows.Automation.Condition]::TrueCondition)
        $names=@($items | ForEach-Object { $_.Current.Name })
        if ($names -cnotcontains ("コミット　"+(Get-Content "$folder/SOURCE.txt" -Raw).Trim())) { throw 'Unexpected diagnostic source' }
        $fields=foreach ($prefix in '再生経路','段階','経過','エラー分類') {
            $match=@($names | Where-Object { $_.StartsWith($prefix+'　') })
            if ($match.Count -ne 1 -or $match[0].Length -gt 48 -or $match[0] -match '[\\/:@.]') {
                throw "Expected a single anonymous diagnostic field $prefix"
            }
            $match[0]
        }
        Write-Host "DIAGNOSTICS attempt=$Step PID=$($app.Id) $($fields -join ' | ')"
    } finally {
        Invoke-PlayerButton '閉じる'
        $handle=$owner
        $window=$original
        Wait-ForControl { if ([TrialPlayerWindow]::Find($app.Id,$owner,'バージョン情報') -eq [IntPtr]::Zero) { $true } } 'diagnostic closed' 8 | Out-Null
        if ([TrialPlayerWindow]::GetForegroundWindow() -ne $handle) { Show-Player29 }
    }
}
Write-Host "Source $(Get-Content "$folder/SOURCE.txt"), EXE $((Get-FileHash $exe).Hash)"
$mode = 'repeat'
$startupTimeouts = 0
$session = 1
. "$PSScriptRoot/desk-29.ps1"
'utc,pid,hwnd,step,movie,paused,totalSeconds,timeouts,privateBytes,handles,threads,media,route,priorPaused' | Set-Content "$report/recovery.csv"
    $app = Start-Process -FilePath $exe -WorkingDirectory $folder -PassThru -ArgumentList ('--profile-dir "{0}"' -f $profile)
    $handle = [IntPtr]::Zero
    try {
        $handle = Wait-ForControl { if ($app.MainWindowHandle -ne 0) { $app.MainWindowHandle } } 'player'
        $window = [Windows.Automation.AutomationElement]::FromHandle($handle)
        Wait-ForControl { Find-NamedElement $window '動画を開く' } 'empty player' | Out-Null
        [TrialWindow]::Resize($app.Id,$handle,40,40,1060,720)
        Write-Host "Session $session, PID $($app.Id), HWND $handle, foreground $([TrialPlayerWindow]::GetForegroundWindow())"
        Show-Player29
        $order = @(0) + @(1,2,0,2,1,0)*16
        foreach ($step in 0..($order.Length-1)) {
            $n = $order[$step]
            # Six distinct directed pairs per block. Alternate playback state
            # every block and entry route every two blocks. Each of the 24
            # combinations is exercised four times in the same process.
            $pauseAfter = (($step+[Math]::Floor($step/6))%2 -eq 0)
            $picker = ($step -gt 0 -and ($step+[Math]::Floor(($step-1)/12))%2 -eq 0)
            $route=if ($step -eq 0) { 'first' } elseif ($picker) { 'picker' } else { 'OLE' }
            if ([TrialPlayerWindow]::GetForegroundWindow() -ne $handle) { Show-Player29 }
            $app.Refresh()
            $previous = $app.MainWindowTitle
            $prior = if ($step -gt 0) { (Get-PlayerRange '再生位置').Current.Value } else { -1 }
            $watch = [Diagnostics.Stopwatch]::StartNew()
            if ($step -eq 0) { Select-LocalSample '動画を開く' $movies[$n] }
            elseif ($picker) { Select-LocalSample '開く' $movies[$n] }
            else { Send-LocalDrop $movies[$n] }
            try {
                Confirm-Playback29 $n
            } catch {
                if (!$_.Exception.Message.Contains('動画の準備がタイムアウトしました。') -or $app.HasExited -or $app.MainWindowHandle -ne $handle) { throw }
                $startupTimeouts++
                Write-Host "TIMEOUT attempt=$step target=$n seconds=$($watch.Elapsed.TotalSeconds) PID=$($app.Id) HWND=$handle before=$previous now=$($app.MainWindowTitle)"
                Get-Picture29 "timeout-$step"
                Read-Diagnostic29 $step 'START_TIMEOUT'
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
                    if ($moving.Current.Value -lt 2.5) {
                        $oldPicture = Test-SeekPicture 0 $colors[$order[$step-1]][0] -Playing
                        Write-Host "RECOVERED-PICTURE attempt=$step old=$old $oldPicture"
                    } else {
                        Write-Host "RECOVERED-PICTURE attempt=$step old=$old beyond initial cue window"
                    }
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
            if ($pauseAfter) {
                Invoke-PlayerButton '一時停止'
                Wait-ForControl { if ($app.MainWindowTitle.Contains('一時停止')) { $true } } 'controlled pause' | Out-Null
                Start-Sleep -Milliseconds 280
            }
            $app.Refresh()
            $row = '{0:o},{1},{2},{3},{4},{5},{6:F3},{7},{8},{9},{10},{11},{12},{13}' -f [DateTime]::UtcNow,$app.Id,$handle,$step,$n,$pauseAfter,$watch.Elapsed.TotalSeconds,$startupTimeouts,$app.PrivateMemorySize64,$app.HandleCount,$app.Threads.Count,(Get-PlayerRange '再生位置').Current.Value,$route,$previous.Contains('一時停止')
            Add-Content "$report/recovery.csv" $row
        }
        if ($app.MainWindowTitle.Contains('一時停止')) {
            Invoke-PlayerButton '再生'
            Wait-ForControl { if ($app.MainWindowTitle.Contains('再生中')) { $true } } 'resume after all switches' | Out-Null
        }
        Test-PlaybackSpeed 'After 96 switches' 1
        Read-Diagnostic29 $order.Length 'なし'
        Close-Player29
        Write-Host "All changes completed. Player timeouts $startupTimeouts"
        if ($startupTimeouts) { throw "Recovered after $startupTimeouts timeout events. Review the recorded failures." }
    } catch {
        Write-Host "FINAL FAILURE $mode PID=$($app.Id) title=$($app.MainWindowTitle) exited=$($app.HasExited)"
        if (!$app.HasExited -and $handle -ne [IntPtr]::Zero) { Get-Picture29 'last' }
        throw
    } finally {
        if (!$app.HasExited) { $app.Kill(); $app.WaitForExit(10000) | Out-Null }
        $app.Dispose()
        Reset-Desktop29
        Stop-Transcript
    }
