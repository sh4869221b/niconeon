# Only use the disposable hosted desktop. All input is for the process we
# started or for the selected synthetic movie in a known Explorer window.
if (!$IsWindows -or $env:GITHUB_ACTIONS -ne 'true' -or $env:RUNNER_ENVIRONMENT -ne 'github-hosted' -or !$env:RUNNER_TEMP) {
    throw 'Require a disposable GitHub-hosted Windows desktop'
}
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
using System.Threading;

public static class InputDesktop {
    [DllImport("user32.dll")] static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll")] static extern bool SetWindowPos(IntPtr hwnd, IntPtr after, int x, int y, int w, int h, uint flags);
    [DllImport("user32.dll")] static extern bool PostMessageW(IntPtr hwnd, uint msg, IntPtr wp, IntPtr lp);
    [DllImport("user32.dll")] static extern bool SetForegroundWindow(IntPtr hwnd);
    [DllImport("user32.dll")] static extern IntPtr WindowFromPoint(long point);
    [DllImport("user32.dll")] static extern IntPtr GetAncestor(IntPtr h, uint flags);
    [DllImport("user32.dll")] static extern bool GetCursorPos(out long point);
    [DllImport("user32.dll")] static extern bool SetCursorPos(int x, int y);
    [DllImport("user32.dll")] static extern uint SendInput(uint count, Input[] events, int size);
    [DllImport("user32.dll")] static extern uint MapVirtualKeyW(uint key, uint map);
    [DllImport("user32.dll")] static extern IntPtr GetKeyboardLayout(uint thread);
    [DllImport("user32.dll")] static extern int GetKeyboardLayoutList(int count, [Out] IntPtr[] layouts);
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

    public static int Language(IntPtr hwnd, uint pid) =>
        (int)(GetKeyboardLayout(ThreadOf(hwnd, pid)).ToInt64() & 0xffff);

    // A shell shortcut can open another panel. Ask only the test HWND
    // to select an installed input profile, never to commit any text.
    public static void RequestLanguage(IntPtr hwnd, uint pid, int language) {
        ThreadOf(hwnd, pid);
        if (GetForegroundWindow() != hwnd) throw new InvalidOperationException("Player not foreground");
        var layouts = new IntPtr[GetKeyboardLayoutList(0, null)];
        int count = GetKeyboardLayoutList(layouts.Length, layouts);
        for (int i=0; i<count; i++) {
            if ((layouts[i].ToInt64() & 0xffff) == language &&
                PostMessageW(hwnd, 0x0050, new IntPtr(1), layouts[i])) return;
        }
        throw new InvalidOperationException($"No installed layout {language}");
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

    static void Mouse(uint flags) {
        if (SendInput(1, new[] { new Input { mouseFlags=flags } }, Marshal.SizeOf<Input>()) != 1)
            throw new InvalidOperationException("Mouse input failed");
    }

    static void MoveTo(IntPtr hwnd, uint pid, int x, int y) {
        ThreadOf(hwnd, pid);
        if (!SetCursorPos(x,y)) throw new InvalidOperationException("Pointer move failed");
        Thread.Sleep(100);
        if (!GetCursorPos(out long p) || GetAncestor(WindowFromPoint(p),2) != hwnd)
            throw new InvalidOperationException($"Unexpected window at {x},{y}");
    }

    // No synthetic OLE object. Explorer must start the drag itself.
    public static void Drag(IntPtr source, uint sourcePid, int x, int y,
        IntPtr target, uint appId, int destX, int destY) {
        MoveTo(target, appId, destX, destY);
        MoveTo(source, sourcePid, x, y);
        Mouse(2);
        try {
            Thread.Sleep(150);
            MoveTo(source, sourcePid, x+14, y);
            for (int i=1; i<10; i++) {
                if (!SetCursorPos(x+(destX-x)*i/10, y+(destY-y)*i/10))
                    throw new InvalidOperationException("Drag move failed");
                Thread.Sleep(35);
            }
            MoveTo(target, appId, destX, destY);
            Thread.Sleep(250);
        } finally { Mouse(4); }
    }
}
'@
