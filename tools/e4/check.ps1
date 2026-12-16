param([Parameter(Mandatory)][string]$ExpectedSid)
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
    foreach ($cmd in 'go','git','gcc','cl','clang','msbuild','devenv','dotnet','node','npm','python','py','qmake','cmake','ffmpeg','7z','aria2c') {
        if (Get-Command $cmd -CommandType Application -ErrorAction SilentlyContinue) { throw "Unexpected tool: $cmd" }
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
function Invoke-Package {
    Confirm-User
    Report "scoop $args"
    $out = & "$PSHOME\powershell.exe" -NoProfile -NonInteractive -ExecutionPolicy RemoteSigned -File $scoop @args 2>&1
    $status = $LASTEXITCODE
    $message = ($out -join "`n") -replace '\x1b\[[\d;]*m', ''
    Report "$message`nexit=$status"
    if ($status -ne 0) { throw "scoop $args failed" }
}
try {
    # Start-Process -Credential may carry the orchestrator's environment. Bind
    # this process to its own real, loaded local profile before doing any I/O.
    $id = [Security.Principal.WindowsIdentity]::GetCurrent()
    $account = $id.Name.Split('\')[-1]
    if ($id.User.Value -ne $ExpectedSid -or $account -notmatch '^E4[a-f0-9]{10}$' -or $id.Groups.Value -contains 'S-1-5-32-544') {
        throw 'Unexpected identity'
    }
    $userDir = (Get-ItemProperty "HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\ProfileList\$ExpectedSid").ProfileImagePath
    if ($userDir -ine "$env:SystemDrive\Users\$account" -or !(Test-Path "Registry::HKEY_USERS\$ExpectedSid")) { throw 'User hive not loaded' }
    Report "ProfileList for worker SID: $userDir. Initial USERPROFILE matched: $($userDir -ieq $env:USERPROFILE)"
    $env:USERNAME = $account
    $env:USERPROFILE = $userDir
    $env:HOMEDRIVE = $userDir.Substring(0, 2)
    $env:HOMEPATH = $userDir.Substring(2)
    $env:APPDATA = "$userDir\AppData\Roaming"
    $env:LOCALAPPDATA = "$userDir\AppData\Local"
    $env:TMP = $env:TEMP = "$env:LOCALAPPDATA\Temp"
    [IO.Directory]::CreateDirectory($env:TEMP) | Out-Null
    foreach ($known in 'ApplicationData', 'LocalApplicationData', 'StartMenu') {
        Report "$known created: $([Environment]::GetFolderPath($known, 'Create'))"
    }
    Report "Windows known folders: $([Environment]::GetFolderPath('UserProfile')), $([Environment]::GetFolderPath('ApplicationData')), $([Environment]::GetFolderPath('LocalApplicationData'))"
    $env:SCOOP = "$env:USERPROFILE\scoop"
    $env:SCOOP_CACHE = "$env:SCOOP\cache"
    $env:SCOOP_GLOBAL = "$env:USERPROFILE\empty-global"
    $env:XDG_CONFIG_HOME = "$env:USERPROFILE\.config"
    $env:PATH = "$env:SCOOP\shims;$env:SystemRoot\System32;$env:SystemRoot;$PSHOME;$env:SystemRoot\System32\Wbem"
    $env:PSModulePath = "$PSHOME\Modules"
    Confirm-User
    Report "SID=$ExpectedSid standard user, no administrator group, Windows $([Environment]::OSVersion.Version), PS=$($PSVersionTable.PSVersion)"
    Report "PROFILE=$env:USERPROFILE APPDATA=$env:APPDATA LOCALAPPDATA=$env:LOCALAPPDATA PATH=$env:PATH"
    Report 'Tool lookup empty: go git gcc cl clang msbuild devenv dotnet node npm python py qmake cmake ffmpeg 7z aria2c'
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
    $scoop = "$env:SCOOP\apps\scoop\current\bin\scoop.ps1"
    $source = 'https://raw.githubusercontent.com/sh4869221b/scoop-bucket'
    $previous = 'fd9b90c72f452ef617ef5e5ce95de5d7d6c6419f'
    $currentBucket = 'f1fc55cc67f19bbda3d83d4372fdc484f8144106'
    Receive-Checked "$source/$previous/bucket/niconeon-mygo.json" "$work\old.json" 'c751d032da54e081310ce9c12dd8322eabfb67212ea2529a8004ab497c7bcf92'
    Receive-Checked "$source/$currentBucket/bucket/niconeon-mygo.json" "$work\new.json" '2eb84de541314dbad96e9321aead78ea5e01896610721e99e276527cda8657cc'
    $manifest = "$bucket\niconeon-mygo.json"
    Invoke-Package config last_update ([DateTime]::Now.ToString('o'))
    Invoke-Package config aria2-enabled false
    Invoke-Package --version
    Copy-Item "$work\old.json" $manifest
    Invoke-Package install e4/niconeon-mygo
    if ((Get-Digest "$current\NiconeonMyGo.exe") -ne '4428e708128463258421530c37c00093de0c90a7b244d1597af8d5f7081d86fa') { throw 'Old binary' }
    Add-Type -AssemblyName UIAutomationClient,UIAutomationTypes
    $launcher = Start-Process -FilePath $shim -PassThru
    Start-Sleep -Seconds 4
    $player = Get-Process -Name NiconeonMyGo
    $null = $player.SafeHandle
    $window = [Windows.Automation.AutomationElement]::FromHandle($player.MainWindowHandle)
    Report "PID $($player.Id) window=$($window.Current.Name) path=$($player.Path)"
    if (!$player.CloseMainWindow() -or !$player.WaitForExit(10000) -or $player.ExitCode -ne 0) { throw 'Old startup' }
    Invoke-Package uninstall niconeon-mygo
    Report 'PASS end of standard-user checks'
} catch {
    Report "FAIL $_ $($_.ScriptStackTrace)"
    exit 1
}
