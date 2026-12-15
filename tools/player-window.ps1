# Used by the packaged tests after smoke.ps1's hosted-runner guard.
# Enumerate top-level HWNDs rather than accepting an in-player UIA panel.
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class TrialPlayerWindow {
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    static extern IntPtr FindWindowExW(IntPtr parent, IntPtr after, string className, string title);
    [DllImport("user32.dll")]
    static extern uint GetWindowThreadProcessId(IntPtr hwnd, out uint processId);
    [DllImport("user32.dll")]
    static extern IntPtr GetWindow(IntPtr hwnd, uint cmd);
    [DllImport("user32.dll")]
    public static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")]
    public static extern bool IsIconic(IntPtr hwnd);
    [DllImport("user32.dll")]
    static extern bool PostMessageW(IntPtr hwnd, uint msg, IntPtr wParam, IntPtr lParam);

    public static IntPtr Find(uint pid, IntPtr player, string name) {
        const uint GW_OWNER = 4;
        IntPtr hwnd = IntPtr.Zero, found = IntPtr.Zero;
        while ((hwnd = FindWindowExW(IntPtr.Zero, hwnd, null, name + " | NiconeonMyGo")) != IntPtr.Zero) {
            if (GetWindowThreadProcessId(hwnd, out uint process) == 0 || process != pid) continue;
            if (hwnd == player || GetWindow(hwnd, GW_OWNER) != player || found != IntPtr.Zero)
                throw new InvalidOperationException("Expected a single " + name + " window owned by this player");
            found = hwnd;
        }
        return found;
    }

    public static void Command(uint pid, IntPtr player, string name, bool minimize) {
        const uint WM_SYSCOMMAND = 0x112, SC_MINIMIZE = 0xF020, SC_CLOSE = 0xF060;
        IntPtr hwnd = Find(pid, player, name);
        if (hwnd == IntPtr.Zero || !PostMessageW(hwnd, WM_SYSCOMMAND,
            new IntPtr(minimize ? SC_MINIMIZE : SC_CLOSE), IntPtr.Zero))
            throw new InvalidOperationException(name + " window command failed");
    }
}
'@

function Wait-PlayerWindow([string]$Name) {
    Wait-ForControl {
        $found = [TrialPlayerWindow]::Find($app.Id, $handle, $Name)
        if ($found -ne [IntPtr]::Zero -and ![TrialPlayerWindow]::IsIconic($found) -and
            [TrialPlayerWindow]::GetForegroundWindow() -eq $found) { $found }
    } "one active, restored $Name window" 6
}

function Wait-PlayerWindowClosed([string]$Name) {
    Wait-ForControl {
        if ([TrialPlayerWindow]::Find($app.Id, $handle, $Name) -eq [IntPtr]::Zero -and
            [TrialPlayerWindow]::GetForegroundWindow() -eq $handle -and
            (Find-NamedElement $window 'メニュー').Current.HasKeyboardFocus) { $true }
    } "$Name closed and focus back on the menu button" 6 | Out-Null
}

# Scope the existing UIA and keyboard helpers to the separate window for
# just this operation. Keep the original player accessible by its own HWND.
function Use-PlayerWindow([string]$Name, [scriptblock]$Exercise, [switch]$Dismissed) {
    $ownerHandle = $handle
    $ownerWindow = $window
    $handle = Wait-PlayerWindow $Name
    $window = [Windows.Automation.AutomationElement]::FromHandle($handle)
    Wait-ForControl { Find-NamedElement $window '閉じる' } "$Name controls" | Out-Null
    & $Exercise
    if (!$Dismissed) { Invoke-PlayerButton '閉じる' }
    $handle = $ownerHandle
    $window = $ownerWindow
    Wait-PlayerWindowClosed $Name
}

function Use-SettingsWindow([scriptblock]$Exercise, [switch]$Dismissed) {
    Use-PlayerWindow '設定' $Exercise -Dismissed:$Dismissed
}

function Use-CommentWindow([scriptblock]$Exercise) {
    Invoke-PlayerMenuItem 'コメント一覧・NGユーザー'
    Use-PlayerWindow 'コメント一覧' $Exercise
}
