. ./tools/player-display.ps1
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class View29 {
    [DllImport("user32.dll")] public static extern bool IsWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool IsIconic(IntPtr h);
    [DllImport("user32.dll")] static extern bool ShowWindowAsync(IntPtr h, int cmd);
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll")] static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] static extern bool SetWindowPos(IntPtr h, IntPtr z, int x, int y, int w, int t, uint flags);
    public static void Raise(IntPtr h, int process) {
        uint pid;
        if (GetWindowThreadProcessId(h, out pid)==0 || process != pid || !SetWindowPos(h, new IntPtr(-1),0,0,0,0,3))
            throw new InvalidOperationException("Cannot raise player window");
        SetForegroundWindow(h);
    }
    [DllImport("user32.dll")] static extern bool PostMessageW(IntPtr h, uint msg, IntPtr wParam, IntPtr lParam);
    [DllImport("user32.dll")] static extern IntPtr GetForegroundWindow();
    public static void DismissWelcome(IntPtr h, int process) {
        uint pid;
        if (GetWindowThreadProcessId(h, out pid)==0 || process != pid || GetForegroundWindow()!=h ||
            !PostMessageW(h,0x10,IntPtr.Zero,IntPtr.Zero))
            throw new InvalidOperationException("Cannot dismiss hosted welcome window");
    }
    public static void SetState(IntPtr h, int process, int cmd) {
        uint pid;
        if (GetWindowThreadProcessId(h, out pid)==0 || process != pid || !ShowWindowAsync(h, cmd))
            throw new InvalidOperationException("Cannot change player window state");
    }
}
'@
function Show-Player29 {
    # The hosted ARM shell can cover the initial player. Only touch our own
    # window, before the file dialog, and re-check the focus before sampling.
    $active = [Windows.Automation.AutomationElement]::FromHandle([TrialPlayerWindow]::GetForegroundWindow())
    Write-Host "Foreground process $((Get-Process -Id $active.Current.ProcessId -ErrorAction SilentlyContinue).ProcessName), class $($active.Current.ClassName), player $($window.Current.BoundingRectangle)"
    [View29]::Raise($handle,$app.Id)
    Start-Sleep -Milliseconds 550
    if ([TrialPlayerWindow]::GetForegroundWindow() -ne $handle) {
        $b = $window.Current.BoundingRectangle
        $y = $b.Top + 54
        foreach ($fraction in 0.5,0.25,0.74) {
            $x = $b.Left + $b.Width*$fraction
            try { [TrialDrop]::Move($app.Id,$x,$y) } catch { continue }
            [TrialDrop]::Pointer($app.Id,$x,$y,$x,$y)
            break
        }
    }
    Wait-ForControl { if ([TrialPlayerWindow]::GetForegroundWindow() -eq $handle) { $true } } 'foreground player' 6 | Out-Null
}
$dpiContext = [PlayerDisplay]::SetThreadDpiAwarenessContext([IntPtr](-4))
$initialDisplay = [PlayerDisplay]::Current()
$resizeDisplay = $initialDisplay.Width -lt 1500 -or $initialDisplay.Height -lt 950
if ($resizeDisplay) {
    [PlayerDisplay]::Resize(1920,1080)
    Start-Sleep -Milliseconds 1100
}
Write-Host "Display $initialDisplay -> $([PlayerDisplay]::Current())"
$front = [TrialPlayerWindow]::GetForegroundWindow()
if ($front -ne [IntPtr]::Zero) {
    $element = [Windows.Automation.AutomationElement]::FromHandle($front)
    $hosting = Get-Process -Id $element.Current.ProcessId -ErrorAction SilentlyContinue
    Write-Host "Initial foreground process $($hosting.ProcessName), type $($element.Current.ClassName)"
    # Only the blank first-run overlay on a fresh hosted runner, no sign-in.
    if ($hosting.ProcessName -eq 'WWAHost' -and $element.Current.ClassName -eq 'Windows.UI.Core.CoreWindow' -and
        $element.Current.Name -eq 'Microsoft account') {
        [View29]::DismissWelcome($front,$hosting.Id)
        Start-Sleep -Milliseconds 2000
        Write-Host "Dismissed hosted welcome window, changed foreground=$([TrialPlayerWindow]::GetForegroundWindow() -ne $front)"
    }
}
function Reset-Desktop29 {
    if ($resizeDisplay) { [PlayerDisplay]::Resize($initialDisplay.Width,$initialDisplay.Height) }
    [void][PlayerDisplay]::SetThreadDpiAwarenessContext($dpiContext)
}
