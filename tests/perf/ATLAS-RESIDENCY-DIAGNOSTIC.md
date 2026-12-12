# Isolated atlas residency diagnosis

The existing strict quality gate still rejects any unresident sprite
observation, incomplete work, expiry, failed raster, or observer overflow.
Do not include these diagnostic runs in frame-time comparisons. The experimental
allocator is opt-in and has no effect on a default invocation.

Run the helper from a **separate copy** of the validated candidate Windows bundle.
Keep the original signed Qt/libmpv runtime, fixture, fonts, hardware renderer,
1280×720 viewport and DPR 1. Use the exact same original 180-second movie.
For each 400/s timing run use 30 seconds of feed and 15 seconds of drain.

```powershell
.\real_render_profile.exe --video $fixture --output original-trace.json --cps 400 --duration-ms 30000 --tail-ms 15000 --text-mode unique --renderer atlas --worker on --expected-dpr 1 --atlas-residency-trace
python .\summarize_atlas_residency.py original-trace.json
```

Run the instrumented original first. The summary reads existing uninstrumented
raw JSON too. In those runs it can place aggregate sprite observations on the
timeline and join GUI-ready timestamps to first GL submission. It cannot
recover pre/post first-draw residency attribution without the new trace.

## Normal application with adaptive QoS

The `niconeon-atlas-diagnostic.exe` helper has the existing application's
adaptive QoS, lifetime, and admission logic. Copy it into a separate copy of
the same candidate bundle alongside its DLLs. Keep that trial's original
synthetic workload, media, viewport, and child-only `TEMP`/`TMP`. Use a new
JSON output path, `NICONEON_PERF_TEMP_PROFILE=1`, and
`NICONEON_RENDER_DIAGNOSTICS=1`. Add `NICONEON_APP_ATLAS_RESIDENCY_TRACE=1`
to that child's environment and launch the diagnostic executable. The opt-in
is rejected unless the isolated synthetic profile and render observer are
enabled. Use the same actual hardware/driver context as the control run.

Run `python .\summarize_atlas_residency.py app-profile.json` even if the app
exits with code 3. The offline summary joins admitted IDs to first GL draws and
counts missing IDs last observed unresident before leaving the active set,
still unresident at the trace cutoff, subsequently observed in another state,
or never observed unresident. An active-set exit alone does not identify
whether lifetime, viewport, or another controller transition removed it.
The trace and first GL submissions use the same renderer cutoff. QoS drops
before admission are separate from after-admission misses. Keep the existing
normal-app exact-ID criterion and do not combine this run with the profiler's
equal-work gate or use its timing for acceptance.

## Reading the evidence

- A legacy unresident observation is one distinct CPU-image-ready sprite that
  lacks at least one placed atlas tile after the allocation attempt, per
  observed render pass. Repeated renders of a single sync have distinct render
  sequences. Mixed marks a sprite shared by comments at different first-draw
  stages. Comment-pass counts and sprite-pass counts have different units.
- Missing CPU image, unplaced atlas tile, placement complete without a
  submitted draw, and successful draw are separate observations. A fallback
  frame-image draw with unplaced atlas tiles is explicitly counted. Neither
  the renderer diagnostics nor first GL submission measure physical scanout.
- Episodes group adjacent unresident render observations for an active
  comment. A gap in the active set counts as an exit. Another waiting state
  closes the unresident episode without counting it as a recovery. Open
  episodes are marked as censored; the interval from first to last observation
  is a lower bound, with zero valid for one sample. Final first submissions
  are joined by comment ID.
- The peak snapshot retains at most 16,384 active tile records. Area includes
  real source dimensions and sampling gutters. Active tile area greater than
  all eight pages proves insufficient simultaneous atlas area for those images.
  Area below that bound leaves packing and page locality to investigate. The
  offline per-page replay starts from an empty page, requires all active
  residents of that page, and compares protected-first and joint ordering. It
  is a counterfactual planning check, not evidence of what was drawn on the
  sampled frame.
- A separate JSON count marks attempts and viable plans for the experimental
  joint-order fallback. It runs only on an existing reclaimable-page attempt
  when the current protected-first planner admitted nothing. It keeps the
  existing page budget, text/pixel size, expiry, and active protections. The
  transaction is discarded if even one protected tile cannot fit.

Consider the joint-order probe after the original trace finds failed placement
with a viable alternative. Use the same command with a new output filename
and `--atlas-joint-repack`. Keep this comparison diagnostic. For quality
checks on the alternate packing path, use the usual pixel-suite invocation
with `--atlas-joint-repack` and without `--atlas-residency-trace`.

## Same-ID stage receipts

Set child-only `NICONEON_ATLAS_STAGE_TRACE=1` in addition to the existing
residency trace to record the high-unique, no-seek workload. The app still
requires the disposable profile and the dedicated profiler still requires
the regular atlas path, unique text and timing mode. Leave joint repacking
disabled. This observer is local to the diagnostic checkout at base 643e685.

Run `python summarize_atlas_stages.py app-profile.json` (or point it at the
dedicated JSON). The script joins admission and CPU raster/GUI timing to the
same comment and sprite in a single node. It records the GUI upload mailbox
enqueue and take, the node's accepted normalized image, and the first sync
in which all tiles are allocated. It separately joins the ID's contributions
to actual GL buffers and the calls that submitted every contributed tile in
one pass. The first actual submit is timestamped after the last such call.
Physical visibility, GPU execution and scanout remain outside its scope.

An ID can leave the synchronized active set while its last state is image
absent, unplaced, or placed. Those are observed last states, not a controller
expiry reason. The time between the last present and first absent sync is the
exit bracket. An ID still present on the final sync is censored at that
boundary. A raster completion can precede the controller's admission receipt.
Admission and worker preparation are therefore kept as separate clock events.

The trace rejects changed sprite keys, re-entry, more than one node, ambiguous
or missing observations, fallback submissions and capacity overflow. The
original dedicated and normal-app gates remain in the raw reports and are
unmodified. Stage granularity and observer overhead restrict this trace to
diagnosis. Compare actual ID populations before interpreting a paired timing
result.

### Pinned Windows handoff

Use the outer GitHub Actions ZIP 16504855750 from run 48750360009 as
`candidate.zip`, the original 180-second MP4 as `sm90001.mp4`, and extract
the diagnostic kit into a fresh directory. The kit does not contain nor
replace the production runtime. It verifies the candidate ZIP, matching DLLs,
fixture and its own executable before starting.

```powershell
py -3 .\run_windows_atlas_stages.py --candidate-archive .\candidate.zip --video .\sm90001.mp4 --output .\stage-400
```

Use 96 DPI, the same monitor, font, driver and normal-app window as the archived
control. When its Qt overlay size is available, pass `--overlay WIDTHxHEIGHT`.
Do not use the dedicated harness's 1280×720 requirement as a substitute for an
unrecorded normal-app overlay size. The wrapper reports actual Intel OpenGL,
Qt overlay dimensions and Windows native client geometry. The ready-to-run mode
feeds 400 unique comments/s for 30 media seconds, uses the original eight-page
atlas, and ends after 48,000 ms of wall time. A fresh isolated profile is
observed during startup and checked for cleanup.

The report accounts for offered, pre-admission exclusion, admission, IDs
without first sync, app-side releases without an observed sync, active-set
departure, unsubmitted IDs still in the last observed sync, and actual first
GL submissions. The original strict result and app exit code remain separate
from successful diagnostic collection. A timestamp after the last observed
sync cannot establish an actual exposure opportunity.

A last observed unplaced ID is assigned the same sync's area/allocator reason.
`active_area_over_budget` proves that the known active group did not
simultaneously fit eight pages. It does not identify which ID must lose.
`no_fit_at_page_limit` means the current shelves/repack left tiles unplaced
while using all pages and without an arithmetic area-overflow witness. This
is not proof that another packing could fit them. Otherwise the reason is
`unknown`. The trace stores no per-frame, per-ID event log.

### Independent capacity and shelf-gap contrasts

Use the same kit, runtime and video for both arms. Run control against one
variant at a time, with fresh directories. Run AB and BA separately before
interpreting timing, and keep the historical overlay dimensions fixed.

```powershell
$common = @("--candidate-archive", ".\candidate.zip", "--video", ".\sm90001.mp4", "--overlay", "1264x661")
py -3 .\run_windows_atlas_stages.py @common --mode control --output .\control
py -3 .\run_windows_atlas_stages.py @common --mode cap12 --output .\cap12
py -3 .\compare_windows_atlas_stages.py .\control .\cap12 > .\compare-cap12.json
# Use a separately paired control for the other variant.
py -3 .\run_windows_atlas_stages.py @common --mode shelf-gap8 --output .\shelf-gap8
py -3 .\compare_windows_atlas_stages.py .\control .\shelf-gap8 > .\compare-gap.json
```

Override the example overlay only with the archived Qt overlay for the target
comparison. The modes are exclusive and accepted only through the isolated
application profile with stage tracing. The 12-page arm changes only the
allocation ceiling. The other arm retains eight pages and, after an ordinary
placement/repack attempt, searches short shelf columns for the first remaining
tile. The search can place one tile per sync, with a transparent guard and
clearance from existing mapped tiles. It does not move existing mapped tiles.
A no-fit result in that arm remains a result of this bounded search.

The report records child-process working set (including the Windows-reported
peak), sampled private commit, the largest measured retained CPU atlas page
bytes, and the maximum atlas page count. A full 2048x2048 RGBA8 page is 16 MiB.
Nominal texture bytes inferred from that size are not a VRAM or driver memory
measurement. The CPU page count excludes a transient repack replacement and
raster image/cache memory. Process memory is sampled independently.

Report timing as diagnostic, including p95/p99/max of the fixed 20-second
window and of ID stage transitions. The pair tool reports every admission
and first-GL set difference; equal sets alone do not establish a performance
pass. Page batches are submitted in page order and changing a page assignment
can change the order of overlapping translucent sprites. The pair tool flags
first-submit page-mask changes and leaves cross-arm blend order and overlay
pixels unqualified. Before promoting a variant, hold a fixed snapshot with
overlapping and differently colored semitransparent sprites, compare ordered
quad IDs and captured pixels at the same media position, and verify seek/reset
and repeated cleanup. The shelf-gap test compares all CPU page bytes outside
the new rect/guard and verifies protected placement and reuse.

### Compositing order

The QA compositor treats the render snapshot vector as back-to-front, because
the existing frame-image path applies QPainter source-over in precisely that
order. Each sprite's nonoverlapping tile cores are emitted consecutively
before advancing to the next instance. Equal sprite IDs may be reused by
different comment IDs. Placement and render order are independent.

`ordered8` and `ordered12` retain the original allocator and reuse one VBO
upload for a flat, ordered stream each pass. Each run is one draw and texture
bind. Only adjacent quads on the same physical page may be merged. The
instanced path changes instance attribute offsets and the vertex path changes
the draw's starting vertex. Texture initialization/upload failure is handled
before the first atlas draw, using the existing frame-image fallback. The
diagnostic runner requires that the ordered atlas path actually issued the
natural loop's submitted atlas quads.

For renderer-only proof and timing, use the Windows replay from the same QA
kit and runtime. The test uses no player, source admission, raster worker or
normal profile and writes only a synthetic JSON receipt.

```powershell
py -3 .\run_windows_atlas_order.py --candidate-archive .\candidate.zip --output .\fixed-order.json --frames 120
```

The capacity witness uses the same ordered IDs, raster bytes, geometry and
alpha across the two layouts. It forces an 8-page repack which 12 pages can
bypass, checks complete submissions and full-image equality across the new
paths, checks an overlap point against the CPU frame-image reference, reverses
the logical order as a negative control, and repeats using the vertex fallback.
The wide cohort spans two physical pages and checks both sides of the seam.
The probe also distinguishes separated runs on the same physical page and
checks that the actual GL-call timestamps for the two IDs follow their run
order. Natural ordered-mode timestamps use the final issued run that contains
a tile of the ID. An empty snapshot and resubmission exercise retained textures. The fixed
alternating cohort times A/B/B/A, uses the same 256 quads in every sample, and
keeps pixel readbacks outside timed frames. The CPU renderer intervals include
driver submission. They are neither completed GPU frame latency nor scanout.
Texture and geometry uploads, staging heap capacity and retained atlas CPU
backing are separately reported; these are not measured driver VRAM.

For the natural workload, use the existing script with `--mode ordered8`
and `--mode ordered12` or compare `cap12` with `ordered12` to vary only the
submission order policy. Keep the Intel driver, overlay/DPR, verified clip
and rate fixed; use paired AB/BA where practical. The pair script reports
admission and actual first-GL set differences. Report the draw calls, quads,
geometry bytes and CPU percentile diagnostics independently of the equal-work
replay. Timing is exploratory when the adaptive admissions differ.

Ordered runs are a portable reference for the existing desktop GL / GLES
paths. A 2D array could preserve this same stream in far fewer draws, with
layer selection in the shader. A separate proposal would need a runtime
array-capability and GLSL probe, layer update/repack tests, bounded
allocation/growth with no simultaneous page/array duplication in steady
state, context-loss/cleanup tests, and full framebuffer equality against
the ordered runs before comparing measured cost.

### Opt-in array texture contrast for #65 / #71

The diagnostic uses the same snapshot order as the ordered-run reference, with
one indexed layer attribute per instance. It checks desktop GL 3.3+ or ES 3+,
the physical page extent and the array depth limit. All contributing quads
are emitted in one instanced draw. This is pinned to the diagnostic candidate
and the previous QA reference. Porting and revalidating against the actual
merge target is a separate gate.

No array is allocated before the first nonempty resident frame. A single
RGBA8 array grows from 1 to 2, 4, 8 and, for the larger arm, 12 layers. Unused
reserved layers are not uploaded. Growth releases the old name and uploads
only established pages from their canonical CPU images. A steady frame
updates only dirty layers; unchanged pages are left in GL. Layer capacities
and upload counts are reported alongside the requested bytes, placement,
render CPU and geometry bytes. The capacity times 16 MiB is nominal texture
storage, not measured driver residency. A driver may retain a deleted
allocation until prior commands complete. Process private bytes and working
set are independently sampled by the Windows natural-playback launcher.

The fixed replay checks complete same-cohort output, intrinsic color and
hover opacity, order reversal, cross-page wide tiles, growth/repack, a
one-layer cold start and reuse, and ABBA with 256 alternating quads. A
synthetic depth refusal, a rejection after eight successful layer uploads,
and a forced vertex path exercise the same-frame ordered fallback before
any array draw. Actual GL failure codes are recorded separately. GL does
not guarantee context state after GL_OUT_OF_MEMORY; synthetic checks do not
qualify physical OOM recovery. A reported draw error never triggers a second
overlay submission on that pass.

```powershell
py -3 .\run_windows_atlas_order.py --candidate-archive .\candidate.zip --output .\array-fixed.json --frames 120
$common = @("--candidate-archive", ".\candidate.zip", "--video", ".\sm90001.mp4", "--overlay", "1264x661")
py -3 .\run_windows_atlas_stages.py @common --mode ordered12 --rate 400 --output .\run-a
py -3 .\run_windows_atlas_stages.py @common --mode array12 --rate 400 --output .\run-b
py -3 .\compare_windows_atlas_stages.py .\run-a .\run-b
```

Repeat BA and run a separate pair at `--rate 40` for startup and low density.
`array8` versus `array12` varies the budget. `ordered12` versus `array12`
varies the submission method at the same budget. Natural receipts compare
the input rate and exact admitted/submitted sets, CPU p95/p99, and intervals
of 34/50/100 ms in the fixed post-start analysis window. Qt frameSwapped is
distinct from display scanout. Native runs reject unexpected fallbacks and
retain the receipts for diagnosis; fixed negative controls deliberately
exercise those paths.

### Capacity transitions and independent 2D pages

These arms exist only in the isolated stage experiment on the historical
candidate. The ordinary page limit stays at eight. No changes to comment
selection, placement, visibility, timers or lifetime are part of this test.

* `array12` is the original growth schedule. On arrival of page 9 it replaces
  an eight-layer array with twelve layers and resends all nine active pages.
* `preallocated12` reserves the full 192 MiB at first nonempty use. It uploads
  exactly the initial pages, then just dirty pages. This counterfactual shifts
  work to startup even with only one 16 MiB page of content.
* `samplers12` and `samplers8` bind the existing individual RGBA8 textures.
  One flat page attribute selects a statically named sampler via a switch
  with explicit LOD zero. No sampler array is dynamically indexed. Unused
  uniforms alias the first valid texture. The shader requires GL 3.3 or
  GLES 3 and enough fragment and combined texture units for the selected
  limit. Failure before submission uses ordered runs and fails the natural
  arm's single-draw gate. A draw error is recorded without a second draw.

Use the fixed replay command above with a fresh output file. Each measured
iteration requires a new renderer receipt and increasing frame sequence.
Check `capacity_transitions`, `named_pixels_and_fallback`, `named_sparse_and_reserved`,
and `named_timing_abba`. The two `colored_page_growth` cohorts add pages 8→9
and 9→12 with distinct colors, identical IDs and no repack. They check
whole-target equality to ordered runs and every page's expected color.
The first transition uploads 144/16/16 MiB respectively. All three send
48 MiB on 9→12. Separately `samplers8` repacks one page and uploads just
that page. The replay also checks rejected sampler capacity, rejected page
upload and forced frame-image fallback, with foreign sampler, active unit,
2D texture, pixel unpack buffer and row length in a private GL context.

For the natural experiment use the same verified runtime, media, overlay
and child-only environment. In the directory containing the runner scripts,
choose a new output prefix per pair and change the rate for a separate
400/s run. Stop on a collection error. Run the opposite order in fresh
directories and keep the comparison arguments in the original order.

```powershell
$common = @("--candidate-archive", ".\candidate.zip", "--video", ".\sm90001.mp4", "--overlay", "1264x661")
foreach ($mode in @("array12", "preallocated12", "samplers12")) {
    py -3 .\run_windows_atlas_stages.py @common --mode $mode --rate 40 --output ".\sparse-$mode"
    if ($LASTEXITCODE) { throw "collection failed for $mode" }
}
py -3 .\compare_windows_atlas_stages.py .\sparse-array12 .\sparse-preallocated12
py -3 .\compare_windows_atlas_stages.py .\sparse-array12 .\sparse-samplers12
```

Report first GL receipt from the profile clock and full-run texture costs
separately from the steady window. A natural allocation may coincide with
a repack or updates to earlier pages. Only the fixed transitions isolate
the expansion cost. CPU allocation timing covers different API wrappers
for arrays and Qt 2D textures. Inspect render CPU including state restoration,
first pass, uploaded bytes, process memory and Qt swap tails as well.
The byte counts describe requested storage and transfers. They do not
establish GPU residency, completed GPU time or physical display latency.
