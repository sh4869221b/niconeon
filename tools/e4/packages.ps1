# The installed package and the AppData files are independent. Verify both.
$release = @{
    '0.1.10' = @{
        Manifest='old.json'; Zip='7844b680d39daf6fdc167ef8d483f67827b726f008dde8d057f3d05bc850aa9e'
        Binary='4428e708128463258421530c37c00093de0c90a7b244d1597af8d5f7081d86fa'
        Source='e93315c8a823f40333c990f6acb7c2b81ea40f24'
        Sums='7262c98f15d5ddc0003a71293f3f66c0c85fca1ab4ca388953bd08f505cce516'
    }
    '0.1.11' = @{
        Manifest='new.json'; Zip='1b569e5cbeb99ce5a71c3a1552a530e6b434c6406f238786d2483c7530fedc39'
        Binary='316ddba2e8f0c0cf9e79109092bc47c64e0bac4581b257f69516cf4096cba71a'
        Source='a77ef5454b817385d71323b1987f60d13b1d27b7'
        Sums='1792dad3ce566f788bc9aa50b7a8cb60618f6f5f9268c852f61bda50afa006d0'
    }
}
$invalid = '0' * 64
$wsh = New-Object -ComObject WScript.Shell
function Read-Json([string]$Path) {
    [IO.File]::ReadAllText($Path) | ConvertFrom-Json
}
function Confirm-PublicInputs {
    foreach ($version in $release.Keys) {
        $spec = $release[$version]
        $m = Read-Json "$work\$($spec.Manifest)"
        $base = "https://github.com/sh4869221b/niconeon-mygo/releases/download/v$version"
        $name = "NiconeonMyGo-$version-win-x64.zip"
        Receive-Checked "$base/SHA256SUMS.txt" "$work\$version.txt" $spec.Sums
        if ([IO.File]::ReadAllText("$work\$version.txt").Trim() -cne "$($spec.Zip)  $name" -or
            $m.version -cne $version -or $m.architecture.'64bit'.url -cne "$base/$name" -or
            $m.architecture.'64bit'.hash -cne $spec.Zip -or $m.PSObject.Properties.Name -contains 'persist' -or
            $m.architecture.'64bit'.PSObject.Properties.Name -contains 'persist') { throw "Unexpected public manifest for $version" }
    }
    Report 'PASS versions, release URLs, ZIP sums and both manifests without persist'
}
function Confirm-Links([string]$Name, [string]$Link, [string]$Target) {
    $command = Get-Command $Name -CommandType Application -ErrorAction Stop | Select-Object -First 1
    $shims = "$env:SCOOP\shims"
    if ($command.Source -ine "$shims\$Name.exe" -or
        [IO.File]::ReadAllText("$shims\$Name.shim").Trim() -ine ('path = "' + $Target + '"') -or
        !(Test-Path -LiteralPath $Link) -or !(Test-Path -LiteralPath $Target)) { throw "Missing or incorrect shim or link for $Name" }
    $lnk = $wsh.CreateShortcut($Link)
    if ($lnk.TargetPath -ine $Target -or $lnk.Arguments -or $lnk.WorkingDirectory -ine (Split-Path $Target)) { throw "Wrong shortcut for $Name" }
}
function Confirm-Install([string]$Version) {
    $spec = $release[$Version]
    $target = "$current\NiconeonMyGo.exe"
    $metadata = Read-Json "$current\scoop-install.json"
    if ((Get-Digest "$current\scoop-manifest.json") -cne (Get-Digest "$work\$($spec.Manifest)") -or
        $metadata.architecture -ne '64bit' -or $metadata.bucket -ne 'e4' -or
        [IO.File]::ReadAllText("$current\SOURCE.txt").Trim() -cne $spec.Source -or
        (Get-Digest $target) -cne $spec.Binary -or (Get-Digest "$pkg\$Version\NiconeonMyGo.exe") -cne $spec.Binary -or
        (Test-Path "$env:SCOOP\persist\niconeon-mygo")) { throw "Incorrect package for $Version" }
    $junction = Get-Item -LiteralPath $current
    if ($junction.LinkType -ne 'Junction' -or ($junction.Target -join '') -ine "$pkg\$Version") { throw "Wrong current target: $($junction.Target)" }
    Confirm-Links 'niconeon-mygo' $shortcut $target
    $zip = @(Get-ChildItem -LiteralPath $env:SCOOP_CACHE -File | Where-Object { $_.Name -like "niconeon-mygo#$Version#*.zip" })
    if ($zip.Count -ne 1 -or (Get-Digest $zip[0].FullName) -cne $spec.Zip) { throw "Wrong $Version ZIP" }
    $ref = "$work\reference-$Version"
    if (!(Test-Path $ref)) { Expand-Archive -LiteralPath $zip[0].FullName -DestinationPath $ref }
    $files = @(Get-ChildItem $ref -Recurse -File)
    if ($files.Count -ne 18 -or @(Get-ChildItem "$ref\third_party" -File).Count -ne 13) { throw 'Wrong reference file count' }
    foreach ($file in $files) {
        $rel = $file.FullName.Substring($ref.Length + 1)
        if ((Get-Digest $file.FullName) -cne (Get-Digest "$current\$rel")) { throw "Installed $rel differs from ZIP" }
    }
    Report "PASS $Version current junction, metadata, shim, Start link, 18 ZIP files incl. credits, no persist. ZIP=$($spec.Zip) SOURCE=$($spec.Source)"
}
function Confirm-Removed {
    if ((Test-Path $pkg) -or (Test-Path $shortcut) -or (Test-Path "$env:SCOOP\shims\niconeon-mygo.*") -or
        (Get-Command 'niconeon-mygo' -CommandType Application -ErrorAction SilentlyContinue) -or
        (Test-Path "$env:SCOOP\persist\niconeon-mygo")) { throw 'Package or command still present' }
    Report 'PASS package versions, junction, shim, launcher and Start link absent after uninstall. No persist directory.'
}
function Get-Inventory([string[]]$Paths) {
    foreach ($file in (Get-ChildItem -LiteralPath $Paths -File -Recurse -Force | Sort-Object FullName)) {
        "$($file.FullName)|$($file.LastWriteTimeUtc.Ticks)|$(Get-Digest $file.FullName)"
    }
}
function Install-Neighbors {
    Receive-Checked "$source/$currentBucket/bucket/niconeon.json" "$bucket\niconeon.json" '5c690ae19e37700586d8ee38d96a574a53048e7d4846a3ddf76b064073d08f2a'
    Receive-Checked "$source/$currentBucket/bucket/niconico-desktop-mygo.json" "$bucket\niconico-desktop-mygo.json" 'c42f2da9a1115ee16621e08d088c510ce1683eb5451f1115fe6cc68fc03a7e2a'
    Invoke-Package install e4/niconeon e4/niconico-desktop-mygo
    if ((Test-Path $qtKey) -or (Test-Path $desktopRoot) -or (Test-Path $qtData) -or (Test-Path $qtCache)) { throw 'Pre-existing neighbors' }
    New-Item -Path "$qtKey\playback", "$qtKey\comments" -Force | Out-Null
    New-ItemProperty -Path "$qtKey\playback" -Name rate -Value '2' -PropertyType String | Out-Null
    New-ItemProperty -Path "$qtKey\comments" -Name offlineMode -Value 1 -PropertyType DWord | Out-Null
    New-Item -ItemType Directory -Path $desktopRoot, "$qtData\data", "$qtCache\cache" | Out-Null
    [IO.File]::WriteAllText("$desktopRoot\playback.json", '{"player":"native"}')
    [IO.File]::WriteAllText("$desktopRoot\library.json", '{"Pins":[],"History":[]}')
    # Byte markers only. The two neighboring applications are never launched.
    [IO.File]::WriteAllText("$qtData\data\niconeon.db", 'E4 Qt marker data')
    [IO.File]::WriteAllText("$qtCache\cache\comment-cache.db", 'E4 Qt marker cache')
}
function Get-Neighbors {
    Confirm-Links 'niconeon' "$startMenu\Niconeon.lnk" "$env:SCOOP\apps\niconeon\current\niconeon.exe"
    Confirm-Links 'niconicodesktopmygo' "$startMenu\Niconico Desktop MyGo.lnk" "$env:SCOOP\apps\niconico-desktop-mygo\current\NiconicoDesktopMyGo.exe"
    foreach ($k in (Get-ChildItem -LiteralPath $qtKey -Recurse | Sort-Object Name)) {
        foreach ($v in ($k.GetValueNames() | Sort-Object)) {
            "$($k.Name)|$v|$($k.GetValueKind($v))|$($k.GetValue($v))"
        }
    }
    $items = @($qtData, $qtCache, $desktopRoot, "$startMenu\Niconeon.lnk", "$startMenu\Niconico Desktop MyGo.lnk")
    foreach ($cmd in 'niconeon', 'niconicodesktopmygo') {
        $items += "$env:SCOOP\shims\$cmd.exe", "$env:SCOOP\shims\$cmd.shim"
    }
    $items += "$env:SCOOP\apps\niconeon\current\niconeon.exe", "$env:SCOOP\apps\niconico-desktop-mygo\current\NiconicoDesktopMyGo.exe"
    Get-Inventory $items
}
function Confirm-Neighbors([string]$Phase) {
    Confirm-User
    if ((Get-Neighbors) -join "`n" -cne $neighbors) { throw "Changed neighbor at $Phase" }
    Report "PASS $Phase Qt registry, data/cache markers, Desktop playback/library, both EXEs, shims and shortcuts unchanged"
}
function Confirm-Profile([string]$Stage, [bool]$Panel, [string]$Baseline, [switch]$Hidden) {
    Confirm-User
    $settings = Read-Json "$roaming\settings.json"
    $filters = Read-Json "$local\comment-filters.json"
    $ng = Read-Json "$local\ng-users.json"
    if ($settings.version -ne 1 -or $settings.playbackRatePercent -ne 150 -or $settings.offline -ne $true -or
        $settings.volumePercent -ne 50 -or $filters.version -ne 1 -or $filters.patterns.Count -ne 1 -or
        $filters.patterns[0] -cne $rule -or $ng.version -ne 1 -or $ng.blocked.Count -ne 1) { throw "$Stage profile mismatch" }
    if ($Panel) {
        $saved = Read-Json "$local\file-panel.json"
        if ($saved.version -ne 1 -or $saved.visible -ne (!$Hidden) -or !$saved.descending -or $saved.folder -ine $media) {
            throw "$Stage panel preferences not saved"
        }
    } elseif (Test-Path "$local\file-panel.json") { throw "$Stage unexpected panel file" }
    if ((Test-Path "$env:SCOOP\persist\niconeon-mygo") -or (Test-Path "$local\settings.json") -or
        (Test-Path "$roaming\file-panel.json") -or (Test-Path "$roaming\comment-filters.json")) { throw 'Wrong settings location' }
    $snapshot = (Get-Inventory @($roaming, $local)) -join "`n"
    if ($Panel) { Report "Saved panel visible=$($saved.visible) descending=$($saved.descending) top=$($saved.top.name) width=$($saved.width)" }
    if ($Baseline -and $Baseline -cne $snapshot) {
        foreach ($entry in (Compare-Object ($Baseline -split "`n") ($snapshot -split "`n"))) {
            $parts = $entry.InputObject.Split('|')
            Report "Changed file $($entry.SideIndicator) $([IO.Path]::GetFileName($parts[0])) at $($parts[1])"
        }
        throw "$Stage changed app files or modification times"
    }
    $kind = if ($Baseline) { 'bytes and timestamps unchanged' } else { 'baseline' }
    Report "PASS $Stage profile $kind SID=$ExpectedSid speed=150 offline=true regex=1 NG=1 panelFile=$Panel"
    if ($Case -in 'upgrade','recovery') { Confirm-Neighbors $Stage }
}
function Test-HashFailure([bool]$PanelExists, [string]$Snapshot) {
    $official = [IO.File]::ReadAllText("$work\new.json")
    $wrong = $official.Replace($release['0.1.11'].Zip, $invalid)
    if ($wrong -ceq $official -or $wrong.Replace($invalid, $release['0.1.11'].Zip) -cne $official) { throw 'Unexpected negative control manifest' }
    $before = (Get-Inventory @("$pkg\0.1.10", $shortcut, $shim, "$env:SCOOP\shims\niconeon-mygo.shim")) -join "`n"
    Report 'NEGATIVE CONTROL: only the 64bit SHA-256 in the local e4 manifest is replaced with 64 zeros. Original release URL retained.'
    [IO.File]::WriteAllText($manifest, $wrong)
    try {
        Invoke-Package -ExpectHashFailure update niconeon-mygo
        if ((Test-Path "$pkg\0.1.11") -or (Test-Path "$env:SCOOP_CACHE\niconeon-mygo#0.1.11#*.zip")) {
            throw 'Version staged or rejected ZIP left in cache'
        }
        Confirm-Install '0.1.10'
        $after = (Get-Inventory @("$pkg\0.1.10", $shortcut, $shim, "$env:SCOOP\shims\niconeon-mygo.shim")) -join "`n"
        if ($after -cne $before) { throw 'Hash rejection changed old installation or links' }
        Confirm-Profile 'hash rejection' $PanelExists $Snapshot
        Invoke-Player 'after hash rejection' '0.1.10' $false
        Invoke-Player 'after hash rejection' '0.1.10' $false -ShortcutTest
        Confirm-Profile 'old player recovered through both entry points' $PanelExists $Snapshot
    } finally {
        Copy-Item -LiteralPath "$work\new.json" -Destination $manifest -Force
    }
    Report 'PASS rejected hash before uninstall. No version reset, repair, profile copy or reinstall was used for the old launch.'
}
