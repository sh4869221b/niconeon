# Operate only the verified package, in a fresh job on a disposable runner.
# No existing Recycle Bin item is altered. Only specific fixtures are restored.
$ErrorActionPreference = 'Stop'
if (!$IsWindows -or $env:GITHUB_ACTIONS -ne 'true' -or $env:RUNNER_ENVIRONMENT -ne 'github-hosted' -or !$env:RUNNER_TEMP) {
    throw 'Run only on the isolated GitHub-hosted Windows workflow.'
}
. "$PSScriptRoot/smoke.ps1" -PrepareOnly
. "$PSScriptRoot/preset-smoke.ps1" -KeysOnly
. "$PSScriptRoot/file-selection-smoke.ps1"
. "$PSScriptRoot/playing-rate-smoke.ps1"
Write-Output "Recycle test EXE SHA-256 $((Get-FileHash -LiteralPath $exe).Hash)"

function Read-RecyclePicture {
    # Read the silent fixture's visible marker independently of the clock.
    # Only the right pane of our maximized test window is sampled in memory.
    $open = (Find-NamedElement $window '開く').Current.BoundingRectangle
    $right = (Find-NamedElement $window 'メニュー').Current.BoundingRectangle.Right
    $bottom = (Find-NamedElement $window '再生位置').Current.BoundingRectangle.Top
    $image = [Drawing.Bitmap]::new([int]($right - $open.Left), [int]($bottom - $open.Bottom))
    $graphics = [Drawing.Graphics]::FromImage($image)
    try {
        $graphics.CopyFromScreen($open.Left, $open.Bottom, 0, 0, $image.Size)
        return Read-PlayingMarker $image
    } finally {
        $graphics.Dispose()
        $image.Dispose()
    }
}

function Find-FixtureInBin([int]$Index) {
    $original = $paths[$Index]
    $name = [IO.Path]::GetFileName($original)
    $shell = New-Object -ComObject Shell.Application
    $bin = $shell.Namespace(10)
    if (!$bin) { throw 'Missing Windows Recycle Bin' }
    $bin.Items() | Where-Object {
        $_.Name -cin @($name,[IO.Path]::GetFileNameWithoutExtension($name)) -and
        $_.ExtendedProperty('System.Recycle.DeletedFrom') -ceq $root -and
        [IO.Path]::GetExtension($_.Path) -ceq [IO.Path]::GetExtension($name)
    }
}

function Test-Fixture([int]$Index, [string]$Path, [switch]$Exclusive) {
    if ($Index -eq 0) { $Path = Join-Path $Path $nested }
    if ((Get-FileHash -LiteralPath $Path).Hash -cne $videoHash) { throw "Wrong synthetic payload for $Index" }
    if ($Exclusive) {
        $check = [IO.File]::Open($Path, 'Open', 'Read', 'None')
        $check.Dispose()
    }
}

function Restore-Fixture([int]$Index) {
    $original = $paths[$Index]
    $found = @(Find-FixtureInBin $Index)
    if ((Test-Path -LiteralPath $original) -or $found.Count -ne 1) { throw "Expected one moved fixture $Index" }
    Test-Fixture $Index $found[0].Path -Exclusive
    & "$PSScriptRoot/restore-recycle-fixture.ps1" $original $found[0].Path
    Test-Fixture $Index $original -Exclusive
    if (@(Find-FixtureInBin $Index).Count -ne 0) { throw "Item $Index was not restored" }
    Write-Host "$mode item $Index verified in the Recycle Bin, exclusive open, restored and SHA-256 matched"
}

function Show-RecycleMenu([int]$Index, [int]$Count) {
    $row = Wait-ForControl { Find-NamedElement $window $fileLabels[$Index] } "target $Index" 5
    $r = $row.Current.BoundingRectangle
    [TrialDrop]::RightClick($app.Id, $r.Left + $r.Width/2, $r.Top + $r.Height/2)
    $menu = Wait-ForControl { Find-NamedElement $window 'ファイルメニュー' } 'file context menu' 5
    $item = Wait-ForControl { Find-NamedElement $menu 'ごみ箱に移す' } 'recycle action' 5
    if (!$item.Current.IsEnabled -or !$item.Current.HelpText.Contains("$Count 件")) {
        throw "Unexpected menu scope (enabled=$($item.Current.IsEnabled)) $($item.Current.HelpText)"
    }
    return $item.Current.BoundingRectangle
}

function Open-RecycleConfirmation([int[]]$Indices) {
    $n = $Indices.Count
    $r = Show-RecycleMenu $Indices[0] $n
    $x = $r.Left + $r.Width/2
    $y = $r.Top + $r.Height/2
    [TrialDrop]::Pointer($app.Id, $x, $y, $x, $y)
    $dialog = Wait-ForControl { Find-NamedElement $window "$n 件をごみ箱に移しますか？" } 'confirmation' 5
    $contents = Wait-ForControl { Find-NamedElement $window '移動する項目' } 'exact targets' 5
    if ($dialog.Current.ProcessId -ne $app.Id -or !(Find-NamedElement $window $root)) {
        throw 'Wrong confirmation window or folder'
    }
    foreach ($index in $Indices) {
        if (!(Find-NamedElement $contents $details[$index])) { throw "Missing target in confirmation ($index)" }
        Test-Fixture $index $paths[$index]
    }
    Wait-PresetFocus 'キャンセル'
}

function Confirm-Recycle([int[]]$Indices, [int[]]$Moved, [string]$Failure) {
    $n = $Indices.Count
    # Invoke only the app's own explicit button, never a Shell prompt.
    $button = Find-NamedElement $window "$n 件をごみ箱に移す"
    if (!$button -or $button.Current.ProcessId -ne $app.Id -or !$button.Current.IsEnabled) { throw 'Unexpected confirmation action' }
    $button.GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
    Wait-ForControl { Find-NamedElement $window 'ごみ箱への移動結果' } 'per-item outcomes' 9 | Out-Null
    $summary = "成功 $($Moved.Count) 件　失敗 $($n - $Moved.Count) 件　キャンセル 0 件"
    $contents = Find-NamedElement $window '移動する項目'
    if (!(Find-NamedElement $window $summary)) { throw "Expected $summary" }
    foreach ($i in $Indices) {
        $result = if ($i -in $Moved) { '移動しました' } else { "失敗　$Failure" }
        if (!(Find-NamedElement $contents "$($details[$i])　$result")) { throw "Wrong result for item $i, expected $result" }
    }
    Write-Host "$mode $summary. $Failure"
    Invoke-PlayerButton '閉じる'
    Wait-ForControl { if (!(Find-NamedElement $window 'ごみ箱への移動結果')) { $true } } 'dismissed result' 5 | Out-Null
}

# Only the freshly copied, playing fixture can reach the permanent button.
function Test-PermanentKey {
    if ($Indices.Count -ne 1 -or $Indices[0] -ne 1 -or $playing -cne $paths[1]) { throw 'Wrong permanent target' }
    Test-Fixture 1 $playing
    foreach ($cancel in $true,$false) {
        Wait-FileSelection 1 1
        [TrialDrop]::Chord($app.Id, $handle, $false, 46)
        Wait-ForControl { Find-NamedElement $window '1 件を完全に削除しますか？' } 'permanent confirmation' 5 | Out-Null
        Wait-PresetFocus 'キャンセル'
        $list = Find-NamedElement $window '完全に削除するファイル'
        if (!(Find-NamedElement $window $root) -or !(Find-NamedElement $list $details[1])) { throw 'Unexpected target' }
        if ($cancel) {
            Send-PresetKey Delete
            Wait-PresetFocus 'キャンセル'
            if (!(Find-NamedElement $window '1 件を完全に削除しますか？')) { throw 'Delete changed the dialog' }
            Send-PresetKey Enter
            Wait-FileSelection 1 1
            Test-Fixture 1 $playing
            if (!(Find-NamedElement $window '再生位置')) { throw 'Cancel stopped playback' }
        } else {
            Invoke-PlayerButton '1 件を完全に削除'
            Wait-ForControl { Find-NamedElement $window '完全削除の結果' } 'permanent result' 8 | Out-Null
            if (!(Find-NamedElement $window '成功 1 件　失敗 0 件　キャンセル 0 件') -or
                (Test-Path -LiteralPath $playing) -or @(Find-FixtureInBin 1).Count) { throw 'Unexpected deletion result' }
            Invoke-PlayerButton '閉じる'
        }
    }
}

function Test-PackagedRecycle([string]$Mode, [int[]]$Indices, [int[]]$Moved, [int]$Focus, [string]$Failure = '') {
    $seed = [Guid]::NewGuid().ToString('N')
    $root = Join-Path $folder "Recycle-$seed"
    $env:APPDATA = $env:LOCALAPPDATA = Join-Path $folder "Profile-$seed"
    $nested = "Child-$seed\MyGo-F-$seed.mp4"
    $videoHash = (Get-FileHash -LiteralPath $clip).Hash
    $names = "MyGo-A-$seed","MyGo-B-$seed.mp4","MyGo-C-$seed.mp4","MyGo-D-$seed.mp4","MyGo-E-$seed.mp4"
    $paths = $names | ForEach-Object { Join-Path $root $_ }
    $fileLabels = $names | ForEach-Object { if ($_ -ceq $names[0]) { "フォルダー項目 $_" } else { "ファイル $_" } }
    $details = $names | ForEach-Object { if ($_ -ceq $names[0]) { "フォルダー　$_" } else { "ファイル　$_" } }
    $child = Join-Path $paths[0] $nested
    # Publish the completed tree in one rename. Adding Child after the
    # parent appears can leave the NTFS listing with an older write time
    # than the directory handle, even before the app opens the panel.
    $stage = Join-Path $folder "Stage-$seed"
    $payload = Join-Path $stage $nested
    New-Item -ItemType Directory -Path $root,$env:APPDATA,$stage,([IO.Path]::GetDirectoryName($payload)) | Out-Null
    foreach ($f in @($payload) + $paths[1..4]) { [IO.File]::Copy($clip,$f) }
    [IO.Directory]::Move($stage,$paths[0])
    $isParent = $Mode.StartsWith('parent')
    $unrelated = $Mode -in 'unrelated','replaced','denied','junction'
    $playing = if ($isParent) { $child } else { $paths[1] }
    $app = Start-Process -FilePath $exe -WorkingDirectory $folder -ArgumentList ('"{0}"' -f $playing) -PassThru
    $watch = [TrialPicker]::Watch($app)
    $lock = $null
    try {
        $handle = Wait-ForControl { if ($app.MainWindowHandle -ne 0) { $app.MainWindowHandle } } 'recycle player'
        $window = [Windows.Automation.AutomationElement]::FromHandle($handle)
        Wait-ForSwitch $playing
        [TrialWindow]::Maximize($app.Id,$handle,$true)
        Wait-ForControl { if ([TrialWindow]::IsZoomed($handle)) { $true } } 'maximized player' 5 | Out-Null
        if ($Mode -eq 'paused') {
            Invoke-PlayerButton '一時停止'
            Wait-ForControl { if ($app.MainWindowTitle.Contains('一時停止')) { $true } } 'paused before recycling' 5 | Out-Null
        }
        Invoke-PlayerMenuItem 'ファイルパネル'
        if ($isParent) {
            foreach ($dir in $paths[0],$root) {
                Invoke-PlayerButton '親フォルダーへ'
                Wait-ForControl { Find-NamedElement $window "現在のフォルダー $dir" } 'expected parent' 5 | Out-Null
            }
        }
        $first = Wait-ForControl { Find-NamedElement $window $fileLabels[0] } 'synthetic folder' 5
        # The folder has a separate arrow button and can be taller than a file.
        $file = Wait-ForControl { Find-NamedElement $window $fileLabels[1] } 'first movie' 5
        $rowHeight = [Math]::Min($first.Current.BoundingRectangle.Height,$file.Current.BoundingRectangle.Height)
        if ($rowHeight -lt 24) { throw 'Missing or clipped fixture row' }
        Write-Host "$Mode folder height $($first.Current.BoundingRectangle.Height), file height $($file.Current.BoundingRectangle.Height)"
        if ($Mode -eq 'unrelated') { $firstPicture = Read-RecyclePicture }
        $from = (Get-PlayerRange '再生位置').Current.Value
        $clock = [Diagnostics.Stopwatch]::StartNew()
        if ($Mode -eq 'unrelated') {
            Click-FileRow 2
            Wait-FileSelection 2 1
            Show-RecycleMenu 1 1 | Out-Null
            Send-PresetKey Escape
            Wait-FileSelection 2 1
            Open-RecycleConfirmation @(1)
            Invoke-PlayerButton 'キャンセル'
            Wait-FileSelection 2 1
            Open-RecycleConfirmation @(1)
            Send-PresetKey Escape
            Wait-FileSelection 2 1
            Test-Fixture 1 $playing
            if (@(Find-FixtureInBin 1).Count) { throw 'Cancellation recycled the movie' }
            Write-Host 'Menu dismissal and cancellation preserved the active file and prior selection'
            $lock = [IO.File]::Open($paths[3], 'Open', 'Read', 'Read')
        }
        for ($i = 0; $i -lt $Indices.Count; $i++) {
            Click-FileRow $Indices[$i] -Ctrl:($i -ne 0)
            Wait-FileSelection $Indices[$i] ($i+1)
        }
        if ($Mode -eq 'permanent') {
            Test-PermanentKey
        } elseif ($Mode -eq 'delete-key') {
            Send-PresetKey Delete
            Wait-ForControl { Find-NamedElement $window '1 件をごみ箱に移しますか？' } 'Delete confirmation' 5 | Out-Null
            Wait-PresetFocus 'キャンセル'
            if (!(Find-NamedElement $window $root) -or !(Find-NamedElement $window $details[1])) { throw 'Wrong Delete target' }
        } else {
            Open-RecycleConfirmation $Indices
        }
        if ($Mode.EndsWith('locked')) { $lock = [IO.File]::Open($playing, 'Open', 'Read', 'ReadWrite') }
        if ($Mode -eq 'replaced') {
            # Same name, length, contents and mtime, different NTFS file ID.
            $target = $paths[2]
            $saved = Join-Path $folder "Saved-$seed.mp4"
            [IO.File]::Move($target,$saved)
            [IO.File]::Copy($saved,$target)
            [IO.File]::SetLastWriteTimeUtc($target,[IO.File]::GetLastWriteTimeUtc($saved))
        }
        if ($Mode -eq 'junction') {
            # A link inserted into the selected tree after confirmation must
            # stop the move, including when it points at another local folder.
            $other = Join-Path $folder "Outside-$seed"
            $link = Join-Path $paths[0] "Junction-$seed"
            $outsideFile = Join-Path $other "Other-$seed.mp4"
            New-Item -ItemType Directory -Path $other | Out-Null
            [IO.File]::Copy($clip,$outsideFile)
            New-Item -ItemType Junction -Path $link -Target $other | Out-Null
        }
        if ($Mode -eq 'denied') {
            # Deny enumeration only on this synthetic directory. Restore its
            # original permissions even if the per-item assertion fails.
            $originalAcl = Get-Acl -LiteralPath $paths[0]
            $restricted = Get-Acl -LiteralPath $paths[0]
            $restricted.AddAccessRule([Security.AccessControl.FileSystemAccessRule]::new(
                [Security.Principal.WindowsIdentity]::GetCurrent().User, 'ListDirectory', 'Deny'))
            try {
                Set-Acl -LiteralPath $paths[0] -AclObject $restricted
                Confirm-Recycle $Indices $Moved $Failure
            } finally {
                Set-Acl -LiteralPath $paths[0] -AclObject $originalAcl
            }
        } elseif ($Mode -ne 'permanent') {
            Confirm-Recycle $Indices $Moved $Failure
        }
        if ($lock) { $lock.Dispose(); $lock = $null }
        Wait-FileSelection $Focus 1
        if ($unrelated) {
            $to = (Get-PlayerRange '再生位置').Current.Value
            $elapsed = $clock.Elapsed.TotalSeconds
            if (!$app.MainWindowTitle.StartsWith("$($names[1])  ・  再生中") -or $to -le $from -or
                [Math]::Abs($to - $from - $elapsed) -gt 0.5) { throw "Playback interrupted: $from to $to in $elapsed s" }
            Write-Host ('{0} same video playing {1:F3}s -> {2:F3}s in {3:F3}s' -f $Mode,$from,$to,$elapsed)
            if ($Mode -eq 'unrelated') {
                $lastPicture = Read-RecyclePicture
                Write-Host ('Unrelated picture marker before and after cancellation and batch {0:F3}s -> {1:F3}s' -f $firstPicture,$lastPicture)
                if ($lastPicture -le $firstPicture) { throw 'The picture did not advance' }
            }
            if ($Mode -eq 'junction' -and (!(Test-Path -LiteralPath $link) -or
                (Get-FileHash -LiteralPath $outsideFile).Hash -cne $videoHash)) { throw 'A link or its target was changed' }
        } elseif ($app.MainWindowTitle -cne 'NiconeonMyGo' -or (Find-NamedElement $window '再生位置') -or
            !(Find-NamedElement $window '動画を開く')) { throw 'Player did not stop and return to the empty state' }
        foreach ($i in $Indices) {
            if ($i -in $Moved) {
                if (Find-NamedElement $window $fileLabels[$i]) { throw "Moved row $i remained in panel" }
            } else {
                Test-Fixture $i $paths[$i] -Exclusive
                if (@(Find-FixtureInBin $i).Count) { throw "Rejected fixture $i entered Recycle Bin" }
            }
        }
        Send-PresetKey Down
        Wait-FileSelection ($Focus+1) 1
        Send-PresetKey Up
        Wait-FileSelection $Focus 1
        if ($Mode -eq 'single') {
            Send-PresetKey Enter
            Wait-ForSwitch $paths[$Focus]
            Wait-FileSelection $Focus 1
        }
        Write-Host "$Mode focus on row $Focus, Down/Up round trip, player state and per-item paths verified"
        if (!$app.CloseMainWindow() -or !$app.WaitForExit(10000) -or $app.ExitCode -ne 0) { throw 'Unclean exit' }
        if ($Mode -ne 'permanent') { foreach ($index in $Moved) { Restore-Fixture $index } }
    } catch {
        if (!$app.HasExited -and $window) {
            $nodes = $window.FindAll([Windows.Automation.TreeScope]::Descendants,[Windows.Automation.Condition]::TrueCondition)
            Write-Host "Case $Mode, visible controls" (($nodes | ForEach-Object { $_.Current.Name }) -join ' / ')
        }
        throw
    } finally {
        if ($lock) { $lock.Dispose() }
        $watch.Dispose()
        if (!$app.HasExited) { $app.Kill(); $app.WaitForExit(10000) | Out-Null }
        $app.Dispose()
    }
}

$releaseError = '動画を停止しましたがファイルの解放を確認できません。使用中のアプリを閉じてください'
Test-PackagedRecycle unrelated @(0,2,3) @(0,2) 3 '他のアプリが使用中です'
Test-PackagedRecycle single @(1) @(1) 2
Test-PackagedRecycle paused @(1) @(1) 2
Test-PackagedRecycle batch @(1,2) @(1,2) 3
Test-PackagedRecycle parent @(0) @(0) 1
Test-PackagedRecycle parent-batch @(0,2) @(0,2) 3
Test-PackagedRecycle denied @(0,2) @(2) 0 'アクセスが拒否されました'
Test-PackagedRecycle locked @(1) @() 1 $releaseError
Test-PackagedRecycle parent-locked @(0,2) @(2) 0 $releaseError
Test-PackagedRecycle replaced @(2) @() 3 '一覧の表示後に対象が変わりました'
Test-PackagedRecycle junction @(0) @() 0 'パスやリンクを安全に確認できません'
Test-PackagedRecycle delete-key @(1) @(1) 2
Test-PackagedRecycle permanent @(1) @(1) 2
