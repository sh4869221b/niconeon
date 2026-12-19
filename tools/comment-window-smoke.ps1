# Dot-sourced by local-comments-smoke.ps1 with a disposable offline
# profile, one cached comment, and a loopback fixture expecting no traffic.
. "$PSScriptRoot/preset-smoke.ps1" -KeysOnly

function Wait-ListText([string]$Text) {
    Wait-ForControl { Find-NamedElement $comments $Text } "comment list text '$Text'" 6 | Out-Null
}

function Select-FromVideo([string]$Name) {
    [TrialDrop]::RightClick($app.Id, $x, $y)
    $item = Wait-ForControl { Find-NamedElement $window $Name } "right-click $Name" 6
    $r = $item.Current.BoundingRectangle
    [TrialDrop]::Pointer($app.Id, $r.X + $r.Width/2, $r.Y + $r.Height/2, $r.X + $r.Width/2, $r.Y + $r.Height/2)
    Wait-PlayerMenuClosed
}

Wait-CommentText '保存済みコメント 1 件'
$playerBounds = $window.Current.BoundingRectangle
$x = $playerBounds.X + $playerBounds.Width/2
$y = $playerBounds.Y + $playerBounds.Height/2
$action = 'コメント一覧・NGユーザー'
Select-FromVideo $action
$first = Wait-PlayerWindow 'コメント一覧'
$comments = [Windows.Automation.AutomationElement]::FromHandle($first)
foreach ($text in 'オフライン','保存済みコメント 1 件','0:00','CACHE') { Wait-ListText $text }
[PresetKeys]::Press($app.Id, $first, 'M')
[PresetKeys]::Press($app.Id, $first, 'F11')
[PresetKeys]::Press($app.Id, $first, 'Space')
Test-PlaybackSpeed 'Right-click comment list open' 2
if (!(Find-NamedElement $window '消音') -or !$playerBounds.Equals($window.Current.BoundingRectangle)) {
    throw 'List shortcuts changed the player'
}
[PresetKeys]::Press($app.Id, $first, 'Escape')
Wait-PlayerWindowClosed 'コメント一覧'
Wait-CommentText '一時停止'
Pause-AtStart -Exact | Out-Null
Test-SeekPicture 0 'cyan'
Write-Output "Player HWND $handle, right-click comments HWND $first. Offline CACHE at 0:00. Esc returned focus, playback continued."

Invoke-PlayerMenuItem $action
$listHandle = Wait-PlayerWindow 'コメント一覧'
$comments = [Windows.Automation.AutomationElement]::FromHandle($listHandle)
Wait-ListText 'CACHE'
[TrialPlayerWindow]::Command($app.Id, $handle, 'コメント一覧', $true)
Wait-ForControl { if ([TrialPlayerWindow]::IsIconic($listHandle)) { $true } } 'minimized list' 6 | Out-Null
Send-PresetKey Apps
Wait-PresetFocus '動画を開く'
foreach ($name in '再生終了','コメントを開く','動画IDを指定','再読み込み',$action) {
    Send-PresetKey Down
    Wait-PresetFocus $name
}
Send-PresetKey Enter
if ((Wait-PlayerWindow 'コメント一覧') -ne $listHandle) { throw 'Menu key duplicated the comment list' }
Wait-ListText 'CACHE'
# Keep the next context menu clear of the owned list on smaller displays.
if ($comments.Current.BoundingRectangle.Left -gt $playerBounds.Left + 100) {
    $x = $playerBounds.X + $playerBounds.Width/4
}
if ((Get-PlayerRange '再生位置').Current.Value -ne 0) { throw 'List moved the paused movie' }
Write-Output "Menu key restored the same comments HWND $listHandle at paused 0s."

# Keep the very same UIA root across two actual Shell drops.
Send-LocalDrop $replacement
Wait-ForSwitch $replacement
Wait-ListText ([IO.Path]::GetFileName($replacement))
Wait-ListText 'コメントは未取得です。プレーヤーのメニューからコメントファイルや動画IDを指定できます。'
if ((Find-NamedElement $comments 'CACHE') -or (Find-NamedElement $comments 'sm9')) { throw 'Old cached rows after switch' }
$sidecarMovie = Join-Path $folder '動画.part.1 [SM9].mp4'
Copy-Item -LiteralPath $clip -Destination $sidecarMovie
Send-LocalDrop $sidecarMovie
Wait-CommentText "同名$verified"
Wait-ListText "同名$verified"
foreach ($text in 'START','0:04','予告12','0:10','THIRD','0:15','LAST') { Wait-ListText $text }
if (Find-NamedElement $comments 'CACHE') { throw 'Mixed cache and sidecar' }
Test-PlaybackSpeed 'Same list after two video switches' 2
Pause-AtStart -Exact | Out-Null
Write-Output "Comments HWND $listHandle changed CACHE -> no ID, not fetched -> 4 local rows, moving cue at 0:04."

Select-FromVideo '本文フィルター'
$field = Wait-ForControl { Find-NamedElement $window '正規表現' } 'filter input'
$value = $field.GetCurrentPattern([Windows.Automation.ValuePattern]::Pattern)
$value.SetValue('^予告')
Wait-ForControl { if ($value.Current.Value -ceq '^予告') { $true } } 'filter value' | Out-Null
Invoke-PlayerButton '追加'
Wait-CommentText '式を追加しました。'
# The owner and the owned window both expose a 閉じる button to UIA.
# Dismiss just the filter dialog by directing Escape to the player.
Send-PresetKey Escape
Wait-PresetFocus 'メニュー'
if ([TrialPlayerWindow]::Find($app.Id, $handle, 'コメント一覧') -ne $listHandle) {
    throw 'Dismissing the player filter dialog closed or replaced the list'
}
Wait-CommentText '本文で非表示 1 件'
Wait-ListText '表示 3 件'
Wait-ListText '本文で非表示 1 件'
if ((Find-NamedElement $comments '予告12') -or (Find-NamedElement $comments '0:04')) {
    throw 'Text filter left a hidden row in the comment list'
}
Wait-ListText 'THIRD'
Select-FromVideo '設定'
$prefs = Wait-PlayerWindow '設定'
$editor = [Windows.Automation.AutomationElement]::FromHandle($prefs)
$inputField = Wait-ForControl { Find-NamedElement $editor '標準文字サイズ' } 'settings size'
$size = $inputField.GetCurrentPattern([Windows.Automation.ValuePattern]::Pattern)
$size.SetValue('39')
Wait-ForControl { if ($size.Current.Value -ceq '39') { $true } } 'draft size' | Out-Null
[TrialPlayerWindow]::Command($app.Id, $handle, 'コメント一覧', $false)
Wait-ForControl {
    if ([TrialPlayerWindow]::Find($app.Id, $handle, 'コメント一覧') -eq [IntPtr]::Zero -and
        [TrialPlayerWindow]::GetForegroundWindow() -eq $prefs) { $true }
} 'background list closed with settings still active' 6 | Out-Null
if ($size.Current.Value -cne '39') { throw 'Closing the list discarded the settings draft' }
[PresetKeys]::Press($app.Id, $prefs, 'Escape')
Wait-PlayerWindowClosed '設定'
Test-SeekPicture 0 'yellow'
(Get-PlayerRange '再生位置').SetValue(5)
Test-SeekPicture 5 'hidden'
Write-Output "Regex hid 1 of 4 rows and the 5s cue. Closing the background list retained settings HWND $prefs and draft 39."

Invoke-PlayerMenuItem $action
$last = Wait-PlayerWindow 'コメント一覧'
$comments = [Windows.Automation.AutomationElement]::FromHandle($last)
Wait-ListText '表示 3 件'
Select-FromVideo '設定'
$settings = Wait-PlayerWindow '設定'
if ([TrialPlayerWindow]::Find($app.Id, $handle, 'コメント一覧') -ne $last) { throw 'Lost list while opening settings' }
Write-Output "Closing player HWND $handle with comments HWND $last and settings HWND $settings both open."
