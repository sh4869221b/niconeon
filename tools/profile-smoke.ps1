# Only TestWindowsPackagedProfile supplies the disposable defaults and guest fixture.
param([ValidateSet('createA','createB','offlineA','fallbackB','demoB','normal','errors')][string]$Mode, [string]$Trial)
. "$PSScriptRoot/smoke.ps1" -PrepareOnly
if ($env:HTTPS_PROXY -notmatch '^http://127\.0\.0\.1:\d+$' -or $env:HTTP_PROXY -ne $env:HTTPS_PROXY -or
    !$env:SSL_CERT_FILE -or $env:NO_PROXY) {
    throw 'No loopback guest fixture'
}

$sample = Join-Path $folder '同じ 動画 [SM9].mp4'
Copy-Item -LiteralPath $clip -Destination $sample

function Test-ProfileError([string]$Arguments) {
    $app = Start-Process -FilePath $exe -WorkingDirectory $folder -PassThru -ArgumentList $Arguments
    $watch = [TrialPicker]::Watch($app)
    try {
        Wait-ForControl {
            if ($app.MainWindowTitle -ceq 'NiconeonMyGo - プロファイルエラー') { $true }
        } 'profile error dialog' | Out-Null
        if (!$app.CloseMainWindow() -or !$app.WaitForExit(10000) -or $app.ExitCode -ne 2) {
            throw "Expected startup error and exit code 2 for $Arguments"
        }
        Write-Output "PID $($app.Id) visible error and exit 2 for $Arguments"
    } finally {
        $watch.Dispose()
        if (!$app.HasExited) { $app.Kill(); $app.WaitForExit(10000) | Out-Null }
        $app.Dispose()
    }
}

if ($Mode -eq 'errors') {
    Test-ProfileError '--profile-dir'
    Test-ProfileError ('--profile-dir "相対 パス" "{0}"' -f $sample)
    Test-ProfileError ('--profile-dir "{0}" --profile-dir "{0}"' -f $Trial)
    Test-ProfileError ('--profile-dir "{0}" "{1}"' -f $clip, $sample)
    Test-ProfileError ('--profile-dir "{0}" "{1}"' -f $env:LOCALAPPDATA, $sample)
    # Alias just the temporary parent of the synthetic settings root.
    $used = [Environment]::GetLogicalDrives()
    $drive = 90..68 | ForEach-Object { ([char]$_).ToString() + ':' } |
        Where-Object { "$_\" -notin $used } | Select-Object -First 1
    if (!$drive -or [IO.Path]::GetFileName($env:APPDATA) -cne '普段の設定') { throw 'No disposable settings root' }
    subst.exe $drive ([IO.Path]::GetDirectoryName($env:APPDATA))
    if ($LASTEXITCODE) { throw 'Cannot create the temporary drive alias' }
    try {
        $alias = "$drive\普段の設定"
        if (![IO.File]::Exists("$alias\NiconeonMyGo\settings.json")) { throw 'Missing aliased settings' }
        Test-ProfileError ('--profile-dir "{0}" "{1}"' -f $alias, $sample)
    } finally {
        subst.exe $drive /D
        if ($LASTEXITCODE) { throw 'Cannot remove the temporary drive alias' }
    }
    $junction = Join-Path $folder '転送 フォルダー'
    New-Item -ItemType Junction -Path $junction -Target $Trial | Out-Null
    try {
        Test-ProfileError ('--profile-dir "{0}" "{1}"' -f $junction, $sample)
    } finally {
        [IO.Directory]::Delete($junction)
    }
    # Deny file creation only in disposable folders, one store at a time.
    $blocked = Join-Path $folder '書き込み 禁止'
    $settings = Join-Path $blocked 'NiconeonMyGo'
    $comments = Join-Path $settings 'comments'
    [IO.Directory]::CreateDirectory($comments) | Out-Null
    foreach ($dir in $settings, $comments) {
        Write-Output "Deny file creation in $dir"
        icacls.exe $dir /deny '*S-1-1-0:(WD)' | Out-Null
        if ($LASTEXITCODE) { throw 'Cannot deny writes in test directory' }
        try {
            Test-ProfileError ('--profile-dir "{0}" "{1}"' -f $blocked, $sample)
        } finally {
            icacls.exe $dir /remove:d '*S-1-1-0' | Out-Null
            if ($LASTEXITCODE) { throw 'Cannot restore test permissions' }
        }
    }
    if (Get-ChildItem -LiteralPath $blocked -Recurse -Force -File) { throw 'Files left after denied startup' }
    $broken = Join-Path $settings 'settings.json'
    [IO.File]::WriteAllText($broken, '{"version":1,"offline":')
    Test-ProfileError ('--profile-dir "{0}" "{1}"' -f $blocked, $sample)
    if ([IO.File]::ReadAllText($broken) -cne '{"version":1,"offline":') { throw 'Damaged settings were overwritten' }
    return
}

$arguments = '"{0}"' -f $sample
if ($Mode -eq 'createB') {
    $arguments = '--profile-dir="{0}"' -f $Trial
} elseif ($Mode -eq 'demoB') {
    $arguments = '--profile-dir "{0}" --demo {1}' -f $Trial, $arguments
} elseif ($Mode -ne 'normal') {
    $arguments = '--profile-dir "{0}" {1}' -f $Trial, $arguments
}
$app = Start-Process -FilePath $exe -WorkingDirectory $folder -PassThru -ArgumentList $arguments
$watch = [TrialPicker]::Watch($app)
try {
    $handle = Wait-ForControl { if ($app.MainWindowHandle -ne 0) { $app.MainWindowHandle } } 'player'
    $window = [Windows.Automation.AutomationElement]::FromHandle($handle)
    if ($Mode -eq 'createB') {
        Wait-ForControl { Find-NamedElement $window '動画を開く' } 'initial screen' | Out-Null
        Send-LocalDrop $sample
    }
    $notice = switch ($Mode) {
        'normal' { '保存済みコメント 0 件' }
        'offlineA' { '保存済みコメント 1 件' }
        'fallbackB' { '保存済みコメント 1 件' }
        'demoB' { '同期デモ（合成コメント・通信なし）' }
        default { 'コメント 1 件' }
    }
    Wait-ForControl { Find-NamedElement $window $notice } $notice | Out-Null
    if ($Mode -eq 'fallbackB') {
        Wait-ForControl { Find-NamedElement $window 'コメントを取得できませんでした（HTTP 503）' } 'online failure' | Out-Null
    }
    $box = Wait-ForControl { Find-NamedElement $window 'オフラインモード' } 'offline checkbox'
    $offline = $box.GetCurrentPattern([Windows.Automation.TogglePattern]::Pattern)
    $expected = if ($Mode -in 'offlineA','normal') { 'On' } else { 'Off' }
    $volume = if ($Mode -eq 'normal') { 37 } else { 50 }
    if ($offline.Current.ToggleState -ne $expected -or (Get-PlayerRange '音量').Current.Value -ne $volume) {
        throw "Wrong profile in $Mode"
    }
    $rate = switch ($Mode) { 'offlineA' { 1.5 } 'fallbackB' { 1.25 } 'demoB' { 1.25 } 'normal' { 0.75 } default { 1 } }
    $cue = switch ($Mode) { 'createB' { 'cyan' } 'fallbackB' { 'cyan' } 'normal' { 'hidden' } default { 'yellow' } }
    Test-PlaybackSpeed $Mode $rate
    $position = Pause-AtStart -Exact
    Test-SeekPicture 0 $cue
    Write-Output "PID $($app.Id) $Mode volume=$volume offline=$expected $notice"
    if ($Mode -eq 'createA') {
        # Wait for publication before the toggle retires the online session.
        $path = Join-Path $Trial 'NiconeonMyGo/comments/sm9.json'
        Wait-ForControl { if (Test-Path -LiteralPath $path) { $true } } 'first published comment file' | Out-Null
        Select-Speed '1.5×'
        $offline.Toggle()
        Wait-ForControl { Find-NamedElement $window '保存済みコメント 1 件' } 'offline A after toggle' | Out-Null
    } elseif ($Mode -eq 'createB') {
        Select-Speed '1.25×'
    }
    if (!$app.CloseMainWindow() -or !$app.WaitForExit(10000) -or $app.ExitCode -ne 0) { throw 'Player failed to exit' }
} finally {
    $watch.Dispose()
    if (!$app.HasExited) { $app.Kill(); $app.WaitForExit(10000) | Out-Null }
    $app.Dispose()
}
