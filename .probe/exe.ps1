# Use only the verified ZIP built from the tested revision and its UI Automation helpers.
. ./tools/smoke.ps1 -PrepareOnly
foreach ($mode in 'silent', 'audio') {
    $env:APPDATA = $env:LOCALAPPDATA = Join-Path $folder "settings-$mode"
    New-Item -ItemType Directory -Path $env:APPDATA -Force | Out-Null
    $video = if ($mode -eq 'silent') { $clip } else { $avReplacement }
    $app = Start-Process -FilePath $exe -PassThru -WorkingDirectory $folder -ArgumentList ('"{0}"' -f $video)
    $watch = [TrialPicker]::Watch($app)
    try {
        $handle = Wait-ForControl { if ($app.MainWindowHandle -ne 0) { $app.MainWindowHandle } } 'main window'
        $window = [Windows.Automation.AutomationElement]::FromHandle($handle)
        Wait-ForSwitch $video
        Select-Speed '2×'
        Test-PlaybackSpeed 'First manual selection' 2
        Select-Speed '1.5×'
        Test-PlaybackSpeed 'Downshift while playing' 1.5
        Invoke-PlayerButton '一時停止'
        Wait-ForControl { if ($app.MainWindowTitle.Contains('一時停止')) { $true } } 'pause for seek' | Out-Null
        $pos = Get-PlayerRange '再生位置'
        Wait-ForControl {
            if ($pos.Current.Value -eq 0) { return $true }
            $pos.SetValue(0)
        } 'rewind' | Out-Null
        $pos.SetValue(5)
        Wait-ForControl { if ($pos.Current.Value -eq 5) { return $true } } 'paused seek to 5 s' | Out-Null
        Invoke-PlayerButton '再生'
        Test-PlaybackSpeed '1.5 after paused seek' 1.5
        Select-Speed '1×'
        Test-PlaybackSpeed 'Return to 1 while playing' 1
        Resume-Player
        Test-PlaybackSpeed 'Resume after return to 1' 1
        if (!$app.CloseMainWindow() -or !$app.WaitForExit(10000) -or $app.ExitCode -ne 0) { throw 'Unclean exit' }
        $settings = [IO.File]::ReadAllText("$env:APPDATA/NiconeonMyGo/settings.json") | ConvertFrom-Json
        if ($settings.playbackRatePercent -ne 100) { throw 'Wrong final saved speed' }
        Write-Output "$mode window closed, persisted $($settings.playbackRatePercent)%."
    } finally {
        $watch.Dispose()
        if (!$app.HasExited) { $app.Kill(); $app.WaitForExit(10000) | Out-Null }
        $app.Dispose()
    }
}
