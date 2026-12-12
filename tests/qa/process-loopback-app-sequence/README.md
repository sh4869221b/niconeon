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

## Read-only level comparison

The separate level-comparison kit builds the same pinned main tree with the
disposable audio guard and six bounded libmpv property measurements. It also
builds a direct WASAPI renderer for the same two hash-pinned AVIs. The reference
reads the uncompressed 48 kHz stereo track in memory and feeds it directly to a
shared render stream. Both arms launch their own process inside the same
process-loopback capture harness. No raw playback PCM is written.

```powershell
./run-numbered.ps1 -LevelComparison -RuntimeArchive ./runtime.zip -OutputDirectory ./levels
```

Report the mpv volume and mute properties at named media positions, audio
output sample rate and channel count when available, the scoped Windows session
observations and the calibrated per-channel output. No volume setter is used.
If direct WASAPI retains the unattenuated pilot while the app stays near
0.2×, the result narrows the problem to the differences in the app's
playback path or stream format. If both are near 0.2×, inspect the factors
shared by the two streams and process-loopback route. Neither outcome alone
identifies a physical endpoint gain or proves playback continuity.

## Private Job and digital reference kit

Use the dedicated private-digital kit with the same runtime 16543439574. This
kit requires the level comparison command above. It reuses the two playback
binaries and two AVI controls from artifact 16582321540 unchanged. The new
observer verifies membership, PID, process and parent creation time, process
exit time, and image path and volume/file identity against handles pinned
before launch. It compares the Job's notifications with its final accounting.
An extra member qualifies only for the app arm, only once, and only for the
direct app's System32 conhost.exe. Unknown, unverified, abnormal, missing or
duplicate records fail closed. No system process list or image paths are saved.
A matching system file ID is an identity check, not binary attestation.

The digital control reads the synthetic stereo samples in memory through the
same coded AVI reader and the identical numbered-signal decoder. It neither
plays nor captures sound. The four live arms are unchanged. Compare levels.json
against digital/summary.json for per-channel pilot ratios to the decoder input.
Missing or ambiguous pilots remain unmeasured. Content mismatches or missing
timing can still give a nonzero runner exit, with per-arm receipts retained.

The original strict continuity gate still requires exactly one app process.
The separate verified-tree result additionally reports the identified console
case under the same content and timing requirements. A zero device counter
cannot pass either gate. Neither result demonstrates physical sound output.
