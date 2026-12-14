// Used only by smoke.ps1 on the hosted Windows runner. Read the output meter
// of the test EXE's own sessions, never the microphone or an endpoint mix.
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Threading;

public static class TrialAudio {
    // Windows SDK mmdeviceapi.h, audiopolicy.h and endpointvolume.h.
    // Unused methods preserve the order of the COM vtables.
    [ComImport, Guid("BCDE0395-E52F-467C-8E3D-C4579291692E")]
    class DeviceEnumerator { }

    [ComImport, Guid("A95664D2-9614-4F35-A746-DE8DB63617E6"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    interface IMMDeviceEnumerator {
        void EnumAudioEndpoints(int flow, uint state, out IMMDeviceCollection outputs);
    }

    [ComImport, Guid("0BD7A1BE-7A1A-44DB-8397-CC5392387B5E"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    interface IMMDeviceCollection {
        void GetCount(out uint count);
        void Item(uint index, out IMMDevice output);
    }

    [ComImport, Guid("D666063F-1587-4E43-81F1-B948E807363F"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    interface IMMDevice {
        void Activate(ref Guid iid, uint context, IntPtr parameters, [MarshalAs(UnmanagedType.IUnknown)] out object manager);
    }

    [ComImport, Guid("77AA99A0-1BD6-484F-8BC7-2C654C9A9B6F"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    interface IAudioSessionManager2 {
        void GetAudioSessionControl();
        void GetSimpleAudioVolume();
        void GetSessionEnumerator(out IAudioSessionEnumerator sessions);
    }

    [ComImport, Guid("E2F5BB11-0570-40CA-ACDD-3AA01277DEE8"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    interface IAudioSessionEnumerator {
        void GetCount(out int count);
        void GetSession(int index, [MarshalAs(UnmanagedType.IUnknown)] out object session);
    }

    [ComImport, Guid("BFB7FF88-7239-4FC9-8FA2-07C950BE9C6D"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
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
        [PreserveSig] int GetProcessId(out uint pid);
    }

    [ComImport, Guid("C02216F6-8C67-4B5B-9D00-D008E73E0064"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    interface IAudioMeterInformation {
        void GetPeakValue(out float peak);
    }

    static void FindMeters(uint player, IMMDevice output, Stack<object> release, List<IAudioMeterInformation> meters) {
        var iid = typeof(IAudioSessionManager2).GUID;
        output.Activate(ref iid, 1, IntPtr.Zero, out var manager);
        release.Push(manager);
        ((IAudioSessionManager2)manager).GetSessionEnumerator(out var sessions);
        release.Push(sessions);
        sessions.GetCount(out var count);
        for (int i = 0; i < count; i++) {
            sessions.GetSession(i, out var session);
            release.Push(session);
            var control = (IAudioSessionControl2)session;
            if (control.GetProcessId(out uint pid) != 0 || pid != player) continue;
            control.GetState(out int state);
            if (state == 1) meters.Add((IAudioMeterInformation)session);
        }
    }

    public static float? Measure(uint player, int milliseconds) {
        var release = new Stack<object>();
        var meters = new List<IAudioMeterInformation>();
        try {
            var devices = (IMMDeviceEnumerator)new DeviceEnumerator();
            release.Push(devices);
            devices.EnumAudioEndpoints(0, 1, out var outputs); // eRender, DEVICE_STATE_ACTIVE
            release.Push(outputs);
            outputs.GetCount(out uint count);
            if (count == 0) return null;
            for (uint i = 0; i < count; i++) {
                outputs.Item(i, out var output);
                release.Push(output);
                FindMeters(player, output, release, meters);
            }
            if (meters.Count != 1) throw new InvalidOperationException($"Expected one active player audio session, got {meters.Count}");
            float peak = 0;
            var clock = Stopwatch.StartNew();
            while (clock.ElapsedMilliseconds < milliseconds) {
                meters[0].GetPeakValue(out float level);
                peak = Math.Max(peak, level);
                Thread.Sleep(8);
            }
            return peak;
        } finally {
            foreach (var obj in release) Marshal.ReleaseComObject(obj);
        }
    }
}
