param([ValidateSet('absent','denied','recover','rebuild','restart','healthy','faults')][string]$Mode)
. "$PSScriptRoot/smoke.ps1" -PrepareOnly
if ($env:HTTPS_PROXY -notmatch '^http://127\.0\.0\.1:\d+$' -or $env:HTTP_PROXY -ne $env:HTTPS_PROXY -or
    !$env:SSL_CERT_FILE -or $env:NO_PROXY) {
    throw 'Missing loopback fixture or disposable profile'
}
foreach ($dir in $env:APPDATA,$env:LOCALAPPDATA,$env:E3_PROFILE) {
    if (!([IO.Path]::GetFullPath($dir).StartsWith([IO.Path]::GetFullPath($env:RUNNER_TEMP) + '\TestWindowsPackagedRecovery',[StringComparison]::OrdinalIgnoreCase))) {
        throw 'Unexpected profile location'
    }
}
. "$PSScriptRoot/playing-rate-smoke.ps1"
$evidence = New-Item -Force -ItemType Directory -Path dist/recovery-30
$sample = Join-Path $folder '障害復旧 [sm9].mp4'
Copy-Item -LiteralPath $avReplacement -Destination $sample
Write-Host "Verified package SHA-256 $expected, EXE $((Get-FileHash -LiteralPath $exe).Hash), sync.mp4 $((Get-FileHash -LiteralPath $sample).Hash)"
$settings = Join-Path $env:E3_PROFILE 'NiconeonMyGo/settings.json'
$cache = Join-Path $env:E3_PROFILE 'NiconeonMyGo/comments/sm9.json'
$network = 'ニコニコと通信できませんでした'
$writeError = '設定を保存できませんでした。元の設定は変更していません。'
$cacheError = '保存分を使えません'
$badSave = 'コメント 3 件（コメントを保存できませんでした）'
$goodSave = 'コメント 3 件'
$saved = '保存済みコメント 3 件'
Add-Type -TypeDefinition @'
using System;
using System.Drawing;
using System.Runtime.InteropServices;
public static class PlayerArea {
    [DllImport("user32.dll")] static extern bool GetClientRect(IntPtr window, out Rectangle box);
    [DllImport("user32.dll")] static extern bool ClientToScreen(IntPtr window, ref Point origin);
    public static Rectangle Client(IntPtr window) {
        var origin = Point.Empty;
        if (!GetClientRect(window, out var rect) || !ClientToScreen(window, ref origin) ||
            rect.Left != 0 || rect.Top != 0 || rect.Width < 320 || rect.Height < 200)
            throw new InvalidOperationException("Missing player area");
        return new Rectangle(origin, rect.Size);
    }
}
'@ -ReferencedAssemblies System.Drawing.Primitives

function Assert-Visible([string]$Text) {
    $box = Wait-ForControl { Find-NamedElement $window $Text } $Text 5
    if ($box.Current.IsOffscreen -or $box.Current.BoundingRectangle.IsEmpty) { throw "Not visible: $Text" }
    Write-Host "Visible: $Text"
}

function Save-Player([string]$Stage) {
    if ([TrialPlayerWindow]::GetForegroundWindow() -ne $handle -or $window.Current.ProcessId -ne $app.Id) {
        throw 'Cannot capture outside the active test player'
    }
    $r = [PlayerArea]::Client($handle)
    [TrialDrop]::Move($app.Id,$r.Left+55,$r.Top+[int]($r.Height/2))
    Start-Sleep -Milliseconds 150
    if ([TrialPlayerWindow]::GetForegroundWindow() -ne $handle) { throw 'Player lost focus' }
    $img = [Drawing.Bitmap]::new($r.Width,$r.Height)
    $g = [Drawing.Graphics]::FromImage($img)
    try {
        $g.CopyFromScreen($r.Left,$r.Top,0,0,$img.Size)
        $img.Save((Join-Path $evidence.FullName "$Mode-$Stage.png"),[Drawing.Imaging.ImageFormat]::Png)
    } finally { $g.Dispose(); $img.Dispose() }
    $labels = $window.FindAll([Windows.Automation.TreeScope]::Descendants, [Windows.Automation.Condition]::TrueCondition) |
        ForEach-Object { $_.Current.Name } | Where-Object { $_ -match '保存|通信|コメント|設定|オフライン|取得' }
    Write-Host "$Stage status: $($labels -join ' / ')"
}

function Get-PlayerPeak([int]$Milliseconds, $FirstFrame = $null) {
    $info = [Diagnostics.ProcessStartInfo]::new("$PSScriptRoot/loopback-meter.exe")
    $info.UseShellExecute = $false
    $info.CreateNoWindow = $true
    $info.RedirectStandardOutput = $true
    foreach ($v in $app.Id,$Milliseconds,$exe) { $info.ArgumentList.Add([string]$v) }
    $meter = [Diagnostics.Process]::Start($info)
    try {
        if ($FirstFrame) {
            $previous = $FirstFrame
            $recentChange = $FirstFrame.PictureTime
            $observed = $changes = 0
            $longest = 0.0
            while (!$meter.WaitForExit(75)) {
                $sample = Get-PlayingSample
                $observed++
                $gap = $sample.PictureTime - $recentChange
                $longest = [Math]::Max($longest,$gap)
                if ($gap -gt 1 -or $sample.Marker -lt $previous.Marker -or $sample.Media -lt $previous.Media) {
                    throw "No monotonic frame progress in $Stage"
                }
                if ($sample.Marker -gt $previous.Marker) {
                    $recentChange = $sample.PictureTime
                    $changes++
                }
                $previous = $sample
            }
            Write-Host ("Frame checks during {0}: {1}/{2} advanced, longest observed interval {3:F3}s" -f $Stage,$changes,$observed,$longest)
            if ($changes -lt 4) { throw "Insufficient moving frames during $Stage" }
        } elseif (!$meter.WaitForExit(7000)) { throw 'Timed out waiting for mute measurement' }
        if ($meter.ExitCode) { throw "No process loopback data (exit $($meter.ExitCode))" }
        $out = $meter.StandardOutput.ReadToEnd().Trim()
    } finally {
        if (!$meter.HasExited) { $meter.Kill(); $meter.WaitForExit(3000) | Out-Null }
        $meter.Dispose()
    }
    $data = $out | ConvertFrom-Json
    Write-Host "PID $($app.Id) process-only output $out"
    if ($data.frames -lt 12000 -or $data.packets -lt 10 -or ($data.peak -gt 8 -and $data.nonzero -lt 100)) { throw 'Insufficient audio samples' }
    return $data.peak / 32768.0
}

function Test-AV([string]$Stage,[double]$Rate,[int]$Milliseconds = 1450) {
    $position = Get-PlayerRange '再生位置'
    $speed = (Find-NamedElement $window '再生速度').GetCurrentPattern([Windows.Automation.ValuePattern]::Pattern)
    if ($speed.Current.Value -ne ("$Rate" + '×') -or (Get-PlayerRange '音量').Current.Value -ne 37 -or
        !(Find-NamedElement $window '消音') -or !$app.MainWindowTitle.Contains('再生中')) { throw "Wrong media controls in $Stage" }
    $open = (Find-NamedElement $window '開く').Current.BoundingRectangle
    $right = (Find-NamedElement $window 'メニュー').Current.BoundingRectangle.Right
    $bottom = (Find-NamedElement $window '再生位置').Current.BoundingRectangle.Top
    $image = [Drawing.Bitmap]::new([int]($right - $open.Left), [int]($bottom - $open.Bottom))
    $graphics = [Drawing.Graphics]::FromImage($image)
    $timer = [Diagnostics.Stopwatch]::StartNew()
    try {
        # Use the same first-changing-frame rule as the standard playing rate tests.
        $first = Get-AdvancingFrame
        $peak = Get-PlayerPeak $Milliseconds $first
        $last = Get-AdvancingFrame
    } finally { $graphics.Dispose(); $image.Dispose() }
    $actual = ($last.Media-$first.Media)/($last.ClockTime-$first.ClockTime)
    $rendered = ($last.Marker-$first.Marker)/($last.PictureTime-$first.PictureTime)
    Write-Host ("PID {0} {1}: media {2:F3} -> {3:F3}s, clock {4:F2}x, marker {5:F3} -> {6:F3}s, frames {7:F2}x, audio session peak {8:F6} at 37%" -f
        $app.Id,$Stage,$first.Media,$last.Media,$actual,$first.Marker,$last.Marker,$rendered,$peak)
    if ([Math]::Abs($actual-$Rate) -gt 0.2 -or [Math]::Abs($rendered-$Rate) -gt 0.2 -or ($null -eq $peak -or $peak -le 0.002)) {
        throw "No confirmed video and audio in $Stage"
    }
    if ($script:lastClipTime -and ($first.Media -lt $script:lastClipTime.Media -or $first.Marker -lt $script:lastClipTime.Marker)) {
        throw "Playback jumped back across $Stage"
    }
    $script:lastClipTime = $last
}

function Test-Notice([bool]$Corrupt) {
    Assert-Visible $network
    if (Find-NamedElement $window $saved) { throw 'Invalid fallback' }
    $hint = [bool](Find-NamedElement $window $cacheError)
    Write-Host "Corrupt file=$Corrupt, separate unusable cache message=$hint"
    if ($Corrupt -ne $hint) { throw 'Wrong damaged cache warning' }
    if ($Corrupt) { Assert-Visible $cacheError }
}

function Test-RecoveryRoute([string]$Route) {
    # Read only the in-app preview. No clipboard request or copy operation.
    $version = (Get-Content -Raw -LiteralPath 'VERSION').Trim()
    $revision = (Get-Content -Raw -LiteralPath "$folder/SOURCE.txt").Trim()
    Invoke-PlayerMenuItem 'バージョン情報'
    Use-PlayerWindow 'バージョン情報' {
        Invoke-PlayerButton '診断情報を表示'
        Assert-Visible "Niconeon MyGo v$version"
        Assert-Visible "コミット　$revision"
        Assert-Visible '再生方式　Windows Media Foundation / Direct3D 11'
        Assert-Visible "再生経路　$Route"
        Assert-Visible '段階　再生中'
        Assert-Visible 'エラー分類　なし'
        Save-Player 'route'
    }
}

$lock = $null
$denied = $false
$settingsDir = Split-Path -Parent $settings
$start = @{FilePath=$exe;WorkingDirectory=$folder;PassThru=$true}
if ($Mode -ne 'absent') { $start.ArgumentList = '"{0}"' -f $sample }
if ($Mode -eq 'restart') {
    $start.ArgumentList = '--profile-dir "{0}" "{1}"' -f $env:E3_PROFILE,$sample
} elseif ($env:E3_PROFILE -ne $env:APPDATA -or $env:E3_PROFILE -ne $env:LOCALAPPDATA) { throw 'Unexpected default directory' }
$app = $watch = $null
try {
    $original = (Get-FileHash -LiteralPath $settings).Hash
    if ($Mode -eq 'recover') {
        # Only the fresh default settings directory. No inheritance into the comments store.
        icacls.exe $settingsDir /deny '*S-1-1-0:(WD)' | Out-Null
        if ($LASTEXITCODE) { throw 'Could not set test directory permissions' }
        $denied = $true
        try {
            [IO.File]::WriteAllText((Join-Path $settingsDir 'write-check.tmp'),'test')
            throw 'Unexpectedly writable settings directory'
        } catch [UnauthorizedAccessException] { Write-Host 'Verified write denial before starting the player' }
        if ((Get-FileHash -LiteralPath $settings).Hash -ne $original) { throw 'Existing settings no longer readable' }
    }
    $app = Start-Process @start
    $watch = [TrialPicker]::Watch($app)
    $handle = Wait-ForControl { if ($app.MainWindowHandle -ne 0) { $app.MainWindowHandle } } 'player'
    $window = [Windows.Automation.AutomationElement]::FromHandle($handle)
    if ($Mode -eq 'absent') { Select-LocalSample '動画を開く' $sample }
    Wait-ForControl { if ($app.MainWindowTitle.Contains('再生中') -and $app.MainWindowTitle.Contains('障害復旧 [sm9].mp4')) { $true } } 'playing the AV fixture' | Out-Null
    $initial = if ($Mode -in 'rebuild','restart') { 1.25 } else { 1.0 }
    $expectedExit = 0
    if ($Mode -in 'healthy','faults') {
        Wait-ForControl { if (Test-Path -LiteralPath ($env:SSL_CERT_FILE + '.waiting')) { $true } } 'initial connection pending' 5 | Out-Null
        Assert-Visible '取得中…'
        Test-AV 'paired initial' 1.0
        if ($Mode -eq 'faults') {
            $lock = [IO.File]::Open($settings, 'Open', 'Read', 'Read')
            $expectedExit = 2
        }
        Select-Speed '1.5×'
        if ($Mode -eq 'faults') { Assert-Visible $writeError }
        Test-AV 'paired pending' 1.5 2150
        [IO.File]::WriteAllText($env:SSL_CERT_FILE + '.drop','')
        if ($Mode -eq 'faults') {
            Test-Notice $true
            Assert-Visible $writeError
        } else {
            Assert-Visible '表示できるコメントはありません'
            if ((Find-NamedElement $window $network) -or (Find-NamedElement $window $cacheError) -or (Find-NamedElement $window $writeError)) {
                throw 'Unexpected failure in the healthy control'
            }
        }
        Test-AV 'paired after response' 1.5 3900
        if (!$app.CloseMainWindow() -or !$app.WaitForExit(10000) -or $app.ExitCode -ne $expectedExit) {
            throw "Expected exit $expectedExit, got $($app.ExitCode)"
        }
        Write-Host "PID $($app.Id) exit $($app.ExitCode)"
        return
    }
    Assert-Visible $network
    if (Find-NamedElement $window $writeError) { throw 'Stale save error on startup' }
    Test-PlayerMenuItem '文字サイズ 31'
    Test-DanmakuState 'On'
    if ($Mode -ne 'restart') { Test-Notice ($Mode -in 'denied','recover') }
    Save-Player 'initial'
    Test-AV 'initial' $initial
    if ($Mode -eq 'absent') {
        Test-RecoveryRoute 'ファイル選択'
        Test-Notice $false
    }

    if ($Mode -in 'denied','recover') {
        if ($Mode -eq 'denied') {
            $lock = [IO.File]::Open($settings, 'Open', 'Read', 'Read')
            Write-Host 'Settings readable but replacement blocked by the test handle'
        }
        Select-Speed '1.5×'
        Assert-Visible $writeError
        if ($Mode -eq 'denied') {
            Invoke-PlayerMenuItem '再取得'
            $expectedExit = 2
            Wait-ForControl { if (Test-Path -LiteralPath ($env:SSL_CERT_FILE + '.waiting')) { $true } } 'pending loopback connection' 5 | Out-Null
            Assert-Visible '取得中…'
            Assert-Visible $writeError
            if ((Find-NamedElement $window $network) -or (Find-NamedElement $window $cacheError)) { throw 'Stale notices during retry' }
            Save-Player 'waiting'
            Test-AV 'waiting on retry before disconnect' 1.5
            [IO.File]::WriteAllText($env:SSL_CERT_FILE + '.drop','')
        }
        Test-Notice $true
        Assert-Visible $writeError
        Save-Player 'combined'
        Test-AV 'combined' 1.5
        Invoke-PlayerMenuItem '設定'
        Use-SettingsWindow {
            Assert-Visible $writeError
            if ($Mode -eq 'denied') { Save-Player 'settings' }
        }
        Use-CommentWindow {
            Assert-Visible $network
            Assert-Visible $cacheError
            if ($Mode -eq 'denied') { Save-Player 'comment-list' }
        }
        if ((Get-FileHash -LiteralPath $settings).Hash -ne $original) { throw 'Original settings altered' }
        if ($Mode -eq 'denied') {
            Invoke-PlayerButton '消音'
            Assert-Visible '消音解除'
            Start-Sleep -Milliseconds 220
            $muted = Get-PlayerPeak 1100
            Write-Host "Muted PID $($app.Id) session peak $muted"
            if ($null -eq $muted -or $muted -gt 0.0001) { throw 'Unexpected sound when muted' }
            Invoke-PlayerButton '消音解除'
            Assert-Visible '消音'
            $position = Pause-AtStart -Exact
            $script:lastClipTime = $null
            Test-SeekPicture 0 'hidden'
            Invoke-PlayerButton '再生'
            Wait-ForControl { if ($app.MainWindowTitle.Contains('再生中')) { $true } } 'resume' | Out-Null
            Test-AV 'combined after resume and unmute' 1.5
            Invoke-PlayerMenuItem 'オフラインモード'
            Assert-Visible 'オフライン・動画のみ（保存分を使えません）'
            Assert-Visible $writeError
            if ((Find-NamedElement $window $network) -or (Find-NamedElement $window $cacheError)) { throw 'Stale online notices' }
            Invoke-PlayerMenuItem '再読み込み'
            Assert-Visible 'オフライン・動画のみ（保存分を使えません）'
            Save-Player 'offline'
            Test-AV 'offline reload with damaged cache' 1.5
        } else {
            Test-RecoveryRoute '起動時に指定'
            Test-Notice $true
            Assert-Visible $writeError
            icacls.exe $settingsDir /remove:d '*S-1-1-0' | Out-Null
            if ($LASTEXITCODE) { throw 'Failed to restore temporary settings permissions' }
            $denied = $false
            Select-Speed '1.25×'
            Wait-ForControl { if (!(Find-NamedElement $window $writeError) -and ([IO.File]::ReadAllText($settings) | ConvertFrom-Json).playbackRatePercent -eq 125) { $true } } 'save retry' 5 | Out-Null
            Test-Notice $true
            Invoke-PlayerMenuItem '再取得'
            Assert-Visible $badSave
            Assert-Visible '本文で非表示 1 件'
            Assert-Visible 'NG非表示 1 件'
            if ((Find-NamedElement $window $network) -or (Find-NamedElement $window $writeError) -or (Find-NamedElement $window $cacheError)) { throw 'Stale failure after recovery' }
            Save-Player 'retried'
            Test-AV 'retried without overwriting damaged cache' 1.25
            $position = Pause-AtStart -Exact
            Test-SeekPicture 0 'yellow'
        }
    } elseif ($Mode -in 'rebuild','restart') {
        if ($Mode -eq 'rebuild') {
            Invoke-PlayerMenuItem '再取得'
            Assert-Visible $goodSave
            Wait-ForControl { if (Test-Path -LiteralPath $cache) { $true } } 'rebuilt cache' 5 | Out-Null
            if ((Find-NamedElement $window $network) -or (Find-NamedElement $window $badSave)) { throw 'Stale cache failure' }
        } else { Assert-Visible $saved }
        Assert-Visible '本文で非表示 1 件'
        Assert-Visible 'NG非表示 1 件'
        $position = Pause-AtStart -Exact
        $script:lastClipTime = $null
        Test-SeekPicture 0 'yellow'
        Save-Player 'filtered'
        $position.SetValue(5)
        Test-SeekPicture 5 'hidden'
        Invoke-PlayerButton '再生'
        Wait-ForControl { if ($app.MainWindowTitle.Contains('再生中')) { $true } } 'resume' | Out-Null
        Test-AV 'after seek and retry or restart' 1.25
        if ($Mode -eq 'restart') {
            Test-RecoveryRoute '起動時に指定'
            Assert-Visible $saved
            Assert-Visible $network
        }
    }
    if (!$app.CloseMainWindow() -or !$app.WaitForExit(10000) -or $app.ExitCode -ne $expectedExit) {
        throw "Expected exit $expectedExit, got $($app.ExitCode)"
    }
    Write-Host "PID $($app.Id) exit $($app.ExitCode)"
} finally {
    if ($watch) { $watch.Dispose() }
    if ($app) {
        if (!$app.HasExited) { $app.Kill(); $app.WaitForExit(10000) | Out-Null }
        $app.Dispose()
    }
    if ($lock) { $lock.Dispose() }
    if ($denied) { icacls.exe $settingsDir /remove:d '*S-1-1-0' | Out-Null }
}
