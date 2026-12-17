# Manual investigation on isolated hosted runners only. Run from the repo
# root after tools/package.ps1, in a fresh PowerShell process.
param([ValidateRange(1, 16)][int]$Passes = 8)

. "$PSScriptRoot/smoke.ps1" -PrepareOnly
. "$PSScriptRoot/player-display.ps1"
. "$PSScriptRoot/playing-rate-smoke.ps1"
$os = Get-CimInstance Win32_OperatingSystem
Write-Host "OS $($os.Caption) $($os.BuildNumber) $env:RUNNER_ARCH, EXE x64, $(git rev-parse HEAD)"
$rows = [Collections.Generic.List[object]]::new()
$movies = @{JP=$clip; ASCII=(Join-Path $folder 'Episode 01.mp4')}
Copy-Item -LiteralPath $clip -Destination $movies.ASCII

# The hosted desktop may have an unrelated topmost welcome window.
# Raise only our own test process, after the initial observation.
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class StartupWindow {
    [DllImport("user32.dll")]
    static extern uint GetWindowThreadProcessId(IntPtr hwnd, out uint pid);
    [DllImport("user32.dll")]
    static extern bool SetWindowPos(IntPtr hwnd, IntPtr after, int x, int y, int width, int height, uint flags);
    [DllImport("user32.dll")]
    static extern bool SetForegroundWindow(IntPtr hwnd);

    [DllImport("user32.dll")]
    static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")]
    static extern bool PostMessageW(IntPtr hwnd, uint msg, IntPtr wp, IntPtr lp);

    public static void DismissWelcome(IntPtr hwnd, uint pid) {
        if (GetForegroundWindow() != hwnd || GetWindowThreadProcessId(hwnd, out uint owner) == 0 ||
            pid != owner || !PostMessageW(hwnd, 0x10, IntPtr.Zero, IntPtr.Zero))
            throw new InvalidOperationException("Hosted welcome changed");
    }

    public static void Raise(IntPtr hwnd, uint pid) {
        if (GetWindowThreadProcessId(hwnd, out uint owner) == 0 || pid != owner ||
            !SetWindowPos(hwnd, new IntPtr(-1), 0, 0, 0, 0, 3))
            throw new InvalidOperationException("Cannot raise this test player");
        SetForegroundWindow(hwnd);
    }
}
'@

# Don't move, activate, resize or attach UIA to the startup window until
# the title reports an outcome. Sample focus separately from readiness.
function Wait-Startup {
    $clock = [Diagnostics.Stopwatch]::StartNew()
    do {
        $app.Refresh()
        if ($app.HasExited) { throw 'Early exit' }
        $hwnd = $app.MainWindowHandle
        if ($hwnd -ne 0) {
            $title = $app.MainWindowTitle
            $row.samples++
            if ([TrialPlayerWindow]::GetForegroundWindow() -ne $hwnd) { $row.background++ }
            if ($title.Contains('準備中')) { $row.preparing++ }
            if ($title.StartsWith("$name  ・  再生中")) { return 'playing' }
            if ($title.StartsWith("$name  ・  再生エラー")) { return 'error' }
        }
        Start-Sleep -Milliseconds 100
    } while ($clock.Elapsed.TotalSeconds -lt 32)
    return 'observer-deadline'
}

function Read-StartupFailure {
    Wait-ForControl { Find-NamedElement $window '動画の準備がタイムアウトしました。別の動画を開いてください。' } 'player timeout' 3 | Out-Null
    $row.initial = 'player-timeout'
    Invoke-PlayerMenuItem 'バージョン情報'
    Use-PlayerWindow 'バージョン情報' {
        Invoke-PlayerButton '診断情報を表示'
        Wait-ForControl { Find-NamedElement $window 'エラー分類　START_TIMEOUT' } 'diagnostic code' 5 | Out-Null
        $expected = if ($row.route -eq 'argument') { '起動時に指定' } else { 'ファイル選択' }
        if (!(Find-NamedElement $window "再生経路　$expected")) { throw 'Unexpected open route' }
        if (Find-NamedElement $window '段階　最初の映像の読み込みで失敗') { $row.stage = 'decode' }
        elseif (Find-NamedElement $window '段階　最初の映像の表示で失敗') { $row.stage = 'present' }
        else { throw 'Unexpected failure stage' }
    }
}

# Independently check movement of the synthetic picture and the media clock.
function Test-StartupMotion {
    Wait-ForSwitch $movie
    $range = Get-PlayerRange '再生位置'
    $open = (Find-NamedElement $window '開く').Current.BoundingRectangle
    $right = (Find-NamedElement $window 'メニュー').Current.BoundingRectangle.Right
    $bottom = (Find-NamedElement $window '再生位置').Current.BoundingRectangle.Top
    $image = [Drawing.Bitmap]::new([int]($right - $open.Left), [int]($bottom - $open.Bottom))
    $graphics = [Drawing.Graphics]::FromImage($image)
    try {
        $timer = [Diagnostics.Stopwatch]::StartNew()
        do {
            [void][PlayerDisplay]::Client($handle, $app.Id)
            $graphics.CopyFromScreen($open.Left, $open.Bottom, 0, 0, $image.Size)
            $marker = Read-PlayingMarker $image
            $clock = $range.Current.Value
            if ($null -eq $row.firstFrame) {
                $row.firstFrame = [Math]::Round($marker, 3)
                $row.firstClock = [Math]::Round($clock, 3)
            }
            $row.lastFrame = [Math]::Round($marker, 3)
            $row.lastClock = [Math]::Round($clock, 3)
            if ($marker -gt $row.firstFrame + 0.6 -and $clock -gt $row.firstClock + 0.6) { return }
            Start-Sleep -Milliseconds 240
        } while ($timer.Elapsed.TotalSeconds -lt 5)
        throw 'Video marker or playback clock stopped'
    } finally { $graphics.Dispose(); $image.Dispose() }
}

function Test-Startup([string]$Route, [string]$Kind, [int]$Pass) {
    $movie = (Resolve-Path -LiteralPath $movies[$Kind]).ProviderPath
    $name = [IO.Path]::GetFileName($movie)
    $profile = New-Item -ItemType Directory -Path (Join-Path $folder "$dpi-$Pass-$Route-$Kind")
    $row = [ordered]@{dpi=$dpi; pass=$Pass; route=$Route; path=$Kind; samples=0; background=0; preparing=0
        initial='unobserved'; initialMs=$null; stage=$null; retry=$false; phase='launch'; result='failure'
        firstFrame=$null; lastFrame=$null; firstClock=$null; lastClock=$null; exit=$null}
    $params = @{FilePath=$exe; WorkingDirectory=$folder; PassThru=$true
        Environment=@{APPDATA=$profile.FullName; LOCALAPPDATA=$profile.FullName; STARTUP_OUTPUT=(Join-Path $profile.FullName "startup.txt")}}
    if ($Route -eq 'argument') { $params.ArgumentList = ('"{0}"' -f $movie) }
    $elapsed = [Diagnostics.Stopwatch]::StartNew()
    $app = Start-Process @params
    $watch = [TrialPicker]::Watch($app)
    try {
        if ($Route -eq 'dialog') {
            $row.phase = 'picker'
            $handle = Wait-ForControl { if ($app.MainWindowHandle -ne 0) { $app.MainWindowHandle } } 'window'
            $window = [Windows.Automation.AutomationElement]::FromHandle($handle)
            Select-LocalSample '動画を開く' $movie
            $elapsed.Restart()
        }
        $row.phase = 'title'
        $row.initial = Wait-Startup
        $row.initialMs = $elapsed.ElapsedMilliseconds
        if ($row.initial -eq 'observer-deadline') { throw 'No terminal title in 32 seconds' }
        $row.phase = 'focus'
        $handle = $app.MainWindowHandle
        $window = [Windows.Automation.AutomationElement]::FromHandle($handle)
        if ([PlayerDisplay]::GetDpiForWindow($handle) -ne $dpi) { throw 'Incorrect window DPI' }
        [TrialWindow]::Resize($app.Id, $handle, 40, 40, 1040*$dpi/96, 620*$dpi/96)
        [StartupWindow]::Raise($handle, $app.Id)
        Start-Sleep -Milliseconds 350
        if ([TrialPlayerWindow]::GetForegroundWindow() -ne $handle) {
            $b = $window.Current.BoundingRectangle
            $y = $b.Top + 54*$dpi/96
            foreach ($fraction in 0.5,0.25,0.74) {
                $x = $b.Left + $b.Width*$fraction
                try { [TrialDrop]::Move($app.Id, $x, $y) } catch { continue }
                [TrialDrop]::Pointer($app.Id, $x, $y, $x, $y)
                break
            }
            Wait-ForControl { if ([TrialPlayerWindow]::GetForegroundWindow() -eq $handle) { $true } } 'foreground' 5 | Out-Null
        }
        if ($row.initial -eq 'error') {
            $row.phase = 'diagnostics'
            Read-StartupFailure
            $row.phase = 'retry'
            [TrialDrop]::Chord($app.Id, $handle, $true, 79)
            Submit-LocalSample $movie
            Wait-ForControl { if ($app.MainWindowTitle.StartsWith("$name  ・  再生中")) { $true } } 'retry playback' 26 | Out-Null
            $row.retry = $true
        }
        $row.phase = 'motion'
        Test-StartupMotion
        $row.phase = 'close'
        if (!$app.CloseMainWindow() -or !$app.WaitForExit(8000)) { throw 'Cannot close the test player' }
        $row.exit = $app.ExitCode
        if ($row.exit -ne 0) { throw 'Unexpected exit code' }
        $row.result = if ($row.retry) { 'recovered' } else { 'pass' }
    } catch {
        Write-Warning "$Route $Kind $Pass at $($row.phase): $($_.Exception.Message)"
    } finally {
        if (!$app.HasExited) { $app.Kill(); [void]$app.WaitForExit(10000) }
        $watch.Dispose()
        $app.Dispose()
        $trace = Join-Path $profile.FullName 'startup.txt'
        if (Test-Path -LiteralPath $trace) { Get-Content -LiteralPath $trace }
        $rows.Add([PSCustomObject]$row)
        Write-Host "STARTUP $(ConvertTo-Json -InputObject $row -Compress)"
    }
}

Test-DisplayScales {
    param($dpi)
    # As in the previous comparison, dismiss only the optional hosted
    # runner welcome if it covers this disposable desktop before launch.
    $front = [TrialPlayerWindow]::GetForegroundWindow()
    if ($front -ne [IntPtr]::Zero) {
        $info = [Windows.Automation.AutomationElement]::FromHandle($front).Current
        $owner = Get-Process -Id $info.ProcessId -ErrorAction SilentlyContinue
        if ($owner.ProcessName -eq 'WWAHost' -and $info.Name -eq 'Microsoft account' -and
            $info.ClassName -eq 'Windows.UI.Core.CoreWindow') {
            [StartupWindow]::DismissWelcome($front, $owner.Id)
            Start-Sleep -Milliseconds 2000
            Write-Host "Hosted welcome dismissed: $([TrialPlayerWindow]::GetForegroundWindow() -ne $front)"
        }
    }
    foreach ($pass in 1..$Passes) {
        $routes = @('argument')
        foreach ($kind in 'ASCII','JP') {
            foreach ($route in $routes) { Test-Startup $route $kind $pass }
        }
    }
}
$rows | Group-Object dpi,route,initial,stage,result | Format-Table Name,Count -AutoSize
if ($rows.Count -ne 4*$Passes -or @($rows | Where-Object result -eq 'failure').Count) {
    throw 'Missing observation, test failure or unrecovered error'
}
