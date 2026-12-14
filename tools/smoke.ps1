# This test runs only on an isolated GitHub-hosted Windows runner.
$ErrorActionPreference = 'Stop'
if ($env:GITHUB_ACTIONS -ne 'true' -or $env:RUNNER_ENVIRONMENT -ne 'github-hosted') {
    throw 'Use the Windows workflow for this packaged application test.'
}
Add-Type -AssemblyName UIAutomationClient,UIAutomationTypes

function Wait-ForControl([scriptblock]$Find, [string]$Description) {
    $clock = [Diagnostics.Stopwatch]::StartNew()
    do {
        $app.Refresh()
        if ($app.HasExited) { throw "Application exited with code $($app.ExitCode)." }
        $found = & $Find
        if ($null -ne $found) { return $found }
        Start-Sleep -Milliseconds 100
    } while ($clock.Elapsed.TotalSeconds -lt 20)
    throw "No $Description. Title $($app.MainWindowTitle)"
}

function Find-NamedElement($Root, [string]$Name) {
    $condition = [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::NameProperty, $Name)
    return $Root.FindFirst([Windows.Automation.TreeScope]::Descendants, $condition)
}

function Invoke-PlayerButton([string]$Name) {
    $button = Wait-ForControl { Find-NamedElement $window $Name } $Name
    $button.GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
}

function Get-PickerPattern($Dialog, [bool]$ForFileName) {
    # Shell versions expose the file name as an editable combo box or as
    # its child. Other panes can share its ID. Accept only writable values.
    $all = $Dialog.FindAll([Windows.Automation.TreeScope]::Descendants, [Windows.Automation.Condition]::TrueCondition)
    foreach ($element in $all) {
        $info = $element.Current
        if (!$info.IsEnabled -or $info.IsOffscreen) { continue }
        $pattern = $null
        if ($ForFileName) {
            if ($info.AutomationId -notin '1148', '1001' -and $info.Name -notmatch '^File name|^ファイル名') { continue }
            if ($element.TryGetCurrentPattern([Windows.Automation.ValuePattern]::Pattern, [ref]$pattern) -and !$pattern.Current.IsReadOnly) {
                return $pattern
            }
        } elseif ($info.AutomationId -eq '1' -or $info.Name -in 'Open','開く') {
            if ($element.TryGetCurrentPattern([Windows.Automation.InvokePattern]::Pattern, [ref]$pattern)) { return $pattern }
        }
    }
}

function Select-LocalSample {
    Invoke-PlayerButton '動画を開く'
    $sameProcess = [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::ProcessIdProperty, $app.Id)
    $class = [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::ClassNameProperty, '#32770')
    $match = [Windows.Automation.AndCondition]::new($sameProcess, $class)
    $dialog = Wait-ForControl {
        $child = $window.FindFirst([Windows.Automation.TreeScope]::Descendants, $match)
        if ($null -ne $child) { return $child }
        [Windows.Automation.AutomationElement]::RootElement.FindFirst([Windows.Automation.TreeScope]::Children, $match)
    } 'native file dialog'
    try {
        $edit = Wait-ForControl { Get-PickerPattern $dialog $true } 'writable file name'
        $edit.SetValue($clip)
        if ($edit.Current.Value -ne $clip) { throw 'Picker did not accept the sample path' }
        $open = Wait-ForControl { Get-PickerPattern $dialog $false } 'file dialog confirmation'
        $open.Invoke()
    } catch {
        # Report only structural control metadata, never file names.
        foreach ($element in $dialog.FindAll([Windows.Automation.TreeScope]::Descendants, [Windows.Automation.Condition]::TrueCondition)) {
            $item = $element.Current
            Write-Host "Picker control $($item.ControlType.ProgrammaticName) class=$($item.ClassName) id=$($item.AutomationId) enabled=$($item.IsEnabled) offscreen=$($item.IsOffscreen)"
        }
        throw
    }
}

$zip = 'dist/NiconeonMyGo-win-x64.zip'
$expected = ((Get-Content dist/SHA256SUMS.txt -Raw).Trim() -split '  ')[0]
if ((Get-FileHash $zip -Algorithm SHA256).Hash -ne $expected) { throw 'Bad checksum' }
$folder = Join-Path $env:RUNNER_TEMP ("Niconeon test " + [Guid]::NewGuid())
Expand-Archive -LiteralPath $zip -DestinationPath $folder
$exe = Join-Path $folder 'NiconeonMyGo.exe'
if ((Get-Content "$folder/SOURCE.txt" -Raw).Trim() -ne (git rev-parse HEAD)) { throw 'Wrong source revision' }
if ((Get-FileHash "$folder/sync.mp4").Hash -ne (Get-FileHash testdata/sync.mp4).Hash) { throw 'Wrong AV sample' }
if (!(Test-Path "$folder/third_party/mygo-LICENSE")) { throw 'Missing notices' }
$clip = Join-Path $folder '動作確認 #01.mp4'
Copy-Item testdata/silent.mp4 $clip
$profileDir = Join-Path $folder 'profile'
New-Item -ItemType Directory $profileDir | Out-Null
$env:APPDATA = $env:LOCALAPPDATA = $profileDir

foreach ($mode in @('picker', 'local', 'demo', 'bundled')) {
    $start = @{FilePath=$exe; PassThru=$true; WorkingDirectory=$folder}
    if ($mode -eq 'local') { $start.ArgumentList = ('"{0}"' -f $clip) }
    if ($mode -eq 'demo') { $start.ArgumentList = ('--demo "{0}"' -f $clip) }
    $app = Start-Process @start
    try {
        $handle = Wait-ForControl { if ($app.MainWindowHandle -ne 0) { $app.MainWindowHandle } } 'main window'
        $window = [Windows.Automation.AutomationElement]::FromHandle($handle)
        if ($mode -eq 'picker') { Select-LocalSample }
        if ($mode -eq 'bundled') { Invoke-PlayerButton '同期デモ' }
        $state = Wait-ForControl {
            if ($app.MainWindowTitle.Contains('再生中')) { return 'playing' }
            if ($app.MainWindowTitle.Contains('再生エラー')) { return 'failed' }
        } 'presented first frame'
        if ($state -eq 'failed') {
            if ($mode -ne 'bundled') { throw "Playback failed in $mode" }
            Wait-ForControl { Find-NamedElement $window '音声出力先がありません。Windows の音声設定を確認してください（0xC00D36FA）' } 'specific audio endpoint error' | Out-Null
            Write-Warning 'No audio endpoint on the runner. Skipping only the bundled AV playback case.'
        } else {
            if ($mode -eq 'local' -or $mode -eq 'picker') {
                Wait-ForControl { Find-NamedElement $window '動画ID' } 'ID input' | Out-Null
            } else {
                Wait-ForControl { Find-NamedElement $window '同期デモ（合成コメント・通信なし）' } 'offline cues' | Out-Null
            }
            Invoke-PlayerButton '一時停止'
            Wait-ForControl { if ($app.MainWindowTitle.Contains('一時停止')) { $true } } 'pause' | Out-Null
            Invoke-PlayerButton '再生'
            Wait-ForControl { if ($app.MainWindowTitle.Contains('再生中')) { $true } } 'resume' | Out-Null
            Write-Output "Packaged EXE passed ($mode) $($app.MainWindowTitle)"
        }
        if (!$app.CloseMainWindow() -or !$app.WaitForExit(10000) -or $app.ExitCode -ne 0) {
            throw 'Application did not close cleanly'
        }
    } finally {
        if (!$app.HasExited) { $app.Kill(); $app.WaitForExit() }
        $app.Dispose()
    }
}
if (Test-Path "$profileDir/NiconicoDesktopMyGo") { throw 'Unexpected legacy profile' }
