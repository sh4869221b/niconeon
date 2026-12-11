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
