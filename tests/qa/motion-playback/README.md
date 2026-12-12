# Niconeon #78 Windows native qualification

The kit builds the actual QML playback application from main `03c080b5b08caac9446f4648b16967850efe7db4`, original candidate `878b802f06f8bdb6d48045e5fd65e2ca8c5b7b2e` and revised candidate `ca6f3d4a935b7f8bcca53fa1d42c8f6f0ca8fe16`. The workflow verifies all three Git trees, records canonical tar hashes, then applies the checked-in diagnostic hooks in disposable checkouts. The binaries include those hooks. Runtime archive 16598159981 supplies the same Qt and libmpv to both arms. Verify the kit ZIP against its GitHub Actions digest before unpacking. The launcher checks the member manifest and independent runtime ZIP digest. The binary also verifies its private copy of the fixture.

The kit carries a generated 24-second H.264 1920×1080 60 fps clip with a synthetic 48 kHz stereo AAC pulse once per second. No outside media or comments are used. The workflow records decoded frame hashes and checks format and frame count. Every child uses private temporary paths and a fresh INI, an in-memory store and synthetic comments. No desktop input or screen/audio capture is automated. The isolated comparison sets the same 60 Hz high profile in each disposable child. Use PowerShell 7 and Python 3.

## NUCBOX physical session

The parent schedules a serial, uncontended run. Use one physical monitor. Hold display mode, scaling, power, driver and window geometry fixed. Keep the window in the foreground and unobscured during the steady trials. Record output endpoint, monitor mode and refresh, and GPU/driver without exporting personal settings or logs. Baseline is A and candidate is B. Run B/A then A/B for each row count. Use the original outer runtime ZIP downloaded from Actions.

```powershell
$runtime = 'C:\path\to\runtime-16598159981.zip'
.\run_windows_motion_ab.ps1 -RuntimeArchive $runtime -OutputDirectory .\r4608-BA -CapRows 4608 -Order BA
.\run_windows_motion_ab.ps1 -RuntimeArchive $runtime -OutputDirectory .\r4608-AB -CapRows 4608 -Order AB
.\run_windows_motion_ab.ps1 -RuntimeArchive $runtime -OutputDirectory .\r4609-BA -CapRows 4609 -Order BA
.\run_windows_motion_ab.ps1 -RuntimeArchive $runtime -OutputDirectory .\r4609-AB -CapRows 4609 -Order AB
python -B .\summarize.py --physical .\r4608-BA .\r4608-AB .\r4609-BA .\r4609-AB
```

At media 1 s the controlled stimulus appends exactly 4,608 or 4,609 identities with 16 shared sprite keys. At 2.5 s only the 4,609 case fades the extra witness to return to 4,608. Compare offered, appended, activated, sampled geometry, intersecting GL submissions and retired ID sets. The starting workload bypasses timeline admission to match actual active rows across arms. A missing visible ID or differing viewport makes the timing pair ineligible. Keep the original JSON and logs from the kit output directory.

Both arms separately report GUI update duration, wall interval between GUI updates, Qt sync duration, wall interval between Qt swap signals and between swaps carrying a new video frame. Cap trials sample media 2–10 s. Qt timing and GL submissions do not establish physical presentation. The hardware guard requires a recognized GPU vendor/renderer, rejects software and known virtual paths, and checks WASAPI. Corroborate the renderer with the physical machine. Hardware GL, video hardware decoding, scanout and audio continuity are separate observations.

## First visible submission

B defaults to the revised candidate. To reproduce the original pair with the same extra instrumentation, add `-Previous` to all four launches, choose fresh output directories and run the same analyzer on these four directories together. Record each pair separately. The analyzer checks each product SHA, fixture SHA and complete launch order. The source clip SHA-256 is `4ffd83d6efacc4c0c89e31057bd5c274a0f54fe1780dd70568319646c919dea6`.

The original 1,000 ms feed origin and 12 px spawn offset remain in effect. Keep the first draw's cached media position for comparison with the first kit. The app polls time-pos every 100 ms. A later poll can change that number while two draws occur at the same wall time. Check the actual polling bracket and sample age. Compare these fields for both launch orders and both row counts.

- `target_to_draw_est_us` estimates time from the original target by linearly interpolating the two surrounding GUI position callbacks. The bracket duration and trigger overshoot expose sampling uncertainty. The estimate assumes continuous playback over the bracket.
- `trigger_to_draw_us` measures monotonic time from the callback admitting the synthetic rows to the first GL call returning with an intersecting quad. `trigger_to_swap_us` ends at frameSwapped for that Qt frame.
- The per-arm `entry` object records stimulus construction, append, first tick and elapsed step, GUI busy state, first movement and left-edge crossing, GL and swap. Worker submissions include the matched sequence through receipt. A local update can cross without a worker request.
- In raw `entry_gui`, `entry_worker` and `entry_render` arrays each event contains its name, steady-clock timestamp in microseconds, value and sequence or count. The first GL ID and media position are separate observations. Raw left-edge values are in thousandths of a pixel relative to the viewport. Only initial events are recorded.
- The 2–10 s steady window reports onFrame and GUI handling of asynchronous replies separately. `gui_tick_plus_reply_total_us` adds both GUI costs. Local updates are a subset of onFrame. Comparing only the onFrame percentile omits the GUI cost of publishing worker results.

A slower trigger-to-draw interval on both orders warrants inspecting the component deltas. A change confined to the cached timestamp can reflect poll phase. A local or worker motion result is distinct from visible pixels on the monitor.

## CUA and audio observations

Use CUA for on-screen input on NUCBOX. During steady runs, use visual observation and the synthetic audio pulse train only. Record pulse gaps, repeats or audible artifacts independently of video timing. Report mpv absolute A/V sync error separately from the audible result. The kit does not sample endpoint PCM or claim endpoint continuity. If human listening is unavailable, record the audio continuity field as unmeasured. The hosted audio output is null.

Run a fresh separate pair with `-Manual -Order AB` (and reverse if ambiguous). Use CUA to pause after comments first appear, seek back near 1 s, resume, resize down, restore size and close through the window. Record the first fresh frame after seek, any stale or prematurely culled rows, viewport transitions and visible close. The manual receipt records first intersecting draw, viewport changes, retired IDs and elapsed close. Use the synthetic IDs and traces to investigate visible anomalies. Repeated IDs after a seek are expected in this diagnostic; exclude the manual pair from steady timing. The auto-exit watchdog is a failed manual-close observation if it is needed.

## Hosted gate and integration

Hosted Windows runs use software GL and the null audio backend for package, identity and shutdown sanity. Use the physical trials to qualify the hardware path. After #65 is decided, stage a small QA revision against the exact integrated commit and retain the current pair as a reference. Verify comment, motion and raster lifecycle ownership in the integrated build. Independently hold each worker while the other two clean up and require one final close only after all owners are reclaimed. Repeat direct controller destruction with queued replies, cancellation during work and a finite stall that crosses the warning threshold. Record perpetual stalls as pending and keep physical timing qualification separate.
