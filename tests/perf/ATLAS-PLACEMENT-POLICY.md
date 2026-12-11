# Isolated adaptive-QoS atlas placement trial

This experiment keeps eight 2048×2048 atlas pages. Use the diagnostic EXE in a
separate copy of the Windows candidate bundle. Use an absolute fixture/output
path, the synthetic source, a child-only temporary profile, and the same
window, driver, font and 180-second fixture as the original trials. This mode
is available only in the performance build with the isolated synthetic profile.

```powershell
$env:NICONEON_PERF_TEMP_PROFILE = '1'
$env:NICONEON_RENDER_DIAGNOSTICS = '1'
$env:NICONEON_APP_ATLAS_PLACEMENT_POLICY = '1'
$env:NICONEON_AUTO_VIDEO_PATH = $fixture
$env:NICONEON_APP_PROFILE_OUTPUT = $outputJson
$env:NICONEON_AUTO_EXIT_MS = '48000'
$env:NICONEON_SYNTHETIC_COMMENTS = 'ramp'
$env:NICONEON_SYNTHETIC_DURATION_SEC = '30'
$env:NICONEON_SYNTHETIC_BASE_PER_SEC = '400'
$env:NICONEON_SYNTHETIC_RAMP_PER_SEC = '0'
$env:NICONEON_SYNTHETIC_MAX_PER_SEC = '400'
.\niconeon-atlas-diagnostic.exe
python .\summarize_atlas_residency.py $outputJson
```

Set `NICONEON_APP_ATLAS_MIXED_FIXTURE=1` for a separate synthetic trial with
shared text at the same raster size, the same text at a different raster size,
and unique text. Unset it for the previously used all-unique fixture. Use
child-only environment overrides so the next control run has its own settings.

For a separate mixed-fixture stress witness, also set
`NICONEON_APP_ATLAS_POLICY_TEST_PAGES=1`. Only the synthetic placement trial
accepts this reduced budget. Run the same 400/s, 30-second source and 48-second
wall-clock exit with the same video. The output explicitly records the page
budget. Run `python .\summarize_atlas_residency.py --require-placement-pressure
$outputJson` (one command line). The check requires successful exact-ID
accounting and a pressured source-tick cohort where a reuse-priority ID was
adopted and a regular candidate was skipped. The summary includes the first
such cohort in actual attempt order. It also records the sprite ID to distinguish
same-text cases that use different raster sizes. Unset the test budget for all
normal eight-page trials.

- Original source QoS, raster admission, motion, and viewport rules are used.
  The prototype considers only candidates whose images are already available
  at their first render-ready synchronization. It never waits for a later
  placement opportunity. Retrying a source suffix or an outstanding raster
  completion is still part of the original source/raster path.
- Within the render-ready subset of a single identified source tick, try
  original order first. If any candidate fails the full atlas placement plan,
  prefer exact reusable raster IDs (already placed, or repeated in this subset)
  and preserve source order within priority groups. Priority expires after one
  existing source polling interval (50 ms after delivery). Candidates that
  miss the interval still receive their original-order single placement attempt
  when raster-ready, without new waiting. A coalesced result without individual
  tick provenance gets no cross-comment priority. An existing cache
  raster ID includes the text, font pixel size and DPR; cache invalidation on
  font changes also replaces the ID. Equal text alone gives no priority.
- The render owner prepares all tiles of a sprite in bounded shelf metadata
  before changing its atlas images. It may reclaim currently inactive tiles
  while keeping prior live residency, including accepted comments that move
  off the edge. Selections keep the existing per-page rendering policy. A
  capacity rejection is terminal for the display instance, even if a later
  frame has space. The GUI hides matching rejected instances from snapshots and hit testing
  through a nonblocking drain of a capped mailbox on the existing observer timer.
  The simulation keeps its original bounded-lifetime expiry; the drain does
  not post extra simulation-worker edits for normal placement skips.
  A candidate awaiting its placement disposition cannot start a drag or an NG
  drop. Adoption enables the ordinary interaction path.
- In a no-seek trial, source admitted IDs must equal display-adopted IDs plus
  intentional capacity skips. First atlas GL IDs must equal display-adopted IDs.
  Raster failure/expiry/remaining work, duplicate identity, lost residency,
  unexpected frame-image fallback, and observation overflow still fail. The
  separate exact-work `real_render_profile` timing mode retains its original
  ID and quality gates. Capacity skips cannot pass the original 400/s gate.
- Run matched 100/200 controls, 400 all-unique and 400 mixed. Inspect the
  exact IDs as well as the counts. Use separate functional trials for seek,
  visibility, zoom/DPR changes, and shutdown. This prototype has no additional
  raster wait and does not establish physical presentation or GPU qualification.

To diagnose the base allocator without changing decisions, leave placement
policy disabled and enable `NICONEON_APP_ATLAS_RESIDENCY_TRACE=1`. Newly traced
allocation syncs report logical viewport intersection of any instance sharing
a sprite, counting its entire physical tile set once. The disjoint `near_entry`
class counts a conservative right-side strip of 64 logical pixels on visible
lanes. The rectangle uses the full logical sprite, so it may include transparent
pixels. These are area estimates, not shelf feasibility or a rule for early
admission. Trace trials are diagnostic only.

## Terminal placement reason diagnostics

In the reason QA artifact, add `NICONEON_APP_ATLAS_REJECTION_REASONS=1`
to the isolated placement run above. Use the existing Windows candidate
runtime archive from run 48750360009, artifact 16504855750. Verify the QA
helper SHA-256 manifest, replace only its `niconeon.exe` with
`niconeon-atlas-diagnostic.exe`, and run in the fresh extracted copy. Leave
all policy, page-budget, renderer and font settings fixed. Use the original
180-second synthetic clip and the same 400/s all-unique and mixed inputs,
30-second feed and 48-second process timer. Separate the normal eight-page
arms from the optional one-page mixed witness.

Run `python .\summarize_atlas_residency.py --require-rejection-reasons $outputJson`.
The existing exact admission and first GL rules still apply. The parser
checks the evidence for each exact terminal capacity-skip ID, including
zero skips, and returns nonzero on an incomplete or inconsistent record.
Only the final attempt in actual priority order contributes. Successful,
duplicate and backing-allocation outcomes keep their existing meanings.

- `oversize_tile` uses physical tile dimensions, including any source tile
  border, against one empty page.
- `area_limit` proves the pre-attempt protected tiles plus all needed
  candidate tiles exceed the effective page budget. It deduplicates physical
  tile keys and excludes inactive pixels and rolled-back partial placements.
- `shelf_geometry` means existing shelves and the page budget could not
  accommodate the candidate and there were no eligible reclaimable pages
  on the failing tile. Another packer or layout may succeed.
- `recovery_exhausted` means the existing bounded per-page recovery
  exhausted eligible pages on the failing tile. The current policy has no
  additional time cutoff or cross-page solver. A repack miss under budget
  does not establish impossibility.
- Invalid evidence makes the diagnostic fail. Rejection counts do not
  convert skips into original all-work acceptance. Timing with this
  observer enabled is for diagnostic use.

Reason collection is compiled only with `NICONEON_BUILD_ATLAS_REASON_QA=ON`
and activated only by the isolated profile above. You can use the new binary
with the reason variable absent as an additional overhead control.

## Free-rectangle comparison candidate

Use the new free-rectangle QA helper on a fresh extraction of the same
Windows runtime, with the checksum-verified original clip and the same
1280×720/DPR 1 overlay, seeds, source rate, fonts, renderer and 48-second
deadline. Use the same EXE for the shelf and free-rectangle measurements.
For shelves leave `NICONEON_APP_ATLAS_FREE_RECTS` unset. For the candidate
set it to `1` along with the existing placement policy and rejection
reason variables. Preserve both raw JSONs and the launch provenance.

```powershell
python .\summarize_atlas_residency.py --require-free-rectangles free.json
python .\summarize_atlas_residency.py --compare-allocators shelves.json free.json
```

The comparison checks observed offer count, geometry, policy budget and
actual admission/submission ID sets. Verify the clip, EXE, source modes,
runtime and driver digests independently. Same ID sets alone do not qualify
a timing claim or the original full-work gate.

The candidate keeps every protected texture rectangle fixed and rebuilds
free geometry from those physical rectangles at a placement sync. The
deterministic ranking uses short-side slack, long-side slack, page, y, x.
All overlapping free rectangles are updated when an area is occupied.
A successful placement batch retires obsolete atlas mappings on touched
pages. The sprite CPU cache remains available. Painting replaces the old
pixels, including transparency, inside each newly occupied rectangle.
Whole-sprite trials commit together; rejection leaves the prior atlas
untouched. Already displayed sprites retain their source order and
protection. The same-raster priority policy and deadlines still apply.

The eight-page cap, 512 free rectangles per page, 2,048 scratch rectangles
per update and 1,500,000 geometry tests per sync bound the trial. Speculative
placement reserves half the remaining tests for the real priority pass.
A search cap is reported separately from dimensions, area proof and a
completed geometry search. The predicate budget is separate from cost
of metadata reconstruction/sort, raw diagnostics, CPU painting and GPU
upload. Review observer timings, copied/invalidated mappings and upload
bytes along with exact dispositions. Pixel and physical workload checks
remain part of the native comparison.

## Shelf backing delta candidate

The delta candidate keeps the shelf planner, source priority, page limits
and all chosen destination rectangles. The public QA package contains both
modes. Run two arms with the same hash-pinned Windows runtime, EXE, video,
synthetic input, font, 1280×720/DPR 1 and native backend. For the control
unset `NICONEON_APP_ATLAS_BACKING_DELTA`. For the candidate set it to `1`.
Both arms require the placement policy and reason observer. Keep
`NICONEON_APP_ATLAS_FREE_RECTS` unset in both arms.

```powershell
python .\summarize_atlas_residency.py --require-rejection-reasons --compare-backing full.json delta.json
```

At a shelf rebuild the candidate clears the complement of the final tile
rectangles. This covers stale texels whose mapping has already been
retired, including outside source margins that linear sampling can see.
Tiles with a current source mapping at exactly the same destination stay
byte-for-byte. Changed tiles overwrite the entire rectangle in Source
mode, including transparent texels and guards. All source images are
immutable during this commit. Oversized or incompatible region plans
fall back to the full CPU rebuild. Limits are 512 destination rectangles
and 1,024 region rectangles. GL still receives a full dirty page.

The observer separately reports planned rebuilds, delta fallbacks, retained
tiles, measured CPU region/clear/copy times and bytes. The sync series keeps
one positive sample per render sequence and counts later zero-work draws,
duplicate positives and invalid entries separately. Compare observed IDs,
backing work and time independently. An adaptive pair with differing
observed IDs cannot establish an equal-work speed improvement. The
existing original 400/s full-completion qualification is separate.

## Fixed eight-page backing replay

The Windows replay kit uses the candidate runtime from artifact `16504855750`
and one QA helper for both modes. Verify its `SHA256SUMS`, unpack a fresh copy
of the runtime, and run with PowerShell 7 and Python 3.11 or later.

```powershell
& .\run_windows_atlas_backing_replay.ps1 -RuntimeDirectory $runtime -Replay .\atlas_backing_replay.exe -ResultDirectory .\backing-replay-full-first
python .\compare_atlas_backing_replay.py .\backing-replay-full-first
```

Repeat with `-DeltaFirst` and a fresh output directory to reverse the
full/delta/footprint order. The launcher checks Qt and libmpv DLL digests,
stores the helper SHA-256 and keeps all six raw runs and their logs. It does
not change display settings. There is no clip, font or application profile
dependency.

The fixed input uses 40 sprite instances and an eight-page, 2048×2048 shelf
atlas at 1280×720/DPR 1. Each step replaces four retired IDs on one full page
and keeps one tile at the same physical coordinates. All modes must adopt
the exact new IDs and submit every active instance. The comparator verifies
physical shelf and per-frame submission fingerprints, draw counts, and GL
upload bytes. The readback pass verifies 17 identical full RGBA images and
known opaque, transparent, alpha blend and subpixel boundary witnesses. It
also checks the complete CPU backing of each rebuilt atlas page byte for
byte by digest, including pixels hidden from the viewport.
The timing pass renders without readback and repeats the same steps beyond
the readback prefix. The first 16 rebuilds warm up both modes and 112 are
compared at a 33 ms target interval from each actual start. Overruns appear
in the actual start interval data and never trigger catch-up frames.

The footprint arm uses the same painter as delta and remembers physical
rectangles written to each page, including retired mappings. It clears the
old footprint outside the next placements. Placement widths alternate so the
replay must clear some stale strips and verifies those strips in the backing
digest. The history stays bounded to 1,024 rectangles. Unknown or overly
fragmented histories trigger a complement clear, which re-establishes the
new footprint. The report measures history updates separately, records
exact cleared bytes, and verifies identical sprite-copy and GL-upload work.
Row-copy alone was a separate experiment in run 48792345892. The normal app
and GL upload path keep their prior behavior.

## Footprint in the isolated playback application

Run two fresh copies of the conventional 8-page, 400/s all-distinct
30-second feed and 48-second deadline described above. Both arms use the
same diagnostic EXE, driver, fixture, target at 1280×720/DPR 1, and ordinary
isolated playback. Both enable `NICONEON_APP_ATLAS_BACKING_DELTA=1` and the
shelf reason observer. Set `NICONEON_APP_ATLAS_BACKING_FOOTPRINT=1` only in
the candidate child environment. Run the parser below, then repeat in the
opposite execution order. Save the actual EXE, fixture and runtime hashes by
run.

```powershell
python .\summarize_atlas_residency.py --require-rejection-reasons --require-matching-work --compare-backing delta.json footprint.json
```

Review exact admission and GL ID sets before comparing timing. A difference
is useful as an adaptive workload observation. The app reports the
atlas placement remainder, clearing, copying, delta planning and history
updates in distinct CPU time spans, with resident-history rebuild and
fallback counts. Copy and clear byte totals are separate from GL upload
bytes. Equal offered load alone does not meet the original complete-work
gate or establish the effect on pacing.

Report sync, backing clear/copy/plan, GL upload CPU, draw CPU and frame-control
time independently. Delayed GL timestamp results include sample, skip and
invalid counts. Offscreen pacing measures the harness on this OpenGL driver.
It does not measure app playback frame swaps, display scanout or adaptive QoS
admission. Keep the normal 400/s hardware run and complete-work gate separate.
