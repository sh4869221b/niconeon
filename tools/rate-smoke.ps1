# Use the same hosted-runner guard, verified ZIP, silent video, native
# picker, OLE drop source and media-clock measurement as the switch test.
. "$PSScriptRoot/smoke.ps1" -PrepareOnly

function New-RateProfile([string]$Name, [string]$Body) {
    Write-Host "Temporary settings case: $Name"
    $env:APPDATA = Join-Path $folder "速度 $Name"
    $env:LOCALAPPDATA = Join-Path $env:APPDATA 'Local'
    New-Item -ItemType Directory -Path $env:LOCALAPPDATA -Force | Out-Null
    $path = Join-Path $env:APPDATA 'NiconeonMyGo/settings.json'
    if ($Body) {
        New-Item -ItemType Directory -Path (Split-Path $path) | Out-Null
        [IO.File]::WriteAllText($path, $Body)
    }
    return $path
}

function Test-RateProcess([string]$Mode, [double]$Initial, [double[]]$Choose = @(), [int]$Volume = 50,
                          [switch]$ChangeVolume, [switch]$Paused, [switch]$ReadError, [switch]$WriteError) {
    $body = $null
    if (Test-Path -LiteralPath $path) {
        $body = [IO.File]::ReadAllText($path)
        [IO.File]::SetLastWriteTimeUtc($path, [DateTime]::UnixEpoch)
    }
    $start = @{FilePath=$exe; PassThru=$true; WorkingDirectory=$folder}
    if ($Mode -eq 'local') { $start.ArgumentList = ('"{0}"' -f $clip) }
    $app = Start-Process @start
    $watch = [TrialPicker]::Watch($app)
    $lock = $null
    try {
        Write-Output "PID $($app.Id) first video via $Mode, expected $Initial× and $Volume%, choices=[$($Choose -join ', ')], paused=$([bool]$Paused)"
        $handle = Wait-ForControl { if ($app.MainWindowHandle -ne 0) { $app.MainWindowHandle } } 'main window'
        $window = [Windows.Automation.AutomationElement]::FromHandle($handle)
        if ($Mode -eq 'picker') { Select-LocalSample '動画を開く' $clip }
        if ($Mode -eq 'drop') {
            Wait-ForControl { Find-NamedElement $window '動画を開く' } 'empty player' | Out-Null
            Send-LocalDrop $clip
        }
        Wait-ForSwitch $clip
        Test-PlaybackSpeed 'First video' $Initial
        $range = Get-PlayerRange '音量'
        $notice = '設定を読み込めません。既定値を使い、設定ファイルは上書きしません。'
        if ($range.Current.Value -ne $Volume -or [bool](Find-NamedElement $window $notice) -ne [bool]$ReadError) {
            throw 'Unexpected initial volume or recovery notice'
        }
        Resume-Player
        Test-PlaybackSpeed 'First video after resume' $Initial
        if ($ChangeVolume) {
            $range.SetValue($Volume - 1)
            Wait-ForControl { if ($range.Current.Value -eq ($Volume - 1)) { $true } } 'session volume' | Out-Null
        }
        if ($Paused) {
            Invoke-PlayerButton '一時停止'
            Wait-ForControl { if ($app.MainWindowTitle.Contains('一時停止')) { $true } } 'pause before selection' | Out-Null
        }
        if ($WriteError) {
            # Let the app read the disposable file but deny replacement.
            $lock = [IO.File]::Open($path, 'Open', 'Read', 'Read')
        }
        foreach ($rate in $Choose) {
            Select-Speed ($rate.ToString([CultureInfo]::InvariantCulture) + '×')
        }
        if ($WriteError) {
            Wait-ForControl { Find-NamedElement $window '設定を保存できませんでした。元の設定は変更していません。' } 'save failure' | Out-Null
            Test-PlaybackSpeed 'After denied replacement' $Choose[-1]
        }
        # Close as soon as the selector shows the choice. No delay, file
        # polling or wait for a successful save before posting WM_CLOSE.
        if (!$app.CloseMainWindow() -or !$app.WaitForExit(10000)) { throw 'Player did not exit' }
        $expectedExit = if ($WriteError) { 2 } else { 0 }
        if ($app.ExitCode -ne $expectedExit) { throw "Unexpected exit code $($app.ExitCode)" }
        Write-Output "PID $($app.Id) exited with $($app.ExitCode)"
    } finally {
        $watch.Dispose()
        if (!$app.HasExited) { $app.Kill(); $app.WaitForExit(10000) | Out-Null }
        $app.Dispose()
        if ($lock) { $lock.Dispose() }
    }
    if (!$Choose.Count -or $ReadError -or $WriteError) {
        if ([IO.File]::ReadAllText($path) -cne $body -or [IO.File]::GetLastWriteTimeUtc($path) -ne [DateTime]::UnixEpoch) {
            throw 'Unexpected settings write'
        }
        Write-Output "Settings unchanged (read error=$([bool]$ReadError), write error=$([bool]$WriteError))"
    } else {
        $saved = [IO.File]::ReadAllText($path) | ConvertFrom-Json
        if ($saved.version -ne 1 -or $saved.volumePercent -ne $Volume -or $saved.playbackRatePercent -ne ($Choose[-1] * 100)) {
            throw 'Wrong saved rate or volume'
        }
        Write-Output "Saved $($saved.playbackRatePercent)% speed and $($saved.volumePercent)% volume"
    }
    if (Get-ChildItem -Force -LiteralPath (Split-Path $path) -Filter '.settings-*.tmp') { throw 'Leftover temporary file' }
}

$path = New-RateProfile '初回'
Test-RateProcess local 1 -Choose 2
Test-RateProcess local 2
Test-RateProcess picker 2
Test-RateProcess drop 2 -Choose 1,2,1.5 -Paused
Test-RateProcess picker 1.5
Test-RateProcess local 1.5 -Choose 1
Test-RateProcess drop 1

$path = New-RateProfile '音量' '{"version":1,"volumePercent":37}'
Test-RateProcess local 1 -Volume 37 -ChangeVolume -Choose 2
Test-RateProcess picker 2 -Volume 37 -Choose 1.5 -WriteError
Test-RateProcess local 2 -Volume 37

foreach ($invalid in @(
    @{Name='corrupt'; Body='{"version":1,'}
    @{Name='future'; Body='{"version":2,"playbackRatePercent":150}'}
    @{Name='invalid rate'; Body='{"version":1,"playbackRatePercent":155}'}
    @{Name='duplicate presets'; Body='{"version":1,"playbackRatePresetsPercent":[100,115,100]}'}
)) {
    $path = New-RateProfile $invalid.Name $invalid.Body
    Test-RateProcess local 1 -Choose 2 -ReadError
}

# Run against the same verified ZIP, synthetic clips and isolated profiles.
. "$PSScriptRoot/preset-smoke.ps1"
