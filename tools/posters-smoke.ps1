# Only TestWindowsPackagedPosters supplies the disposable profile and loopback fixture.
param([ValidateSet('block','separate','live','partial','fallback','offline','legacy','remove','restored',
        'anonymous','other-video','anonymous-live','damaged','drag','drag-restart')][string]$Mode,
    [Parameter(Mandatory)][ValidateSet('sm9','nm9','so9')][string]$VideoID,
    [Parameter(Mandatory)][string]$Trial)
. "$PSScriptRoot/smoke.ps1" -PrepareOnly
if ($env:HTTPS_PROXY -notmatch '^http://127\.0\.0\.1:\d+$' -or $env:HTTP_PROXY -ne $env:HTTPS_PROXY -or
    !$env:SSL_CERT_FILE -or $env:NO_PROXY) {
    throw 'No loopback guest fixture'
}

function Wait-ForPosterText([string]$Text) {
    Wait-ForControl { Find-NamedElement $window $Text } $Text | Out-Null
}

function Test-UnidentifiedPoster([int]$Index) {
    $row = Wait-ForControl { Find-NamedElement $window "コメント $Index の投稿者を登録" } 'unidentified poster'
    if ($row.Current.IsEnabled) { throw 'Unidentified comment can be blocked' }
}

function Switch-PosterSource {
    $box = Wait-ForControl { Find-NamedElement $window 'オフラインモード' } 'offline switch'
    $box.GetCurrentPattern([Windows.Automation.TogglePattern]::Pattern).Toggle()
}

function Test-PosterFrames([string]$PublicCue, [string]$AnonymousCue = 'cyan') {
    Test-SeekPicture 0 $PublicCue
    # Opening the modal replaces the UIA tree. Never reuse a pre-dialog slider.
    (Get-PlayerRange '再生位置').SetValue(5)
    Test-SeekPicture 5 $PublicCue
    if ($Mode -ne 'partial') {
        (Get-PlayerRange '再生位置').SetValue(10)
        Test-SeekPicture 10 $AnonymousCue
        (Get-PlayerRange '再生位置').SetValue(15)
        Test-SeekPicture 15 'yellow'
    }
}

function Get-PosterControlPoint([string]$Name) {
    $button = Wait-ForControl { Find-NamedElement $window $Name } $Name
    $r = $button.Current.BoundingRectangle
    if (!$button.Current.IsEnabled -or $r.Width -lt 10 -or $r.Height -lt 10) { throw "Unavailable control $Name" }
    [Drawing.Point]::new($r.X + $r.Width/2, $r.Y + $r.Height/2)
}

function Invoke-PosterPointer($From, [string]$Target) {
    if ($null -eq $From) { throw 'No visible comment pixel or control' }
    $to = if ($Target) { Get-PosterControlPoint $Target } else { $From }
    [TrialDrop]::Pointer($app.Id, $From.X, $From.Y, $to.X, $to.Y)
    Write-Output "Pointer $From -> $to $Target"
}

function Test-PosterList([string]$ExpectedHash, [bool]$Undo) {
    if ((Get-FileHash -LiteralPath $list).Hash -ne $ExpectedHash -or
        [bool](Find-NamedElement $window 'NG登録を取り消す') -ne $Undo -or
        (Find-NamedElement $window 'NGユーザーの管理')) {
        throw 'Unexpected list, undo state or dialog'
    }
}

function Test-PosterDrag {
    $list = Join-Path $Trial 'NiconeonMyGo/ng-users.json'
    $cache = Join-Path $Trial 'NiconeonMyGo/comments/sm9.json'
    Wait-ForControl { if (Test-Path -LiteralPath $cache) { $true } } 'complete snapshot' | Out-Null
    $original = (Get-FileHash -LiteralPath $cache).Hash
    $empty = (Get-FileHash -LiteralPath $list).Hash
    $failure = 'NGユーザーを保存できませんでした。一覧は変更していません。'
    $undo = 'NG登録を取り消す'
    Test-SeekPicture 0 'yellow'
    (Get-PlayerRange '再生位置').SetValue(5)
    Test-SeekPicture 5 'yellow'
    # Both LAYER labels coincide. Drag the yellow foreground to a miss,
    # then to the actual NG button. The cyan author must be revealed.
    Invoke-PosterPointer (Get-PictureSamples).YellowPoint '再生位置'
    Test-PosterList $empty $false
    Test-SeekPicture 5 'yellow'
    Invoke-PosterPointer (Get-PictureSamples).YellowPoint 'NGユーザー'
    Wait-ForPosterText 'NG非表示 2 件'
    Test-SeekPicture 5 'cyan'
    $first = (Get-FileHash -LiteralPath $list).Hash
    if ($first -eq $empty) { throw 'Missing first registration' }
    Test-PosterList $first $true
    Invoke-PosterPointer (Get-PictureSamples).CyanPoint '弾幕'
    Test-PosterList $first $true
    Test-DanmakuState 'On'
    Test-SeekPicture 5 'cyan'

    # Deny publication on this disposable file only. The UI must still
    # show the same paused frame, filters and undo after both failures.
    $lock = [IO.File]::Open($list, 'Open', 'Read', 'None')
    try {
        Invoke-PosterPointer (Get-PictureSamples).CyanPoint 'NGユーザー'
        Wait-ForPosterText $failure
    } finally { $lock.Dispose() }
    Test-PosterList $first $true
    Test-SeekPicture 5 'cyan'
    Invoke-PosterPointer (Get-PictureSamples).CyanPoint 'NGユーザー'
    Wait-ForPosterText 'NG非表示 4 件'
    Test-SeekPicture 5 'hidden'
    if (Find-NamedElement $window $failure) { throw 'Stale registration failure' }
    $both = (Get-FileHash -LiteralPath $list).Hash
    if ($both -eq $first) { throw 'Missing second registration' }
    (Get-PlayerRange '再生位置').SetValue(10)
    Test-SeekPicture 10 'hidden'
    $lock = [IO.File]::Open($list, 'Open', 'Read', 'None')
    try {
        Invoke-PosterPointer (Get-PosterControlPoint $undo)
        Wait-ForPosterText $failure
    } finally { $lock.Dispose() }
    Test-PosterList $both $true
    Test-SeekPicture 10 'hidden'
    Invoke-PosterPointer (Get-PosterControlPoint $undo)
    Wait-ForPosterText 'NG非表示 2 件'
    Test-SeekPicture 10 'cyan'
    Test-PosterList $first $false
    if (Find-NamedElement $window $failure) { throw 'Stale undo failure' }
    Write-Output 'Both locked saves reported failure. Retrying undo restored the exact first list.'

    (Get-PlayerRange '再生位置').SetValue(15)
    Test-SeekPicture 15 'yellow'
    Invoke-PosterPointer (Get-PictureSamples).YellowPoint 'NGユーザー'
    Test-PosterList $first $false
    Test-SeekPicture 15 'yellow'
    (Get-PlayerRange '再生位置').SetValue(10)
    Test-SeekPicture 10 'cyan'
    $point = (Get-PictureSamples).CyanPoint
    Switch-Danmaku 'Off'
    Test-SeekPicture 10 'hidden'
    Invoke-PosterPointer $point 'NGユーザー'
    Test-PosterList $first $false
    Switch-Danmaku 'On'
    Test-SeekPicture 10 'cyan'
    Invoke-PosterPointer (Get-PictureSamples).CyanPoint
    Wait-ForControl { if ($app.MainWindowTitle.Contains('再生中')) { $true } } 'video click' | Out-Null
    Test-PlaybackSpeed 'Click on a comment' 1.5
    Send-LocalDrop $replacement
    Wait-ForSwitch $replacement
    Test-PlaybackSpeed 'External file drop after NG drag' 1.5
    Switch-PosterSource
    # UIA queues the toggle. On the dropped file without a video ID, the
    # submit button changes when the player has actually entered offline mode.
    Wait-ForPosterText '保存分を表示'
    Test-PosterList $first $false
    if ((Get-FileHash -LiteralPath $cache).Hash -ne $original) { throw 'Modified the full snapshot' }
}

$sample = Join-Path $folder "NGの試験 [$VideoID].mp4"
Copy-Item -LiteralPath $clip -Destination $sample
$arguments = '--profile-dir "{0}" "{1}"' -f $Trial, $sample
$app = Start-Process -FilePath $exe -ArgumentList $arguments -WorkingDirectory $folder -PassThru
$watch = [TrialPicker]::Watch($app)
try {
    $handle = Wait-ForControl { if ($app.MainWindowHandle -ne 0) { $app.MainWindowHandle } } 'player'
    $window = [Windows.Automation.AutomationElement]::FromHandle($handle)
    if ($Mode -eq 'other-video') {
        Wait-ForPosterText 'オフライン・動画のみ（保存分なし）'
        Switch-PosterSource
    }
    $notice = switch ($Mode) {
        'legacy' { '保存済みコメント 1 件' }
        'drag' { 'コメント 5 件' }
        'drag-restart' { '保存済みコメント 5 件' }
        'partial' { 'コメント 2 件' }
        'damaged' { 'オフライン・動画のみ（保存分を使えません）' }
        { $_ -in 'block','separate','live','other-video','anonymous-live' } { 'コメント 4 件' }
        default { '保存済みコメント 4 件' }
    }
    Wait-ForPosterText $notice
    if ($Mode -eq 'fallback') { Wait-ForPosterText 'コメントを取得できませんでした（HTTP 503）' }
    if ($Mode -in 'live','partial','fallback','offline','remove') { Wait-ForPosterText 'NG非表示 2 件' }
    if ($Mode -in 'block','drag') { Select-Speed '1.5×' }
    $rate = if ($Mode -eq 'separate') { 1 } else { 1.5 }
    if ($Mode -in 'block','live','offline','restored') { Test-PlaybackSpeed $Mode $rate }
    Pause-AtStart -Exact | Out-Null
    Write-Output "PID $($app.Id) $Mode $notice"
    if ($Mode -eq 'drag') {
        Test-PosterDrag
    } elseif ($Mode -eq 'drag-restart') {
        Wait-ForPosterText 'NG非表示 2 件'
        if (Find-NamedElement $window 'NG登録を取り消す') { throw 'Reconstructed undo from disk' }
        Test-SeekPicture 0 'hidden'
        (Get-PlayerRange '再生位置').SetValue(5)
        Test-SeekPicture 5 'cyan'
        (Get-PlayerRange '再生位置').SetValue(10)
        Test-SeekPicture 10 'cyan'
        (Get-PlayerRange '再生位置').SetValue(15)
        Test-SeekPicture 15 'yellow'
    } elseif ($Mode -in 'block','separate') {
        Test-SeekPicture 0 'yellow'
        $cache = Join-Path $Trial 'NiconeonMyGo/comments/sm9.json'
        Wait-ForControl { if (Test-Path -LiteralPath $cache) { $true } } 'complete snapshot' | Out-Null
        Invoke-PlayerButton 'NGユーザー'
        Test-UnidentifiedPoster 4
        if ($Mode -eq 'separate') {
            # Deny a single edit on the synthetic profile after a successful fetch.
            $key = Join-Path $Trial 'NiconeonMyGo/ng-users.json'
            $lock = [IO.File]::Open($key, 'Open', 'Read', 'None')
            try {
                Invoke-PlayerButton 'コメント 1 の投稿者を登録'
                Wait-ForPosterText 'NGユーザーを保存できませんでした。一覧は変更していません。'
            } finally { $lock.Dispose() }
            Invoke-PlayerButton '閉じる'
            Test-PosterFrames 'yellow'
        } else {
            Invoke-PlayerButton 'コメント 1 の投稿者を登録'
            Wait-ForPosterText 'NGユーザーを登録しました。'
            Invoke-PlayerButton '閉じる'
            Wait-ForPosterText 'NG非表示 2 件'
            Test-PosterFrames 'hidden'
        }
    } elseif ($Mode -eq 'legacy') {
        Test-SeekPicture 0 'yellow'
        $list = Join-Path $Trial 'NiconeonMyGo/ng-users.json'
        $before = (Get-FileHash -LiteralPath $list).Hash
        Invoke-PosterPointer (Get-PictureSamples).YellowPoint 'NGユーザー'
        Test-PosterList $before $false
        Test-SeekPicture 0 'yellow'
        Invoke-PlayerButton 'NGユーザー'
        Test-UnidentifiedPoster 1
        Invoke-PlayerButton '閉じる'
        Test-SeekPicture 0 'yellow'
    } elseif ($Mode -eq 'damaged') {
        Wait-ForPosterText 'NGユーザーを読み込めません。投稿者を識別できるコメントと保存を停止しました。'
        Test-SeekPicture 0 'hidden'
    } elseif ($Mode -eq 'remove') {
        Test-SeekPicture 0 'hidden'
        Invoke-PlayerButton 'NGユーザー'
        Invoke-PlayerButton '登録済み一覧'
        Invoke-PlayerButton '登録 1 を解除'
        Wait-ForPosterText 'NGユーザーを解除しました。'
        Invoke-PlayerButton '閉じる'
        Test-PosterFrames 'yellow'
    } elseif ($Mode -in 'restored','other-video') {
        Test-PosterFrames 'yellow'
    } elseif ($Mode -in 'anonymous','anonymous-live') {
        if ($Mode -eq 'anonymous') {
            Invoke-PlayerButton 'NGユーザー'
            Invoke-PlayerButton 'コメント 3 の投稿者を登録'
            Wait-ForPosterText 'NGユーザーを登録しました。'
            Invoke-PlayerButton '閉じる'
        }
        Wait-ForPosterText 'NG非表示 1 件'
        Test-PosterFrames 'yellow' 'hidden'
        if ($Mode -eq 'anonymous-live') {
            Switch-PosterSource
            Wait-ForPosterText 'オフライン'
            Wait-ForPosterText '保存済みコメント 4 件'
            Wait-ForPosterText 'NG非表示 1 件'
            (Get-PlayerRange '再生位置').SetValue(10)
            Test-SeekPicture 10 'hidden'
        }
    } else {
        if ($Mode -eq 'fallback') {
            Test-SeekPicture 0 'hidden'
            Switch-PosterSource
            Wait-ForPosterText 'オフライン'
            Wait-ForPosterText '保存済みコメント 4 件'
            Wait-ForPosterText 'NG非表示 2 件'
        }
        Test-PosterFrames 'hidden'
    }
    $selector = Wait-ForControl { Find-NamedElement $window '再生速度' } 'speed'
    $label = $rate.ToString([CultureInfo]::InvariantCulture) + '×'
    if ($selector.GetCurrentPattern([Windows.Automation.ValuePattern]::Pattern).Current.Value -ne $label) {
        throw 'Playback rate changed during a filter edit'
    }
    $expectedExit = if ($Mode -eq 'separate') { 2 } else { 0 }
    if (!$app.CloseMainWindow() -or !$app.WaitForExit(10000) -or $app.ExitCode -ne $expectedExit) {
        throw "Unexpected player exit code $($app.ExitCode)"
    }
} finally {
    $watch.Dispose()
    if (!$app.HasExited) { $app.Kill(); $app.WaitForExit(10000) | Out-Null }
    $app.Dispose()
}
