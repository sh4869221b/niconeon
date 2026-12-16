param([Parameter(Mandatory)][string]$ExpectedSid, [ValidateSet('clean','upgrade','recovery','roundtrip','timing')][string]$Case)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
function Report([string]$Message) {
    [IO.File]::AppendAllText("$PSScriptRoot\result\check.log", "$Message`r`n", [Text.Encoding]::UTF8)
}
function Confirm-User {
    $identity = [Security.Principal.WindowsIdentity]::GetCurrent()
    if ($identity.User.Value -ne $ExpectedSid -or $identity.Groups.Value -contains 'S-1-5-32-544' -or
        ([Security.Principal.WindowsPrincipal]::new($identity)).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
        throw 'Wrong user or administrative group present'
    }
    if ($env:USERNAME -notmatch '^E4[a-f0-9]{10}$' -or $env:USERPROFILE -ine "$env:SystemDrive\Users\$env:USERNAME" -or
        $env:USERPROFILE -ine [Environment]::GetFolderPath('UserProfile') -or $env:APPDATA -ine "$env:USERPROFILE\AppData\Roaming" -or
        $env:LOCALAPPDATA -ine "$env:USERPROFILE\AppData\Local" -or $env:APPDATA -ine [Environment]::GetFolderPath('ApplicationData') -or
        $env:LOCALAPPDATA -ine [Environment]::GetFolderPath('LocalApplicationData')) { throw 'Wrong known folders' }
    foreach ($cmd in 'go','git','gcc','cl','clang','csc','cvtres','msbuild','devenv','dotnet','node','npm','python','py','qmake','cmake','ffmpeg','7z','aria2c') {
        if (Get-Command $cmd -CommandType Application -ErrorAction SilentlyContinue) { throw "Unexpected tool $cmd ($((Get-Command $cmd -CommandType Application).Source))" }
    }
}
function Get-Digest([string]$Path) {
    (Get-FileHash -Algorithm SHA256 -LiteralPath $Path).Hash.ToLowerInvariant()
}
function Receive-Checked([string]$Url, [string]$Path, [string]$Expected) {
    Invoke-WebRequest -UseBasicParsing -Uri $Url -OutFile $Path -TimeoutSec 60
    $actual = Get-Digest $Path
    if ($actual -cne $Expected) { throw "Unexpected SHA256 $actual for $Url" }
    Report "GET $Url SHA256=$actual"
}
function Invoke-Package([switch]$ExpectHashFailure) {
    Confirm-User
    Report "scoop $args"
    $ErrorActionPreference = 'Continue'
    $out = & "$PSHOME\powershell.exe" -NoProfile -NonInteractive -ExecutionPolicy RemoteSigned -File "$PSScriptRoot\scoop-command.ps1" @args 2>&1
    $status = $LASTEXITCODE
    $ErrorActionPreference = 'Stop'
    $message = ($out -join "`n") -replace '\x1b\[[\d;]*m', ''
    Report "$message`nexit=$status"
    if ($ExpectHashFailure) {
        if ($status -ne 1 -or $message -notmatch 'Scoop LASTEXITCODE=1' -or $message -notmatch 'Hash check failed!' -or $message -notmatch "Expected:\s+$invalid" -or
            $message -notmatch "Actual:\s+$($release['0.1.11'].Zip)" -or $message -match "Uninstalling 'niconeon-mygo'") {
            throw 'Negative control failed for an unexpected reason'
        }
        Report "EXPECTED FAILURE update exit=$status confirmed bad expected and correct downloaded SHA256"
        return
    }
    if ($status -ne 0 -or $message -match '\bERROR\b|Hash check failed!' -or $message -notmatch 'Scoop LASTEXITCODE=0') {
        throw "scoop $args failed"
    }
}
try {
    # Require the actual, loaded user profile before staging Scoop or test files.
    $id = [Security.Principal.WindowsIdentity]::GetCurrent()
    $account = $id.Name.Split('\')[-1]
    if ($id.User.Value -ne $ExpectedSid -or $account -notmatch '^E4[a-f0-9]{10}$' -or $id.Groups.Value -contains 'S-1-5-32-544') {
        throw 'Unexpected identity'
    }
    $userDir = (Get-ItemProperty "HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\ProfileList\$ExpectedSid").ProfileImagePath
    if ($userDir -ine "$env:SystemDrive\Users\$account" -or !(Test-Path "Registry::HKEY_USERS\$ExpectedSid")) { throw 'User hive not loaded' }
    Report "ProfileList for worker SID: $userDir. Initial USERPROFILE matched: $($userDir -ieq $env:USERPROFILE)"
    if ($userDir -ine $env:USERPROFILE -or $env:USERNAME -ine $account) { throw 'Wrong logon environment' }
    $env:TEMP = $env:TMP = "$userDir\AppData\Local\Temp"
    [IO.Directory]::CreateDirectory($env:TEMP) | Out-Null
    foreach ($known in 'ApplicationData', 'LocalApplicationData', 'StartMenu') {
        Report "$known created: $([Environment]::GetFolderPath($known, 'Create'))"
    }
    Report "Windows known folders: $([Environment]::GetFolderPath('UserProfile')), $([Environment]::GetFolderPath('ApplicationData')), $([Environment]::GetFolderPath('LocalApplicationData'))"
    $env:SCOOP = "$env:USERPROFILE\scoop"
    $env:SCOOP_CACHE = "$env:SCOOP\cache"
    $env:SCOOP_GLOBAL = "$env:USERPROFILE\empty-global"
    $env:XDG_CONFIG_HOME = "$env:USERPROFILE\.config"
    $env:PATH = "$env:SCOOP\shims;$env:SystemRoot\System32;$PSHOME;$env:SystemRoot\System32\Wbem"
    $env:PSModulePath = "$PSHOME\Modules"
    Confirm-User
    Report "SID=$ExpectedSid standard user, no administrator group, Windows $([Environment]::OSVersion.Version), PS=$($PSVersionTable.PSVersion)"
    Report "PROFILE=$env:USERPROFILE APPDATA=$env:APPDATA LOCALAPPDATA=$env:LOCALAPPDATA PATH=$env:PATH"
    Report 'Tool lookup empty: go git gcc cl clang csc cvtres msbuild devenv dotnet node npm python py qmake cmake ffmpeg 7z aria2c'
    $work = Join-Path $env:USERPROFILE 'E4'
    $bucket = "$env:SCOOP\buckets\e4\bucket"
    $pkg = "$env:SCOOP\apps\niconeon-mygo"
    $current = "$pkg\current"
    $shim = "$env:SCOOP\shims\niconeon-mygo.exe"
    $startMenu = [Environment]::GetFolderPath('StartMenu', 'Create') + '\Programs\Scoop Apps'
    $shortcut = "$startMenu\Niconeon MyGo.lnk"
    $roaming = "$env:APPDATA\NiconeonMyGo"
    $local = "$env:LOCALAPPDATA\NiconeonMyGo"
    if ($startMenu -notlike "$env:APPDATA\*" -or (Test-Path $shortcut) -or (Test-Path $roaming) -or
        (Test-Path $local) -or (Test-Path $env:SCOOP) -or (Test-Path $work)) { throw 'Not a clean user' }
    New-Item -ItemType Directory -Path $work, $bucket, "$env:SCOOP\apps\scoop", "$env:SCOOP\shims" | Out-Null
    Set-Location $work
    $core = 'fdd8f6a77e42e9650a53b0a6f033b92f263e6dc5'
    Receive-Checked "https://codeload.github.com/ScoopInstaller/Scoop/zip/$core" "$work\core.zip" '54ba36ba836d4046fddac0f45fe8a38306d2a1de0ed4b48f519a33a6d98d07d8'
    Expand-Archive -LiteralPath "$work\core.zip" -DestinationPath $work
    Move-Item -LiteralPath "$work\Scoop-$core" -Destination "$env:SCOOP\apps\scoop\current"
    # A normal per-user Scoop setup has already registered the shims folder.
    # Without it, Scoop broadcasts a PATH change using PowerShell Add-Type.
    # Register just this fresh account's shim folder as part of Scoop setup.
    [Environment]::SetEnvironmentVariable('Path', "$env:SCOOP\shims", 'User')
    if ([Environment]::GetEnvironmentVariable('Path','User') -ine "$env:SCOOP\shims") { throw 'Wrong disposable user path' }
    Report 'Scoop shims registered in disposable user PATH; no machine PATH changes'
    $source = 'https://raw.githubusercontent.com/sh4869221b/scoop-bucket'
    $previous = 'fd9b90c72f452ef617ef5e5ce95de5d7d6c6419f'
    $currentBucket = 'f1fc55cc67f19bbda3d83d4372fdc484f8144106'
    Receive-Checked "$source/$previous/bucket/niconeon-mygo.json" "$work\old.json" 'c751d032da54e081310ce9c12dd8322eabfb67212ea2529a8004ab497c7bcf92'
    Receive-Checked "$source/$currentBucket/bucket/niconeon-mygo.json" "$work\new.json" '2eb84de541314dbad96e9321aead78ea5e01896610721e99e276527cda8657cc'
    $manifest = "$bucket\niconeon-mygo.json"
    Invoke-Package config last_update ([DateTime]::Now.ToString('o'))
    Invoke-Package config aria2-enabled false
    Invoke-Package --version
    . "$PSScriptRoot\packages.ps1"
    . "$PSScriptRoot\ui.ps1"
    Confirm-PublicInputs
    $rule = '^予告[0-9]+$'
    $media = "$work\合成素材"
    $movie = "$media\合成 動画.mp4"
    New-Item -ItemType Directory -Path $media | Out-Null
    Copy-Item -LiteralPath "$PSScriptRoot\silent.mp4" -Destination $movie
    if ((Get-Digest $movie) -cne '00ef83586e440c59e7946d94490c2d5b64933dfbe795e82a87a314e24bf57ec1') { throw 'Wrong synthetic MP4' }
    $comments = @'
[
  {"body":"予告31","vposMs":0,"commands":["ue","big","yellow"]},
  {"body":"VISIBLE","vposMs":5000,"commands":["ue","big","cyan"]},
  {"body":"NEIGHBOR","vposMs":10000,"commands":["ue","big","yellow"],"userId":"99999999999999999999"}
]
'@
    [IO.File]::WriteAllText("$media\合成 動画.comments.json", $comments)
    $inputs = (Get-Inventory @($media)) -join "`n"
    if ($Case -in 'upgrade','recovery') {
        $qtKey = 'HKCU:\Software\sh4869221b\Niconeon'
        $qtData = "$env:APPDATA\sh4869221b\niconeon"
        $qtCache = "$env:LOCALAPPDATA\sh4869221b\niconeon"
        $desktopRoot = "$env:APPDATA\NiconicoDesktopMyGo"
        Install-Neighbors
        $neighbors = (Get-Neighbors) -join "`n"
        if (!$neighbors) { throw 'Missing controls' }
        Confirm-Neighbors 'before MyGo'
        Copy-Item "$work\old.json" $manifest
        Invoke-Package install e4/niconeon-mygo
        Confirm-Install '0.1.10'
        if ((Test-Path $roaming) -or (Test-Path $local)) { throw 'AppData before launch' }
        Invoke-Player 'fresh old' '0.1.10' $false -Create
        Confirm-Profile 'old app wrote settings' $false
        $initial = (Get-Inventory @($roaming, $local)) -join "`n"
        Invoke-Player 'old normal restart' '0.1.10' $false
        Confirm-Profile 'old restart' $false $initial
        if ($Case -eq 'recovery') { Test-HashFailure $false $initial }
        Copy-Item -LiteralPath "$work\new.json" -Destination $manifest -Force
        Report 'POSITIVE CONTROL: unmodified public manifest in e4'
        Invoke-Package update niconeon-mygo
        Confirm-Install '0.1.11'
        Confirm-Profile 'successful update before first launch' $false $initial
        Invoke-Player 'upgraded' '0.1.11' $false -SavePanel
        foreach ($file in ($initial -split "`n")) {
            if ((Get-Inventory @($file.Split('|')[0])) -cne $file) { throw 'First launch rewrote a 0.1.10 file' }
        }
    } else {
        Copy-Item "$work\new.json" $manifest
        Invoke-Package install e4/niconeon-mygo
        Confirm-Install '0.1.11'
        if ((Test-Path $roaming) -or (Test-Path $local)) { throw 'AppData before launch' }
        Invoke-Player 'fresh current' '0.1.11' $false -Create -SavePanel
    }
    Confirm-Profile 'v0.1.11 wrote panel state' $true
    $final = (Get-Inventory @($roaming, $local)) -join "`n"
    if ($Case -eq 'timing') {
        # Observe the *first* restart after immediately closing a freshly sorted panel.
        # Keep the user's logical choices mandatory; compare the physical files too.
        $before = Read-Json "$local\file-panel.json"
        Invoke-Player 'first launch following immediate close' '0.1.11' $true -ShortcutTest
        Confirm-Profile 'rapid close and first restart' $true
        $later = (Get-Inventory @($roaming, $local)) -join "`n"
        if ($later -cne $final) {
            $after = Read-Json "$local\file-panel.json"
            foreach ($entry in (Compare-Object ($final -split "`n") ($later -split "`n"))) {
                $parts = $entry.InputObject.Split('|')
                if ($parts[0] -ine "$local\file-panel.json") { throw 'A non-panel file changed on the first restart' }
                Report "OBSERVE $($entry.SideIndicator) file-panel.json timestamp=$($parts[1]) sha256=$($parts[2])"
            }
            if ($before.width -ne $after.width -or $before.column -ne $after.column -or $before.selected -or $after.selected) {
                throw 'Changed width, sort column or selection on the first restart'
            }
            Report "OBSERVE first visible row: [$($before.top.name)] -> [$($after.top.name)] with the same folder, width, visibility and ordering"
        } else { Report 'OBSERVE first restart after immediate close: all app-owned bytes and timestamps identical' }
        $final = $later
    }
    # Extra control: a real v0.1.11 profile passes through a v0.1.10 install.
    # This tests retention of an unknown file. It cannot replace a future
    # upgrade from v0.1.11 to a newer published version.
    if ($Case -eq 'roundtrip') {
        Invoke-Package uninstall niconeon-mygo
        Confirm-Removed
        Confirm-Profile 'before installing older player' $true $final
        Copy-Item -LiteralPath "$work\old.json" -Destination $manifest -Force
        Invoke-Package install e4/niconeon-mygo
        Confirm-Install '0.1.10'
        Confirm-Profile 'older package beside existing 0.1.11 profile' $true $final
        Invoke-Player 'panel file unknown to old player' '0.1.10' $false
        Confirm-Profile 'old player ignored newer panel file' $true $final
        Test-HashFailure $true $final
        Invoke-Package update niconeon-mygo
        Confirm-Install '0.1.11'
        Confirm-Profile 'newer panel passed through older package' $true $final
        Invoke-Player 'back on current' '0.1.11' $true
        Confirm-Profile 'panel usable again after upgrade' $true $final
    }
    Invoke-Player 'before removal' '0.1.11' $true -ShortcutTest
    Confirm-Profile 'before uninstall' $true $final
    Invoke-Package uninstall niconeon-mygo
    Confirm-Removed
    Confirm-Profile 'uninstalled' $true $final
    Invoke-Package install e4/niconeon-mygo
    Confirm-Install '0.1.11'
    Confirm-Profile 'reinstalled before launch' $true $final
    Invoke-Player 'reinstalled' '0.1.11' $true
    Invoke-Player 'reinstalled' '0.1.11' $true -ShortcutTest
    Confirm-Profile 'reinstalled after both launches' $true $final
    if ((Get-Inventory @($media)) -join "`n" -cne $inputs -or (Get-Digest $manifest) -cne (Get-Digest "$work\new.json")) { throw 'Fixture changed' }
    if ($Case -eq 'clean') {
        Invoke-Player 'hide after reinstall' '0.1.11' $true -ShortcutTest -HidePanel
        Confirm-Profile 'hidden panel' $true -Hidden
        $hidden = (Get-Inventory @($roaming, $local)) -join "`n"
        Invoke-Package uninstall niconeon-mygo
        Confirm-Removed
        Confirm-Profile 'uninstalled with hidden panel' $true $hidden -Hidden
        Invoke-Package install e4/niconeon-mygo
        Confirm-Install '0.1.11'
        Confirm-Profile 'reinstalled with hidden panel' $true $hidden -Hidden
        Invoke-Player 'hidden after reinstall' '0.1.11' $false -ShortcutTest
        Confirm-Profile 'hidden after first launch' $true $hidden -Hidden
        Invoke-Player 'reopen after reinstall' '0.1.11' $false -ReopenPanel
        Confirm-Profile 'visible again with previous folder and sort' $true
    }
    if ($Case -eq 'timing') {
        # Recheck the early-close observation separately from package operations.
        # Alternate the actual sort direction, close once the button changes,
        # and give the restored list a complete playback interval on restart.
        $descending = $true
        $changes = 0
        $persistent = @("$roaming\settings.json", "$local\comment-filters.json", "$local\ng-users.json")
        $untouched = (Get-Inventory $persistent) -join "`n"
        foreach ($step in 1..8) {
            Invoke-Player "sort and close $step" '0.1.11' $true -ShortcutTest -Descending $descending -InvertSort
            $descending = !$descending
            $path = "$local\file-panel.json"
            $first = Read-Json $path
            $hash = Get-Digest $path
            $stamp = [IO.File]::GetLastWriteTimeUtc($path)
            if ($first.descending -ne $descending -or !$first.visible -or $first.folder -ine $media) { throw 'Saved order, visibility or folder lost' }
            Invoke-Player "restart after sort $step" '0.1.11' $true -ShortcutTest -Descending $descending
            $next = Read-Json $path
            if ($next.descending -ne $descending -or !$next.visible -or $next.folder -ine $media -or
                $first.column -ne $next.column -or $first.width -ne $next.width -or $first.selected -or $next.selected -or
                ((Get-Inventory $persistent) -join "`n") -cne $untouched) { throw 'Unexpected player or panel changes on restart' }
            $changed = $hash -cne (Get-Digest $path) -or $stamp -ne [IO.File]::GetLastWriteTimeUtc($path)
            if ($changed) { $changes++ }
            Report "OBSERVE cycle=$step visible=True descending=$descending top=[$($first.top.name)] -> [$($next.top.name)] panel file changed=$changed"
        }
        Confirm-Profile 'after 8 rapid sort and restart cycles' $true
        Report "PASS 8 rapid close cycles retained folder, visibility, width and sort. Panel file changed on $changes of 8 restarts"
    }
    Invoke-Package list
    Report "PASS $Case lifecycle complete"
    Report 'PASS end of standard-user checks'
} catch {
    Report "FAIL $_ $($_.ScriptStackTrace)"
    exit 1
}
