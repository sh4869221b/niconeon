# Numbered synthetic audio through the pinned Niconeon QA executable

Reuse the exact Niconeon QA ZIP from artifact 16573945511 and the exact runtime
ZIP from artifact 16543439574. Nothing recompiles or modifies that player.
The new SDK observer starts and measures its own suspended test child only,
with the existing process-tree Application Loopback API and an isolated profile.

```powershell
./run-numbered.ps1 -NiconeonQaArchive ./audio-app.zip -RuntimeArchive ./runtime.zip -OutputDirectory ./results
```

The two 12-second AVI fixtures contain the same frames and numbered 20 ms audio
slots. The fault fixture deletes ID 99 and repeats ID 141 within the same length.
The new runner copies the stimuli under the exact old filenames accepted by
the pinned player. Launch receipts identify the actual fixture and the copy's
verified SHA-256. The experiment measures the central 10 ms of each numbered
slot after a single leading alignment pilot and requires the full trailer.
A 4 ms edge fault outside that window is beyond its demonstrated resolution.

The collector retains at most 4.8 MB of decoded test PCM in RAM. It writes only
packet receipts, decoded slot IDs, and scoped Job process/exit metadata. It
records the content result for each channel, QPC continuity, device positions,
and the Job lifecycle separately. All-zero device positions fail the strict
gate even with correct numbered content and QPC evidence. If an additional Job
member is observed, the report distinguishes verified names from unresolved
counts. A complete diagnostic observation is not itself a strict pass.

## Optional read-only calibration

The same two pinned clips and the same QA player are required. The helper still
emits the original numbered-signal receipt. The separate calibration receipt
contains the original alignment pilot's 400 Hz peak and central RMS, plus left
and right RMS and each band's strongest, second-strongest and expected bin at
nine fixed offsets (0, ±2/4/6/10 ms). It has 15 predeclared slots and 6
independent holdout slots. No raw waveform, device-wide signal or selected
best-per-slot offset is saved. The summary keeps all offsets and both groups.

A bounded worker observes session scalar and mute on the current default
multimedia render device only if a session belongs to the live launched PID,
unambiguously and by itself. A missing or inactive session is recorded as
unavailable. The pinned player does not expose internal volume or mute, so
these are reported as unavailable. The helper never changes session gain,
endpoint settings or playback parameters.

Uniform attenuation should retain the expected winning frequencies and
peak ratios in both groups at the original offset while reducing pilot and
band magnitudes. An offset explanation instead predicts a shared nonzero
offset restoring the expected bands, including independently held-out slots
on both channels. Mixed or inconsistent spectra can falsify both. Use the
clean and planted deletion/repetition cases to check that agreement would
preserve content discrimination. Calibration does not change the decoder's
threshold, sequence checks, packet clocks, or strict qualification.
