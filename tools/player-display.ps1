# Only for the disposable single-display Windows VM. Keep the player EXE
# unchanged and measure its actual per-monitor DPI, not a scaled bitmap.
if (!$IsWindows -or $env:GITHUB_ACTIONS -ne 'true' -or $env:RUNNER_ENVIRONMENT -ne 'github-hosted' -or !$env:RUNNER_TEMP) {
    throw 'Use the isolated GitHub-hosted Windows workflow.'
}

Add-Type -TypeDefinition @'
using System;
using System.ComponentModel;
using System.Runtime.InteropServices;

public static class PlayerDisplay {
    [DllImport("user32.dll")]
    public static extern IntPtr SetThreadDpiAwarenessContext(IntPtr context);
    [DllImport("user32.dll")]
    public static extern uint GetDpiForWindow(IntPtr hwnd);
    [DllImport("user32.dll")]
    public static extern int GetSystemMetrics(int index);
    [DllImport("user32.dll")]
    static extern bool EnumDisplaySettingsW(string name, int index, ref Mode mode);
    [DllImport("user32.dll")]
    static extern int ChangeDisplaySettingsW(ref Mode mode, uint flags);
    [DllImport("user32.dll")]
    static extern int GetDisplayConfigBufferSizes(uint flags, out uint paths, out uint modes);
    [DllImport("user32.dll")]
    static extern int QueryDisplayConfig(uint flags, ref uint paths, [Out] byte[] pathInfo,
        ref uint modes, [Out] byte[] modeInfo, IntPtr topology);
    [DllImport("user32.dll")]
    static extern int DisplayConfigGetDeviceInfo([In,Out] int[] packet);
    [DllImport("user32.dll")]
    static extern int DisplayConfigSetDeviceInfo(int[] packet);
    [DllImport("user32.dll")]
    static extern bool GetClientRect(IntPtr hwnd, out Rect rect);
    [DllImport("user32.dll")]
    static extern bool ClientToScreen(IntPtr hwnd, ref long point);
    [DllImport("user32.dll")]
    static extern IntPtr WindowFromPoint(long point);
    [DllImport("user32.dll")]
    static extern uint GetWindowThreadProcessId(IntPtr hwnd, out uint pid);
    public struct Rect { public int X, Y, Width, Height; }

    // Capture just the client. Check the bounds and the owning process
    // at the corners, edges and center of the synthetic player.
    public static Rect Client(IntPtr hwnd, uint appId) {
        long point = 0;
        if (!GetClientRect(hwnd, out Rect r) || !ClientToScreen(hwnd, ref point))
            throw new InvalidOperationException("Cannot locate client");
        r.X = (int)point;
        r.Y = (int)(point >> 32);
        if (r.X < 0 || r.Y < 0 || r.X + r.Width > GetSystemMetrics(0) || r.Y + r.Height > GetSystemMetrics(1))
            throw new InvalidOperationException("Player extends beyond display");
        foreach (int x in new[] { r.X + 2, r.X + r.Width / 2, r.X + r.Width - 3 })
            foreach (int y in new[] { r.Y + 2, r.Y + r.Height / 2, r.Y + r.Height - 3 })
                if (GetWindowThreadProcessId(WindowFromPoint(((long)y << 32) | (uint)x), out uint pid) == 0 || pid != appId)
                    throw new InvalidOperationException($"Unexpected capture target at {x},{y}");
        return r;
    }

    [StructLayout(LayoutKind.Explicit, Size = 220)] // DEVMODEW
    public struct Mode {
        [FieldOffset(68)] public ushort Size;
        [FieldOffset(72)] public uint Fields;
        [FieldOffset(172)] public int Width;
        [FieldOffset(176)] public int Height;
        public override string ToString() => $"{Width}x{Height}";
    }

    public static Mode Current() {
        var mode = new Mode { Size = 220 };
        if (!EnumDisplaySettingsW(null, -1, ref mode)) throw new InvalidOperationException("No display mode");
        return mode;
    }

    // A 1024x768 desktop may only offer 100%. Choose a temporary mode
    // with enough room for the same window at 150%. Do not save the mode.
    public static void Resize(int width, int height) {
        var mode = new Mode { Size = 220, Fields = 0x180000, Width = width, Height = height };
        int result = ChangeDisplaySettingsW(ref mode, 0);
        if (result != 0) throw new InvalidOperationException($"Display mode {mode}: {result}");
    }

    static void Check(int result) {
        if (result != 0) throw new Win32Exception(result);
    }

    // Windows' display settings use relative scale steps for the source.
    // The -3 / -4 packets are not public SDK contracts. Check the range
    // first, then require the actual DPI on the packaged player's HWND.
    static int[] ScaleRange() {
        const uint active = 2;
        Check(GetDisplayConfigBufferSizes(active, out uint paths, out uint modes));
        var path = new byte[72 * paths]; // DISPLAYCONFIG_PATH_INFO
        Check(QueryDisplayConfig(active, ref paths, path, ref modes, new byte[64 * modes], IntPtr.Zero));
        if (paths != 1) throw new InvalidOperationException($"Expected one active path, got {paths}");
        // Header, source adapter LUID (low, high), source ID, min/current/max.
        int[] info = { -3, 32, BitConverter.ToInt32(path, 0), BitConverter.ToInt32(path, 4),
            BitConverter.ToInt32(path, 8), 0, 0, 0 };
        Check(DisplayConfigGetDeviceInfo(info));
        return info;
    }

    public static int Scale() => ScaleRange()[6];

    public static void SetScale(int step) {
        var info = ScaleRange();
        Console.WriteLine($"Single display {Current()}, range {info[5]}..{info[7]}, scale {info[6]} -> {step}");
        if (step < info[5] || step > info[7]) throw new InvalidOperationException("Unavailable scale");
        if (step != info[6]) Check(DisplayConfigSetDeviceInfo(new[] { -4, 24, info[2], info[3], info[4], step }));
    }
}
'@

function Test-DisplayScales([scriptblock]$Test) {
    if ([PlayerDisplay]::GetSystemMetrics(80) -ne 1) { throw 'Need one display' }
    $previous = [PlayerDisplay]::SetThreadDpiAwarenessContext([IntPtr](-4))
    if ($previous -eq [IntPtr]::Zero) { throw 'Need a DPI-aware desktop' }
    try {
        $mode = [PlayerDisplay]::Current()
        Write-Host "Original display $mode"
        $resize = $mode.Width -lt 1500 -or $mode.Height -lt 950
        if ($resize) {
            [PlayerDisplay]::Resize(1920, 1080)
            Start-Sleep -Milliseconds 700
        }
        try {
            $original = [PlayerDisplay]::Scale()
            try {
                foreach ($dpi in 96,144) {
                    [PlayerDisplay]::SetScale($original + ($dpi - 96) / 24)
                    Start-Sleep -Milliseconds 700
                    & $Test $dpi
                }
            } finally { [PlayerDisplay]::SetScale($original) }
        } finally {
            if ($resize) { [PlayerDisplay]::Resize($mode.Width, $mode.Height) }
        }
    } finally { [void][PlayerDisplay]::SetThreadDpiAwarenessContext($previous) }
}
