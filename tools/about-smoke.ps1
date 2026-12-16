# Only TestWindowsPackagedDiagnostics supplies this disposable offline profile.
param([string]$Trial)
. "$PSScriptRoot/smoke.ps1" -PrepareOnly
. "$PSScriptRoot/preset-smoke.ps1" -KeysOnly
. "$PSScriptRoot/player-display.ps1"
if ($env:HTTPS_PROXY -notmatch '^http://127\.0\.0\.1:\d+$' -or !$env:SSL_CERT_FILE -or $env:NO_PROXY -or
    !$Trial.EndsWith('PII-TEST-profile@example.invalid')) { throw 'Missing isolated test fixtures' }
Add-Type -AssemblyName System.Windows.Forms
$captures = New-Item -ItemType Directory -Path dist/about -Force
$title = 'バージョン情報'
$version = (Get-Content -Raw -LiteralPath VERSION).Trim()
$source = (Get-Content -Raw -LiteralPath "$folder/SOURCE.txt").Trim()
if ((Get-AuthenticodeSignature -LiteralPath $exe).Status -ne 'NotSigned') { throw 'Expected unsigned ZIP executable' }
$build = go version -m -json $exe | ConvertFrom-Json
if ($LASTEXITCODE -or $build.Path -cne 'github.com/sh4869221b/niconeon-mygo') { throw 'Wrong module' }
$modules = @{}
foreach ($dep in $build.Deps) { $modules[$dep.Path] = $dep.Version }
$mygo = ($build.Deps | Where-Object Path -eq 'github.com/egoist/mygo').Replace
if ($modules.Count -ne 6 -or $mygo.Path -cne 'github.com/sh4869221b/niconico-desktop-mygo/dependencies/mygo' -or
    $mygo.Version -cnotmatch '-([0-9a-f]{12})$') { throw 'Recheck dependency notices' }
$revision = ($mygo.Version -split '-')[-1]
$system = [Environment]::OSVersion.Version.ToString(3)
$sample = Join-Path $folder 'PII-TEST-film [sm9876543210].mp4'
Copy-Item -LiteralPath $clip -Destination $sample
$sentinel = 'PII-TEST-clipboard'
$private = 'PII-TEST|fake9876|@example\.invalid|sm9876543210|--profile-dir|\.mp4|\.webm|[A-Za-z]:\\|Cookie=|Authorization='

function Save-AboutView([string]$Name) {
    if ($window.Current.ProcessId -ne $app.Id -or [TrialPlayerWindow]::GetForegroundWindow() -ne $handle) {
        throw 'Expected the active package information window'
    }
    Start-Sleep -Milliseconds 200
    $r = [PlayerDisplay]::Client($handle, $app.Id)
    $image = [Drawing.Bitmap]::new($r.Width, $r.Height)
    $graphics = [Drawing.Graphics]::FromImage($image)
    try {
        $graphics.CopyFromScreen($r.X, $r.Y, 0, 0, $image.Size)
        $image.Save((Join-Path $captures.FullName "$Name.png"), [Drawing.Imaging.ImageFormat]::Png)
    } finally {
        $graphics.Dispose()
        $image.Dispose()
    }
}

function Test-AboutPrivacy {
    $all = $window.FindAll([Windows.Automation.TreeScope]::Descendants, [Windows.Automation.Condition]::TrueCondition)
    foreach ($control in $all) {
        if ($control.Current.Name -match $private -or $control.Current.HelpText -match $private) {
            throw 'Synthetic private data in package window'
        }
    }
}

function Test-Report([string]$Route, [string]$Stage, [string]$Code) {
    [Windows.Forms.Clipboard]::SetText($sentinel)
    Invoke-PlayerButton '診断情報を表示'
    Wait-ForControl { Find-NamedElement $window "段階　$Stage" } 'playback stage' 5 | Out-Null
    Test-AboutPrivacy
    if ([Windows.Forms.Clipboard]::GetText() -cne $sentinel) { throw 'Preview changed clipboard' }
    $expected = @(
        "Niconeon MyGo v$version", "コミット　$source", "OS　Windows $system x64 / アプリ x64",
        '再生方式　Windows Media Foundation / Direct3D 11', "再生経路　$Route", "段階　$Stage",
        '経過　[0-9]{1,5} 秒', "エラー分類　$Code"
    )
    $names = $window.FindAll([Windows.Automation.TreeScope]::Descendants, [Windows.Automation.Condition]::TrueCondition) |
        ForEach-Object { $_.Current.Name }
    for ($i = 0; $i -lt $expected.Count; $i++) {
        if ($i -eq 6) {
            $elapsed = @($names -cmatch ('^' + $expected[$i] + '$'))
            if ($elapsed.Count -ne 1) { throw 'Expected a single elapsed time rounded to seconds' }
            $expected[$i] = $elapsed[0]
        } elseif ($names -cnotcontains $expected[$i]) { throw "Missing diagnostic field $i" }
    }
    Invoke-PlayerButton '表示内容をコピー'
    Wait-ForControl { Find-NamedElement $window '診断情報をコピーしました。' } 'explicit copy' 5 | Out-Null
    $copy = [Windows.Forms.Clipboard]::GetText().ReplaceLineEndings([char]10)
    if ($copy -match $private -or $copy -cne ($expected -join [char]10)) { throw 'Clipboard differed from the eight preview fields' }
    if (![Windows.Forms.Clipboard]::GetDataObject().GetDataPresent('ExcludeClipboardContentFromMonitorProcessing', $false)) {
        throw 'Missing exclusion from clipboard history and sync'
    }
    Test-AboutPrivacy
    Write-Host "Verified preview and explicit local copy: $Route / $Stage / $Code, no private markers"
    if ($Stage -eq '一時停止') {
        [Windows.Forms.Clipboard]::SetText($sentinel)
        Invoke-PlayerButton '更新'
        Wait-ForControl { if (!(Find-NamedElement $window '診断情報をコピーしました。')) { $true } } 'refreshed preview' 5 | Out-Null
        if ([Windows.Forms.Clipboard]::GetText() -cne $sentinel) { throw 'Refresh changed clipboard' }
        Test-AboutPrivacy
    }
}

function Test-Licenses {
    Invoke-PlayerButton '依存ライセンス'
    # Obtain the displayed versions independently from the ZIP's executable.
    $labels = @(
        "MyGo 改修版 $revision ・ MIT",
        "Go $($build.GoVersion.Substring(2)) ・ BSD-3-Clause",
        "purego $($modules['github.com/ebitengine/purego']) ・ Apache-2.0",
        "go-text/typesetting $($modules['github.com/go-text/typesetting']) ・ Unlicense OR BSD-3-Clause",
        "golang.org/x/image $($modules['golang.org/x/image']) ・ BSD-3-Clause",
        "golang.org/x/net $($modules['golang.org/x/net']) ・ BSD-3-Clause",
        "golang.org/x/text $($modules['golang.org/x/text']) ・ BSD-3-Clause",
        'Unicode データ ・ Unicode License v3', 'Public Suffix List ・ MPL-2.0'
    )
    $prefixes = 'mygo','go','purego','go-text-typesetting','golang-x-image','golang-x-net','golang-x-text','Unicode','public-suffix-list'
    $checked = 0
    for ($i = 0; $i -lt $labels.Count; $i++) {
        $label = $labels[$i]
        if ($i) {
            $select = Find-NamedElement $window '依存関係'
            $select.GetCurrentPattern([Windows.Automation.ExpandCollapsePattern]::Pattern).Expand()
            $option = Wait-ForControl { Find-NamedElement $window $label } "option $label" 5
            $option.GetCurrentPattern([Windows.Automation.SelectionItemPattern]::Pattern).Select()
        }
        Wait-PresetValue '依存関係' $label | Out-Null
        if (!$i) { Save-AboutView 'licenses' }
        foreach ($suffix in '-LICENSE','-PATENTS') {
            $file = Join-Path $folder ("third_party/" + $prefixes[$i] + $suffix)
            if (!(Test-Path -LiteralPath $file)) { continue }
            $text = [IO.File]::ReadAllText($file).ReplaceLineEndings([char]10).Trim()
            Wait-ForControl {
                $items = $window.FindAll([Windows.Automation.TreeScope]::Descendants, [Windows.Automation.Condition]::TrueCondition)
                foreach ($element in $items) {
                    if ($element.Current.Name.ReplaceLineEndings([char]10).Trim() -ceq $text) { return $true }
                }
            } "license text $label $suffix" 5 | Out-Null
            $checked++
        }
    }
    if ($checked -ne 13) { throw 'Missing license or patent text' }
    Write-Host "Confirmed all $checked bundled texts, $($build.GoVersion), six dependencies and MyGo replacement $revision"
}

$launchArgs = '--profile-dir "{0}" "{1}"' -f $Trial, $sample
[Windows.Forms.Clipboard]::SetText($sentinel)
$app = Start-Process -FilePath $exe -ArgumentList $launchArgs -WorkingDirectory $folder -PassThru
$watch = [TrialPicker]::Watch($app)
try {
    $handle = Wait-ForControl { if ($app.MainWindowHandle -ne 0) { $app.MainWindowHandle } } 'player'
    $window = [Windows.Automation.AutomationElement]::FromHandle($handle)
    Wait-ForControl { Find-NamedElement $window '保存済みコメント 1 件' } 'synthetic cached comment' | Out-Null
    if ((Get-PlayerRange '音量').Current.Value -ne 37 -or (Find-NamedElement $window $title)) { throw 'Wrong profile or extra player control' }
    $bounds = $window.Current.BoundingRectangle
    [TrialDrop]::RightClick($app.Id, $bounds.X + $bounds.Width/2, $bounds.Y + $bounds.Height/2)
    $r = (Wait-ForControl { Find-NamedElement $window $title } 'right-click about command').Current.BoundingRectangle
    [TrialDrop]::Pointer($app.Id, $r.X+$r.Width/2, $r.Y+$r.Height/2, $r.X+$r.Width/2, $r.Y+$r.Height/2)
    Wait-PlayerMenuClosed
    Wait-PlayerWindow $title | Out-Null
    Test-PlaybackSpeed 'About dialog open' 1
    Use-PlayerWindow $title {
        foreach ($line in "Niconeon MyGo v$version", $build.Path, "コミット　$source", '梱包時の EXE 署名　未署名',
            'Windows Media Foundation / Direct3D 11', '選択できる形式　MP4 / M4V / MOV',
            '基準は H.264 / AAC の MP4 です。再生可否は Windows のデコーダーに依存します。') {
            Wait-ForControl { Find-NamedElement $window $line } "about field $line" 5 | Out-Null
        }
        Test-AboutPrivacy
        Save-AboutView 'overview'
        if ((Find-NamedElement $window '表示内容をコピー') -or [Windows.Forms.Clipboard]::GetText() -cne $sentinel) {
            throw 'Unrequested diagnostics or automatic copy'
        }
        Write-Host "ZIP EXE v$version / $source / NotSigned / Media Foundation / D3D11 / MP4 M4V MOV"
        Test-Report '起動時に指定' '再生中' 'なし'
        Send-PresetKey Escape
    } -Dismissed
    Pause-AtStart -Exact | Out-Null
    Invoke-PlayerMenuItem $title
    Use-PlayerWindow $title {
        Test-Licenses
        Test-Report '起動時に指定' '一時停止' 'なし'
    }
    Send-LocalDrop $unsupported
    Wait-ForControl { Find-NamedElement $window $formatError } 'rejected switch' | Out-Null
    Invoke-PlayerMenuItem $title
    Use-PlayerWindow $title { Test-Report 'プレーヤーにドロップ（切替）' 'ファイルの確認で失敗' 'INPUT' }
    Send-LocalDrop $badHeader
    Wait-ForControl { Find-NamedElement $window $headerError } 'invalid header' | Out-Null
    Invoke-PlayerMenuItem $title
    Use-PlayerWindow $title { Test-Report 'プレーヤーにドロップ（切替）' '最初の映像の読み込みで失敗' 'MEDIA (0xC00Dxxxx)' }
    Send-LocalDrop $badFrames
    Wait-ForControl { Find-NamedElement $window $frameError } 'damaged video' | Out-Null
    Invoke-PlayerMenuItem $title
    Use-PlayerWindow $title { Test-Report 'プレーヤーにドロップ（切替）' '最初の映像の読み込みで失敗' 'NO_FRAME' }
    if ((Get-PlayerRange '再生位置').Current.Value -ne 0 -or !(Find-NamedElement $window '保存済みコメント 1 件')) {
        throw 'Rejected selection changed the paused picture or its comments'
    }
    Send-LocalDrop $replacement
    Wait-ForSwitch $replacement
    Invoke-PlayerMenuItem $title
    Use-PlayerWindow $title { Test-Report 'プレーヤーにドロップ' '再生中' 'なし' }
    Select-LocalSample '開く' $third
    Wait-ForSwitch $third
    Invoke-PlayerMenuItem $title
    Use-PlayerWindow $title { Test-Report 'ファイル選択' '再生中' 'なし' }
    if (!$app.CloseMainWindow() -or !$app.WaitForExit(10000) -or $app.ExitCode -ne 0) { throw 'Failed to exit' }
} finally {
    $watch.Dispose()
    if (!$app.HasExited) { $app.Kill(); $app.WaitForExit(10000) | Out-Null }
    $app.Dispose()
    [Windows.Forms.Clipboard]::Clear()
}
