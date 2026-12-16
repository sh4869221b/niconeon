# Temporary side-by-side measurement, never copied to the portable ZIP.
if ($env:GITHUB_ACTIONS -ne 'true' -or $env:RUNNER_ENVIRONMENT -ne 'github-hosted') {
    throw 'Use the isolated GitHub-hosted Windows workflow.'
}

function Measure-TransferredFrames {
    $probe = Join-Path $folder 'observation'
    [IO.Directory]::CreateDirectory($probe) | Out-Null
    $env:APPDATA = $env:LOCALAPPDATA = $probe
    $source = (Resolve-Path playback.go).Path
    $copy = Join-Path $probe 'playback.go'
    $overlay = Join-Path $probe 'overlay.json'
    $probeExe = Join-Path $probe 'obs.exe'
    $text = [IO.File]::ReadAllText($source)
    if (!$text.Contains('current = s.Position()')) { throw "Missing measurement location" }
    [IO.File]::WriteAllText($copy, $text.Replace('current = s.Position()', 'current = s.Position();track41(current)'))
    [IO.File]::WriteAllText($overlay,(ConvertTo-Json -InputObject @{Replace=@{$source=$copy}}))
    go build -overlay $overlay -mod=readonly -trimpath -buildvcs=false -tags 'mygo_nowebview,mygo_noinspector,mygo_measure58,niconeon_probe' -ldflags '-s -w -H windowsgui -X github.com/egoist/mygo.production=1' -o $probeExe .
    if ($LASTEXITCODE) { throw "Probe failed to build" }
    $app = Start-Process -FilePath $probeExe -WorkingDirectory $folder -PassThru
    $watch = [TrialPicker]::Watch($app)
    try {
        $handle = Wait-ForControl { if ($app.MainWindowHandle -ne 0) { $app.MainWindowHandle } } 'probe player'
        $window = [Windows.Automation.AutomationElement]::FromHandle($handle)
        Wait-ForControl { Find-NamedElement $window '動画を開く' } 'ordinary empty player' | Out-Null
        [TrialWindow]::Maximize($app.Id, $handle, $true)
        Wait-ForControl { if ([TrialWindow]::IsZoomed($handle)) { $true } } 'maximized player' 5 | Out-Null
        Select-LocalSample '動画を開く' $clip
        Wait-ForSwitch $clip
        Invoke-PlayerMenuItem 'ファイルパネル'
        $panel = Get-FilePanel
        [TrialDrop]::Move($app.Id, $panel.Left + 6, $panel.Top + 6)
        foreach ($case in 'AV', 'silent', 'AV without captures') {
            $video = if ($case -eq 'silent' -or $panelClip -eq $clip) { $third } else { $avReplacement }
            Select-Speed '2×'
            Send-LocalDrop $video
            Wait-ForSwitch $video
            Write-Host "Probe source $case at $([DateTimeOffset]::UtcNow.ToUnixTimeMilliseconds())"
            [TrialDrop]::Move($app.Id, $panel.Left + 6, $panel.Top + 6)
            if ($case -eq 'AV without captures') {
                $pos = Get-PlayerRange '再生位置'
                Wait-ForControl { if ($pos.Current.Value -gt 6) { $true } } '6s' 6 | Out-Null
                Select-Speed '1.5×'
                Start-Sleep -Milliseconds 5200
            } else {
                try { Test-PlayingRateChange } catch { Write-Host "Additional comparison $case on diagnostic build, $_" }
            }
        }
        if (!$app.CloseMainWindow() -or !$app.WaitForExit(10000) -or $app.ExitCode -ne 0) { throw 'probe failed to exit' }
    } finally {
        $watch.Dispose()
        if (!$app.HasExited) { $app.Kill(); $app.WaitForExit(10000) | Out-Null }
        $app.Dispose()
        Get-Content (Join-Path $probe 'clock.log')
    }
}

Measure-TransferredFrames
