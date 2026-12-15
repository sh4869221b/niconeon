# Only TestWindowsPackagedOffline supplies the isolated profiles and loopback guest.
param([Parameter(Mandatory)][ValidateSet('density','densityRetry','window','sidecar','retry','playback','limits','pending')][string]$Mode)
. "$PSScriptRoot/smoke.ps1" -PrepareOnly
if ($env:HTTPS_PROXY -notmatch '^http://127\.0\.0\.1:\d+$' -or $env:HTTP_PROXY -ne $env:HTTPS_PROXY -or
    !$env:SSL_CERT_FILE -or $env:NO_PROXY) {
    throw 'No loopback guest fixture'
}

function Wait-CommentText([string]$Text) {
    Wait-ForControl { Find-NamedElement $window $Text } $Text 6 | Out-Null
}

function Open-CommentFile([string]$Path, [string]$Notice) {
    Open-PlayerMenu
    Select-LocalSample 'コメントを開く' $Path
    Wait-CommentText $Notice
    Write-Output "Native picker $([IO.Path]::GetFileName($Path)) -> $Notice"
}

function Test-SameNameComments {
    $same = "同名$verified"
    Select-LocalSample '動画を開く' $sample
    Wait-CommentText $same
    Write-Output "Native video picker -> $same"
    $position = Pause-AtStart -Exact
    Test-SeekPicture 0 'yellow'
    if ($Mode -eq 'sidecar') {
        Select-Speed '2×'
        $position.SetValue(5)
        Test-SeekPicture 5 'cyan'
        $position.SetValue(0)
        Test-SeekPicture 0 'yellow'
        Invoke-PlayerButton '再生'
        Test-PlaybackSpeed 'Same-name file' 2
        Test-SeekPicture 5 'cyan' -Playing
        Pause-AtStart -Exact | Out-Null

        # A manual choice overrides automatic comments for this open only.
        $manual = Join-Path $folder '手動指定.json'
        [IO.File]::WriteAllText($manual, '[{"body":"MANUAL","vposMs":0,"commands":["ue","big","cyan"]}]')
        Open-CommentFile $manual 'ファイル 1 件（動画ID未照合）'
        Test-SeekPicture 0 'cyan'
        Send-LocalDrop $sample
        Wait-CommentText $same
        Write-Output "Reopened by drop -> $same"
        Pause-AtStart -Exact | Out-Null
        Test-SeekPicture 0 'yellow'
        Invoke-PlayerMenuItem '保存分を表示'
        Wait-CommentText '保存済みコメント 1 件'
        Test-SeekPicture 0 'cyan'
    }

    $mismatch = '[{"body":"WRONG","videoId":"nm9","vposMs":0,"commands":["ue","big","yellow"]}]'
    $broken = '[{"body":"PARTIAL","vposMs":0,"commands":["ue","big","yellow"]},'
    $cases = @(
        @('別作品 [sm9]', $mismatch, 'コメントファイルの動画IDが一致しません', '保存済みコメント 1 件', 'cyan'),
        @('途中 [sm9]', $broken, 'yt-dlp のニコニココメント形式ではありません', '保存済みコメント 1 件', 'cyan'),
        @('保存なし [sm10]', $mismatch, 'コメントファイルの動画IDが一致しません', 'オフライン・動画のみ（保存分なし）', 'hidden')
    )
    foreach ($case in $cases) {
        $base = Join-Path $folder $case[0]
        Copy-Item -LiteralPath $clip -Destination "$base.mp4"
        [IO.File]::WriteAllText("$base.comments.json", $case[1])
        Send-LocalDrop "$base.mp4"
        Wait-CommentText ("同名ファイル：" + $case[2])
        Wait-CommentText $case[3]
        Write-Output "$($case[2]) -> $($case[3])"
        Pause-AtStart -Exact | Out-Null
        Test-SeekPicture 0 $case[4]
        if ($Mode -eq 'retry') {
            Invoke-PlayerMenuItem '再取得'
            Wait-CommentText 'コメント 1 件'
            Test-SeekPicture 0 'yellow'
            Write-Output 'Explicit retry -> live comment'
            break
        }
    }
    if ((Get-FileHash -LiteralPath $known).Hash -ne (Get-FileHash -LiteralPath $aliasFile).Hash) {
        throw 'Same-name file changed'
    }
}

function Test-FilePlayback {
    Open-CommentFile $aliasFile $unverified
    Test-SeekPicture 0 'yellow'
    Select-Speed '2×'
    (Get-PlayerRange '再生位置').SetValue(5)
    Test-SeekPicture 5 'cyan'
    Use-CommentWindow {
        foreach ($index in 2, 3) {
            $row = Wait-ForControl { Find-NamedElement $window "コメント $index の投稿者を登録" } 'unidentified author'
            if ($row.Current.IsEnabled) { throw 'Missing or unscoped anonymous author could be registered' }
        }
    }
    Invoke-PlayerMenuItem '本文フィルター'
    $field = Wait-ForControl { Find-NamedElement $window '正規表現' } 'regex input'
    $value = $field.GetCurrentPattern([Windows.Automation.ValuePattern]::Pattern)
    $value.SetValue('^予告')
    Wait-ForControl { if ($value.Current.Value -ceq '^予告') { $true } } 'regex value' | Out-Null
    Invoke-PlayerButton '追加'
    Wait-CommentText '式を追加しました。'
    Invoke-PlayerButton '閉じる'
    Wait-CommentText '本文で非表示 1 件'
    Test-SeekPicture 5 'hidden'
    Open-CommentFile $known $verified
    Wait-CommentText '本文で非表示 1 件'
    Test-SeekPicture 5 'hidden'
    (Get-PlayerRange '再生位置').SetValue(10)
    Test-SeekPicture 10 'yellow'
    Use-CommentWindow {
        Invoke-PlayerButton 'コメント 3 の投稿者を登録'
        Wait-CommentText 'NGユーザーを登録しました。'
    }
    Wait-CommentText 'NG非表示 1 件'
    Test-SeekPicture 10 'hidden'
    Invoke-PlayerMenuItem 'NG登録を取り消す'
    Test-SeekPicture 10 'yellow'
    Invoke-PlayerMenuItem '本文フィルター'
    Invoke-PlayerButton '式 1 を削除'
    Wait-CommentText '式を削除しました。'
    Invoke-PlayerButton '閉じる'
    (Get-PlayerRange '再生位置').SetValue(5)
    Test-SeekPicture 5 'cyan'
    (Get-PlayerRange '再生位置').SetValue(0)
    Test-SeekPicture 0 'yellow'
    Invoke-PlayerButton '再生'
    Test-SeekPicture 0 'yellow' -Playing
    Test-PlaybackSpeed 'Local file' 2
    Test-SeekPicture 5 'cyan' -Playing

    Send-LocalDrop $replacement
    Wait-ForSwitch $replacement
    Pause-AtStart -Exact | Out-Null
    Test-SeekPicture 0 'hidden'
    Open-CommentFile $known $unverified
    Invoke-PlayerMenuItem '動画IDを指定'
    Wait-CommentText '動画ID'
    Invoke-PlayerButton '閉じる'
    Test-SeekPicture 0 'yellow'
}

function Test-FileLimits {
    # The first invalid file must leave the cached picture intact.
    $invalid = Join-Path $folder '壊れた.json'
    [IO.File]::WriteAllText($invalid, '[{"body":"partial","vposMs":0},')
    Open-CommentFile $invalid 'yt-dlp のニコニココメント形式ではありません'
    Wait-CommentText '保存済みコメント 1 件'
    Test-SeekPicture 0 'cyan'
    Open-CommentFile $aliasFile $unverified
    Test-SeekPicture 0 'yellow'
    Select-Speed '2×'
    $later = '{"body":"later","vposMs":60000},'
    $last = '{"body":"LIMIT","commands":["ue","cyan","big"],"vposMs":0}]'
    $exact = '[' + ($later * 14999) + $last
    $cases = @(
        @('空.json', '[]', 'コメントファイルが空です'),
        @('時刻なし.json', '[{"body":"no clock","postedAt":0}]', 'コメントの本文または再生時刻が不正です'),
        @('別動画 [nm9].comments.json', $exact, 'コメントファイルの動画IDが一致しません'),
        @('件数超過.json', ('[' + $later + $exact.Substring(1)), 'コメントは 15,000 件までです'),
        @('サイズ超過.json', $exact.PadRight(16MB + 1), 'コメントファイルは 16 MiB までです'),
        @('コマンド超過.json', ('[{"vposMs":0,"body":"x","commands":[' + ('"x",' * 64) + '"ue"]}]'), 'コマンドはコメント 1 件につき 64 個までです')
    )
    foreach ($case in $cases) {
        $path = Join-Path $folder $case[0]
        [IO.File]::WriteAllText($path, $case[1])
        Open-CommentFile $path $case[2]
        Wait-CommentText $unverified
        Test-SeekPicture 0 'yellow'
    }
    $limit = Join-Path $folder '上限 [sm9].json'
    [IO.File]::WriteAllText($limit, $exact.PadRight(16MB))
    $label = 'ファイル 15000 件（動画ID一致）'
    Open-CommentFile $limit $label
    Test-SeekPicture 0 'cyan'
    Invoke-PlayerButton '再生'
    Test-SeekPicture 0 'cyan' -Playing
    $before = (Get-PlayerRange '再生位置').Current.Value
    Open-CommentFile $invalid 'yt-dlp のニコニココメント形式ではありません'
    Wait-CommentText $label
    if ((Get-PlayerRange '再生位置').Current.Value -lt $before) { throw 'Restarted after a failed import' }
    Test-PlaybackSpeed 'After malformed file' 2
    Pause-AtStart -Exact | Out-Null
    Test-SeekPicture 0 'cyan'
}

$sample = Join-Path $folder '動画.part.1 [SM9].mp4'
$known = Join-Path $folder '動画.part.1 [SM9].comments.json'
$aliasFile = Join-Path $folder '別名のコメント.json'
$verified = 'ファイル 4 件（動画ID一致）'
$unverified = 'ファイル 4 件（動画ID未照合）'
$automatic = $Mode -in 'sidecar','retry'
if (!$automatic) { $sample = Join-Path $folder '別の動画 [SM9].mp4' }
Copy-Item -LiteralPath $clip -Destination $sample
Copy-Item -LiteralPath 'testdata/yt-dlp.comments.json' -Destination $known
Copy-Item -LiteralPath $known -Destination $aliasFile
if ($Mode -eq 'densityRetry') {
    # A present but invalid sibling selects the cache without a guest
    # lookup. Only the explicit retry should use the loopback fixture.
    [IO.File]::WriteAllText([IO.Path]::ChangeExtension($sample, 'comments.json'), '[')
}
$start = @{FilePath=$exe; WorkingDirectory=$folder; PassThru=$true}
if (!$automatic) { $start.ArgumentList = ('"{0}"' -f $sample) }
$app = Start-Process @start
$watch = [TrialPicker]::Watch($app)
try {
    $handle = Wait-ForControl { if ($app.MainWindowHandle -ne 0) { $app.MainWindowHandle } } 'player'
    $window = [Windows.Automation.AutomationElement]::FromHandle($handle)
    if ($Mode -in 'density','densityRetry') {
        . "$PSScriptRoot/comment-density-smoke.ps1"
    } elseif ($Mode -eq 'window') {
        . "$PSScriptRoot/comment-window-smoke.ps1"
    } elseif ($automatic) {
        Test-SameNameComments
    } elseif ($Mode -eq 'pending') {
        Wait-ForControl { if (Test-Path -LiteralPath "$env:SSL_CERT_FILE.pending") { $true } } 'pending guest request' 6 | Out-Null
        Wait-CommentText '取得中…'
        Use-CommentWindow {
            Wait-CommentText '取得中…'
            if (Find-NamedElement $window 'CACHE') { throw 'Pending guest lookup showed an old snapshot' }
        }
        Open-CommentFile $known $verified
        Wait-ForControl { if (Test-Path -LiteralPath "$env:SSL_CERT_FILE.canceled") { $true } } 'guest cancellation' 5 | Out-Null
        Test-PlaybackSpeed 'After canceling guest request' 1
        Pause-AtStart -Exact | Out-Null
        foreach ($button in '保存分を表示', 'コメント取得') {
            Invoke-PlayerMenuItem 'オフラインモード'
            Test-PlayerMenuItem $button
            Wait-CommentText $verified
            Test-SeekPicture 0 'yellow'
        }
    } else {
        # Different basename, same ID. Only the manual picker may import it.
        Wait-CommentText 'オフライン'
        Wait-CommentText '保存済みコメント 1 件'
        Pause-AtStart -Exact | Out-Null
        Test-SeekPicture 0 'cyan'
        if ($Mode -eq 'playback') { Test-FilePlayback } else { Test-FileLimits }
    }
    if (!$app.CloseMainWindow() -or !$app.WaitForExit(10000) -or $app.ExitCode -ne 0) { throw 'Player failed to exit' }
} finally {
    $watch.Dispose()
    if (!$app.HasExited) { $app.Kill(); $app.WaitForExit(10000) | Out-Null }
    $app.Dispose()
}
