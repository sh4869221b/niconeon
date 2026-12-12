# First visible ink after payload delivery and seek

This is an isolated Windows QA experiment for #65. Run from a verified extraction of
the kit. Keep the synthetic clip and outer CI runtime zip (artifact 16598159981)
unchanged. A single 100% scale monitor should fit the normal window. Leave it
exposed throughout. Use a new extraction for each invocation.

```powershell
pwsh -NoProfile -File ./run.ps1 -RuntimeArchive C:/qa/runtime.zip
python -B ./opportunity.py (Get-ChildItem -Directory -Filter "results-*").FullName
```

The collector checks both CPU suites, then runs twelve separate instances of
one instrumented executable. It validates all temporary profiles and cleanup.
The standard executable is removed from its scratch extraction before launch.
Only CI uses -Hosted and --hosted for software OpenGL. Native analysis requires
Intel GL on Windows. A collector exit of zero only establishes observation.
Analyzer exit 2 means invalid evidence. Exit 3 retains any strict first-visible
or synchronization failure and flags unexercised interventions. Zero applies
only to this natural synthetic test. The separate instant fully exposed
cold test, and the offscreen Qt font discrepancy, remain unresolved.

The 52 s 320x180 clip is sampled through 4.5 s, a seek to 25 s and playback
through 28.5 s. Timing and pixel readback have separate processes. Each uses
the same 25 IDs and GUI raster reference computed after playback. The
confirmed arm retains the previous worker. Direct requests an item update
from the GUI completion callback without a second queue hop. Lead adds
one read-only local lookup during a seek, plus a bounded list on the existing
dataset response if playback has already advanced. Only fully completed
reservations with exact ordered keys can cross the replacement reset.
Warm also conditions a worker with one independent multi-script width
measurement while playback is moving and the late data has yet to arrive.
That single Qt operation is non-preemptible. Report its cost and any
interference with player progress. Fresh payloads compare confirmed and
lead. Late payloads compare all four arms. No extra hold is introduced.

The summary retains first eligible sync, first actual pose, node receipts,
GL submissions, missing IDs, per-ID pixel witnesses and event windows
relative to admission. Markers in those windows describe all nearby work.
A publish marker precedes a release store and a claim marks GUI acquisition.
A marker alone does not identify a successful hit. Use the per-ID receipts
and first GL join. Video callbacks use the latest observed player position.
No physical scanout or audio inference is supported. The direct arm still
requires a GUI opportunity and a render sync. The cold worker cannot cover
an unknown text requested after its first eligible synchronization.
