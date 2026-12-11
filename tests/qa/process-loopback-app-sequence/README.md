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
