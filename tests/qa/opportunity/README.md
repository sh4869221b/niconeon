# First visible ink after payload delivery and seek

This is an isolated Windows QA experiment for #65. Run from a verified extraction of
the kit. Keep the synthetic clip and outer CI runtime zip (artifact 16598159981)
unchanged. A single 100% scale monitor should fit the normal window. Leave it
exposed throughout. Use a new extraction for each invocation.

```powershell
pwsh -NoProfile -File ./run.ps1 -RuntimeArchive C:/qa/runtime.zip
python -B ./dense.py (Get-ChildItem -Directory -Filter "results-*").FullName
```

The collector checks both CPU suites, then runs twelve pairs of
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
dataset response if playback has already advanced. A single deferred intention can wait behind earlier real commands.
After actual landing, fully completed images can cross the overlay reset.
A job already started in this same cleared session may join the one real
replacement without a second raster cancellation. Actual user seek and
source resets still cancel older work. Both paths check the ordered keys
and compare the post-cull registered set, style and byte budget.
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

## Attribution

The original confirmed-arm activation check remains mandatory and is
reported independently of a successful earlier reservation. If a reservation
replaces every confirmed issue, activation_unobserved may remain true. Do not
interpret this alone as a missing image. A seek request alone does not
exercise the reservation. The summary follows a unique preview, its job and
publication, GUI claim, exact carried set and consumed images for the first
cohort of each origin. Match first_receipt and first_gl separately.
An interrupted marker only detects a preview observed cancelled at its
worker boundary. Ordinary dispatch markers include first-time work. A
replacement label requires a declined reservation and one more matching
start before the next independent batch. Other cases are unassigned.

## Equal-time entry trial

Each pair uses the same binary and one isolated process per arm. Timing uses
FIFO then entry, pixel checks use entry then FIFO. Reverse with -Reverse.
The two original opportunity summaries remain independent. The paired
analyzer requires the same oracle across both, both original gates, actual
exercise, one use of each accepted reservation, observed bounded work and
the fixed replay. Inspect paired.json even if a control misses. No ordinary
user input or production executable is accepted.

Only a complete group of 9 to 16 same-time rows with more than eight distinct
text keys is eligible for the experiment. The existing short preview checks
up to 16 rows. Shared keys use their fastest instance, ties stay stable.
At fixed origin, timestamp and playback rate, faster comments reach the edge
earlier. Leading transparent pixels vary, so actual alpha eligibility still
decides the result. The controller rechecks active rows, current priorities,
key order, style, dimensions, byte budget and consumer. A declined prediction
leaves actual work on the standard path. No extra image reservation exists.
A queued GUI opportunity follows the actual first node receipt and rechecks
the serial, binding, generation, consumer and remaining work. Ordinary
scheduling can win that race. Cancelled work keeps the worker occupied until
acknowledged. A later callback cannot request the old cohort by ID.

The reference in original.json comes from the authenticated synthetic traces
of 29331ee5, run 48959417539. It freezes the original receipt sync numbers
and projected nonzero-alpha windows. The replay asks whether the measured
leader set fits those windows. It cannot stand in for the new live draws.
Neither ordering can promise 12 new images on an initial already-visible
frame with only eight transfers. The original instantaneous, unannounced
cold failures remain failures.

## First receipt opportunity

At c8e2ddc2 the preview was ready at +0.75 ms in late-lead-timing,
but an ordinary pre-sync at +0.79 ms did not mark the overlay dirty.
By the first node sync at +35.41 ms ten IDs already had projected ink.
Eight fresh uploads in that sync alone cannot serve all ten. Retain
that negative control in the CPU test. At an existing GUI pre-sync,
mark the overlay dirty if the first matching batch is already awaiting
transfer, even if acquisition happened in an earlier GUI callback.
No timer or extra render-thread work queue is used. A clock jump across
the entire preview window has no speculative work. In that case apply
the same entry order to the actual, already registered group. Require
two real jobs, no preview hit and actual transfer before the second job.
The report distinguishes this case from eight preview hits and one
real job. If neither path ran, qualification still fails.

The worker CPU value uses GetThreadTimes kernel and user time inside
each job, in ns after conversion. Many sub-tick jobs can read zero.
Scheduling, thread startup and the separate conditioning pass are outside
these samples. Negative means unavailable. Wall timestamps retain the
process-wide steady clock. Count interruptions at build, later cancellation
at publication, actual claim and consumer transfer separately.
