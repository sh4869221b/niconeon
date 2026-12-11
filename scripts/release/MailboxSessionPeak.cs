using System;
using System.Runtime.InteropServices;

public static class MailboxSessionPeak
{
    [ComImport, Guid("BCDE0395-E52F-467C-8E3D-C4579291692E")]
    private class DeviceEnumerator { }

    [ComImport, Guid("A95664D2-9614-4F35-A746-DE8DB63617E6"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    private interface IDeviceEnumerator
    {
        [PreserveSig] int UnusedEnumEndpoints();
        [PreserveSig] int GetDefaultAudioEndpoint(int flow, int role, out IDevice endpoint);
    }

    [ComImport, Guid("D666063F-1587-4E43-81F1-B948E807363F"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    private interface IDevice
    {
        [PreserveSig] int Activate(ref Guid iid, int clsctx, IntPtr parameters,
            [MarshalAs(UnmanagedType.IUnknown)] out object instance);
    }

    [ComImport, Guid("77AA99A0-1BD6-484F-8BC7-2C654C9A9B6F"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    private interface ISessionManager
    {
        [PreserveSig] int UnusedSessionControl();
        [PreserveSig] int UnusedSessionVolume();
        [PreserveSig] int GetSessionEnumerator(out ISessions sessions);
    }

    [ComImport, Guid("E2F5BB11-0570-40CA-ACDD-3AA01277DEE8"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    private interface ISessions
    {
        [PreserveSig] int GetCount(out int count);
        [PreserveSig] int GetSession(int index, [MarshalAs(UnmanagedType.IUnknown)] out object session);
    }

    [ComImport, Guid("BFB7FF88-7239-4FC9-8FA2-07C950BE9C6D"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    private interface ISessionControl2
    {
        [PreserveSig] int UnusedGetState();
        [PreserveSig] int UnusedGetDisplayName();
        [PreserveSig] int UnusedSetDisplayName();
        [PreserveSig] int UnusedGetIconPath();
        [PreserveSig] int UnusedSetIconPath();
        [PreserveSig] int UnusedGetGroupingParam();
        [PreserveSig] int UnusedSetGroupingParam();
        [PreserveSig] int UnusedRegisterAudioSessionNotification();
        [PreserveSig] int UnusedUnregisterAudioSessionNotification();
        [PreserveSig] int UnusedGetSessionIdentifier();
        [PreserveSig] int UnusedGetSessionInstanceIdentifier();
        [PreserveSig] int GetProcessId(out uint processId);
    }

    [ComImport, Guid("C02216F6-8C67-4B5B-9D00-D008E73E0064"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    private interface IMeter
    {
        [PreserveSig] int GetPeakValue(out float peak);
    }

    public static float Read(uint expectedPid)
    {
        object enumerator = null;
        IDevice endpoint = null;
        object manager = null;
        ISessions sessions = null;
        try
        {
            enumerator = new DeviceEnumerator();
            if (((IDeviceEnumerator)enumerator).GetDefaultAudioEndpoint(0, 1, out endpoint) != 0)
                return float.NaN; // eRender / eMultimedia only.
            var iid = typeof(ISessionManager).GUID;
            if (endpoint.Activate(ref iid, 23, IntPtr.Zero, out manager) != 0 ||
                ((ISessionManager)manager).GetSessionEnumerator(out sessions) != 0)
                return float.NaN;
            int count;
            if (sessions.GetCount(out count) != 0 || count < 0 || count > 128)
                return float.NaN;
            float combinedPeak = float.NaN;
            for (var i = 0; i < count; ++i)
            {
                object session = null;
                try
                {
                    if (sessions.GetSession(i, out session) != 0)
                        return float.NaN;
                    var control = session as ISessionControl2;
                    uint pid;
                    // S_OK only. A nominal PID on a shared session does not
                    // prove this process owns the returned peak.
                    if (control == null)
                        return float.NaN;
                    var processResult = control.GetProcessId(out pid);
                    if (processResult < 0 || (pid == expectedPid && processResult != 0))
                        return float.NaN;
                    if (pid != expectedPid)
                        continue;
                    var meter = session as IMeter;
                    float value;
                    if (meter == null || meter.GetPeakValue(out value) != 0 || !(value >= 0 && value <= 1))
                        return float.NaN;
                    combinedPeak = float.IsNaN(combinedPeak) ? value : Math.Max(combinedPeak, value);
                }
                finally { Release(session); }
            }
            return combinedPeak;
        }
        catch (Exception error) when (error is COMException || error is UnauthorizedAccessException ||
                                      error is InvalidCastException)
        {
            return float.NaN;
        }
        finally
        {
            Release(sessions);
            Release(manager);
            Release(endpoint);
            Release(enumerator);
        }
    }

    private static void Release(object instance)
    {
        if (instance != null && Marshal.IsComObject(instance))
            Marshal.ReleaseComObject(instance);
    }
}
