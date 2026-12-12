# Windows synthetic stream-clock diagnostic (#59)

Use the verified GitHub Actions ZIP from the isolated QA branch, extracted into its own directory.
Requires Windows process loopback support, PowerShell 7 and Python 3.10+ on PATH. No installation,
elevation, user media, endpoint controls, system loopback, microphone, Qt runtime or Niconeon profile.
Run from the extracted directory with a **new** output path.

```powershell
pwsh -NoProfile -File .\run-clock.ps1 -OfflineOnly -OutputDirectory ..\digital-check
pwsh -NoProfile -File .\run-clock.ps1 -OutputDirectory ..\direct-clock-pair
```

The first command is optional. The second runs the same offline checks first and **plays two 12-second
synthetic clips** on the normal default output at its existing settings. Only the runner's suspended
direct-render child is targeted with INCLUDE_TARGET_PROCESS_TREE. A verified single direct member,
matching process handles and no remaining children are mandatory. No PID, custom program or media
arguments. A private temporary directory is removed on exit. The only audio on disk is the known
generated input. Captured PCM is analyzed in bounded memory after collection and never exported.

## Read the evidence

Exit zero means the observations were collected and inspected. No product, output, device-clock or
continuity acceptance is granted. Read clean and fault separately under `live` in `live-results.json`.
Retain the per-arm receipts locally if a step fails. Never merge clocks or impute missing samples.

* `render` records the child stream, while `virtual_capture` records the process-loopback stream in the
  observer. Each IAudioClock uses its own GetFrequency and GetPosition. Only S_OK positions participate.
  Failed, inaccurate (S_FALSE), repeated and backwards observations are counted. The first-to-last OK
  span excludes failed endpoints. Nominal brackets index adjacent successful render samples in
  render-clock.json around each nominal source offset. They do not map a PCM sample to a DAC instant.
  The 8192-row cap, incomplete transfer, late padding and early zero padding must be inspected separately.
  Queue counts are observations around calls, not timestamps. Render stream channel levels are read
  before playback and after drain only. Each filled PCM buffer is compared before ReleaseBuffer.
* `packets` contains the independent positional, flag and QPC evidence from GetBuffer. Each detected marker
  links to its packet start plus an offset in frames. Examine marker trains separately from the numbered
  window. All-zero device positions remain unqualified even when both stream clocks advance. There is
  no physical sound, per-sample output-time or endpoint-volume measurement.
* The synthetic input is 48 kHz stereo PCM16. The original pilot, decoder thresholds and trailer are
  unchanged. The new diagnostic uses 7/5 amplitude in the numbered section only. Clean has IDs 0–179.
  Fault removes 99 and repeats 141 without changing duration. Both should match their own sequence,
  only clean should match clean. The independent BPSK landmarks start at 19200, 257280 and 518400 frames.
  The measured separations should be 238080 and 261120. The pilot-derived origin is an estimate.
  A missing/extra landmark or any spacing error precludes exact alignment. With at most 48 frames of
  error the level summary is still shown for diagnosis, labelled by step_alignment_exact.
* Each 400 Hz step uses the central 80 ms of a 160 ms block. Left/right peak input levels are
  (2000,8000), (4000,2000), (8000,4000), (6000,6000), (0,8000), (8000,0) PCM units.
  Compare fundamental and RMS against the offline unity control. A common ratio near 0.2 across the
  first three, small held-out residual at 6000 and quiet silent sides support a common linear change
  between buffer and captured samples. Different gains by level or side, crossfeed, or marker errors
  challenge that interpretation. This alone cannot localize a Windows mixer or driver.
* Offline controls include known 0.199 gain and 317 leading frames, sub-threshold 0.1 gain,
  a 960-frame cut after the numbered payload, erased and additional markers, and swapped channels.
  These controls verify the analysis, not Windows playback.

The CI workflow checks the pinned stimuli, SDK helpers, receipt mutations and real Job membership
with an idle child. It executes only the offline audio path. No raw signals or reports from a native
device are published.
