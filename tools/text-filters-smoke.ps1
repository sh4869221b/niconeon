# Only TestWindowsPackagedTextFilters supplies the disposable trial and loopback fixture.
param([Parameter(Mandatory)][ValidateSet('edit','separate','live','fallback','offline','removed')][string]$Mode,
    [Parameter(Mandatory)][string]$Trial)
. "$PSScriptRoot/smoke.ps1" -PrepareOnly
if ($env:HTTPS_PROXY -notmatch '^http://127\.0\.0\.1:\d+$' -or $env:HTTP_PROXY -ne $env:HTTPS_PROXY -or
    !$env:SSL_CERT_FILE -or $env:NO_PROXY) {
    throw 'No loopback guest fixture'
}

function Wait-ForFilterText([string]$Text) {
    Wait-ForControl { Find-NamedElement $window $Text } $Text | Out-Null
}

function Set-FilterPattern([string]$Expression, [string]$Original = '') {
    $field = Wait-ForControl { Find-NamedElement $window '正規表現' } 'pattern input'
    $value = $field.GetCurrentPattern([Windows.Automation.ValuePattern]::Pattern)
    Wait-ForControl { if ($value.Current.Value -ceq $Original) { $true } } 'original expression' | Out-Null
    $value.SetValue($Expression)
    Wait-ForControl { if ($value.Current.Value -ceq $Expression) { $true } } 'typed expression' | Out-Null
}

function Test-FilterPictures([string]$AtZero, [string]$AtEnd) {
    Test-SeekPicture 0 $AtZero
    (Get-PlayerRange '再生位置').SetValue(5)
    Test-SeekPicture 5 'cyan'
    if ($Mode -eq 'offline') {
        # Rows 1 and 2 share an author. Only the second is visible and
        # eligible for NG registration. Undo must leave both regex hits hidden.
        Use-CommentWindow {
            Wait-ForFilterText '保存済みコメント 4 件'
            Wait-ForFilterText '本文で非表示 2 件'
            Wait-ForFilterText '予告編'
            if ((Find-NamedElement $window '予告12') -or (Find-NamedElement $window '予告99')) {
                throw 'Reading list exposed filtered cache rows'
            }
            Invoke-PlayerButton 'コメント 2 の投稿者を登録'
            Wait-ForFilterText 'NGユーザーを登録しました。'
            Wait-ForFilterText 'NG非表示 1 件'
            Wait-ForFilterText '続き'
            if (Find-NamedElement $window '予告編') { throw 'Blocked author left in list' }
            Write-Output 'Offline comments window: 4 cached, 2 hidden by regex, 1 more by NG, 1 remaining'
        }
        Wait-ForFilterText '本文で非表示 2 件'
        Wait-ForFilterText 'NG非表示 1 件'
        Test-SeekPicture 5 'hidden'
        Invoke-PlayerMenuItem 'NG登録を取り消す'
        Test-SeekPicture 5 'cyan'
        Wait-ForFilterText '本文で非表示 2 件'
        (Get-PlayerRange '再生位置').SetValue(0)
        Test-SeekPicture 0 'hidden'
        (Get-PlayerRange '再生位置').SetValue(5)
        Test-SeekPicture 5 'cyan'
        Write-Output 'NG registration and undo affected only the remaining matching author row'
    }
    (Get-PlayerRange '再生位置').SetValue(10)
    Test-SeekPicture 10 'yellow'
    (Get-PlayerRange '再生位置').SetValue(15)
    Test-SeekPicture 15 $AtEnd
}

function Test-RejectedEdits {
    $hash = (Get-FileHash -LiteralPath $list).Hash
    $failure = '本文フィルターを保存できませんでした。一覧は変更していません。'
    foreach ($case in 'syntax','locked','length','read-only') {
        Invoke-PlayerMenuItem '本文フィルター'
        if ($case -eq 'locked') {
            $lock = [IO.File]::Open($list, 'Open', 'Read', 'None')
            try {
                Invoke-PlayerButton '式 1 を削除'
                Wait-ForFilterText $failure
            } finally { $lock.Dispose() }
        } elseif ($case -eq 'length') {
            Set-FilterPattern ('長' * 129)
            Invoke-PlayerButton '追加'
            Wait-ForFilterText '正規表現は 128 文字以内で入力してください。'
        } else {
            Invoke-PlayerButton '式 1 を編集'
            if ($case -eq 'syntax') {
                Set-FilterPattern '[' $firstRule
                Invoke-PlayerButton '変更を保存'
                Wait-ForFilterText '正規表現に閉じ角括弧 ] がありません。'
            } else {
                Set-FilterPattern '^続き$' $firstRule
                # Let the app read and compare the original, then deny replacement.
                $attrs = [IO.File]::GetAttributes($list)
                [IO.File]::SetAttributes($list, $attrs -bor [IO.FileAttributes]::ReadOnly)
                try {
                    Invoke-PlayerButton '変更を保存'
                    Wait-ForFilterText $failure
                } finally { [IO.File]::SetAttributes($list, $attrs) }
            }
        }
        Wait-ForFilterText '1 / 32 件'
        Invoke-PlayerButton '閉じる'
        Wait-ForFilterText '本文で非表示 1 件'
        Test-SeekPicture 0 'hidden'
        if ((Get-FileHash -LiteralPath $list).Hash -ne $hash) { throw 'Changed list after rejection' }
        Write-Output "$case rejection visible, unchanged list, original rule still active at 0s"
    }
}

function Test-PlayingEdit {
    Invoke-PlayerButton '再生'
    $position = Get-PlayerRange '再生位置'
    $before = Wait-ForControl { if ($position.Current.Value -gt 0.2) { $position.Current.Value } } 'resume'
    $timer = [Diagnostics.Stopwatch]::StartNew()
    Invoke-PlayerMenuItem '本文フィルター'
    Invoke-PlayerButton '式 1 を編集'
    Set-FilterPattern $finalRule $firstRule
    Invoke-PlayerButton '変更を保存'
    Wait-ForFilterText '式を変更しました。'
    Invoke-PlayerButton '閉じる'
    Wait-ForFilterText '本文で非表示 2 件'
    # Modal UIA elements replace the playback tree. Read the new slider.
    $position = Get-PlayerRange '再生位置'
    $after = Wait-ForControl { if ($position.Current.Value -gt $before + 0.6) { $position.Current.Value } } 'playing edit' 4
    $elapsed = $timer.Elapsed.TotalSeconds
    if (!$app.MainWindowTitle.Contains('再生中') -or [Math]::Abs($after-$before-1.5*$elapsed) -gt 0.35) {
        throw 'Editing interrupted playback'
    }
    Write-Output ('Edited while playing at 1.5x, {0:F3}s -> {1:F3}s in {2:F3}s' -f $before, $after, $elapsed)
    Test-PlaybackSpeed 'After text filter edit' 1.5
}

$firstRule = '^予告12$'
$finalRule = '^予告[0-9]+$'
$list = Join-Path $Trial 'NiconeonMyGo/comment-filters.json'
$cache = Join-Path $Trial 'NiconeonMyGo/comments/sm9.json'
$settings = Join-Path $Trial 'NiconeonMyGo/settings.json'
$sample = Join-Path $folder '本文の試験 [sm9].mp4'
Copy-Item -LiteralPath $clip -Destination $sample
$arguments = '--profile-dir "{0}" "{1}"' -f $Trial, $sample
$app = Start-Process -FilePath $exe -ArgumentList $arguments -WorkingDirectory $folder -PassThru
$watch = [TrialPicker]::Watch($app)
try {
    $handle = Wait-ForControl { if ($app.MainWindowHandle -ne 0) { $app.MainWindowHandle } } 'player'
    $window = [Windows.Automation.AutomationElement]::FromHandle($handle)
    if ($Mode -eq 'edit') {
        Wait-ForControl { if (Test-Path -LiteralPath "$env:SSL_CERT_FILE.pending") { $true } } 'pending guest reply' | Out-Null
        Wait-ForFilterText '取得中…'
        Invoke-PlayerMenuItem '本文フィルター'
        Set-FilterPattern $firstRule
        Invoke-PlayerButton '追加'
        Wait-ForFilterText '式を追加しました。'
        Invoke-PlayerButton '閉じる'
        [IO.File]::WriteAllText("$env:SSL_CERT_FILE.reply", '')
        Write-Output "Added $firstRule while the synthetic response was pending"
    }
    if ($Mode -in 'edit','live','separate') {
        Wait-ForFilterText 'コメント 4 件'
    } else {
        Wait-ForFilterText '保存済みコメント 4 件'
        if ($Mode -eq 'fallback') {
            Wait-ForFilterText 'コメントを取得できませんでした（HTTP 503）'
        } else {
            Wait-ForFilterText 'オフライン'
        }
    }
    if ($Mode -eq 'edit') { Select-Speed '1.5×' }
    Pause-AtStart -Exact | Out-Null
    Write-Output "PID $($app.Id) $Mode"
    if ($Mode -eq 'edit') {
        Wait-ForFilterText '本文で非表示 1 件'
        Wait-ForControl { if ((Test-Path -LiteralPath $cache) -and (Test-Path -LiteralPath $settings)) { $true } } 'saved snapshot and speed' | Out-Null
        $original = (Get-FileHash -LiteralPath $cache).Hash
        $prefs = (Get-FileHash -LiteralPath $settings).Hash
        Test-SeekPicture 0 'hidden'
        Test-RejectedEdits
        Test-PlayingEdit
        if ((Get-FileHash -LiteralPath $cache).Hash -ne $original -or (Get-FileHash -LiteralPath $settings).Hash -ne $prefs) {
            throw 'An edit changed playback settings or cached data'
        }
        Pause-AtStart -Exact | Out-Null
        Test-FilterPictures 'hidden' 'hidden'
    } elseif ($Mode -in 'separate','removed') {
        Invoke-PlayerMenuItem '本文フィルター'
        Wait-ForFilterText '0 / 32 件'
        Invoke-PlayerButton '閉じる'
        Test-FilterPictures 'yellow' 'cyan'
    } else {
        Wait-ForFilterText '本文で非表示 2 件'
        Invoke-PlayerMenuItem '本文フィルター'
        Invoke-PlayerButton '式 1 を編集'
        $field = Wait-ForControl { Find-NamedElement $window '正規表現' } 'restored pattern'
        $value = $field.GetCurrentPattern([Windows.Automation.ValuePattern]::Pattern)
        Wait-ForControl { if ($value.Current.Value -ceq $finalRule) { $true } } 'exact restored Japanese pattern' | Out-Null
        Invoke-PlayerButton '閉じる'
        Test-FilterPictures 'hidden' 'hidden'
        if ($Mode -eq 'fallback') {
            Invoke-PlayerMenuItem 'オフラインモード'
            Wait-ForFilterText 'オフライン'
            Wait-ForFilterText '本文で非表示 2 件'
            Test-SeekPicture 15 'hidden'
        } elseif ($Mode -eq 'offline') {
            Invoke-PlayerMenuItem '本文フィルター'
            Invoke-PlayerButton '式 1 を削除'
            Wait-ForFilterText '式を削除しました。'
            Invoke-PlayerButton '閉じる'
            Test-SeekPicture 15 'cyan'
            Send-LocalDrop $replacement
            Wait-ForSwitch $replacement
            Test-PlaybackSpeed 'External drop after offline removal' 1.5
        }
    }
    if (!$app.CloseMainWindow() -or !$app.WaitForExit(10000) -or $app.ExitCode -ne 0) {
        throw "Unexpected exit code $($app.ExitCode)"
    }
} finally {
    $watch.Dispose()
    if (!$app.HasExited) { $app.Kill(); $app.WaitForExit(10000) | Out-Null }
    $app.Dispose()
}
