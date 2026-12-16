. "$PSScriptRoot/smoke.ps1" -PrepareOnly
. "$PSScriptRoot/player-display.ps1"

Write-Host "Extracted x64 EXE SHA256 $((Get-FileHash -LiteralPath $exe).Hash)"
Test-DisplayScales {
    param($dpi)
    $trial = Join-Path $folder "試用 $dpi"
    $videoDir = New-Item -ItemType Directory -Path (Join-Path $folder "日本語の動画 $dpi")
    $video = Join-Path $videoDir.FullName '夜の街　第一話 ＃１.mp4'
    Copy-Item -LiteralPath $clip -Destination $video
    $app = Start-Process -FilePath $exe -WorkingDirectory $folder -ArgumentList ('--profile-dir "{0}" "{1}"' -f $trial, $video) -PassThru
    $watch = [TrialPicker]::Watch($app)
    try {
        $handle = Wait-ForControl { if ($app.MainWindowHandle -ne 0) { $app.MainWindowHandle } } 'main window'
        $window = [Windows.Automation.AutomationElement]::FromHandle($handle)
        $actual = [PlayerDisplay]::GetDpiForWindow($handle)
        if ($actual -ne $dpi) { throw "Expected $dpi DPI, window got $actual" }
        Wait-ForSwitch $video
        $position = Get-PlayerRange '再生位置'
        $at = Wait-ForControl { if ($position.Current.Value -gt 0.25) { $position.Current.Value } } 'moving clock'
        Write-Host "$actual DPI, $($app.MainWindowTitle), position $at"
        Pause-AtStart -Exact | Out-Null
        Invoke-PlayerMenuItem '本文フィルター'
        $inputField = Wait-ForControl { Find-NamedElement $window '正規表現' } 'regex field'
        Write-Host "Input field $($inputField.Current.BoundingRectangle), focus=$($inputField.Current.HasKeyboardFocus)"
        Invoke-PlayerButton '閉じる'
        if (!$app.CloseMainWindow() -or !$app.WaitForExit(10000) -or $app.ExitCode -ne 0) {
            throw "Exit code $($app.ExitCode)"
        }
    } finally {
        $watch.Dispose()
        if (!$app.HasExited) { $app.Kill(); $app.WaitForExit(10000) | Out-Null }
        $app.Dispose()
    }
}
