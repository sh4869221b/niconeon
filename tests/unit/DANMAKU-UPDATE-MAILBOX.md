# Isolated simulation mailbox experiment for #78

The test runs the existing `DanmakuUpdateWorker` in a `QThread` with a test-only
GUI endpoint. It never instantiates `DanmakuController` or a graphics backend.
The production application does not link or enable the prototype.

```powershell
cmake --preset windows-release -DNICONEON_BUILD_UPDATE_MAILBOX_PROTOTYPE=ON -DNICONEON_BUILD_APP=OFF
cmake --build --preset windows-release --target danmaku_update_mailbox_prototype_test
ctest --preset windows-release -R '^danmaku_update_mailbox_prototype_test$' --repeat until-fail:30
```

- The GUI keeps eight authoritative test row slots and coalesces edits by
  row. An earlier remove stays in the outgoing batch when the same number is
  reused, ahead of the latest upsert. Each batch has at most eight upserts
  and eight removes of fixed-size data. There is one queued, running, or
  unacknowledged frame and there are no per-edit Qt events. While it is in
  flight, the GUI stores only pending edit flags and at most 200 ms elapsed.
- An empty reset discards prior edits and elapsed time, invalidates the entire
  in-flight generation, and clears the worker before applying new data.
  Within a generation, per-row edit stamps protect both position updates and
  expiration. A retained or reused row is sent again before the next frame,
  including when the worker already removed the old incarnation internally.
- Qt semaphores hold either the worker queue or the real simulation result
  before publication. Stopping closes admission and requests interruption and
  event-loop exit without joining in the GUI action. Tests verify queued
  payload release, suppression after a running computation, rejection of a
  reply already posted to the GUI, and destruction in the owning QThread.

Eight slots are a test bound. Production integration still needs an explicit
row and byte policy, a bounded full transfer or documented rejection behavior,
application teardown that waits asynchronously for worker ownership to end,
and review of pause/rate/seek transition semantics. The prototype proves
cooperative stop at a reply boundary. It does not interrupt a stuck calculation
or establish real playback timing, GPU behavior, or issue-wide qualification.

## Opt-in controller integration on the QA branch

Configure with `NICONEON_BUILD_UPDATE_MAILBOX_PROTOTYPE=ON` and set the child
process environment variable `NICONEON_DANMAKU_WORKER=bounded`. Ordinary builds
and the default runtime do not select this path. The main-based patch is
independent of the #65 renderer QA branch.

The GUI remains authoritative for membership, row editing and snapshot
publication. The prototype's keyed coalescing contract now runs at the real
controller boundary. At most one typed Qt work item containing sync plus frame
is queued, computing or awaiting its exact acknowledgement. Upsert and remove
fold by numeric row key, keeping remove-before-upsert sticky until dispatch.
While a packet owns the slot, a row in the new delta rejects both that row's
old position/fade update and its old cull. Unrelated old results may still
advance normally. A full reset or a 513th distinct pending edit discards the
pending delta and advances the shared epoch, requiring an authoritative full
snapshot before reusing the worker. Empty resets can be sent while no comments
are active. Elapsed time is saturated at 200 ms while accumulating and cleared
on epoch change. Above 4,096 active rows the trial uses the existing synchronous
GUI simulation until a bounded full snapshot fits. It does not truncate the
active set or send an oversized worker command. This fallback's GUI cost has
not been qualified for production.

A request owns at most 4,096 fixed-size upserts (full snapshot) or 512 upserts
plus 512 integer removes (delta). A reply contains at most 4,096 row changes or
removes combined. The GUI stores up to 512 keyed edits or a reset marker. The
high-water metrics count logical payload bytes and records. Qt container and
allocator overhead, the existing GUI state and renderer storage, and OS
scheduling latency are separate. The existing CommentService queues are
unchanged by this simulation protocol.

The worker checks the epoch and stop flag between 128-row segments of real
scalar or AVX2 position updates and checks during mask and cull/fade work.
Cancellation discards the numerical reply and delivers an acknowledgement.
A partially updated old worker epoch is only reused after a full replacement.
A semaphore test stops after the first real numerical segment of a 384-row
frame, before the next segment, then invalidates the epoch or requests stop.
It verifies the exact processed boundary, no old position or cull output,
correct one-row replacement after epoch reset, owner-thread destruction and a
single thread finish. The fixed row caps bound the individual sync, sort and
allocation phases. This is cooperative cancellation at observed checkpoints,
not an absolute time bound for a defective allocator or OS thread.

The opt-in normal application shutdown stops simulation admission and timers,
requests interruption and quits the worker event loop asynchronously. The
application emits `readyToQuit` once after the service and the update owner
finish. The controller destructor retains its emergency join before destroying
the QThread. No `terminate` call is used.

### Windows targeted gates

```powershell
cmake --preset windows-release -DNICONEON_BUILD_UPDATE_MAILBOX_PROTOTYPE=ON -DNICONEON_BUILD_APP=ON
cmake --build --preset windows-release --target danmaku_update_mailbox_prototype_test danmaku_update_mailbox_controller_test application_controller_test
ctest --preset windows-release -R '^(danmaku_update_mailbox_(prototype|controller)_test|application_controller(_bounded_worker)?_test)$' -V
ctest --preset windows-release -R '^danmaku_update_mailbox_(prototype|controller)_test$' --repeat until-fail:30
```

The controller suite exercises a 20,000-dispatch burst with one in flight,
a stale cull versus remove/reuse of the same row or a viewport height change,
empty reset, oversized state fallback, pause/rate transitions with fade, and
close while a frame is queued
or running. The application suite runs both control and bounded worker modes,
including the existing #106 exact landing tests and an old-seek/source-switch/
hide-show regression using a loopback fixture. These headless tests cover the
controller contract. The G1 rendered text/position, real video/source switches,
resize/DPR, NG/Undo, and clean close/restart checks still require the final
native application artifact and hardware owner. Production admission remains
a separate decision after #65 and full #78 qualification.

## Packaged Windows playback QA

Use the QA artifact's `SHA256SUMS`, `source-sha.txt` and toolchain manifest.
Extract `niconeon-mailbox-qa-binaries.zip` and keep the packaged DLLs next to
its EXE. The runner uses a fresh child-only temporary profile for each process,
observes both SQLite files and the INI, and verifies cleanup. It writes an
application JSON and a second `.launch.json` naming the fixture and EXE digests.
It leaves Windows display and driver settings to the hardware owner.

```powershell
$exe = 'D:\QA\niconeon-mailbox-qa\niconeon.exe'
$run = '.\run_windows_mailbox_probe.ps1'
& $run -Executable $exe -Mode g1 -Worker control -Fixture $firstG1Clip -Result .\g1-control.json
& $run -Executable $exe -Mode g1 -Worker bounded -Fixture $firstG1Clip -Result .\g1-bounded.json
& $run -Executable $exe -Mode sentinel -Worker bounded -Fixture $boundaryClip -Result .\sentinel.json
$fixtureSha = '08146bc284b6aaf0d6975ce6b38e47e38e991dce09895a3a521953e5c2cbdc16'
& $run -Executable $exe -Mode unique400 -Worker bounded -Fixture $longClip -ExpectedFixtureSha256 $fixtureSha -Result .\unique400.json
& $run -Executable $exe -Mode mixed400 -Worker bounded -Fixture $longClip -ExpectedFixtureSha256 $fixtureSha -Result .\mixed400.json
```

For matched comparison use the same EXE, clip SHA, viewport/DPR, Windows
graphics settings and font. Add equivalent `-Worker control` 400/s runs.
The control is the ordinary pre-existing simulation worker. It leaves the
bounded worker variable unset; hardware/SIMD preferences remain paired.

- **G1** takes two local synthetic clips with different video IDs.
  The packaged `sm90001.mp4` (moving pattern, 440 Hz) and `sm90002.mp4`
  (bars, 660 Hz) have distinct pictures and audible tracks. Make
  the window and audio observations yourself. In each mode confirm automatic
  playback and readable comments, pause at the same points and seek forward
  and back (including short, same-position and zero), resume and listen for
  audio, hide/show comments, then switch A→B→A rapidly and confirm the final
  source and overlay. Close normally. Record expected and actual positions,
  stale ID evidence if visible, audio, backend, GPU/driver and OS. The JSON
  requires pause/resume, at least two seek landings and zero seek failures, two visibility changes,
  two source switches and active comments. These coarse event counts do not
  validate physical audio, presented text, or exact individual seek landings.
- **Sentinel** takes a copy of a playable clip named `mailbox-boundary.mp4`
  (no Niconico ID). The ordinary player opens an empty timeline. The QA source
  appends shared-image, distinct-ID rows at most 32 per 25 ms, with exact
  count/identity and worker replies verified at 4,095 and 4,096. At 4,097 it
  verifies fallback, then plays through at least five moving fallback frames.
  It fades only the last QA row and waits for the 4,096-row full worker ACK
  and exact IDs. A separate real-controller test drives natural expiry while
  moving and checks for one authoritative resync, old ACK rejection, and
  consecutive updated frames without repeat snapshots.
- **400/s** uses the original hash-pinned 180-second clip with a video ID,
  12,000 offered source comments over 30 seconds and 48 seconds wall time.
  `unique400` is the existing all-unique source. `mixed400` reproduces the
  #65 mixed text and two raster sizes, in the #78 renderer and simulation
  base. The mixed trace is the better sustained boundary witness. Check
  actual peak active rows and moving fallback frames in each arm. The JSON
  tracks dataset size, not exact per-ID acceptance or GL submission.
  `workload_no_row_fallback` is false if synchronous fallback occurred;
  `success` confirms the probe completed, and never qualifies a fallback
  workload for production.

The fixed-size observer records GUI frame callback time (monotonic wall time),
fallback callbacks and cumulative/longest fallback time, worst GUI callback
and interval, and worst frameSwapped interval. These are neither CPU execution
time nor panel scanout. Exact-row sections include accepted ACK and full-sync
counts. It retains no growing frame log. The probe fails on slow observer
callbacks that exceed its polling cadence. Report misses/stalls and any
fallback independently of whether telemetry closed successfully.

### Native high-start mixed workload

Use the separate high QA package and the existing 180-second synthetic file,
with a Niconico ID in the filename (for example `sm90001.mp4`). The underlying
mixed 400/s source, two raster sizes, 30-second dataset and 48-second process
deadline match the earlier QA fixture. The QA overlay must reach 1280×720
logical pixels at DPR 1 before this mode opens the clip. The player resizes
its own window; change of overlay geometry during observation fails this mode.
The included shorter 52-second Windows CI clip is a separate hosted fixture.

```powershell
$clip = 'D:\QA\sm90001.mp4'
$sha = '08146bc284b6aaf0d6975ce6b38e47e38e991dce09895a3a521953e5c2cbdc16'
& $run -Executable $exe -Mode mixed400-high -Worker control -Fixture $clip -ExpectedFixtureSha256 $sha -Result .\high-control.json
& $run -Executable $exe -Mode mixed400-high -Worker bounded -Fixture $clip -ExpectedFixtureSha256 $sha -Result .\high-bounded.json -CompareTo .\high-control.json
```

Only this isolated mode starts from `high` (60 FPS target, cap 0 meaning
unlimited, content coalescing disabled). The ordinary adaptive policy can
change it during playback. The profile history describes the actual source
worker configuration for delivered results. It includes position, elapsed
time and the number emitted before each change. The launch gate checks the
controller and source both started at the named profile. Offered dataset,
QoS drops, same-content coalescing, service tick coalescing, GUI queue drops,
GUI admission attempts and successful row activations have separate counters.
A fixed 12,000-bit fixture map identifies the unique admitted set. The pair
report compares its SHA-256 as well as actual activations, geometry, video
and EXE. Different admitted sets are a valid adaptive-workload observation.
Only matching sets and activations are eligible for same-work timing analysis.
Row admission is observed at allocation, before rendering or presentation.

The actual GUI frame boundary records crossings in either direction and
separate callback totals/maxima below or above 4,096. The fixed-size swap
histogram reports warmup through 1s, feed from 1s to 30s, and drain. Intervals
crossing phase boundaries are excluded. Percentiles are rounded upward at
1 ms granularity, and a percentile falling above 255 ms is left null with
the overflow bucket count reported. These are frameSwapped wall intervals.
A completed workload probe may show no boundary crossing or mismatched work.
The unchanged earlier Windows package remains available for G1 and sentinel.

### Wider envelope trial

The separate envelope QA package accepts `-Worker envelope`, a 4,608-row
mailbox. The earlier 4,096-row worker remains `-Worker bounded` and the legacy
worker remains `-Worker control`. Native high trials can use `mixed400-high`
with the same 180-second input and either mailbox envelope. Their independent
admission check and adaptive QoS audit still apply.

The selected 4,608 rows are 12.5% above the earlier cap and 192 above the
observed Intel Windows peak of 4,416. At 56 bytes per row the full array is
258,048 bytes (252 KiB), plus packet headers. The app reports actual struct
size, logical packet bytes and capacity high-waters. These exclude the rest
of the GUI state, the renderer, the worker's internal indexes and allocator
overhead. The 512-edit mailbox, one request/response in flight, 128-row
cancellation checks, and stale-epoch filtering are retained.

Above 4,608, the QA worker stops accepting simulation requests. The existing
lossless GUI fallback advances the whole active set. Falling back within the
envelope requires a full snapshot before ordinary deltas resume. This
further-overload policy is explicit and remains ineligible for default
adoption based on this trial. The regression exercises 4,607/4,608/4,609,
an old ACK pending at the crossing, natural expiry of the extra row,
one authoritative reset, and continuation without stale rows.

Run the packaged `mailbox-sustained.mp4` without a Niconico video ID in the
name. Use the SHA-256 from the package manifest. The isolated replayer seeds
4,416 exact IDs in paced batches while paused. A fixed lane clock during
seeding keeps geometry reproducible. It then verifies at least 10 simulated
seconds at 0.5×, sustained for at least 19.684 seconds of wall time with the
same live IDs. Motion uses the real renderer/controller update path. This
long, shared-image synthetic test is separate from normal adaptive 400/s.

```powershell
& $run -Executable $exe -Mode sustained-envelope -Worker bounded -Fixture $clip -ExpectedFixtureSha256 $sha -Result .\sustained-original.json
& $run -Executable $exe -Mode sustained-envelope -Worker envelope -Fixture $clip -ExpectedFixtureSha256 $sha -Result .\sustained-wider.json -CompareTo .\sustained-original.json
```

The pair checks executable/fixture hash, actual viewport/DPR, exact IDs and
starting geometry. It separately marks large motion or media interval
differences. The wider arm requires moving worker commits and zero GUI
fallbacks in this replay. It reports the time of the accepted frame reply
through GUI application and snapshot publication, including count, p95/p99,
maximum and rows applied, plus measured frameSwapped intervals. These are
wall-clock observations. They do not measure physical scanout or establish
an A/B result for adaptive normal playback.

The 25 ms callback limit covers the moving observer. The report separately
times paused preparation, its seed batches, the initial layout validation
and the final immutable snapshot validation. Shutdown begins after sampling
and validation. Hosted CI saves both arms even when one fails its gate.

### Fixed source with natural entry and departure

The separate fixed-playback QA package uses the same mixed 400/s source and
normal controller/raster/player paths. The `high` source profile is held
for this mode so adaptive drop or same-content coalescing cannot turn a
difference in admission into a timing result. It requires all 12,000 exact
activations, upward and downward live boundary crossings past 4,096, and an
empty render snapshot after natural expiry while the video still moves.
No seek, forced row injection, visibility reset or source switch takes place.
Keep the previously qualified adaptive G1 and sustained replay separate.

```powershell
$clip = 'D:\QA\fixed-package\sm90001.mp4'
$sha = '<verified SHA256SUMS media digest>'
& $run -Executable $exe -Mode mixed400-fixed -Worker bounded -Fixture $clip -ExpectedFixtureSha256 $sha -Result .\fixed-bounded.json
& $run -Executable $exe -Mode mixed400-fixed -Worker envelope -Fixture $clip -ExpectedFixtureSha256 $sha -Result .\fixed-envelope.json -CompareTo .\fixed-bounded.json
```

Use `bounded` versus `envelope` for upper-row comparisons, or `control`
versus `envelope` for the earlier worker path. Hash and renderer geometry
must match. Pair equality describes admitted simulation rows; the frame
samples do not certify per-ID physical display or GPU execution time.

Use `mixed400-serial` in a separate pair when comparing the complete work
with bounded source handoff. The same source produces the same 12,000 IDs
in 200 ms slices no earlier than the real media clock. The next tick is
issued only after the service finishes the prior tick and the GUI drains
its batch. The existing 64-row GUI drain, rasterization and natural expiry
still apply. The QA gate checks a single pending batch capped at 512 rows,
every activation in source order, no drops, complete source progress and
natural expiry. It reports deferred ticks, actual source-clock lag, peak
incoming and pending rows/batches, callback intervals and the wait from
GUI enqueue to last append. Use these alongside live rows and frame timing.
The serial mode allows up to 54 wall-clock seconds to observe departure
after a delayed handoff, with the same 30 seconds of source comments. The
ordinary fixed-workload result keeps its 48-second deadline and can fail
strict admission on a slow host.

```powershell
& $run -Executable $exe -Mode mixed400-serial -Worker bounded -Fixture $clip -ExpectedFixtureSha256 $sha -Result .\serial-bounded.json
& $run -Executable $exe -Mode mixed400-serial -Worker envelope -Fixture $clip -ExpectedFixtureSha256 $sha -Result .\serial-envelope.json -CompareTo .\serial-bounded.json
```

### Independent PID audio meter

Use the bundled 52-second AAC clip with `-AudioProbe` in a separate pair.
Keep this run separate from timing because the sampler adds work. The older
180-second reference contains only video. Always use the same EXE and AAC
clip digest in the two audio runs. The launcher passes the exact playback
child PID and verifies its EXE SHA-256, then waits for the sampler to be
ready before playback. The meter samples only single-owner sessions for
that PID on the default multimedia output. It does not read the endpoint
mix or change volume, routing or playback device settings.
Either fixed source mode can be used consistently across an audio pair.

```powershell
& $run -Executable $exe -Mode mixed400-fixed -Worker bounded -Fixture $clip -ExpectedFixtureSha256 $sha -AudioProbe -Result .\tone-bounded.json
& $run -Executable $exe -Mode mixed400-fixed -Worker envelope -Fixture $clip -ExpectedFixtureSha256 $sha -AudioProbe -Result .\tone-envelope.json -CompareTo .\tone-bounded.json
python .\summarize_mailbox_audio.py .\tone-bounded.json
python .\summarize_mailbox_audio.py .\tone-envelope.json
```

The sampler holds one active owned session and checks the exact PID on each
read. It scans endpoint sessions once per second while stable and retries a
missing or ambiguous session after 200 ms. An ambiguous scan or session
change produces a missing sample. Changes wholly between scans may escape
discovery.

An independent libmpv client requests `time-pos` asynchronously, with one
request outstanding. The recording carries the request and reply QPC times.
The analyzer brackets each meter read with those observed media values. It
does not assign a guessed media time or fill missing measurements. It reports
the first nonzero sample and consecutive below-floor observations within the
1–30 second feed. The sample period is 50 ms with explicit bounds on clock
and meter gaps. Exit code 3 means insufficient coverage and preserves the
report. Sampled meters do not establish speaker output or short dropouts.

### GUI and rendering phases

Run a separate matched ordinary workload pair with `-PhaseTrace` on both
invocations and fresh outputs. The same option can be used with the serial
QA flow to check instrumentation, with results kept separate from ordinary
playback and the audio sampler. Inspect `phase_timings.feed_after_1s` along
with the existing frameSwapped rows. Bounded histograms time GUI append,
frame callbacks, fallback and accepted worker reply application. Render
timings separately cover Qt window synchronization, overlay snapshot sync,
Qt render, overlay GL CPU calls, and atlas texture allocation/upload calls
with byte counts. The remaining overlay CPU covers draw submission and
other render work. Individual histograms cannot associate stalls across
threads on the same frame. GL call durations can include driver waits and
do not measure GPU execution or scanout.

Within `overlay_sync`, six mutually exclusive series cover snapshot and
upload-queue acquisition, atlas placement outside repack, repack search and
metadata commit, atlas page clear, tile painting, and the remaining work.
Image normalization and vertex or instance assembly remain in the last
series. Atlas bytes and repack attempts/successes are reported alongside.
Up to 512 feed syncs of at least 40 ms keep their six timings together and
report overflow separately. This makes it possible to inspect what occupied
a slow callback without adding unrelated per-series percentiles.

### One final atlas paint per page within a sync

The isolated candidate leaves the legacy placement and eviction decisions
in order. Once a page has a logical repack, that page's subsequent pixel
writes in the same synchronization are deferred. The render node clears
and paints the page once from the final resident rectangles before building
GL draw buffers. The CPU image is not sampled by the placement code.
Frames never carry a deferred page into another sync. The number of pages
is still limited to eight.

The fixed GL replay compares all CPU pages, viewport pixels and the exact
draw ID and rectangle sequence. It includes an empty snapshot followed by
fresh IDs, and requires a witness where logical rebuilds outnumber physical
page writes. The same package can test normal playback with the envelope
held fixed and a fresh result for each arm:

```powershell
& $run -Executable $exe -Mode mixed400-fixed -Worker envelope -Fixture $clip -ExpectedFixtureSha256 $sha -PhaseTrace -Result .\atlas-full.json
& $run -Executable $exe -Mode mixed400-fixed -Worker envelope -Fixture $clip -ExpectedFixtureSha256 $sha -PhaseTrace -CoalesceAtlasRebuilds -Result .\atlas-coalesced.json -CompareTo .\atlas-full.json
```

Use the same pinned AAC clip for the timing pair with the separate PID
sampler absent. The comparison rejects changing both the mailbox envelope
and the atlas policy in one pair. Review logical repack successes, physical
commits, actual ID eligibility and the slow-sync partition together.

### Live atlas checks on Windows

Use the Windows atlas QA package, its `SHA256SUMS`, and a single monitor at
DPR 1 with room for a 1280×720 video viewport plus application chrome. Extract
the binaries ZIP and point `$exe` at its `niconeon.exe`. Use the packaged
`sm90001.mp4` and `sm90002.mp4` as `$a` and `$b` and the two manifest
digests as `$shaA` and `$shaB`.

```powershell
$common = @{ Executable = $exe; Mode = 'atlas-live'; Worker = 'envelope'; PhaseTrace = $true
             Fixture = $a; ExpectedFixtureSha256 = $shaA
             FixtureB = $b; ExpectedFixtureBSha256 = $shaB }
& $run @common -Result .\atlas-live-full.json
& $run @common -CoalesceAtlasRebuilds -Result .\atlas-live-coalesced.json -CompareTo .\atlas-live-full.json
```

The probe waits for repeated rebuilding of one page during playback at
400 synthetic rows/s, then pauses and runs the short seeks using libmpv's
confirmed landings. A QA-only comment image shared at 20 ms intervals
keeps the seek witness independent of the capacity of a new raster.
The witness ID must still enter the snapshot and the submitted GL draws
only on the forward landing side. It also checks the same timestamp, hide/show at the
paused position, resize to a 1100×600 video viewport, zero, resume, and
A→B→A. A and B have different image and comment content. Both runs use
the same 4,608-row worker and fresh INI/SQLite stores.

At each checked draw, the probe matches resident snapshot IDs against
the submitted GL passes, rejects duplicate and foreign IDs, and verifies
the UV rectangle and sample tiles from actual GL textures against their
raster data. It reports tested sample counts, including the pages
rebuilt more than once in the pressure sync. Hidden playback must yield
an empty snapshot and no overlay draw during the checked swaps. These
checks use selected draw checkpoints and texture readback. The fixed
replay remains the full-screen pixel comparison. The live probe adds
deliberate measurement overhead and does not report a performance A/B.
