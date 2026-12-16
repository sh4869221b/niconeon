# Only use the disposable hosted desktop. All input is for the process we
# started.
if (!$IsWindows -or $env:GITHUB_ACTIONS -ne 'true' -or $env:RUNNER_ENVIRONMENT -ne 'github-hosted' -or !$env:RUNNER_TEMP) {
    throw 'Require a disposable GitHub-hosted Windows desktop'
}
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;

public static class InputDesktop {
    [DllImport("user32.dll")] static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll")] static extern bool SetWindowPos(IntPtr hwnd, IntPtr after, int x, int y, int w, int h, uint flags);
    [DllImport("user32.dll")] static extern bool PostMessageW(IntPtr hwnd, uint msg, IntPtr wp, IntPtr lp);
    [DllImport("user32.dll")] static extern bool SetForegroundWindow(IntPtr hwnd);
    [DllImport("user32.dll")] static extern uint SendInput(uint count, Input[] events, int size);
    [DllImport("user32.dll")] static extern uint MapVirtualKeyW(uint key, uint map);
    [StructLayout(LayoutKind.Explicit, Size=40)]
    struct Input {
        [FieldOffset(0)] public uint type;
        [FieldOffset(8)] public ushort key;
        [FieldOffset(10)] public ushort scan;
        [FieldOffset(12)] public uint keyFlags;
        [FieldOffset(20)] public uint mouseFlags;
    }

    static uint ThreadOf(IntPtr hwnd, uint pid) {
        uint thread = GetWindowThreadProcessId(hwnd, out uint owner);
        if (thread == 0 || pid != owner) throw new InvalidOperationException("Unexpected window owner");
        return thread;
    }

    public static uint ForegroundPid() {
        GetWindowThreadProcessId(GetForegroundWindow(), out uint owner);
        return owner;
    }

    public static void RequestClose(IntPtr hwnd, uint pid) {
        ThreadOf(hwnd, pid);
        if (GetForegroundWindow() != hwnd || !PostMessageW(hwnd, 0x10, IntPtr.Zero, IntPtr.Zero))
            throw new InvalidOperationException("Could not request welcome window closure");
    }

    public static void Raise(IntPtr hwnd, uint pid, bool inFront) {
        ThreadOf(hwnd, pid);
        if (!SetWindowPos(hwnd, new IntPtr(inFront ? -1 : -2), 0, 0, 0, 0, 3))
            throw new InvalidOperationException("Could not raise test window");
        SetForegroundWindow(hwnd);
    }

    static Input Key(ushort key, bool up) =>
        new Input { type=1, key=key, scan=(ushort)MapVirtualKeyW(key,0), keyFlags=(up ? 2u : 0u) | (key == 91 || (key >= 33 && key <= 40) ? 1u : 0u) };

    public static void Press(IntPtr hwnd, uint pid, ushort key, ushort modifier) {
        ThreadOf(hwnd, pid);
        if (GetForegroundWindow() != hwnd) throw new InvalidOperationException("Player not foreground");
        Input[] events = modifier == 0 ? new[] { Key(key,false), Key(key,true) }
            : new[] { Key(modifier,false), Key(key,false), Key(key,true), Key(modifier,true) };
        int size = Marshal.SizeOf<Input>();
        uint sent = SendInput((uint)events.Length, events, size);
        if (sent != events.Length) {
            if (sent != 0) {
                SendInput(1, new[] { Key(key,true) }, size);
                if (modifier != 0) SendInput(1, new[] { Key(modifier,true) }, size);
            }
            throw new InvalidOperationException("Incomplete key sequence");
        }
    }

}
'@
