param([switch]$CheckCtrlO, [switch]$Diagnose)
# Probe the one previously observed startup error. Compare the same bytes
# and the same EXE under Japanese and ASCII paths. In every case use
# the normal profile code and a new isolated APPDATA for just that player.
# Control for launch route and DPI, with reversed order on repeat.
. "$PSScriptRoot/smoke.ps1" -PrepareOnly
. "$PSScriptRoot/player-display.ps1"
. "$PSScriptRoot/preset-smoke.ps1" -KeysOnly
. "$PSScriptRoot/windows-input-desktop.ps1"

Write-Host "Extracted x64 EXE SHA256 $((Get-FileHash -LiteralPath $exe).Hash)"
if ($Diagnose) {
    if (!$CheckCtrlO) { throw 'Diagnostic mode needs the keyboard comparison' }
    Write-Host 'The reference EXE above is not used for the following diagnostic run.'
    $exe = & "$PSScriptRoot/windows-input-diagnose.ps1"
}
$failures = [Collections.Generic.List[string]]::new()
$initialTimeouts = [Collections.Generic.List[string]]::new()
$hash = (Get-FileHash -LiteralPath $clip).Hash
Write-Host "Source SHA256 $hash"
function Test-PathLaunch([string]$Kind,[string]$Route,[int]$Pass) {
    $tag = "$dpi-$Pass-$Route-$Kind"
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
    New-Item -ItemType Directory -Path $trial | Out-Null
    $startParams = @{FilePath=$exe; WorkingDirectory=$folder; Environment=@{APPDATA=$trial; LOCALAPPDATA=$trial}; PassThru=$true}
    if ($Diagnose) { $startParams.Environment.NICON_W28_TEST = '1' }
    if ($Route -eq 'Argument') { $startParams.ArgumentList = ('"{0}"' -f $video) }
    $app = Start-Process @startParams
    $watch = [TrialPicker]::Watch($app)
    try {
        $handle = Wait-ForControl { if ($app.MainWindowHandle -ne 0) { $app.MainWindowHandle } } 'main window'
        $window = [Windows.Automation.AutomationElement]::FromHandle($handle)
        $actual = [PlayerDisplay]::GetDpiForWindow($handle)
        if ($actual -ne $dpi) { throw "Expected $dpi DPI, window got $actual" }
        $front = (Get-Process -Id ([InputDesktop]::ForegroundPid()) -ErrorAction SilentlyContinue).ProcessName
        Write-Host "$tag foreground=$front, $actual DPI, $dir / $name"
        if ($Route -eq 'Picker') {
            Wait-ForControl { Find-NamedElement $window '動画を開く' } 'normal startup' 10 | Out-Null
        }
        # The initial rectangle can still refer to the smaller desktop.
        # Position the test player completely within the current display.
        [TrialWindow]::Resize($app.Id, $handle, 40, 40, 1040*$dpi/96, 610*$dpi/96)
        [InputDesktop]::Raise($handle,$app.Id,$true)
        Start-Sleep -Milliseconds 600
        if ([TrialPlayerWindow]::GetForegroundWindow() -ne $handle) {
            $bounds = $window.Current.BoundingRectangle
            $x = $bounds.Left + $bounds.Width/2
            $y = $bounds.Top + 54*$dpi/96
            Write-Host "$tag player $bounds, guarded click at header $x,$y"
            [TrialDrop]::Pointer($app.Id,$x,$y,$x,$y)
        }
        Wait-ForControl { if ([TrialPlayerWindow]::GetForegroundWindow() -eq $handle) { $true } } 'player in foreground' 4 | Out-Null
        Write-Host "$tag focused player before validation"
        if ($Route -eq 'Picker') { Select-LocalSample '動画を開く' $video }
        $elapsed = [Diagnostics.Stopwatch]::StartNew()
        $initial = Wait-ForControl {
            if ($app.MainWindowTitle.Contains('再生エラー')) {
                if ($CheckCtrlO -and (Find-NamedElement $window '動画の準備がタイムアウトしました。別の動画を開いてください。')) {
                    return 'timeout'
                }
                throw $app.MainWindowTitle
            }
            if ($app.MainWindowTitle.StartsWith("$name  ・  再生中")) { 'playing' }
        } 'playing the named video' 30 # Player timeout is 20 seconds of visible time.
        if ($CheckCtrlO) {
            if ($initial -eq 'timeout') {
                # Keep the initial failure visible, even if the same process can
                # now reopen exactly the same file via the normal picker.
                $initialTimeouts.Add($tag)
                if ($Diagnose) {
                    $state = Get-Content -LiteralPath (Join-Path $trial 'player-state.txt') -Raw
                    Write-Host "$tag diagnostic on timeout: $state"
                }
                $next = $video
                Write-Warning "$tag playback preparation timeout, Ctrl+O will reopen the exact same file"
            } else {
                $next = Join-Path $box.FullName '続きの動画　第二話.mp4'
                Copy-Item -LiteralPath $clip -Destination $next
                Write-Host "$tag initially playing, Ctrl+O to open the Japanese sibling"
            }
            if ((Get-FileHash -LiteralPath $next).Hash -ne $hash) { throw 'Changed bytes' }
            [InputDesktop]::Press($handle, $app.Id, 79, 17)
            Submit-LocalSample $next
            $nextName = [IO.Path]::GetFileName($next)
            Wait-ForControl {
                if ($app.MainWindowTitle.StartsWith("$nextName  ・  再生中")) { $true }
            } 'playing after Ctrl+O' 30 | Out-Null
            Wait-ForSwitch $next
            $elapsed.Restart()
            Write-Host "$tag Ctrl+O after $initial, same PID $($app.Id) target $nextName"
        }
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
        if ($Diagnose -and (Test-Path -LiteralPath (Join-Path $trial 'player-state.txt'))) {
            Write-Host "$tag final diagnostic file: $(Get-Content -LiteralPath (Join-Path $trial 'player-state.txt') -Raw)"
        }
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
    $passes = if ($CheckCtrlO) { 1,2,3 } else { 1,2 }
    foreach ($pass in $passes) {
        $order = if ($pass -ne 2) { 'JP','ASCII' } else { 'ASCII','JP' }
        $routes = if ($CheckCtrlO) { 'Argument' } elseif ($pass -eq 1) { 'Picker','Argument' } else { 'Argument','Picker' }
        foreach ($route in $routes) {
            foreach ($kind in $order) { Test-PathLaunch $kind $route $pass }
        }
    }
}
if ($CheckCtrlO) {
    Write-Host "Initial argument timeouts: $($initialTimeouts.Count) [$($initialTimeouts -join ', ')], Ctrl+O/control failures: $($failures.Count)"
}
if ($failures.Count) { throw ($failures -join [Environment]::NewLine) }
