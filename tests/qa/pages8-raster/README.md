# Windows pages8 raster diagnostic only

Main 727bf9e includes #111. A consumer change invalidates this single-consumer experiment.
The 2ea38bb observer originally ran on 3ccd607 before node rehydration.

Use Python 3.11+ and a fresh extraction. Keep the original compressed candidate runtime
artifact 16504855750 and the 180 s synthetic motion_sm9.mp4. The launcher enforces both
hashes, a child-only temporary INI/DB profile and disabled Qt/QML caches. No ordinary app
launch. All generated results remain local. Keep console logs private.

```powershell
python -B fixed.py $runtime ..\fixed
python -B pair.py $runtime $clip ..\ab
python -B pair.py $runtime $clip ..\ba --reverse
```

Fixed runs the same real controller, synthetic ID column, 1264x661 DPR 1, without media or GL.
Pristine uses the base libraries. Control and trace share one instrumented binary. The 17 and
34 ms **simulated** consumer cadences are separate deterministic tests. Each injects at 50 ms
with 17 ms movement and ordinary append passes. No worker or adaptive QoS in this control.
Require byte-identical per-ID CSV over the three variants for each cadence, including all
take ordinals and image hashes. Every ID must drain. Active at take is snapshot membership.
The CSV covers take. The test then drains the final GUI acknowledgement. See fixed.json.

Pair runs two serial 48 s natural app trials, worker on, high initial profile, null audio,
400/s for 30 s, original adaptive QoS, pages8 only. Use --rate 40 for a sparse control.
Use a new directory each time. A single arm is also possible with
`python -B run.py --candidate-archive ARCHIVE --video CLIP --output NEW --observer trace`.
The original stage observer runs in both arms. Trace enables the extra bounded raster
and handoff clocks. The stock archive is used only for dependencies. Verify the
successful process and temporary store checks in summary.json. A successful collection
allows loss, which must be read separately in strict_all_ids, disposition and pair.json.
A set difference rules out a matched-work comparison. No speed or presentation gate.

Each arm writes app-profile.json, summary.json and ids.csv. Source times are media ms.
Other stamps are steady ns relative to app initialization. -1 means no observed event,
blank means not instrumented. Each trace attempt records [start, ready, withdrawn, reason].
Reasons 0, 1, 2, 3 mean no withdrawal, active displaced, inactive displaced, and whole
stale batch retired. Up to 48,000 attempts, 12,000 unique keys, overflow fails. An active
reference can already be outside the viewport. The first bake in the original observer
may precede a re-bake. last_completed_ns is the last completion **observed**, possibly
withdrawn. Check the final attempt and take before calling it delivered. take_ns records
transfer under the existing mutex and node_ns records normalized CPU receipt at setFrame.
placed_ns is the first observed resident sync. first_gl_ns follows the page draw call.
No clock measures scanout. A later sync without the ID confirms departure from the sampled
set. Open-at-cutoff and never-sampled are separate. Censored observations must not be
treated as zero delays. The raw columns exclude names and audio from any other process.
