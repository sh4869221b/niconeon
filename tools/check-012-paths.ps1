# Only disposable single-display hosted desktops and original ZIPs. No real user profile.
$ErrorActionPreference = 'Stop'
$batch = [int]$env:TRIAL_BATCH
if ($batch -notin 1..5 -or $env:RUNNER_ENVIRONMENT -ne 'github-hosted' -or !$IsWindows) { throw 'Wrong host or batch' }
$os = Get-CimInstance Win32_OperatingSystem
Write-Host "OS $($os.Caption) $($os.BuildNumber) $env:RUNNER_ARCH batch $batch"
if ($batch -le 4 -and ($os.Caption -notlike '*Windows 11*' -or $env:RUNNER_ARCH -ne 'ARM64')) { throw 'Windows 11 ARM64 required' }
if ($batch -eq 5 -and $env:RUNNER_ARCH -ne 'X64') { throw 'Windows x64 control required' }
$root012 = $PSScriptRoot
. ./tools/smoke.ps1 -PrepareOnly
. ./tools/player-display.ps1
. ./tools/playing-rate-smoke.ps1
. "$root012/check-012-input.ps1"
$players = @{'0.1.11'=(Join-Path $env:RUNNER_TEMP 'released011/NiconeonMyGo.exe'); '0.1.12'=$exe}
foreach ($player in $players.Values) {
    if ((Get-AuthenticodeSignature -LiteralPath $player).Status -ne 'NotSigned') { throw 'Unexpected signature' }
}
$timeoutText = '動画の準備がタイムアウトしました。別の動画を開いてください。'
$rows = [Collections.Generic.List[object]]::new()
$movies = @{}
foreach ($kind in 'JP','ASCII') {
    $dir = if ($kind -eq 'JP') { '日本語の動画 01' } else { 'Local folder 01' }
    $name = if ($kind -eq 'JP') { '夜の街　第一話 ＃１.mp4' } else { 'Episode 01.mp4' }
    $box = New-Item -ItemType Directory -Path (Join-Path $folder $dir)
    $movies[$kind] = Join-Path $box.FullName $name
    Copy-Item -LiteralPath $clip -Destination $movies[$kind]
    if ((Get-FileHash -LiteralPath $movies[$kind]).Hash -ine '00ef83586e440c59e7946d94490c2d5b64933dfbe795e82a87a314e24bf57ec1') { throw 'Wrong video' }
}

function Wait-Movie012([switch]$Retry) {
    $observed = @{preparing=$false}
    Wait-ForControl {
        if ($app.MainWindowTitle.StartsWith("$name  ・  再生中")) { return 'playing' }
        if ($app.MainWindowTitle.Contains('準備中')) { $observed.preparing=$true }
        if ($app.MainWindowTitle.Contains('再生エラー')) {
            if (Find-NamedElement $window $timeoutText) {
                # A retry can briefly show the previous error while opening the same file.
                if (!$Retry -or $observed.preparing) { return 'timeout' }
            } else {
                foreach ($e in $mediaErrors) { if (Find-NamedElement $window $e) { throw $e } }
            }
        }
    } 'playing the named clip or explicit preparation timeout' 32
}

function Confirm-Motion012 {
    Wait-ForSwitch $movie
    $range = Get-PlayerRange '再生位置'
    $initial = $range.Current.Value
    Wait-ForControl { if ($range.Current.Value -gt $initial + 0.18) { $true } } 'motion after opening' 5 | Out-Null
    $open = (Find-NamedElement $window '開く').Current.BoundingRectangle
    $right = (Find-NamedElement $window 'メニュー').Current.BoundingRectangle.Right
    $bottom = (Find-NamedElement $window '再生位置').Current.BoundingRectangle.Top
    $image = [Drawing.Bitmap]::new([int]($right - $open.Left), [int]($bottom - $open.Bottom))
    $g = [Drawing.Graphics]::FromImage($image)
    try {
        $t = [Diagnostics.Stopwatch]::StartNew()
        do {
            [void][PlayerDisplay]::Client($handle,$app.Id)
            $g.CopyFromScreen($open.Left, $open.Bottom, 0, 0, $image.Size)
            $marker = Read-PlayingMarker $image
            $clock = $range.Current.Value
            if ($null -eq $row.firstFrame) {
                $row.firstFrame = [Math]::Round($marker,3)
                $row.firstClock = [Math]::Round($clock,3)
            }
            $row.lastFrame = [Math]::Round($marker,3)
            $row.lastClock = [Math]::Round($clock,3)
            if ($marker -gt $row.firstFrame + 0.6 -and $clock -gt $row.firstClock + 0.6) { return }
            Start-Sleep -Milliseconds 240
        } while ($t.Elapsed.TotalSeconds -lt 5)
        throw 'Video marker or playback clock stopped'
    } finally { $g.Dispose(); $image.Dispose() }
}

function Confirm-Foreground012 {
    if ([TrialPlayerWindow]::GetForegroundWindow() -ne $handle) {
        [InputDesktop]::Raise($handle,$app.Id,$true)
        Start-Sleep -Milliseconds 350
    }
    if ([TrialPlayerWindow]::GetForegroundWindow() -ne $handle) {
        $b = $window.Current.BoundingRectangle
        $y = $b.Top + 54*$dpi/96
        Write-Host "Focus check: foreground $((Get-Process -Id ([InputDesktop]::ForegroundPid()) -ErrorAction SilentlyContinue).ProcessName), expected player $b"
        foreach ($fraction in 0.5,0.25,0.74) {
            $x = $b.Left + $b.Width*$fraction
            try { [TrialDrop]::Move($app.Id,$x,$y) } catch { continue }
            [TrialDrop]::Pointer($app.Id,$x,$y,$x,$y)
            break
        }
    }
    Wait-ForControl { if ([TrialPlayerWindow]::GetForegroundWindow() -eq $handle) { $true } } 'player in foreground' 5 | Out-Null
}

function Test-Launch012([string]$Version,[string]$Kind,[string]$Route,[int]$Pass) {
    $movie = (Resolve-Path -LiteralPath $movies[$Kind]).ProviderPath
    if ($movie.Contains('/')) { throw 'Require native Windows paths' }
    $name = [IO.Path]::GetFileName($movie)
    $tag = "$batch-$dpi-$Pass-$Route-$Kind-$Version"
    $profile = New-Item -ItemType Directory -Path (Join-Path $folder $tag)
    $player = $players[$Version]
    $row = [ordered]@{ batch=$batch; ordinal=($rows.Count+1); dpi=$dpi; pass=$Pass; route=$Route; path=$Kind; version=$Version
        initial='unobserved'; initialMs=$null; retry='none'; retryMs=$null; firstClock=$null; lastClock=$null
        restart='none'; restartMs=$null; retryMotion=$false; firstFrame=$null; lastFrame=$null; exit=$null; result='pending'; phase='launch'; reason='' }
    $args012 = @{FilePath=$player; WorkingDirectory=(Split-Path $player); PassThru=$true
        Environment=@{APPDATA=$profile.FullName; LOCALAPPDATA=$profile.FullName}}
    if ($Route -in 'Argument','Unchanged') { $args012.ArgumentList = ('"{0}"' -f $movie) }
    $elapsed = [Diagnostics.Stopwatch]::StartNew()
    $app = Start-Process @args012
    $watch = [TrialPicker]::Watch($app)
    try {
        $handle = Wait-ForControl { if ($app.MainWindowHandle -ne 0) { $app.MainWindowHandle } } 'main window'
        $window = [Windows.Automation.AutomationElement]::FromHandle($handle)
        if ([PlayerDisplay]::GetDpiForWindow($handle) -ne $dpi) { throw 'Incorrect window DPI' }
        # Unchanged = do not resize, raise or automate the player before it
        # reaches a first playback state. The argument bytes are identical.
        if ($Route -ne 'Unchanged') {
            [TrialWindow]::Resize($app.Id, $handle, 40, 40, 1040*$dpi/96, 620*$dpi/96)
            [InputDesktop]::Raise($handle,$app.Id,$true)
            Start-Sleep -Milliseconds 500
            Confirm-Foreground012
        }
        if ($Route -notin 'Argument','Unchanged') {
            $row.phase='input'
            Wait-ForControl { Find-NamedElement $window '動画を開く' } 'idle player' 10 | Out-Null
            if ($Route -eq 'Picker') { Select-LocalSample '動画を開く' $movie }
            elseif ($Route -eq 'Drop') { Send-LocalDrop $movie }
            else { throw 'Unknown input route' }
            $elapsed.Restart()
        }
        $row.phase='initial'
        $row.initial = Wait-Movie012
        $row.initialMs = $elapsed.ElapsedMilliseconds
        if ($Route -eq 'Unchanged') {
            # Only align the capture area after observing the initial outcome.
            [TrialWindow]::Resize($app.Id, $handle, 40, 40, 1040*$dpi/96, 620*$dpi/96)
            [InputDesktop]::Raise($handle,$app.Id,$true)
            Start-Sleep -Milliseconds 500
            Confirm-Foreground012
        }
        if ($row.initial -eq 'timeout') {
            Write-Warning "$tag explicit player timeout, PID=$($app.Id), HWND=$handle, reopening same file with Ctrl+O"
            $row.phase='Ctrl+O'
            Confirm-Foreground012
            [InputDesktop]::Press($handle, $app.Id, 79, 17)
            Submit-LocalSample $movie
            $elapsed.Restart()
            $row.retry = Wait-Movie012 -Retry
            $row.retryMs = $elapsed.ElapsedMilliseconds
            if ($app.MainWindowHandle -ne $handle) { throw 'Changed window during in-process retry' }
            if ($row.retry -eq 'playing') {
                $row.phase='retry motion'
                Confirm-Motion012
                $row.retryMotion=$true
                foreach ($key in 'firstFrame','lastFrame','firstClock','lastClock') { $row[$key]=$null }
            }
            if ($row.retry -in 'playing','timeout') {
                Write-Host "$tag Ctrl+O=$($row.retry). Test a restart in the same profile and pick the same movie."
                $row.phase='restart'
                $oldPid=$app.Id
                if (!$app.CloseMainWindow() -or !$app.WaitForExit(8000) -or $app.ExitCode -ne 0) { throw 'Exit for the restart control failed' }
                $watch.Dispose()
                $app.Dispose()
                $args012.Remove('ArgumentList')
                $app = Start-Process @args012
                $watch = [TrialPicker]::Watch($app)
                $handle = Wait-ForControl { if ($app.MainWindowHandle -ne 0) { $app.MainWindowHandle } } 'restarted window'
                $window = [Windows.Automation.AutomationElement]::FromHandle($handle)
                if ([PlayerDisplay]::GetDpiForWindow($handle) -ne $dpi) { throw 'Incorrect DPI on restart' }
                Wait-ForControl { Find-NamedElement $window '動画を開く' } 'idle player after restart' 10 | Out-Null
                [TrialWindow]::Resize($app.Id,$handle,40,40,1040*$dpi/96,620*$dpi/96)
                [InputDesktop]::Raise($handle,$app.Id,$true)
                Start-Sleep -Milliseconds 500
                Confirm-Foreground012
                Write-Host "$tag original PID=$oldPid new PID=$($app.Id), unchanged media and profile"
                Select-LocalSample '動画を開く' $movie
                $elapsed.Restart()
                $row.restart = Wait-Movie012
                $row.restartMs = $elapsed.ElapsedMilliseconds
                if ($row.restart -ne 'playing') { throw 'Same file still failed in the idle player after restarting' }
            }
        }
        $row.phase='motion'
        if ($app.MainWindowHandle -ne $handle) { throw 'Window identity changed' }
        Confirm-Motion012
        $row.phase='close'
        $row.result = if ($row.retryMotion -and $row.restart -eq 'playing') { 'recovered' } elseif ($row.retry -eq 'timeout' -and $row.restart -eq 'playing') { 'restarted' } else { 'pass' }
    } catch {
        $row.reason=$_.Exception.Message
        $row.result='failure'
        Write-Warning "$tag $($row.phase) $($row.reason) at $($_.ScriptStackTrace)"
    } finally {
        if (!$app.HasExited -and (!$app.CloseMainWindow() -or !$app.WaitForExit(10000))) {
            $row.result='failure'; $row.reason+=' Unable to close normally'
            if (!$app.HasExited) { $app.Kill(); [void]$app.WaitForExit(10000) }
        }
        $watch.Dispose()
        $row.exit=$app.ExitCode
        if ($row.exit -ne 0) { $row.result='failure'; $row.reason+=' Nonzero exit' }
        $app.Dispose()
        $rows.Add([PSCustomObject]$row)
        $line = ConvertTo-Json -InputObject $row -Compress
        Write-Host "OBS012 $line"
        Add-Content -LiteralPath dist/observations.jsonl -Value $line -Encoding utf8
    }
}

function Test-DisplayOrder012([scriptblock]$Test) {
    if ([PlayerDisplay]::GetSystemMetrics(80) -ne 1) { throw 'Need one display' }
    $previous = [PlayerDisplay]::SetThreadDpiAwarenessContext([IntPtr](-4))
    if ($previous -eq [IntPtr]::Zero) { throw 'Need a DPI-aware desktop' }
    try {
        $mode = [PlayerDisplay]::Current()
        Write-Host "Original display $mode"
        $resize = $mode.Width -lt 1500 -or $mode.Height -lt 950
        if ($resize) {
            [PlayerDisplay]::Resize(1920, 1080)
            Start-Sleep -Milliseconds 700
        }
        try {
            $original = [PlayerDisplay]::Scale()
            try {
                $order012 = if ($batch -in 2,3) { 144,96 } else { 96,144 }
                foreach ($dpi in $order012) {
                    [PlayerDisplay]::SetScale($original + ($dpi - 96) / 24)
                    Start-Sleep -Milliseconds 700
                    & $Test $dpi
                }
            } finally { [PlayerDisplay]::SetScale($original) }
        } finally {
            if ($resize) { [PlayerDisplay]::Resize($mode.Width, $mode.Height) }
        }
    } finally { [void][PlayerDisplay]::SetThreadDpiAwarenessContext($previous) }
}

Test-DisplayOrder012 {
    param($dpi)
    $foreground = [TrialPlayerWindow]::GetForegroundWindow()
    $frontProcess = Get-Process -Id ([InputDesktop]::ForegroundPid()) -ErrorAction SilentlyContinue
    Write-Host "Disposable host at $dpi DPI, foreground process $($frontProcess.ProcessName)"
    if ($frontProcess.ProcessName -eq 'WWAHost') {
        $front = [Windows.Automation.AutomationElement]::FromHandle($foreground)
        if ($front.Current.Name -eq 'Microsoft account' -and $front.Current.ClassName -eq 'Windows.UI.Core.CoreWindow' -and
            $front.Current.ProcessId -eq $frontProcess.Id) {
            [InputDesktop]::RequestClose($foreground, $frontProcess.Id)
            Start-Sleep -Milliseconds 2000
            Write-Host "Dismissed optional hosted welcome: $([TrialPlayerWindow]::GetForegroundWindow() -ne $foreground)"
        }
    }
    foreach ($pass in 1,2) {
        $reverse = ($batch + $pass + ($dpi - 96)/48) % 2
        $versions = if ($reverse) { '0.1.12','0.1.11' } else { '0.1.11','0.1.12' }
        $routes = if ($reverse) { 'Argument','Picker','Unchanged','Drop' } else { 'Drop','Unchanged','Picker','Argument' }
        $paths = if ($reverse) { 'JP','ASCII' } else { 'ASCII','JP' }
        foreach ($route in $routes) {
            foreach ($kind in $paths) {
                foreach ($version in $versions) { Test-Launch012 $version $kind $route $pass }
            }
        }
    }
}
$rows | Group-Object version,route,result | Format-Table Name,Count -AutoSize
if ($rows.Count -ne 64 -or @($rows | Where-Object result -eq 'failure').Count) { throw 'Missing case or unrecovered error' }
Write-Host 'All 64 cases completed with advancing clock and picture. Count initial timeouts separately.'
