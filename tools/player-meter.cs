// Read only the test player's output peak. Never open an input or save audio.
using System;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Threading;

public static class PlayerMeter
{
    [ComImport, Guid("BCDE0395-E52F-467C-8E3D-C4579291692E")]
    class MMDeviceEnumerator {}
    [ComImport, InterfaceType(ComInterfaceType.InterfaceIsIUnknown), Guid("A95664D2-9614-4F35-A746-DE8DB63617E6")]
    interface IMMDeviceEnumerator {
        void EnumAudioEndpoints();
        void GetDefaultAudioEndpoint(int flow, int role, out IMMDevice device);
    }
    [ComImport, InterfaceType(ComInterfaceType.InterfaceIsIUnknown), Guid("D666063F-1587-4E43-81F1-B948E807363F")]
    interface IMMDevice {
        void Activate(ref Guid iid, int context, IntPtr activation, [MarshalAs(UnmanagedType.IUnknown)] out object result);
    }
    [ComImport, InterfaceType(ComInterfaceType.InterfaceIsIUnknown), Guid("77AA99A0-1BD6-484F-8BC7-2C654C9A9B6F")]
    interface IAudioSessionManager2 {
        void GetAudioSessionControl();
        void GetSimpleAudioVolume();
        void GetSessionEnumerator(out IAudioSessionEnumerator sessions);
    }
    [ComImport, InterfaceType(ComInterfaceType.InterfaceIsIUnknown), Guid("E2F5BB11-0570-40CA-ACDD-3AA01277DEE8")]
    interface IAudioSessionEnumerator {
        void GetCount(out int count);
        void GetSession(int index, [MarshalAs(UnmanagedType.IUnknown)] out object session);
    }
    [ComImport, InterfaceType(ComInterfaceType.InterfaceIsIUnknown), Guid("BFB7FF88-7239-4FC9-8FA2-07C950BE9C6D")]
    interface IAudioSessionControl2 {
        void GetState(out int state);
        void GetDisplayName();
        void SetDisplayName();
        void GetIconPath();
        void SetIconPath();
        void GetGroupingParam();
        void SetGroupingParam();
        void RegisterAudioSessionNotification();
        void UnregisterAudioSessionNotification();
        void GetSessionIdentifier();
        void GetSessionInstanceIdentifier();
        void GetProcessId(out uint process);
    }
    [ComImport, InterfaceType(ComInterfaceType.InterfaceIsIUnknown), Guid("C02216F6-8C67-4B5B-9D00-D008E73E0064")]
    interface IAudioMeterInformation {
        void GetPeakValue(out float peak);
    }

    public static float Measure(uint playerId, int durationMs) {
        var devices = (IMMDeviceEnumerator)new MMDeviceEnumerator();
        devices.GetDefaultAudioEndpoint(0, 1, out IMMDevice device);
        Guid id = typeof(IAudioSessionManager2).GUID;
        device.Activate(ref id, 23, IntPtr.Zero, out object manager);
        ((IAudioSessionManager2)manager).GetSessionEnumerator(out IAudioSessionEnumerator sessions);
        sessions.GetCount(out int count);
        for (int i = 0; i < count; ++i) {
            sessions.GetSession(i, out object session);
            var control = (IAudioSessionControl2)session;
            control.GetProcessId(out uint pid);
            if (pid != playerId) continue;
            control.GetState(out int state);
            if (state != 1) continue;
            var meter = (IAudioMeterInformation)session;
            float max = 0;
            var timer = Stopwatch.StartNew();
            while (timer.ElapsedMilliseconds < durationMs) {
                meter.GetPeakValue(out float value);
                max = Math.Max(max, value);
                Thread.Sleep(8);
            }
            return max;
        }
        throw new InvalidOperationException("No active render session for player PID " + playerId);
    }
}
