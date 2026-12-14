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

function Select-Speed([string]$Label) {
    $selector = Wait-ForControl { Find-NamedElement $window '再生速度' } 'rate selector'
    $selector.GetCurrentPattern([Windows.Automation.ExpandCollapsePattern]::Pattern).Expand()
    $option = Wait-ForControl { Find-NamedElement $window $Label } "$Label option"
    $option.GetCurrentPattern([Windows.Automation.SelectionItemPattern]::Pattern).Select()
    Wait-ForControl {
        if ($selector.GetCurrentPattern([Windows.Automation.ValuePattern]::Pattern).Current.Value -eq $Label) { $true }
    } "$Label selection" | Out-Null
}

function Test-PlaybackSpeed([string]$Stage, [double]$Rate) {
    $selector = Wait-ForControl { Find-NamedElement $window '再生速度' } 'rate selector'
    $value = $selector.GetCurrentPattern([Windows.Automation.ValuePattern]::Pattern)
    $label = $Rate.ToString([CultureInfo]::InvariantCulture) + '×'
    if ($value.Current.Value -ne $label) { throw "$Stage first selector was $($value.Current.Value), expected $label" }
    # The slider's numeric value is the media position in seconds, with
    # sub-second precision even though its visible label shows whole seconds.
    $slider = Wait-ForControl { Find-NamedElement $window '再生位置' } 'seek slider'
    $position = $slider.GetCurrentPattern([Windows.Automation.RangeValuePattern]::Pattern)
    $initial = $position.Current.Value
    Wait-ForControl { if ($position.Current.Value -gt $initial + 0.2) { $true } } 'advancing media' | Out-Null
    $from = $position.Current.Value
    $timer = [Diagnostics.Stopwatch]::StartNew()
    Start-Sleep -Milliseconds 1200
    $delta = $position.Current.Value - $from
    $elapsed = $timer.Elapsed.TotalSeconds
    $speed = $delta / $elapsed
    Write-Output ('{0} ({1}) selected {2}, measured {3:F2}× ({4:F3}s media / {5:F3}s elapsed)' -f $Stage, $mode, $value.Current.Value, $speed, $delta, $elapsed)
    if ($value.Current.Value -ne $label -or [Math]::Abs($speed - $Rate) -gt 0.22) { throw "Wrong rate at $Stage" }
}

# On Server runners the standard dialog exposes its edit and button as
# generic panes without UIA ValuePattern or InvokePattern. Use their native
# handles, checking both the parent dialog and this test's process first.
Add-Type -TypeDefinition @'
using System;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Runtime.InteropServices.ComTypes;
using System.Threading;

public static class TrialPicker {
    // A blocked UI Automation or OLE call can outlive Wait-ForControl.
    public static Timer Watch(Process player) {
        return new Timer(_ => {
            try {
                if (!player.HasExited) {
                    Console.Error.WriteLine("Timed out waiting for test player " + player.Id);
                    player.Kill();
                }
            } catch (InvalidOperationException) { }
        }, null, 60000, Timeout.Infinite);
    }

    [DllImport("user32.dll")]
    static extern bool IsChild(IntPtr parent, IntPtr child);
    [DllImport("user32.dll")]
    internal static extern uint GetWindowThreadProcessId(IntPtr hwnd, out uint processId);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    static extern IntPtr SendMessageTimeoutW(IntPtr hwnd, uint message, IntPtr wParam,
        string value, uint flags, uint timeoutMs, out IntPtr result);
    [DllImport("user32.dll")]
    internal static extern bool PostMessageW(IntPtr hwnd, uint message, IntPtr wParam, IntPtr lParam);

    public static void SelectFile(uint appId, IntPtr dialog, IntPtr edit, IntPtr button, string path) {
        foreach (var handle in new[] {edit, button}) {
            uint owner;
            GetWindowThreadProcessId(handle, out owner);
            if (owner != appId || !IsChild(dialog, handle)) {
                throw new InvalidOperationException("Unexpected file picker owner");
            }
        }
        const uint WM_SETTEXT = 0x000C, BM_CLICK = 0x00F5, SMTO_ABORTIFHUNG = 2;
        IntPtr result;
        if (SendMessageTimeoutW(edit, WM_SETTEXT, IntPtr.Zero, path, SMTO_ABORTIFHUNG, 3000, out result) == IntPtr.Zero ||
            result == IntPtr.Zero || !PostMessageW(button, BM_CLICK, IntPtr.Zero, IntPtr.Zero)) {
            throw new InvalidOperationException("The native file picker did not accept the sample");
        }
    }
}

// Shell-style OLE source for the synthetic local file. A private STA
// keeps the drag loop independent of the PowerShell host's COM mode.
[ComVisible(true), Guid("00000121-0000-0000-C000-000000000046"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
public interface IDropSource {
    [PreserveSig] int QueryContinueDrag(int escape, uint keys);
    [PreserveSig] int GiveFeedback(uint effect);
}

[ComImport, Guid("43826D1E-E718-42EE-BC55-A1E261C37BFE"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
interface IShellItem {
    void BindToHandler(IntPtr context, ref Guid handler, ref Guid iid, out IntPtr data);
}

[ComVisible(true), ClassInterface(ClassInterfaceType.None)]
public sealed class TrialDrop : IDropSource {
    [DllImport("ole32.dll")]
    static extern int OleInitialize(IntPtr reserved);
    [DllImport("ole32.dll")]
    static extern void OleUninitialize();
    [DllImport("ole32.dll")]
    static extern int DoDragDrop(IntPtr data, IDropSource source, uint allowed, out uint effect);
    [DllImport("shell32.dll", CharSet = CharSet.Unicode, ExactSpelling = true, PreserveSig = false)]
    static extern void SHCreateItemFromParsingName(string path, IntPtr context, ref Guid iid, out IShellItem item);
    [DllImport("user32.dll")]
    static extern bool SetCursorPos(int x, int y);
    [DllImport("user32.dll")]
    static extern bool GetCursorPos(out long point);
    [DllImport("user32.dll")]
    static extern IntPtr WindowFromPoint(long point);
    [DllImport("user32.dll")]
    static extern IntPtr GetCapture();
    [DllImport("kernel32.dll")]
    static extern uint GetCurrentThreadId();
    [DllImport("user32.dll")]
    static extern bool PostThreadMessageW(uint thread, uint msg, IntPtr keys, IntPtr pos);

    static bool OverPlayer(uint appId) {
        return GetCursorPos(out long point) &&
            TrialPicker.GetWindowThreadProcessId(WindowFromPoint(point), out uint owner) != 0 && owner == appId;
    }

    const uint Copy = 1;
    const int Drop = 0x40100, Cancel = 0x40101;
    readonly uint owner;
    readonly long deadline = Environment.TickCount64 + 5000;
    volatile bool accepted;
    int queries, feedback;

    TrialDrop(uint appId) { owner = appId; }

    public int QueryContinueDrag(int escape, uint keys) {
        if (++queries == 1 || accepted) Console.WriteLine($"OLE query: accepted={accepted}, capture={GetCapture()}");
        if (escape != 0 || Environment.TickCount64 > deadline || !OverPlayer(owner)) return Cancel;
        return accepted ? Drop : 0;
    }

    public int GiveFeedback(uint effect) {
        accepted = (effect & Copy) != 0;
        // Wake the OLE loop of this thread's capture window. A
        // thread-only mouse message may not reach that window.
        var capture = GetCapture();
        if (++feedback == 1) Console.WriteLine($"OLE feedback: effect={effect}, capture={capture}");
        if (accepted && capture != IntPtr.Zero) {
            TrialPicker.PostMessageW(capture, 0x0202, IntPtr.Zero, IntPtr.Zero); // WM_LBUTTONUP
        }
        return 0;
    }

    public static void Send(uint appId, string path, int x, int y) {
        Exception failure = null;
        var source = new TrialDrop(appId);
        var thread = new Thread(() => {
            try {
                Marshal.ThrowExceptionForHR(OleInitialize(IntPtr.Zero));
                IShellItem item = null;
                IntPtr data = IntPtr.Zero;
                try {
                    // Ask the Shell for the same file object that Explorer
                    // exposes, on the thread where the drag will run.
                    var shellId = typeof(IShellItem).GUID;
                    var handler = new Guid("B8C0BD9F-ED24-455C-83E6-D5390C4FE8C4"); // BHID_DataObject
                    var dataId = typeof(IDataObject).GUID;
                    SHCreateItemFromParsingName(path, IntPtr.Zero, ref shellId, out item);
                    item.BindToHandler(IntPtr.Zero, ref handler, ref dataId, out data);
                    if (!SetCursorPos(x, y) || !OverPlayer(appId)) throw new InvalidOperationException("Unexpected drop target");
                    // No physical input arrives on the runner. Supply
                    // motion and release messages to this STA only.
                    uint threadId = GetCurrentThreadId();
                    var point = new IntPtr((y << 16) | (x & 0xffff));
                    using var input = new Timer(_ => {
                        bool down = !source.accepted;
                        PostThreadMessageW(threadId, down ? 0x0200u : 0x0202u, new IntPtr(down ? 1 : 0), point);
                    }, null, 50, 100);
                    Console.WriteLine("Starting Shell file drop");
                    int hr = DoDragDrop(data, source, Copy, out uint effect);
                    Console.WriteLine($"OLE result 0x{hr:X8}, effect={effect}");
                    if (hr != Drop || effect != Copy) {
                        throw new InvalidOperationException($"DoDragDrop 0x{hr:X8}, effect={effect}, accepted={source.accepted}");
                    }
                } finally {
                    if (data != IntPtr.Zero) Marshal.Release(data);
                    if (item != null) Marshal.ReleaseComObject(item);
                    OleUninitialize();
                }
            } catch (Exception e) { failure = e; }
        });
        thread.IsBackground = true;
        thread.SetApartmentState(ApartmentState.STA);
        thread.Start();
        if (!thread.Join(10000)) throw new TimeoutException($"OLE file drop timed out: {source.queries} queries, {source.feedback} feedback, accepted={source.accepted}");
        if (failure != null) throw failure;
    }
}
'@

function Find-PickerControl($Root, [string]$Id, [string]$ClassName) {
    $byId = [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::AutomationIdProperty, $Id)
    $byClass = [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::ClassNameProperty, $ClassName)
    $match = [Windows.Automation.AndCondition]::new($byId, $byClass)
    return $Root.FindFirst([Windows.Automation.TreeScope]::Descendants, $match)
}

function Select-LocalSample([string]$Trigger, [string]$Path) {
    Invoke-PlayerButton $Trigger
    $sameProcess = [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::ProcessIdProperty, $app.Id)
    $class = [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::ClassNameProperty, '#32770')
    $match = [Windows.Automation.AndCondition]::new($sameProcess, $class)
    $dialog = Wait-ForControl {
        $child = $window.FindFirst([Windows.Automation.TreeScope]::Descendants, $match)
        if ($null -ne $child) { return $child }
        [Windows.Automation.AutomationElement]::RootElement.FindFirst([Windows.Automation.TreeScope]::Children, $match)
    } 'native file dialog'
    $edit = Wait-ForControl { Find-PickerControl $dialog '1148' 'Edit' } 'file name edit'
    $open = Wait-ForControl { Find-PickerControl $dialog '1' 'Button' } 'open button'
    [TrialPicker]::SelectFile($app.Id, $dialog.Current.NativeWindowHandle, $edit.Current.NativeWindowHandle, $open.Current.NativeWindowHandle, $Path)
}

function Send-LocalDrop([string]$Path) {
    # MyGo registers an OLE drop target. Send an actual FileDrop data
    # object, with copy as the only allowed effect, to our own EXE.
    $bounds = $window.Current.BoundingRectangle
    [TrialDrop]::Send($app.Id, $Path, $bounds.X + $bounds.Width/2, $bounds.Y + $bounds.Height/2)
    Write-Output "OLE drop accepted: $([IO.Path]::GetFileName($Path))"
}

function Wait-ForSwitch([string]$Path) {
    $name = [IO.Path]::GetFileName($Path)
    Wait-ForControl {
        if ($app.MainWindowTitle.Contains($name) -and $app.MainWindowTitle.Contains('再生中')) { $true }
    } "playing $name" | Out-Null
    Wait-ForControl { Find-NamedElement $window '動画ID' } 'ID input after switch' | Out-Null
    if (Find-NamedElement $window '同期デモ（合成コメント・通信なし）') { throw 'Demo state leaked into next file' }
}

function Resume-Player {
    Invoke-PlayerButton '一時停止'
    Wait-ForControl { if ($app.MainWindowTitle.Contains('一時停止')) { $true } } 'pause' | Out-Null
    Invoke-PlayerButton '再生'
    Wait-ForControl { if ($app.MainWindowTitle.Contains('再生中')) { $true } } 'resume' | Out-Null
}

$zip = 'dist/NiconeonMyGo-win-x64.zip'
$expected = ((Get-Content dist/SHA256SUMS.txt -Raw).Trim() -split '  ')[0]
if ((Get-FileHash $zip -Algorithm SHA256).Hash -ne $expected) { throw 'Bad checksum' }
$folder = Join-Path $env:RUNNER_TEMP ("Niconeon test " + [Guid]::NewGuid())
Expand-Archive -LiteralPath $zip -DestinationPath $folder
$exe = Join-Path $folder 'NiconeonMyGo.exe'
if ((Get-Content "$folder/SOURCE.txt" -Raw).Trim() -ne (git rev-parse HEAD)) { throw 'Wrong source revision' }
if ((Get-FileHash "$folder/sync.mp4").Hash -ne (Get-FileHash testdata/sync.mp4).Hash) { throw 'Wrong AV sample' }
foreach ($credit in Get-ChildItem -File -Path 'NOTICES.md','third_party/*') {
    $relative = Resolve-Path -Relative -LiteralPath $credit.FullName
    if ((Get-FileHash (Join-Path $folder $relative)).Hash -ne (Get-FileHash $credit.FullName).Hash) {
        throw "Missing or changed credit $relative"
    }
}
$clip = Join-Path $folder '動作確認 #01.mp4'
Copy-Item testdata/silent.mp4 $clip
$replacement = Join-Path $folder '切替先 02.mp4'
Copy-Item testdata/silent.mp4 $replacement
$avReplacement = Join-Path $folder '音声付き 02.mp4'
Copy-Item "$folder/sync.mp4" $avReplacement
$third = Join-Path $folder '切替先 03.mp4'
Copy-Item testdata/silent.mp4 $third
$profileDir = Join-Path $folder 'profile'
New-Item -ItemType Directory $profileDir | Out-Null
$env:APPDATA = $env:LOCALAPPDATA = $profileDir

foreach ($mode in @('picker', 'local', 'demo', 'bundled')) {
    $start = @{FilePath=$exe; PassThru=$true; WorkingDirectory=$folder}
    if ($mode -eq 'local') { $start.ArgumentList = ('"{0}"' -f $clip) }
    if ($mode -eq 'demo') { $start.ArgumentList = ('--demo "{0}"' -f $clip) }
    $app = Start-Process @start
    $watch = [TrialPicker]::Watch($app)
    try {
        $handle = Wait-ForControl { if ($app.MainWindowHandle -ne 0) { $app.MainWindowHandle } } 'main window'
        $window = [Windows.Automation.AutomationElement]::FromHandle($handle)
        if ($mode -eq 'picker') { Select-LocalSample '動画を開く' $clip }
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
                if (!$app.MainWindowTitle.Contains('動作確認 #01.mp4')) { throw 'Different file selected' }
                Wait-ForControl { Find-NamedElement $window '動画ID' } 'ID input' | Out-Null
            } else {
                Wait-ForControl { Find-NamedElement $window '同期デモ（合成コメント・通信なし）' } 'offline cues' | Out-Null
            }
            if ($mode -eq 'demo') {
                # Replace a live player through the same window. A second
                # process would not exercise disposal of the first session.
                Select-LocalSample '開く' $replacement
                Wait-ForSwitch $replacement
                Test-PlaybackSpeed 'Default after picker' 1
            }
            if ($mode -eq 'local') { Test-PlaybackSpeed 'New process' 1 }
            if ($mode -in @('picker', 'bundled')) {
                Select-Speed '2×'
                Resume-Player
                Test-PlaybackSpeed 'A after resume' 2
                if ($mode -eq 'picker') {
                    Select-LocalSample '開く' $replacement
                    Wait-ForSwitch $replacement
                } else {
                    Send-LocalDrop $avReplacement
                    Wait-ForSwitch $avReplacement
                }
                Test-PlaybackSpeed 'B after switch' 2
                Resume-Player
                Test-PlaybackSpeed 'B after resume' 2
                Select-Speed '1.5×'
                Test-PlaybackSpeed 'B after manual change' 1.5
                if ($mode -eq 'picker') { Send-LocalDrop $third } else { Select-LocalSample '開く' $third }
                Wait-ForSwitch $third
                Test-PlaybackSpeed 'C after switch' 1.5
            } else {
                Resume-Player
            }
            Write-Output "Packaged EXE passed ($mode) $($app.MainWindowTitle)"
        }
        if (!$app.CloseMainWindow() -or !$app.WaitForExit(10000) -or $app.ExitCode -ne 0) {
            throw 'Application did not close cleanly'
        }
    } finally {
        $watch.Dispose()
        if (!$app.HasExited) { $app.Kill(); $app.WaitForExit(10000) | Out-Null }
        $app.Dispose()
    }
}
if (Test-Path "$profileDir/NiconicoDesktopMyGo") { throw 'Unexpected legacy profile' }
