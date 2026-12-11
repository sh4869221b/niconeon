# Windows startup playback measurements

This diagnostic package builds two test executables, based on #110 `227fa928`
and the isolated prep candidate `96663f4`. The dedicated workflow pins both full
Git trees, reuses the signed Qt 6.12.1 inputs, and links against the same pinned
libmpv 0.42.0 DLL from the verified standard runtime archive. It records the
SHA-256 of the instrumented source files, both executables and runtime DLLs.

The fixture uses real `MpvItem`, a real Qt Quick window, the danmaku render node,
and the real timeline and controller. It assumes the synthetic dataset is
already available. The candidate ordinary arm disables preparation. Its prepare
arm wires one speculative batch in the test harness and requests media open
immediately. This does not exercise any production startup-gate integration,
network delivery, or automatic wait. Input events are delivered at fixed media
checkpoints when the observed mpv position reaches them. Logs retain both the
fixed checkpoint and actual sampled mpv position.

## Inputs and physical invocation

Extract the diagnostic ZIP into a new directory. Pass the **unmodified outer**
standard runtime artifact 16543439574 and the existing clip from artifact
16532041491. The latter is the 52-second `sm90001.mp4` with SHA-256
`6515210c9021160ae19f65e3237d092bee684a9a9247b68f55a5a61965227af4`.
The source video is H.264 320×180, 30 fps, with 44.1 kHz mono AAC. All arms use
that exact clip and a 1280×720 window at DPR 1 on the physical machine. This
qualifies the selected decode/scaling path with a lightweight clip; it is not
a 720p60 decode qualification. The no-comment arm is the clip/graphics control.
Use a desktop with space for the entire client area. Keep native audio output
at WASAPI for both arms.

Run in ordinary PowerShell without changing device settings. The output
directory must be new:

```powershell
.\run_windows_startup_playback.ps1 -RuntimeArchive $runtimeOuterZip -Clip $existingClip -OutputDirectory .\trial-AB -Order AB
.\run_windows_startup_playback.ps1 -RuntimeArchive $runtimeOuterZip -Clip $existingClip -OutputDirectory .\trial-BA -Order BA
```

The launcher verifies the archive, video, executables and key DLLs. It starts
only the test executable from a private extracted directory. It strips
application and Qt/mpv overrides, disables disk shader caches, leaves QML in
AOT-only mode, disables mpv config/scripts/watch-later and mpv ICC cache, and
writes the reports to the new output directory. No ordinary Niconeon EXE,
INI, registry-backed QSettings or comment database is opened by the fixture.
Driver-managed caches beyond the Qt/mpv settings are outside its observations.
Hosted `-Smoke` uses a separate 640×360 viewport, software OpenGL and null audio.
It covers no-comment and 24-comment-at-zero cases in all three arms.
The fixture has a separate 10-second startup watchdog and always observes
3.2 seconds after the first new video swap, with a 14.5-second total watchdog.
These watchdogs bound test execution. The measured startup latency is reported
independently, including late startup on the hosted software renderer.

## Compare

```sh
python summarize.py trial-AB/*.json trial-BA/*.json
```

The analyzer compares exact IDs, text, fixed media checkpoints and per-comment
CPU image SHA-256. Start-to-open includes candidate selection and request setup.
The raw trace joins the successful libmpv render of a new
video frame, Qt's subsequent frameSwapped notification, and actual atlas GL
draw calls on that same scene graph frame. It records the IDs on the first video
swap, overlay-only swaps before it, and the first swap with new video and overlay.
GL rows count submitted, resident
quads whose rectangle intersects the viewport. They do not establish visible
ink for a translucent border or hardware scanout time. Fallback, missing or
duplicate handoffs, unadmitted IDs, overflow and retired instance IDs are logged
separately. Both Qt frame intervals and new-video-frame swap intervals are
reported over the first 100 ms, 1 s and 3 s after the first video swap.
The `mpv_avsync_ms` samples are mpv's internal A/V estimate. They do not prove
speaker audibility or absence of dropped audio samples. Do not infer a benefit
if exchanged IDs or shared image hashes disagree.
