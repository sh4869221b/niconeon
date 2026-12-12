# Late text at a synchronized pose

Diagnostic only. The earlier README and FAULT describe archived tests.
This kit contains no player, clip, account data, font assets or session input.
Use PowerShell 7 with the unchanged **outer zip** from Windows runtime artifact
16598159981. Verify both published archive digests before extracting the kit.

```powershell
./run.ps1 -RuntimeArchive 'C:\qa\runtime-16598159981.zip'
python -B ./draw.py (Get-ChildItem -Directory results-* | Sort-Object CreationTime -Descending | Select-Object -First 1).FullName
```

The runner removes the stock executable from the isolated extracted runtime,
sets Windows QPA and disables Qt disk caches for each private child. Do not
launch the application from that archive. Never use -Hosted on the native
Intel test. The observer processes synthetic hashes, counts and timestamps.
A failed test, invalid run (2) and strict red (3) are different outcomes.
Do not count a collector exit of zero as strict acceptance.

The earlier application tests use a real QML playback clock. Here the actual
timeline, controller, Qt Quick render control, resident atlas, GPU submission
and framebuffer are exercised with deterministic moving inputs at 0, 17, 34,
60 ms after a late append at 1266 or a restore at 25033 ms. The update-worker
timer is off for these manual poses. No wall-time cadence or scanout is inferred.
Each draw must have its own synchronized pose. Each visible output must match
the GUI framebuffer and ordered IDs at that pose. Disjoint lane bands check
ink separately on partially entered and shared sprites. The driver records
readback and injected ordering-barrier durations outside the measured calls.

The two async arms use a single executable. No early text is supplied. In
*free* and *again*, the first three frames run without delivery barriers and
the driver requires eventual completion by the fourth. The first free opening
is process-first for this input. Prior library and Qt initialization is not
controlled. The other cases impose completion order explicitly. *Before*
publishes before GUI sync, *between* after sync and before draw, *claimed*
makes the GUI claim the latter publication first, and *after*, *two* and
*three* publish after one, two or three drawn frames. *Reset* invalidates
after the render claim but before GUI acknowledgement, then reuses the keys.
All frames are submitted, including blanks. Delayed recovery never erases a miss.

The experimental ticket is single-use and test-armed. It only accepts a
complete newly admitted cohort up to eight sprites, eight rows, 128 UTF-16
units per text and 512 KiB. Only the existing first sync of an established
consumer can offer it. A partial or mixed-residency frame, split batch,
DPR mismatch or stale consumer declines. The worker shares immutable QImage
handles. A single atomic decision assigns ownership. A winning draw uses the
ordinary atlas before GL submission. The GUI adopts the receipt exactly once.
This does not introduce a GUI text painter or a new wake. The counts bound
the extra operations, not Windows scheduling or arbitrary Qt calls. Immediate
GUI glyph fallback has no enforceable time ceiling and is not tested.

The archived status is intentionally still red. The non-exercised natural
branches, earlier forced misses, and the separate offscreen-QPA font mismatch
are not excused by success on Windows QPA. No motion queue, shutdown policy,
atlas size, playback schedule or production selection changes are proposed.
