# Windows G1 — 1080p60 cadence only

Extract to a fresh folder. On a single normal monitor run PowerShell 7 with Python 3 on PATH.
Keep the window foreground, unoccluded and stationary. Do not launch the EXE directly.

    pwsh -NoProfile -File ./run-g1.ps1 -OutputPath "$PWD/trial1.json"
    python -B report.py trial1.json

The isolated child auto-opens one hash-locked synthetic H.264 1920×1080p60 clip
(960 distinct decoded frames, no audio) with 3 synthetic comments/s for the first 12 s.
It closes at media 14.5 s. The default G1 window is preserved. Source resolution,
actual player size, logical monitor size, DPR and reported refresh are separate.
For repetition use a fresh output name and identical monitor/window, archive and display settings.
No profiling toggle, synthetic wait for a worker, increased limits or altered pacing.

Each row contains begin, mpv render return, pre-render next-frame flags, return code,
last atlas GL call, node sequence, quads, positive-alpha intersecting bounds, lowest such
comment ID, its x, afterRendering and frameSwapped. Times are elapsed microseconds.
Samples contain elapsed us, media ms, pause, player FPS estimate, profile, target and
controller target, player width/height and DPR. All stream intervals use the timestamp
of the corresponding Qt frameSwapped in a ten-wall-second window beginning at the first
sample with media >= 2 s. New video excludes flags for redraw/repeat. Position change
is a conservative lower bound using a common anchor ID at consecutive overlay draws.
Anchor switches are reported separately. Draw submission and intersecting bounds do
not prove visible pixels. Qt swap signals are not physical scanout. Unsynchronized
or orphan events, unavailable video flags, window changes, software rendering,
multi-monitor or incomplete IDs require separate review. Exit 0 only checks collection.

## Authorized local clip only

Use a fresh directory outside Downloads and a local non-junction TEMP.
Do not put the input in the kit. Pass the approved SHA independently.

    pwsh -NoProfile -File ./run-g1.ps1 -OutputPath "$PWD/local1.json" -LocalInput $absolutePath -ExpectedSha256 $approvedHash

Only the authorized fingerprint, size and format are accepted. The launcher reads
the original through a read-only stream, verifies that same stream, rewinds and
copies to the owned sandbox, then checks the copy. The guarded executable checks
the copy again. The synthetic ID comes from the private working filename sm90001.mp4.
There are no edits to the source, network comment lookups, media excerpts or captures.
Audio remains null. Only the same early 14.5 s of playback are observed.
The 960-frame check is for the synthetic control only. Verify the input field is
local-pinned and use the same monitor and unchanged viewport for repeats.
