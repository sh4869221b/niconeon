// Test-only Core Audio probe for the hosted Windows runner. Read the peak
// meter of just the launched player's render session, never record audio.
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Threading;
using System.Threading.Tasks;

public static class FilePanelAudio {
    // MMDeviceAPI, AudioPolicy and EndpointVolume. Unused methods reserve
    // their COM slots in declaration order.
    [ComImport, Guid("BCDE0395-E52F-467C-8E3D-C4579291692E")]
    class Devices { }

    [ComImport, InterfaceType(ComInterfaceType.InterfaceIsIUnknown), Guid("A95664D2-9614-4F35-A746-DE8DB63617E6")]
    interface DeviceList {
        void EnumAudioEndpoints();
        void GetDefaultAudioEndpoint(int flow, int role, out Device device);
    }
    [ComImport, InterfaceType(ComInterfaceType.InterfaceIsIUnknown), Guid("D666063F-1587-4E43-81F1-B948E807363F")]
    interface Device {
        void Activate(ref Guid iid, uint context, IntPtr parameters, out Manager manager);
    }
    [ComImport, InterfaceType(ComInterfaceType.InterfaceIsIUnknown), Guid("77AA99A0-1BD6-484F-8BC7-2C654C9A9B6F")]
    interface Manager {
        void GetAudioSessionControl();
        void GetSimpleAudioVolume();
        void GetSessionEnumerator(out Sessions sessions);
    }
    [ComImport, InterfaceType(ComInterfaceType.InterfaceIsIUnknown), Guid("E2F5BB11-0570-40CA-ACDD-3AA01277DEE8")]
    interface Sessions {
        void GetCount(out int count);
        void GetSession(int index, [MarshalAs(UnmanagedType.IUnknown)] out object session);
    }
    [ComImport, InterfaceType(ComInterfaceType.InterfaceIsIUnknown), Guid("BFB7FF88-7239-4FC9-8FA2-07C950BE9C6D")]
    interface Session {
        void GetState(out int state);
        void GetDisplayName(); void SetDisplayName();
        void GetIconPath(); void SetIconPath();
        void GetGroupingParam(); void SetGroupingParam();
        void RegisterAudioSessionNotification(); void UnregisterAudioSessionNotification();
        void GetSessionIdentifier(); void GetSessionInstanceIdentifier();
        void GetProcessId(out uint id);
    }
    [ComImport, InterfaceType(ComInterfaceType.InterfaceIsIUnknown), Guid("C02216F6-8C67-4B5B-9D00-D008E73E0064")]
    interface Meter {
        void GetPeakValue(out float peak);
    }

    public static Task<long[]> Pulses(uint playerId, int milliseconds) => Task.Run(() => {
        var devices = (DeviceList)new Devices();
        Device device = null;
        foreach (int role in new[] { 1, 0, 2 }) { // multimedia, console, communications
            try {
                devices.GetDefaultAudioEndpoint(0, role, out device);
                break;
            } catch (COMException ex) when ((uint)ex.HResult == 0x80070490) { } // E_NOTFOUND
        }
        if (device == null) {
            Marshal.ReleaseComObject(devices);
            return null;
        }
        Guid iid = typeof(Manager).GUID;
        device.Activate(ref iid, 23, IntPtr.Zero, out Manager manager);
        manager.GetSessionEnumerator(out Sessions sessions);
        sessions.GetCount(out int count);
        try {
            for (int i = 0; i < count; i++) {
                sessions.GetSession(i, out object session);
                try {
                    var control = (Session)session;
                    control.GetProcessId(out uint id);
                    if (id != playerId) continue;
                    control.GetState(out int state);
                    if (state != 1) continue; // AudioSessionStateActive

                    // sync.mp4 has a single 100 ms tone per media second.
                    var meter = (Meter)session;
                    var pulses = new List<long>();
                    var timer = Stopwatch.StartNew();
                    while (timer.ElapsedMilliseconds < milliseconds) {
                        meter.GetPeakValue(out float peak);
                        long at = timer.ElapsedMilliseconds;
                        if (peak > 0.001f && (pulses.Count == 0 || at - pulses[pulses.Count - 1] > 200))
                            pulses.Add(at);
                        Thread.Sleep(5);
                    }
                    return pulses.ToArray();
                } finally { Marshal.ReleaseComObject(session); }
            }
            throw new InvalidOperationException("No active render session for the test player");
        } finally {
            Marshal.ReleaseComObject(sessions);
            Marshal.ReleaseComObject(manager);
            Marshal.ReleaseComObject(device);
            Marshal.ReleaseComObject(devices);
        }
    });
}
