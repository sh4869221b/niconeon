# This test runs only on an isolated GitHub-hosted Windows runner.
param(
    [switch]$PrepareOnly,
    [ValidateSet('All', 'Playback', 'Files')][string]$Suite = 'All'
)

$ErrorActionPreference = 'Stop'
if ($env:GITHUB_ACTIONS -ne 'true' -or $env:RUNNER_ENVIRONMENT -ne 'github-hosted') {
    throw 'Use the Windows workflow for this packaged application test.'
}
Add-Type -AssemblyName UIAutomationClient,UIAutomationTypes
Add-Type -AssemblyName System.Drawing

function Wait-ForControl([scriptblock]$Find, [string]$Description, [int]$Seconds = 20) {
    $clock = [Diagnostics.Stopwatch]::StartNew()
    do {
        $app.Refresh()
        if ($app.HasExited) { throw "Application exited with code $($app.ExitCode)." }
        $found = & $Find
        if ($null -ne $found) { return $found }
        Start-Sleep -Milliseconds 100
    } while ($clock.Elapsed.TotalSeconds -lt $Seconds)
    throw "No $Description. Title $($app.MainWindowTitle)"
}

function Find-NamedElement($Root, [string]$Name) {
    $condition = [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::NameProperty, $Name)
    try {
        return $Root.FindFirst([Windows.Automation.TreeScope]::Descendants, $condition)
    } catch {
        # Opening or dismissing an editor replaces the UIA subtree during
        # enumeration. Repeat only this read, never a click or a key press.
        $app.Refresh()
        if ($app.HasExited) { throw }
        Write-Host "Repeat UIA lookup for $Name after $($_.Exception.GetBaseException().Message)"
        Start-Sleep -Milliseconds 100
        return $Root.FindFirst([Windows.Automation.TreeScope]::Descendants, $condition)
    }
}

function Invoke-PlayerButton([string]$Name) {
    $button = Wait-ForControl { Find-NamedElement $window $Name } $Name
    $button.GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
}

function Open-PlayerMenu {
    $button = Wait-ForControl { Find-NamedElement $window 'メニュー' } 'player menu button'
    $button.GetCurrentPattern([Windows.Automation.ExpandCollapsePattern]::Pattern).Expand()
    Wait-ForControl { Find-NamedElement $window 'プレーヤーメニュー' } 'open player menu' | Out-Null
}

function Wait-PlayerMenuClosed {
    Wait-ForControl { if (!(Find-NamedElement $window 'プレーヤーメニュー')) { $true } } 'closed player menu' | Out-Null
}

function Close-PlayerMenu {
    $button = Find-NamedElement $window 'メニュー'
    $button.GetCurrentPattern([Windows.Automation.ExpandCollapsePattern]::Pattern).Collapse()
    Wait-PlayerMenuClosed
}

function Invoke-PlayerMenuItem([string]$Name) {
    Open-PlayerMenu
    Invoke-PlayerButton $Name
    Wait-PlayerMenuClosed
}

function Test-PlayerMenuItem([string]$Name, [bool]$Expected = $true) {
    Open-PlayerMenu
    if ([bool](Find-NamedElement $window $Name) -ne $Expected) { throw "Unexpected menu item state for $Name" }
    Close-PlayerMenu
}

function Get-OfflineState {
    Open-PlayerMenu
    $item = Find-NamedElement $window 'オフラインモード'
    $state = $item.GetCurrentPattern([Windows.Automation.TogglePattern]::Pattern).Current.ToggleState
    Close-PlayerMenu
    return $state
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

function Test-PlaybackSpeed([string]$Stage, [double]$Rate, [double]$Tolerance = 0.22) {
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
    if ($value.Current.Value -ne $label -or [Math]::Abs($speed - $Rate) -gt $Tolerance) { throw "Wrong rate at $Stage" }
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
    static extern bool PostMessageW(IntPtr hwnd, uint message, IntPtr wParam, IntPtr lParam);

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

public static class TrialWindow {
    [DllImport("user32.dll")]
    static extern bool SetWindowPos(IntPtr window, IntPtr after, int x, int y, int w, int h, uint flags);
    [DllImport("user32.dll")]
    static extern int GetSystemMetrics(int index);
    [DllImport("user32.dll")]
    static extern bool ShowWindowAsync(IntPtr window, int command);
    [DllImport("user32.dll")]
    public static extern bool IsZoomed(IntPtr window);

    public static void Maximize(uint playerId, IntPtr window, bool maximize) {
        const int SW_MAXIMIZE = 3, SW_RESTORE = 9;
        if (TrialPicker.GetWindowThreadProcessId(window, out uint owner) == 0 || owner != playerId ||
            !ShowWindowAsync(window, maximize ? SW_MAXIMIZE : SW_RESTORE))
            throw new InvalidOperationException("Could not change the test player's window state");
    }

    public static void Resize(uint playerId, IntPtr window, int x, int y, int width, int height) {
        const uint SWP_NOZORDER = 4;
        if (TrialPicker.GetWindowThreadProcessId(window, out uint owner) == 0 || owner != playerId ||
            !SetWindowPos(window, IntPtr.Zero, x, y, width, height, SWP_NOZORDER))
            throw new InvalidOperationException("Could not resize the test player");
    }

    public static bool CoversScreen(int width, int height) {
        return width == GetSystemMetrics(0) && height == GetSystemMetrics(1);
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
    static extern uint SendInput(uint count, Input[] input, int size);
    [DllImport("user32.dll")]
    static extern IntPtr GetForegroundWindow();
    // INPUT containing MOUSEINPUT or KEYBDINPUT on the x64 runner.
    [StructLayout(LayoutKind.Explicit, Size = 40)]
    struct Input {
        [FieldOffset(0)] public uint type;
        [FieldOffset(8)] public ushort key;
        [FieldOffset(12)] public uint keyFlags;
        [FieldOffset(16)] public int mouseData;
        [FieldOffset(20)] public uint flags;
    }
    [DllImport("kernel32.dll")]
    static extern uint GetCurrentThreadId();
    [DllImport("user32.dll")]
    static extern bool PostThreadMessageW(uint thread, uint msg, IntPtr keys, IntPtr pos);

    static bool OverPlayer(uint appId) {
        return GetCursorPos(out long point) &&
            TrialPicker.GetWindowThreadProcessId(WindowFromPoint(point), out uint owner) != 0 && owner == appId;
    }

    public static void Move(uint appId, int x, int y) {
        if (!SetCursorPos(x, y) || !OverPlayer(appId)) throw new InvalidOperationException("Unexpected pointer target");
        Thread.Sleep(60);
    }

    static void MouseButton(uint flag) {
        var input = new Input { type = 0, flags = flag };
        if (SendInput(1, new[] { input }, Marshal.SizeOf<Input>()) != 1) throw new InvalidOperationException("Mouse input failed");
    }

    public static void Wheel(uint appId, IntPtr player, int x, int y, int notches) {
        Move(appId, x, y);
        if (GetForegroundWindow() != player || !OverPlayer(appId)) throw new InvalidOperationException("Unexpected wheel target");
        var input = new Input { flags = 0x0800, mouseData = 120 * notches };
        if (SendInput(1, new[] { input }, Marshal.SizeOf<Input>()) != 1) throw new InvalidOperationException("Wheel input failed");
    }

    // MyGo reads modifiers via GetKeyState. Send the whole chord in one
    // batch on this isolated runner, only with our player in front.
    public static void Chord(uint appId, IntPtr player, bool ctrl, ushort key) {
        bool click = key == 0;
        if (GetForegroundWindow() != player || TrialPicker.GetWindowThreadProcessId(player, out uint owner) == 0 ||
            owner != appId || (click && !OverPlayer(appId))) throw new InvalidOperationException("Unexpected chord target");
        var modifier = new Input { type = 1, key = (ushort)(ctrl ? 17 : 16) };
        var down = click ? new Input { flags = 2 } : new Input { type = 1, key = key, keyFlags = key == 65 ? 0u : 1u };
        var up = down;
        if (click) up.flags = 4; else up.keyFlags |= 2;
        var release = modifier;
        release.keyFlags = 2;
        int size = Marshal.SizeOf<Input>();
        uint sent = SendInput(4, new[] { modifier, down, up, release }, size);
        if (sent != 4) {
            if (sent == 2) SendInput(1, new[] { up }, size);
            if (sent > 0) SendInput(1, new[] { release }, size);
            throw new InvalidOperationException("Incomplete chord");
        }
    }

    public static void RightClick(uint appId, int x, int y) {
        Move(appId, x, y);
        MouseButton(8);
        try { Thread.Sleep(60); }
        finally { MouseButton(16); }
    }

    // Keep the system pointer over our own EXE for both clicks and drags.
    public static void Pointer(uint appId, int x, int y, int destX, int destY) {
        Move(appId, x, y);
        MouseButton(2);
        try {
            Thread.Sleep(60);
            if (x != destX || y != destY) {
                Move(appId, (x + destX) / 2, (y + destY) / 2);
                Move(appId, destX, destY);
            }
        } finally { MouseButton(4); }
        Thread.Sleep(100);
    }

    const uint Copy = 1;
    const int Drop = 0x40100, Cancel = 0x40101;
    readonly uint owner;
    readonly long deadline = Environment.TickCount64 + 5000;
    volatile bool accepted;

    TrialDrop(uint appId) { owner = appId; }

    public int QueryContinueDrag(int escape, uint keys) {
        if (escape != 0 || Environment.TickCount64 > deadline || !OverPlayer(owner)) return Cancel;
        return accepted ? Drop : 0;
    }

    public int GiveFeedback(uint effect) {
        bool ready = (effect & Copy) != 0;
        if (ready != accepted) Console.WriteLine($"OLE target accepts copy: {ready}");
        accepted = ready;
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
                    // Keep both mouse messages at the same point over
                    // the player, on this test thread's queue only.
                    uint threadId = GetCurrentThreadId();
                    var point = new IntPtr((y << 16) | (x & 0xffff));
                    const uint WM_MOUSEMOVE = 0x0200, WM_LBUTTONUP = 0x0202;
                    using var input = new Timer(_ => {
                        bool down = !source.accepted;
                        PostThreadMessageW(threadId, down ? WM_MOUSEMOVE : WM_LBUTTONUP, new IntPtr(down ? 1 : 0), point);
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
        if (!thread.Join(10000)) throw new TimeoutException($"OLE file drop timed out, accepted={source.accepted}");
        if (failure != null) throw failure;
    }
}
'@

. "$PSScriptRoot/player-window.ps1"

function Find-PickerControl($Root, [string]$Id, [string]$ClassName) {
    $byId = [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::AutomationIdProperty, $Id)
    $byClass = [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::ClassNameProperty, $ClassName)
    $match = [Windows.Automation.AndCondition]::new($byId, $byClass)
    return $Root.FindFirst([Windows.Automation.TreeScope]::Descendants, $match)
}

function Select-LocalSample([string]$Trigger, [string]$Path, [switch]$Directory) {
    Invoke-PlayerButton $Trigger
    Submit-LocalSample $Path -Directory:$Directory
}

function Submit-LocalSample([string]$Path, [switch]$Directory) {
    $sameProcess = [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::ProcessIdProperty, $app.Id)
    $class = [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::ClassNameProperty, '#32770')
    $match = [Windows.Automation.AndCondition]::new($sameProcess, $class)
    $dialog = Wait-ForControl {
        $child = $window.FindFirst([Windows.Automation.TreeScope]::Descendants, $match)
        if ($null -ne $child) { return $child }
        [Windows.Automation.AutomationElement]::RootElement.FindFirst([Windows.Automation.TreeScope]::Children, $match)
    } 'native file dialog'
    if ($Directory) {
        # FOS_PICKFOLDERS has a different edit ID. Require a unique visible
        # edit in the lower part of our dialog, away from address and search.
        $byClass = [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::ClassNameProperty, 'Edit')
        $edit = Wait-ForControl {
            $r = $dialog.Current.BoundingRectangle
            $edits = @($dialog.FindAll([Windows.Automation.TreeScope]::Descendants, $byClass) | Where-Object {
                $info = $_.Current
                $info.ProcessId -eq $app.Id -and $info.NativeWindowHandle -ne 0 -and !$info.IsOffscreen -and
                    $info.BoundingRectangle.Top -gt $r.Top + $r.Height / 2
            })
            if ($edits.Count -eq 1) { $edits[0] }
        } 'folder path edit' 5
        Write-Output "Folder picker edit ID $($edit.Current.AutomationId) at $($edit.Current.BoundingRectangle)"
    } else {
        $edit = Wait-ForControl { Find-PickerControl $dialog '1148' 'Edit' } 'file name edit'
    }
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
    Wait-ForControl { Find-NamedElement $window 'ID なし・ローカル再生' } 'local playback after switch' | Out-Null
    if (Find-NamedElement $window '同期デモ（合成コメント・通信なし）') { throw 'Demo state leaked into next file' }
    foreach ($text in $mediaErrors) {
        if (Find-NamedElement $window $text) { throw "Old error leaked into $name" }
    }
}

function Get-PlayerRange([string]$Name) {
    $slider = Wait-ForControl { Find-NamedElement $window $Name } $Name
    return $slider.GetCurrentPattern([Windows.Automation.RangeValuePattern]::Pattern)
}

function Get-DanmakuToggle {
    $box = Wait-ForControl { Find-NamedElement $window '弾幕' } 'overlay checkbox'
    return $box.GetCurrentPattern([Windows.Automation.TogglePattern]::Pattern)
}

function Test-DanmakuState([string]$Expected) {
    $actual = (Get-DanmakuToggle).Current.ToggleState
    if ($actual -ne $Expected) { throw "Expected danmaku $Expected, found $actual" }
    Write-Output "PID $($app.Id) danmaku $actual, $($app.MainWindowTitle)"
}

function Switch-Danmaku([string]$Expected) {
    $toggle = Get-DanmakuToggle
    if ($toggle.Current.ToggleState -eq $Expected) { throw "Danmaku was already $Expected" }
    $toggle.Toggle()
    Wait-ForControl { if ($toggle.Current.ToggleState -eq $Expected) { $true } } "danmaku $Expected" | Out-Null
}

# Recognize the seek targets in generate_sample.py's seven-segment counter.
# Scan across the four vertical strokes above and below the middle. The
# middle stroke of the units digit distinguishes 00 from 08.
function Read-SeekCounter([Drawing.Bitmap]$Image) {
    $w = $Image.Width
    $rows = foreach ($line in 110, 154) {
        $y = [int]($Image.Height * $line / 270)
        $bars = 0, 0, 0, 0
        for ($x = 0; $x -lt $w; $x += 3) {
            $p = $Image.GetPixel($x, $y)
            if ($p.R -le 180 -or $p.G -le 180 -or $p.B -le 180) { continue }
            if ($x -lt $w/3) { $bars[0] = 1 }
            elseif ($x -lt $w/2) { $bars[1] = 1 }
            elseif ($x -lt $w*2/3) { $bars[2] = 1 }
            else { $bars[3] = 1 }
        }
        $bars -join ''
    }
    $middle = 0
    for ($y = [int]($Image.Height * 0.44); $y -lt $Image.Height * 0.54; $y += 3) {
        $p = $Image.GetPixel([int]($w*2/3), $y)
        if ($p.R -gt 180 -and $p.G -gt 180 -and $p.B -gt 180) { $middle = 1; break }
    }
    switch (($rows + $middle) -join ' ') {
        '1111 1111 0' { return 0 }
        '1110 1101 1' { return 5 }
        '0111 0111 0' { return 10 }
        '0110 0101 1' { return 15 }
        default { return -1 }
    }
}

# The fixture has a white counter and no yellow or cyan in the top strip.
# Sample only the player on the hosted runner, in memory.
function Get-PictureSamples([switch]$Split) {
    $bounds = $window.Current.BoundingRectangle
    $open = (Find-NamedElement $window '開く').Current.BoundingRectangle
    $top = $open.Bottom
    $bottom = (Find-NamedElement $window '再生位置').Current.BoundingRectangle.Top
    $width = [int]($bounds.Width / 3)
    $height = [int]($bottom - $top)
    $left = [int]($bounds.X + $width)
    if ($Split) {
        # Center on the right pane only. The two header controls are inset
        # equally, and the 16:9 movie may have bars on either axis.
        $right = (Find-NamedElement $window 'メニュー').Current.BoundingRectangle.Right
        $picture = [Math]::Min($right - $open.Left + 24, $height * 16 / 9)
        $width = [int]($picture / 3)
        $height = [int]($picture * 9 / 16)
        $left = [int](($open.Left + $right - $width) / 2)
        $top = ($top + $bottom - $height) / 2
    }
    $image = [Drawing.Bitmap]::new($width, $height)
    $graphics = [Drawing.Graphics]::FromImage($image)
    try {
        $graphics.CopyFromScreen($left, [int]$top, 0, 0, $image.Size)
        $yellow = $cyan = $white = 0
        $yellowPoint = $cyanPoint = $null
        for ($y = 0; $y -lt $height * 2/3; $y += 3) {
            for ($x = 0; $x -lt $width; $x += 3) {
                $p = $image.GetPixel($x, $y)
                if ($y -lt $height/4 -and $p.R -gt 190 -and $p.G -gt 190 -and $p.B -lt 65) {
                    if (!$yellow) { $yellowPoint = [Drawing.Point]::new($left + $x, [int]$top + $y) }
                    $yellow++
                }
                if ($y -lt $height/4 -and $p.B -gt 190 -and $p.G -gt 190 -and $p.R -lt 65) {
                    if (!$cyan) { $cyanPoint = [Drawing.Point]::new($left + $x, [int]$top + $y) }
                    $cyan++
                }
                if ($y -gt $height/3 -and $p.R -gt 180 -and $p.G -gt 180 -and $p.B -gt 180) { $white++ }
            }
        }
        return [pscustomobject]@{ White=$white; Yellow=$yellow; Cyan=$cyan; Counter=(Read-SeekCounter $image)
            YellowPoint=$yellowPoint; CyanPoint=$cyanPoint }
    } finally {
        $graphics.Dispose()
        $image.Dispose()
    }
}

function Test-PausedPicture([bool]$Demo) {
    $picture = Get-PictureSamples
    Write-Output "Paused picture (demo=$Demo): white counter samples=$($picture.White), yellow cue samples=$($picture.Yellow)"
    if ($picture.White -lt 30 -or ($Demo -and $picture.Yellow -lt 5) -or (!$Demo -and $picture.Yellow -ne 0)) {
        throw 'Unexpected counter or demo overlay'
    }
}

function Test-SeekPicture([double]$Target, [string]$Cue, [switch]$Playing, [switch]$Split) {
    $position = Get-PlayerRange '再生位置'
    $state = if ($Playing) { '再生中' } else { '一時停止' }
    # The slider can report the requested position before Present. Wait for
    # the matching picture too, without sending another seek or redraw.
    $picture = Wait-ForControl {
        if (!$app.MainWindowTitle.Contains($state)) { return }
        $at = $position.Current.Value
        if ($Playing) {
            if ($at -lt $Target + 0.2) { return }
            $end = if ($Target -eq 5) { 7 } else { 3 }
            if ($at -ge $end) { throw "Missed the $Cue cue after resume" }
        } elseif ([Math]::Abs($at - $Target) -gt 0.02) { return }
        $p = Get-PictureSamples -Split:$Split
        if ($p.White -lt 30 -or (!$Playing -and $p.Counter -ne $Target)) { return }
        switch ($Cue) {
            'yellow' { if ($p.Yellow -lt 5 -or $p.Cyan -ne 0) { return } }
            'cyan'   { if ($p.Cyan -lt 5 -or $p.Yellow -ne 0) { return } }
            'hidden' { if ($p.Yellow -ne 0 -or $p.Cyan -ne 0) { return } }
            default  { throw "Unexpected cue $Cue" }
        }
        $p
    } "$state $Cue at ${Target}s" 6
    Write-Output ("Demo seek ($mode, {0}) {1:F3}s {2}: counter={3:D2}, white={4}, yellow={5}, cyan={6}" -f
        $state, $position.Current.Value, $Cue, $picture.Counter, $picture.White, $picture.Yellow, $picture.Cyan)
}

function Pause-AtStart([switch]$Exact) {
    Invoke-PlayerButton '一時停止'
    Wait-ForControl { if ($app.MainWindowTitle.Contains('一時停止')) { $true } } 'pause' | Out-Null
    $position = Get-PlayerRange '再生位置'
    # MyGo's UIA SetValue moves one keyboard step towards the target.
    Wait-ForControl {
        if ($position.Current.Value -eq 0 -or (!$Exact -and $position.Current.Value -lt 0.05)) { return $true }
        $position.SetValue(0)
    } 'rewind' | Out-Null
    return $position
}

function Pause-Sample([switch]$CheckSeek) {
    $position = Pause-AtStart -Exact:$CheckSeek
    if ($CheckSeek) {
        Test-SeekPicture 0 'yellow'
        $position.SetValue(5)
        Test-SeekPicture 5 'cyan'
        Switch-Danmaku 'Off'
        Test-SeekPicture 5 'hidden'
        $position.SetValue(10)
        Test-SeekPicture 10 'hidden'
        Switch-Danmaku 'On'
        Test-SeekPicture 10 'yellow'
        $position.SetValue(5)
        Test-SeekPicture 5 'cyan'
        $position.SetValue(0)
        Test-SeekPicture 0 'yellow'
    }
    Invoke-PlayerButton '再生'
    if ($CheckSeek) { Test-SeekPicture 0 'yellow' -Playing }
    Wait-ForControl { if ($position.Current.Value -gt 1) { $true } } 'first second' | Out-Null
    Invoke-PlayerButton '一時停止'
    Wait-ForControl { if ($app.MainWindowTitle.Contains('一時停止')) { $true } } 'pause on counter' | Out-Null
    if ($position.Current.Value -ge 3) { throw 'Missed the first demo cue' }
}

function Test-RestoredDanmaku {
    $position = Get-PlayerRange '再生位置'
    # Fail on a visible startup cue, even if a later frame hides it.
    $first = Wait-ForControl {
        $p = Get-PictureSamples
        if ($p.Yellow -or $p.Cyan) { throw 'Overlay visible on restart' }
        if ($p.White -ge 30 -and $position.Current.Value -gt 0) { return $p }
    } 'first playing picture'
    if ($position.Current.Value -ge 3) { throw 'Missed the first demo cue on restart' }
    Write-Output "Restarted hidden at $($position.Current.Value)s, counter samples=$($first.White), yellow=$($first.Yellow), cyan=$($first.Cyan)"

    $position = Pause-AtStart -Exact
    Test-SeekPicture 0 'hidden'
    $position.SetValue(5)
    Test-SeekPicture 5 'hidden'
    Switch-Danmaku 'On'
    Test-SeekPicture 5 'cyan'
    Switch-Danmaku 'Off'
    Test-SeekPicture 5 'hidden'
    $position.SetValue(0)
    Test-SeekPicture 0 'hidden'
    Invoke-PlayerButton '再生'
    Test-SeekPicture 0 'hidden' -Playing
    # Let the yellow cue expire without seeking. Turn on mid-scroll and
    # compare the advancing media clock with the elapsed time over the toggle.
    $before = Wait-ForControl { if ($position.Current.Value -ge 4.6) { $position.Current.Value } } 'hidden playback'
    $timer = [Diagnostics.Stopwatch]::StartNew()
    Switch-Danmaku 'On'
    Test-SeekPicture 5 'cyan' -Playing
    $after = $position.Current.Value
    $elapsed = $timer.Elapsed.TotalSeconds
    if ($after -le $before -or [math]::Abs($after - $before - $elapsed) -gt 0.3) {
        throw "Playback discontinuity over toggle: $before to $after in $elapsed seconds"
    }
    Write-Output ('Playing toggle {0:F3}s -> {1:F3}s in {2:F3}s' -f $before, $after, $elapsed)
}

function Test-RejectedSwitch([string]$Path, [string]$Reason, [switch]$Picker, [switch]$Paused) {
    $app.Refresh()
    $title = $app.MainWindowTitle
    $position = Get-PlayerRange '再生位置'
    $before = $position.Current.Value
    $volume = (Get-PlayerRange '音量').Current.Value
    $mute = if (Find-NamedElement $window '消音解除') { '消音解除' } else { '消音' }
    $rate = (Find-NamedElement $window '再生速度').GetCurrentPattern([Windows.Automation.ValuePattern]::Pattern)
    $label = $rate.Current.Value
    if ($Picker) { Select-LocalSample '開く' $Path } else { Send-LocalDrop $Path }
    Wait-ForControl { Find-NamedElement $window $Reason } $Reason | Out-Null
    if ($Paused) {
        Start-Sleep -Milliseconds 250
        if (!$title.Contains('一時停止') -or $position.Current.Value -ne $before) { throw 'Paused position changed' }
    } else {
        Wait-ForControl { if ($position.Current.Value -gt $before + 0.2) { $true } } 'continuing demo' | Out-Null
    }
    $app.Refresh()
    if ($app.MainWindowTitle -ne $title -or !(Find-NamedElement $window '同期デモ（合成コメント・通信なし）') -or
        !(Find-NamedElement $window $mute) -or (Get-PlayerRange '音量').Current.Value -ne $volume -or $rate.Current.Value -ne $label) {
        throw 'Changed the active demo, rate or audio controls on rejection'
    }
    Write-Output ("Rejected {0} ({1}, picker={2}, paused={3}) {4:F3}s -> {5:F3}s, {6}, {7}%, {8}: {9}" -f
        [IO.Path]::GetFileName($Path), $mode, [bool]$Picker, [bool]$Paused, $before, $position.Current.Value, $label, $volume, $mute, $Reason)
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
$badHeader = Join-Path $folder '破損.mp4'
[IO.File]::WriteAllText($badHeader, 'not an MP4')
$badFrames = Join-Path $folder '映像データ破損.mp4'
$bytes = [IO.File]::ReadAllBytes($clip)
$mdat = [Text.Encoding]::ASCII.GetString($bytes).IndexOf('mdat', [StringComparison]::Ordinal)
if ($mdat -lt 0) { throw 'Missing media data' }
[Array]::Clear($bytes, $mdat + 4, $bytes.Length - $mdat - 4)
[IO.File]::WriteAllBytes($badFrames, $bytes)
$unsupported = Join-Path $folder '非対応.webm'
Copy-Item $clip $unsupported
$locked = Join-Path $folder '使用中.mp4'
Copy-Item $clip $locked
$headerError = '動画を再生できません。ファイルの破損や対応形式を確認してください。'
$frameError = '動画の最初のフレームを読み取れません'
$formatError = 'ローカルの MP4・M4V・MOV ファイルを選んでください'
$readError = '動画ファイルを読み取れません'
$mediaErrors = @($headerError, $frameError, $formatError, $readError, '動画の準備がタイムアウトしました。別の動画を開いてください。')
if ($PrepareOnly) { return } # rate-smoke.ps1 reuses this EXE, the fixtures and UI helpers.
$profileDir = Join-Path $folder 'profile'
$panelClip = Join-Path $folder 'sync.mp4'

# The restored session needs the demo profile. The file panel and list
# playback need the audio endpoint decision made by the bundled session.
$modes = @()
if ($Suite -in 'All', 'Playback') { $modes += 'picker', 'local', 'demo', 'restored' }
if ($Suite -in 'All', 'Files') { $modes += 'bundled' }
foreach ($mode in $modes) {
    # Reopen only the demo's isolated profile after the previous EXE exits.
    $profileName = if ($mode -eq 'restored') { 'demo' } else { $mode }
    $env:APPDATA = $env:LOCALAPPDATA = Join-Path $profileDir $profileName
    New-Item -ItemType Directory -Path $env:APPDATA -Force | Out-Null
    $start = @{FilePath=$exe; PassThru=$true; WorkingDirectory=$folder}
    if ($mode -eq 'local') { $start.ArgumentList = ('"{0}"' -f $clip) }
    if ($mode -in @('demo', 'restored')) { $start.ArgumentList = ('--demo "{0}"' -f $clip) }
    $app = Start-Process @start
    $watch = [TrialPicker]::Watch($app)
    try {
        $handle = Wait-ForControl { if ($app.MainWindowHandle -ne 0) { $app.MainWindowHandle } } 'main window'
        $window = [Windows.Automation.AutomationElement]::FromHandle($handle)
        if ($mode -eq 'picker') { Select-LocalSample '動画を開く' $clip }
        if ($mode -eq 'bundled') { Invoke-PlayerMenuItem '同期デモ' }
        if ($mode -eq 'restored') { Test-DanmakuState 'Off' }
        $state = Wait-ForControl {
            if ($app.MainWindowTitle.Contains('再生中')) { return 'playing' }
            if ($app.MainWindowTitle.Contains('再生エラー')) { return 'failed' }
        } 'presented first frame'
        if ($state -eq 'failed') {
            if ($mode -ne 'bundled') { throw "Playback failed in $mode" }
            Wait-ForControl { Find-NamedElement $window '音声出力先がありません。Windows の音声設定を確認してください（0xC00D36FA）' } 'specific audio endpoint error' | Out-Null
            Write-Warning 'No audio endpoint on the runner. Skipping only the bundled AV playback case.'
            $panelClip = $clip
        } else {
            if ($mode -eq 'local' -or $mode -eq 'picker') {
                if (!$app.MainWindowTitle.Contains('動作確認 #01.mp4')) { throw 'Different file selected' }
                Wait-ForControl { Find-NamedElement $window 'ID なし・ローカル再生' } 'local playback' | Out-Null
            } else {
                Wait-ForControl { Find-NamedElement $window '同期デモ（合成コメント・通信なし）' } 'offline cues' | Out-Null
            }
            if ($mode -eq 'restored') { Test-RestoredDanmaku }
            if ($mode -eq 'demo') {
                Test-DanmakuState 'On'
                Test-RejectedSwitch $badHeader $headerError -Picker
                Test-RejectedSwitch $unsupported $formatError
                Pause-Sample -CheckSeek
                $volume = Get-PlayerRange '音量'
                Wait-ForControl {
                    if ($volume.Current.Value -eq 37) { return $true }
                    $volume.SetValue(37)
                } 'custom volume' | Out-Null
                Invoke-PlayerButton '消音'
                Wait-ForControl { Find-NamedElement $window '消音解除' } 'muted demo' | Out-Null
                Test-PausedPicture $true
                $lock = [IO.File]::Open($locked, 'Open', 'Read', 'None')
                try { Test-RejectedSwitch $locked $readError -Paused } finally { $lock.Dispose() }
                Test-RejectedSwitch $badFrames $frameError -Paused
                Test-PausedPicture $true
                Switch-Danmaku 'Off'
                Test-RejectedSwitch $unsupported $formatError -Paused
                Test-DanmakuState 'Off'
                Test-PausedPicture $false
                Select-LocalSample '開く' $replacement
                Wait-ForSwitch $replacement
                Test-DanmakuState 'Off'
                Test-PlaybackSpeed 'Default after picker' 1
                Pause-Sample
                Wait-ForControl { Find-NamedElement $window '消音解除' } 'muted replacement' | Out-Null
                if ((Get-PlayerRange '音量').Current.Value -ne 37) { throw 'Lost volume on switch' }
                Test-PausedPicture $false
                Switch-Danmaku 'On'
                Test-PausedPicture $false
                Switch-Danmaku 'Off'
                Send-LocalDrop $badFrames
                Send-LocalDrop $third
                Wait-ForSwitch $third
                Test-DanmakuState 'Off'
                Test-PlaybackSpeed 'Last of consecutive drops' 1
                Wait-ForSwitch $third
            }
            if ($mode -eq 'local') { Test-PlaybackSpeed 'New process' 1 }
            if ($mode -eq 'bundled') {
                Pause-Sample -CheckSeek
                Invoke-PlayerButton '再生'
            }
            if ($mode -in @('picker', 'bundled')) {
                Select-Speed '2×'
                if ($mode -eq 'bundled') {
                    Test-RejectedSwitch $badHeader $headerError
                    Test-RejectedSwitch $badFrames $frameError
                    Test-PlaybackSpeed 'A after rejected drops' 2
                }
                Resume-Player
                Test-PlaybackSpeed 'A after resume' 2
                if ($mode -eq 'picker') {
                    Select-LocalSample '開く' $replacement
                    Wait-ForSwitch $replacement
                } else {
                    Invoke-PlayerButton '消音'
                    Wait-ForControl { Find-NamedElement $window '消音解除' } 'muted A' | Out-Null
                    Send-LocalDrop $avReplacement
                    Wait-ForSwitch $avReplacement
                }
                Test-PlaybackSpeed 'B after switch' 2
                if ($mode -eq 'bundled') {
                    if ((Get-PlayerRange '音量').Current.Value -ne 50) { throw 'Lost AV volume' }
                    Invoke-PlayerButton '消音解除'
                    Wait-ForControl { Find-NamedElement $window '消音' } 'unmuted B' | Out-Null
                    Write-Output 'AV replacement kept volume at 50% and advanced while muted. Unmute control succeeded.'
                }
                Resume-Player
                Test-PlaybackSpeed 'B after resume' 2
                Select-Speed '1.5×'
                Test-PlaybackSpeed 'B after manual change' 1.5
                # B is silent via the picker and has audio in the bundled case.
                Select-Speed '1×'
                Test-PlaybackSpeed 'B back to normal while playing' 1
                Resume-Player
                Test-PlaybackSpeed 'B back to normal after resume' 1
                Select-Speed '1.5×'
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
        if ($mode -in @('demo', 'restored')) {
            $saved = [IO.File]::ReadAllText("$env:APPDATA/NiconeonMyGo/settings.json") | ConvertFrom-Json
            if ($saved.version -ne 1 -or $saved.volumePercent -ne 50 -or $saved.playbackRatePercent -ne 100 -or
                [bool]$saved.danmakuHidden -ne ($mode -eq 'demo')) {
                throw "Unexpected preferences after $mode"
            }
        }
    } finally {
        $watch.Dispose()
        if (!$app.HasExited) { $app.Kill(); $app.WaitForExit(10000) | Out-Null }
        $app.Dispose()
    }
}
if (Test-Path "$profileDir/*/NiconicoDesktopMyGo") { throw 'Unexpected legacy profile' }

# Both suites use the menu, panel and folder helpers. With no -Suite
# argument run the original sequence on a single desktop.
. "$PSScriptRoot/menu-smoke.ps1"
. "$PSScriptRoot/file-panel-smoke.ps1"
. "$PSScriptRoot/folder-smoke.ps1"
if ($Suite -in 'All', 'Playback') {
    if (Test-Path "$profileDir/local/NiconeonMyGo/settings.json") { throw 'Unrequested save in local playback' }
    Test-PackagedMenu
}
if ($Suite -in 'All', 'Files') { Test-PackagedFilePanel }
if ($Suite -in 'All', 'Playback') {
    Test-AutomaticDisplay $false
    Test-AutomaticDisplay $true
    Test-PackagedFolders
}
if ($Suite -in 'All', 'Files') { . "$PSScriptRoot/file-playback-smoke.ps1" }
if ($Suite -in 'All', 'Playback') {
    . "$PSScriptRoot/panel-restore-smoke.ps1"
    . "$PSScriptRoot/font-size-smoke.ps1"
}
