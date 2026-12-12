# Main-based named 2D sampler diagnostic

Windows QA only. Base 3ccd6078887ee5771853a21e0f4d9b6298cd6d88, tree 4020407268fe23afe05b30efb77ac28d42a104a2.
The build verifies that the QA branch leaves tracked product sources untouched. apply.py instruments
a second clean checkout. inputs.sha256 pins that generated build. Use the same diagnostic EXE for
all natural arms. The old e132fb9 branch used a different tiled/raster worker candidate, shader
and filtering. Its absolute timing and ID counts cannot form the other arm of this comparison.

## Parent-operated Windows procedure

Extract the kit into its own directory. Use Python 3.11+, the original runtime ZIP (Actions artifact
16504855750, SHA-256 40757536a1290a9cfb0dc829f3494eee613adaa682c2cef38ecc80c398583df0) and the
silent 180-second synthetic motion_sm9.mp4 (SHA-256
08146bc284b6aaf0d6975ce6b38e47e38e991dce09895a3a521953e5c2cbdc16).
The old app inside that ZIP is never launched. Run only through these scripts. Do not launch a
normal application as a control. All paths below must be fresh for each run.

```powershell
$runtime = 'C:\qa\windows-raster-candidate.zip'
$clip = 'C:\qa\motion_sm9.mp4'
python -B run_fixed.py --candidate-archive $runtime --output fixed.json --frames 120
if ($LASTEXITCODE) { throw 'fixed replay' }
foreach ($rate in 40,400) {
  $i = 0
  foreach ($arm in 'pages8','named8','named8','pages8') {
    $i++
    python -B run.py --candidate-archive $runtime --video $clip --rate $rate --mode $arm --output "$rate-$i"
    if ($LASTEXITCODE) { throw "$rate $arm" }
  }
  python -B analyze.py "$rate-1" "$rate-2" > "$rate-AB.json"
  python -B analyze.py "$rate-4" "$rate-3" > "$rate-BA.json"
}
```

Each natural launch uses 30 seconds of unmodified unique synthetic comments and a 48-second
wall-clock shutdown timer. High initial profile, normal adaptive QoS, worker on, normal QML,
libmpv null audio, DPR 1, 1264×661 overlay and Intel hardware GL are required by this native test.
The child uses temporary INI and SQLite files and disabled Qt graphics disk caches. run.py verifies
the archive, the EXE and DLL manifests, INI and both databases during playback, cleanup, and process
memory. Never use an ordinary profile or personal clip.

* pages8 vs named8 preserves main's existing page grouping (including order within pages), alpha-mask
  operation, and filtering. The first page takes the regular path. The shader uses separate uniforms
  and explicit mip zero only on desktop GL 3.3+ or GLES 3+, subject to both unit limits. It uses the
  same 2D textures. No texture array, migration, new display cap, text style or eviction rule.
* runs8 vs logical8 is a **separate** snapshot-order reference and one-draw experiment. Page order
  and snapshot order intentionally produce different overlapping pixels. Never compare these two
  contracts as equivalent. The logical fallback also walks contiguous runs.
* Optional capacity-only study compares named8 vs named12 (or pages8 vs pages12) at the same rate,
  with separate fresh output paths. Never infer pixel equivalence across page caps. 12 is test-only.
  The default reference stays at 8. There is no oversized tile splitter in this main revision.
* Fixed offscreen Qt Quick GL replay tests all four paths at 8 and 12 with ordinary first page,
  new pages, active replacement/repack, overlapping tinted transparent edges, reversed order,
  blank/restore and 256 alternating quads. It verifies all pixels per corresponding reference,
  IDs, order, upload counts, forced unit shortage, program rejection, vertex fallback and foreign
  sampler, texture and unpack state. It does not induce a real driver OOM or context loss.
  Timing rows are [sync wall ns, render-call wall ns, GL draw calls], with no blocking readback inside
  the timed repetitions. No presentation or natural playback timing is inferred from fixed replay.
* summary.json separates process CPU user/kernel time, sampled private bytes, working set, page CPU
  backing, nominal GPU page bytes, GL calls, and Qt frameSwapped intervals. No GPU timer, VRAM usage
  or scanout measurements. First GL time starts after fixture verification, just before app setup.
  A GL submission is neither proof that the quad intersects the window nor a measured scanout.
  Steady window starts 5 seconds after first submission and ends 25 seconds after it.
  Each raw frame row contains end ns, render-call ns, setFrame ns, upload-call ns, named setup ns,
  pages, uploads, draws, submitted, resident, active, unit limit, fallback, GL error and named flag.
  A zero sync on a repeated draw is excluded from sync percentiles.
* IDs use the exact sm90001-dummy-second-index ordering, 0-based with rate IDs per second.
  app-profile.json ids rows contain ever in snapshot, ever in snapshot with image, ever resident,
  first GL submission ns, sprite id, admission ns, first raster ready ns, first node receipt ns,
  first placement ns, last snapshot ns and snapshot sprite id. Missing times use -1. These are last-observed dispositions
  through shutdown. They do not prove expiry, user-visible loss, or the cause of a stalled frame.
  Bake timestamps record first preparation, even if a held raster is deferred and baked again.
  Stage delays only include IDs that reached both stages. Inspect the counts separately.
* Successful collection does not imply completeness. Inspect strict_all_ids, missed IDs, source and
  GUI losses, admission set and order, GL set, and the per-frame workload. Mismatched work disqualifies
  performance comparisons. Neither natural playback nor fixed replay alone qualifies any production change.
