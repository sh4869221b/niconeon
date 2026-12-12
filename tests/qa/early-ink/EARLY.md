# Windows early raster qualification, #65 only

In a new private folder extract this QA archive. Use the unchanged Windows runtime archive
16598159981 (outer SHA-256 98c4769418822036ace740e22b3354fa0dc4f4c31b84d2f7068bc976cd8bac43).
Use a single 100% scaling Intel display and PowerShell 7, with no video or account.
Run from the kit directory.

```powershell
pwsh -NoProfile -File ./early.ps1 -RuntimeArchive $runtime
if ($LASTEXITCODE) { throw 'Collection failed. Inspect each named gate.' }
$obs = @(Get-ChildItem -Directory -Filter 'early-*')
if ($obs.Count -ne 1) { throw 'Need one isolated result directory' }
python -B ./early.py $obs[0].FullName
```

Collection exit 0 only confirms observations. Comparison exit 3 rejects qualification,
including a missing cold frame. Inspect early-results.json, native.json, timeline.json and
the per-arm synthetic logs. Preserve all failing controls. Prior and candidate run the same
negative/positive tests. Prior must fail exactly the three held/overlap cases and the
real synthetic service opening. Timed CPU tests are separated from controlled barriers.
The package retains the independent native.ps1 and audit.ps1 baselines with all previous
checks, including offscreen. Do not use an offscreen plugin for the Windows application run.
The production app is never launched. Only service-worker and service-prior instantiate
ApplicationController, with a temporary INI and memory-only SQLite using synthetic data.

The GUI oracle comes from the exact prior kit. Desktop poses use the same IDs and explicit
single sync as known/cold. lead and landed add one earlier service response, either ordinary
or after a simulated seek. Both arms receive the same media clock and input. The test driver
models 50 ms intervals. Only the observed timestamps describe the actual lead. No waits in
the product path. The pose is artificially advanced for pixel comparison. firstInk and
windowInk retain the independent short deadline and first-visible timeline oracles.
Events report [first steady ns from scenario start, count], with -1 for absent events.
request/start/sized/paint/publish cover preview work; claim is GUI pickup. actual counts
new cold jobs. handoff is GUI publication, not renderer receipt. First grab uses the first
captured framebuffer with exactly one overlay sync. mismatch 1, 2 and 3 indicate a prefix
key/font, extent/DPR or joined-batch validation failure. No scanout, video or FPS claims.

The staged patch is relative to the original one-slot worker/preview branch. Eight entries,
512 KiB, one real oversized leader only, no extra request lane. On a committed playing tick
including a restoration, take the first cohort within 50 media ms, or the following interval
if that cohort is empty. Use the existing scan limit, filters, service response and GUI
admission. A matching flight can become real work only if every key fits; validate the
actual dimensions, output in normal priority order, retry invalid results in original
request order. Direct destruction still waits for any current Qt paint, and GUI still
measures text for layout. Cold work with no lead time cannot be guaranteed before the
first sync. Neither limitation is a new acceptance policy.
