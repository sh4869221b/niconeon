using System;
using System.Diagnostics;
using System.Runtime.InteropServices;

public sealed class MailboxSessionPeak : IDisposable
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
        [PreserveSig] int GetState(out int state);
        [PreserveSig] int UnusedGetDisplayName();
        [PreserveSig] int UnusedSetDisplayName();
        [PreserveSig] int UnusedGetIconPath();
        [PreserveSig] int UnusedSetIconPath();
        [PreserveSig] int UnusedGetGroupingParam();
        [PreserveSig] int UnusedSetGroupingParam();
        [PreserveSig] int UnusedRegisterAudioSessionNotification();
        [PreserveSig] int UnusedUnregisterAudioSessionNotification();
        [PreserveSig] int UnusedGetSessionIdentifier();
        [PreserveSig] int GetSessionInstanceIdentifier([MarshalAs(UnmanagedType.LPWStr)] out string id);
        [PreserveSig] int GetProcessId(out uint processId);
    }

    [ComImport, Guid("C02216F6-8C67-4B5B-9D00-D008E73E0064"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    private interface IMeter
    {
        [PreserveSig] int GetPeakValue(out float peak);
    }

    private readonly uint expectedPid;
    private object active;
    private string instanceId;
    private long nextScan;

    public int Scans { get; private set; }
    public int IdentityChanges { get; private set; }
    public int InvalidReads { get; private set; }
    public MailboxSessionPeak(uint pid) { expectedPid = pid; }

    // Runs exclusively on the sampling MTA. Exactly one RCW reference from
    // GetSession is retained. Cast interface views do not own separate releases.
    private bool Refresh()
    {
        ++Scans;
        object enumerator = null, manager = null, candidate = null;
        string identity = null;
        IDevice endpoint = null;
        ISessions sessions = null;
        try
        {
            enumerator = new DeviceEnumerator();
            if (((IDeviceEnumerator)enumerator).GetDefaultAudioEndpoint(0, 1, out endpoint) != 0)
                return false;
            var iid = typeof(ISessionManager).GUID;
            if (endpoint.Activate(ref iid, 23, IntPtr.Zero, out manager) != 0 ||
                ((ISessionManager)manager).GetSessionEnumerator(out sessions) != 0)
                return false;
            int count;
            if (sessions.GetCount(out count) != 0 || count < 0 || count > 128)
                return false;
            for (var i = 0; i < count; ++i)
            {
                object session = null;
                try
                {
                    if (sessions.GetSession(i, out session) != 0)
                        return false;
                    var control = (ISessionControl2)session;
                    uint pid;
                    int state;
                    int hr = control.GetProcessId(out pid);
                    if (hr < 0 || (pid == expectedPid && hr != 0))
                        return false;
                    if (pid != expectedPid)
                        continue;
                    if (control.GetState(out state) != 0)
                        return false;
                    if (state != 1) // AudioSessionStateActive
                        continue;
                    if (candidate != null || !(session is IMeter) ||
                        control.GetSessionInstanceIdentifier(out identity) != 0 || String.IsNullOrEmpty(identity))
                        return false;
                    candidate = session;
                    session = null;
                }
                finally { Release(session); }
            }
            if (candidate == null)
                return false;
            bool changed = instanceId != null && !String.Equals(instanceId, identity, StringComparison.Ordinal);
            Release(active);
            active = candidate;
            candidate = null;
            instanceId = identity;
            if (changed)
                ++IdentityChanges;
            return !changed; // Leave a gap at a session handoff.
        }
        finally
        {
            Release(candidate);
            Release(sessions);
            Release(manager);
            Release(endpoint);
            Release(enumerator);
        }
    }

    public float Read()
    {
        long now = Stopwatch.GetTimestamp();
        try
        {
            if (now >= nextScan)
            {
                // Re-resolve the default endpoint and enumerate active membership
                // periodically, even if the old session still returns valid peaks.
                nextScan = now + Stopwatch.Frequency;
                if (!Refresh())
                    return Invalidate(now);
            }
            if (active == null)
                return float.NaN;
            var control = (ISessionControl2)active;
            uint pid;
            int state;
            float peak;
            if (control.GetState(out state) != 0 || state != 1 ||
                control.GetProcessId(out pid) != 0 || pid != expectedPid ||
                ((IMeter)active).GetPeakValue(out peak) != 0 || !(peak >= 0 && peak <= 1) ||
                control.GetProcessId(out pid) != 0 || pid != expectedPid)
                return Invalidate(now);
            return peak;
        }
        catch (Exception error) when (error is COMException || error is UnauthorizedAccessException ||
                                      error is InvalidCastException)
        {
            return Invalidate(now);
        }
    }

    private float Invalidate(long now)
    {
        ++InvalidReads;
        Release(active);
        active = null;
        nextScan = now + Stopwatch.Frequency / 5;
        return float.NaN;
    }

    public void Dispose()
    {
        Release(active);
        active = null;
    }

    private static void Release(object instance)
    {
        if (instance != null && Marshal.IsComObject(instance))
            Marshal.ReleaseComObject(instance);
    }
}
