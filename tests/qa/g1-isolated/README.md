# Windows G1 — 1080p60 cadence only

Extract to a fresh folder. On a single normal monitor run PowerShell 7 with Python 3 on PATH.
Keep the window foreground, unoccluded and stationary. Do not launch the EXE directly.

    pwsh -NoProfile -File ./run-g1.ps1 -OutputPath "$PWD/trial1.json"
    python -B report.py trial1.json

The isolated child auto-opens one hash-locked synthetic H.264 1920×1080p60 clip
(960 distinct decoded frames, no audio) with 3 synthetic comments/s for the first 12 s.
It closes at media 14.5 s. The default G1 window is preserved. Source resolution,
actual player size, logical monitor size, DPR and reported refresh are separate.
For repetition use a fresh output name and identical monitor/window, archive and display settings.
No profiling toggle, synthetic wait for a worker, increased limits or altered pacing.

Each row contains begin, mpv render return, pre-render next-frame flags, return code,
last atlas GL call, node sequence, quads, positive-alpha intersecting bounds, lowest such
comment ID, its x, afterRendering and frameSwapped. Times are elapsed microseconds.
Samples contain elapsed us, media ms, pause, player FPS estimate, profile, target and
controller target, player width/height and DPR. All stream intervals use the timestamp
of the corresponding Qt frameSwapped in a ten-wall-second window beginning at the first
sample with media >= 2 s. New video excludes flags for redraw/repeat. Position change
is a conservative lower bound using a common anchor ID at consecutive overlay draws.
Anchor switches are reported separately. Draw submission and intersecting bounds do
not prove visible pixels. Qt swap signals are not physical scanout. Unsynchronized
or orphan events, unavailable video flags, window changes, software rendering,
multi-monitor or incomplete IDs require separate review. Exit 0 only checks collection.

## Authorized local clip only

Use a fresh directory outside Downloads and a local non-junction TEMP.
Do not put the input in the kit. Pass the approved SHA independently.

    pwsh -NoProfile -File ./run-g1.ps1 -OutputPath "$PWD/local1.json" -LocalInput $absolutePath -ExpectedSha256 $approvedHash

Only the authorized fingerprint, size and format are accepted. The launcher reads
the original through a read-only stream, verifies that same stream, rewinds and
copies to the owned sandbox, then checks the copy. The guarded executable checks
the copy again. The synthetic ID comes from the private working filename sm90001.mp4.
There are no edits to the source, network comment lookups, media excerpts or captures.
Audio remains null. Only the same early 14.5 s of playback are observed.
The 960-frame check is for the synthetic control only. Verify the input field is
local-pinned and use the same monitor and unchanged viewport for repeats.

## Motion trace for #59, #67, #73 and #78

This diagnostic uses 03c080b5 with only staged test probes. It reuses the G1
launcher and synthetic MP4 from 663bf596. The raw input movie stays local.
Run the same local command as above with a fresh output path. No extra switch is
required. Prefer a single 60 Hz display, original window size, DPR 1, no interaction.
The prior 663bf596 report is the uninstrumented-motion control. The same report.py
still accepts those old rows, with no invented motion stages.

The original twelve fields per frames[] row and steady window are unchanged.
All event times are microseconds from the same steady clock origin, not media PTS.
The first sample at media time >= 2s starts the 10s wall window. GUI rates count
timestamps within the window. Draw rates select swaps in the same window, so
boundary counts can differ. Statistics do not provide a pass/fail threshold.

* gui[] is ordered by execution on the GUI thread. Each entry is
  [us,kind,a,b,c,d]. Its one-based index is the event ID. tick records elapsed
  ms, configured timer ms, busy and active rows. poll is the application tick
  entry, not one motion update. append records accepted row count and media ms.
  animate is Qt afterAnimating. submit records motion sequence, elapsed ms and
  pause. busy, failed and stale are explicit. ack stores motion sequence,
  current sequence, worker entry us, worker pre-emit us. These last two times
  are carried by the existing frame, never polled by the renderer. commit
  records sequence, applied count, proposed count and an accepted-row bitmask
  indexed by admitted[]. The mask records changed rows, not removals.
* publish has source motion sequence (0 for other publications) and row count.
  The event ID travels in the actual immutable snapshot. notify carries
  notification ordinal, published event ID and image-only flag. update carries
  that FIFO ordinal and the newest publication when the queued slot runs.
  An older notification can trigger a newer snapshot. Rebinding or broken
  ordinal joins invalidate this single-window diagnostic.
* cuts[] aligns one-to-one with frames[] and contains Qt before/after sync us,
  last GUI event IDs at both edges, sync count, updatePaintNode entry us,
  paint count, node consumer ID, actual publication ID and submitted positions.
  Each position is [comment ID, snapshot x,y, packed GL x,y, intersects bounds].
  GL coordinates come from the uploaded instance/vertex arrays. The analyzer
  checks float conversion, IDs and all common in-bounds positions. This is
  geometric intersection, not measured alpha coverage or physical visibility.
* retained_stage partitions identical (consumer, node sequence) draw pairs
  by the state observed at that Qt sync. No sync is distinct. Otherwise newer
  undrawn publications take precedence, followed by unfinished requests, then
  stale/empty commits and missing tick intervals. Those are observations, not
  proof of what would have happened with different scheduling. Unknown or
  coincident worker timestamps do not count as a completed handoff. Counts
  of new publications superseded before a direct draw are not lost comments.
  examples contains up to two rows per category with zero-based frame index,
  swap us, sync us, GUI cut and IDs of drawn publication, latest publication,
  request, ack and slot dispatch. Unpaired frames, overflow or inconsistent
  joins invalidate attribution. Run python -B test_motion.py for controls.

The analysis requires the union of per-swap GL position IDs to equal both
the submitted and admitted sets. retained_stage includes draws lacking any
common in-bounds ID. For stationary geometry, use retained_common_unchanged
and its subset retained_common_new_video instead. later_motion_commits
counts how many of those pairs had newer motion publications before the
sync cut, grouped by coverage of those specific in-bounds IDs in the GUI
commit masks. Neither an updated mask nor the state at a sync proves cause.

## G1 frame phase comparison (one QA executable)

The launcher defaults to control. Pass -Arm control, phase, direct or ready.
Use a new filename each time, alternating order for any comparison. For example,
with the approved explicit local path and SHA supplied as above:

    foreach ($arm in 'control','phase','direct','ready') {
        pwsh -NoProfile -File ./run-g1.ps1 -Arm $arm -LocalInput $absolutePath -ExpectedSha256 $approvedHash -OutputPath "$PWD/a-$arm.json"
        if ($LASTEXITCODE) { throw "Incomplete $arm" }
    }
    python -B compare.py a-control.json a-phase.json a-direct.json a-ready.json

- control retains 17 ms producer, queued worker receipt and queued item update.
- phase samples elapsed time on Qt Quick GUI afterAnimating, submitting one
  simulation for a subsequent frame. A fractional 60 Hz clock rejects early
  duplicate pulses. The existing maintenance timer handles raster once and
  supplies fallback motion after two missed periods. Paused simulation uses
  the original timer for fades/culling. No independent new timer.
- direct also uses AutoConnection for item update on the GUI thread, including
  image notifications. No extra queued copy of that notification.
- ready also replaces the queued payload with one motion result and at most
  one queued wake. The GUI can take a completed prior result before issuing
  the next request. It never waits for completion. The original sequence and
  edited-row checks apply. No work is moved onto the render thread.

receipt is [take us,receipt,sequence,pulled at sync,stamp just before release,0].
The release timestamp alone cannot prove a take was possible. pull_empty
records actual misses. A queued wake with no result is inert. phase_cost is
time spent in the GUI callback in us. The new tick marks the effective motion
request opportunity, maintenance still records timer calls. Count fallback
separately. next_frame_request was issued in this same afterAnimating and
cannot be counted as a preceding missed response. submitted_elapsed_ms,
request_to_first_swap, common_motion_swap and new_video_moved expose speed,
pipeline age and actual shared-ID motion. The unit of submitted_elapsed_ms
is elapsed integration time before applying playback speed.

Same-ID equality is checked over the complete trace. Compare video/swap counts
and geometry, new_video_moved, all stalls and tails together. No FPS gate or
visual quality claim is implied. A full production lifecycle, differing
refresh, sparse-video fallback, motion thread teardown and presentation beyond
Qt's swap signal are outside this short test. Existing idle maintenance and
shutdown behavior are unchanged.
