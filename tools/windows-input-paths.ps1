# Probe the one previously observed startup error. Compare the same bytes
# and the same EXE under Japanese and ASCII paths. Bring the player to
# the foreground for the last two pairs, before measuring the clock.
. "$PSScriptRoot/smoke.ps1" -PrepareOnly
. "$PSScriptRoot/player-display.ps1"
. "$PSScriptRoot/preset-smoke.ps1" -KeysOnly
. "$PSScriptRoot/windows-input-desktop.ps1"

Write-Host "Extracted x64 EXE SHA256 $((Get-FileHash -LiteralPath $exe).Hash)"
$failures = [Collections.Generic.List[string]]::new()
$hash = (Get-FileHash -LiteralPath $clip).Hash
Write-Host "Source SHA256 $hash"
function Test-PathLaunch([string]$Kind,[string]$Pass) {
    $tag = "$dpi-$Pass-$Kind"
    $jp = $Kind -eq 'JP'
    $dir = if ($jp) { "日本語の動画 $dpi" } else { "Local folder $dpi" }
    $name = if ($jp) { '夜の街　第一話 ＃１.mp4' } else { 'Episode 01.mp4' }
    $profile = if ($jp) { "試用 $dpi" } else { "Trial $dpi" }
    $root = New-Item -ItemType Directory -Path (Join-Path $folder $tag)
    $box = New-Item -ItemType Directory -Path (Join-Path $root.FullName $dir)
    $video = Join-Path $box.FullName $name
    $trial = Join-Path $root.FullName $profile
    Copy-Item -LiteralPath $clip -Destination $video
    if ((Get-FileHash -LiteralPath $video).Hash -ne $hash) { throw 'Wrong video bytes' }
    $window = $null
    $app = Start-Process -FilePath $exe -WorkingDirectory $folder -ArgumentList ('--profile-dir "{0}" "{1}"' -f $trial,$video) -PassThru
    $watch = [TrialPicker]::Watch($app)
    try {
        $handle = Wait-ForControl { if ($app.MainWindowHandle -ne 0) { $app.MainWindowHandle } } 'main window'
        $window = [Windows.Automation.AutomationElement]::FromHandle($handle)
        $actual = [PlayerDisplay]::GetDpiForWindow($handle)
        if ($actual -ne $dpi) { throw "Expected $dpi DPI, window got $actual" }
        $front = (Get-Process -Id ([InputDesktop]::ForegroundPid()) -ErrorAction SilentlyContinue).ProcessName
        Write-Host "$tag foreground=$front, $actual DPI, $dir / $name"
        if ($Pass -in 'third','fourth') {
            [InputDesktop]::Raise($handle,$app.Id,$true)
            Start-Sleep -Milliseconds 300
            if ([TrialPlayerWindow]::GetForegroundWindow() -ne $handle) {
                $bounds = $window.Current.BoundingRectangle
                $x = $bounds.Left + $bounds.Width/2
                $y = $bounds.Top + 17*$dpi/96
                [TrialDrop]::Pointer($app.Id,$x,$y,$x,$y)
            }
            Wait-ForControl { if ([TrialPlayerWindow]::GetForegroundWindow() -eq $handle) { $true } } 'player in foreground' 4 | Out-Null
            Write-Host "$tag focused player before validation"
        }
        $elapsed = [Diagnostics.Stopwatch]::StartNew()
        Wait-ForControl {
            if ($app.MainWindowTitle.Contains('再生エラー')) { throw $app.MainWindowTitle }
            if ($app.MainWindowTitle.StartsWith("$name  ・  再生中")) { $true }
        } 'playing the named video' 30 | Out-Null # Player timeout is 20 seconds of visible time.
        $position = Get-PlayerRange '再生位置'
        $start = $position.Current.Value
        $at = Wait-ForControl {
            if ($app.MainWindowTitle.Contains('再生エラー')) { throw $app.MainWindowTitle }
            if ($position.Current.Value -gt $start+0.65) { $position.Current.Value }
        } 'moving clock' 6
        Write-Host "$tag $($app.MainWindowTitle) $start -> $at seconds, wait $($elapsed.Elapsed.TotalSeconds)s"
    } catch {
        $failures.Add("$tag $_")
        Write-Warning "$tag $_"
        Write-Host "Failure foreground $((Get-Process -Id ([InputDesktop]::ForegroundPid()) -ErrorAction SilentlyContinue).ProcessName)"
        if (!$app.HasExited -and $window) {
            foreach ($errorText in $mediaErrors + '音声出力先がありません。Windows の音声設定を確認してください（0xC00D36FA）') {
                if (Find-NamedElement $window $errorText) { Write-Host "$tag media status: $errorText" }
            }
        }
    } finally {
        $watch.Dispose()
        if (!$app.HasExited -and (!$app.CloseMainWindow() -or !$app.WaitForExit(10000))) {
            $failures.Add("$tag Could not close player")
            $app.Kill()
            $app.WaitForExit(10000) | Out-Null
        }
        if ($app.ExitCode -ne 0) { $failures.Add("$tag exit code $($app.ExitCode)") }
        $app.Dispose()
    }
}

Test-DisplayScales {
    param($dpi)
    if ($dpi -eq 96) {
        Test-PathLaunch JP warmup
        return
    }
    foreach ($pass in 'first','second','third','fourth') {
        if ($pass -eq 'third') {
            $foreground = [TrialPlayerWindow]::GetForegroundWindow()
            $frontProcess = Get-Process -Id ([InputDesktop]::ForegroundPid()) -ErrorAction SilentlyContinue
            if ($frontProcess.ProcessName -eq 'WWAHost') {
                $front = [Windows.Automation.AutomationElement]::FromHandle($foreground)
                if ($front.Current.Name -eq 'Microsoft account' -and $front.Current.ClassName -eq 'Windows.UI.Core.CoreWindow' -and
                    $front.Current.ProcessId -eq $frontProcess.Id) {
                    [InputDesktop]::RequestClose($foreground, $frontProcess.Id)
                    Start-Sleep -Milliseconds 2000
                    Write-Host "Dismissed optional hosted welcome: $([TrialPlayerWindow]::GetForegroundWindow() -ne $foreground)"
                }
            }
        }
        $order = if ($pass -in 'first','third') { 'JP','ASCII' } else { 'ASCII','JP' }
        foreach ($kind in $order) { Test-PathLaunch $kind $pass }
    }
}
if ($failures.Count) { throw ($failures -join [Environment]::NewLine) }
