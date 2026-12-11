# Windows motion playback comparison

This diagnostic builds the real Niconeon QML application in two disposable source
trees. Baseline is main at `bd8df447`. Candidate is `6f085687`. Both use the real
MpvItem, ApplicationController, CommentService, timeline, DanmakuController and
OpenGL overlay. The hooks force a fixed high profile and deterministic synthetic
comments to compare the motion paths independent of adaptive quality decisions.
Sixteen identical raster keys are shared by distinct comment IDs to reduce atlas
pressure. The workload covers 100, 200 and 400 IDs/s for 30 media seconds, and a
600 IDs/s burst for nine seconds to cross the candidate's 4,608-row bound.
Natural motion trials start the feed at media time 1 s. Earlier Windows runs
also exercised a 0 ms boundary ID. Whether app startup first requested a paused
tick at 0 affected that ID in both arms, so the steady-load fixture avoids that
boundary without reducing any expected workload or changing production timing.
Both arms use the same 52-second H.264 320×180 30 fps fixture with mono AAC.
Audio output is forced to null. The root window is 1280×800 at DPR 1 on the
physical machine. Reports carry the actual overlay size, GPU and driver renderer
string so mismatched runs can be rejected. Hosted smoke requests a 640×480 root and uses software
OpenGL with 100 IDs in one second. The Windows runtime and media have pinned ZIP
digests and the script checks the actual clip and runtime before launching.

With PowerShell 7 in the unpacked QA package, pass the unmodified outer runtime
archive from artifact 16543439574 and the existing clip
`6515210c9021160ae19f65e3237d092bee684a9a9247b68f55a5a61965227af4`
from source artifact 16532041491. Run each order serially in a new directory.

```powershell
.\run_windows_motion_ab.ps1 -RuntimeArchive $runtimeOuterZip -Clip $existingClip -OutputDirectory .\trial-AB -Order AB
.\run_windows_motion_ab.ps1 -RuntimeArchive $runtimeOuterZip -Clip $existingClip -OutputDirectory .\trial-BA -Order BA
python .\summarize.py .\trial-AB .\trial-BA
```

Use `-CapReplay` in a separate output directory to test capacity independently
of upstream GUI batch pressure. At 1 s it passes exactly 4,609 synthetic IDs
directly to the real DanmakuController. At 2.5 s it starts fading one witness
so the candidate can return to 4,608. The real player, snapshot, GL overlay
and shutdown remain active. This controlled admission bypasses the timeline
feed and is a correctness test. Keep its timing separate from natural playback.

The trials use fresh processes and private INI files, and open the application
store in memory. The runner disables Qt and mpv disk caches in the child only,
removes configuration overrides, and removes the trial profiles on exit.
The order reversal helps detect warm-up effects. The runner does not flush
operating-system caches. These trials do not control cache temperature or read
driver-managed caches. They exercise the lightweight pinned decode path and
motion/overlay work without qualifying 1080p60, audio, or physical scanout.

The trace keeps emitted, appended, activated and actually submitted IDs distinct.
It tracks geometry witnesses every eighth overlay sync and counts observed
foreign IDs, duplicate submissions and backwards movement. Actual GL submission is
associated with the submitted page buffer and a nonzero-alpha intersecting quad.
It does not measure scanout. GUI onFrame, Qt sync and Qt frameSwapped intervals
have separate p95 and p99 summaries for a fixed media interval. These measured
frames include the cost of the instrumentation. The raw files include requested
row edits, actual sync and motion posts, ACKs, peak active rows, fallback ticks,
and recovery requests. The native trials require the overlay to drain, and the
burst candidate must enter GUI fallback and resync once it falls back under the
limit. Ordinary application close processing is measured through teardown.

Treat a trial as matched only after all expected IDs are admitted and drawn,
viewport and runtime agree, and the analyzer reports no errors. Even then the
total submitted quad count can differ with frame pacing, so compare rendering
and geometry separately. Differences in decoded frame count or observer overhead
can affect pacing. Inspect both orders and keep incomplete pairs as diagnostics.

## Cadence follow-up

`-Cadence` adds bounded per-Qt-frame timestamps and render-publication metadata to each report. Use the same clip,
`-Rate 400`, runtime, overlay dimensions, and isolated launch. Run the **same executables** in both worker modes and
keep AB and BA outputs separate. `-WorkerOff` is diagnostic and disables motion worker traffic in both executables.
It cannot be combined with cap replay.

```powershell
./run_windows_motion_ab.ps1 -Cadence -Order AB -Rate 400 -RuntimeArchive ./runtime.zip -Clip ./sm90001.mp4 -OutputDirectory ./on-ab
./run_windows_motion_ab.ps1 -Cadence -WorkerOff -Order BA -Rate 400 -RuntimeArchive ./runtime.zip -Clip ./sm90001.mp4 -OutputDirectory ./off-ba
python cadence.py ./on-ab
python cadence.py --worker off ./off-ba
```

Repeat the opposite order for each mode. Check the original ID/admission/draw gate before interpreting phase data.
The parser reproduces the original media-window series exactly and also reports a wall-clock window anchored to the first
GUI media sample at the start of the feed. The phase rows distinguish time before Qt initiates the next frame, synchronization,
after-sync CPU-side work and after-rendering-to-`frameSwapped`. Affected swaps can be joined to the last published overlay
snapshot, sampled worker request/ack timestamps, GUI overlay/video update counters and whether libmpv submitted a
new frame. These counts describe application scheduling. They do not establish DWM presentation, GPU execution time,
scanout or displayed FPS. To distinguish the compositor, a separate PID/swapchain-filtered presentation trace with a
correlated clock is needed on the test device. Do not compare worker-off timing to the earlier uninstrumented files.

## Overlay update pacing control

The pacing kit contains only `baseline.exe`. Both arms use that exact executable with the worker enabled. The
immediate arm calls the usual overlay item update as soon as the GUI receives a snapshot notification. With
`-OverlayPacingMode next-event`, the other arm posts one context-bound GUI callback per pending group. That callback
explicitly updates the overlay, without a timer. Further notifications while it is pending share the same update.
mpv update requests and motion computation keep their original scheduling.

Run one pair, using the same clip, runtime and 1264×661 overlay at DPR 1:

```powershell
./run_windows_motion_ab.ps1 -Cadence -OverlayPacing -OverlayPacingMode next-event -Rate 400 -Order AB -RuntimeArchive ./runtime.zip -Clip ./sm90001.mp4 -OutputDirectory ./pacing-ab
python overlay_pacing.py ./pacing-ab
```

The analyzer verifies exact admission and GL ID coverage. It accounts for every GUI notification as dispatched,
coalesced or still pending. In the fixed media window it reports both the first and the latest receipt-to-dispatch
delay for each dispatched group. Snapshot publication-to-sync and Qt swap timings come from the existing frame join.
The Windows hosted smoke uses 100 IDs and checks the wiring. A substantial amount of natural coalescing requires
measurement at the target 400 IDs/s. The original `delay-4ms` arm remains available for replaying archived diagnostics.
Keep each order separate. The overlay and video request counters show when requests occurred around render-frame starts.
The trace measures Qt scheduling and GL submission. DWM presentation and physical display timing remain outside its scope.
