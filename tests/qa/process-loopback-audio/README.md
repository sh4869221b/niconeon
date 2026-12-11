# Windows G1 application render audio

This QA kit plays two synthetic, offline 12 s videos in the real Niconeon Qt/libmpv application. The fixed
playback profile uses private INI settings and an in-memory store. The fixture name contains no network video
ID. The runner validates the file manifests before starting any playback. It uses the pinned outer Windows
runtime archive from artifact 16543439574.

The independent Windows SDK helper owns the test child from `CreateProcessW`. It starts Application Loopback
with `PROCESS_LOOPBACK_MODE_INCLUDE_TARGET_PROCESS_TREE` for that child ID before resuming it. There is no PID
argument and no microphone or endpoint-wide capture path. A kill-on-close job contains the child, and the report
must show exactly one process. The helper saves packet timestamps, flags and five-millisecond signal summaries.
It retains no PCM. Windows build 20348 or later is required for [Microsoft Application Loopback](https://learn.microsoft.com/en-us/samples/microsoft/windows-classic-samples/applicationloopbackaudio-sample/).

Unpack the QA artifact. Supply the verified outer runtime archive and use a fresh output directory:

```powershell
./run-windows.ps1 -RuntimeArchive ./runtime.zip -OutputDirectory ./audio-results
```

The continuous fixture has a 1 kHz tone and two 2 kHz markers one and eleven seconds into the clip. The second
fixture inserts 80 ms of digital silence at 6.000 s. The analysis uses the two captured markers to align the media
timeline, and verifies device positions, QPC spacing, timestamp validity and the app's `current-ao=wasapi` receipts.
It examines 2–10 s in each fixture, requires the intended active tone in both stereo channels, and rejects
an unexpected quiet run.
Quiet intervals are reported at 5 ms resolution with a 20 ms minimum. Missing or invalid packets do not count as
intentional silence. Artifacts include the exact constraints and evidence for both fixtures separately.
An unreported device position cannot qualify continuity. A partial capture is retained for diagnosis, along with
safe libmpv initialization and audio-track receipts and job counts. The strict gate still requires a normal exit
and one process in the test job.

Keep results separate from CLI playback, session peak samples and physical speaker output. A build or a hosted
machine without a usable audio endpoint establishes the build or the unavailability only. Enabling a Windows
service or changing audio permissions/settings is outside the probe.
