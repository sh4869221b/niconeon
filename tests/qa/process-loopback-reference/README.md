# Windows process-loopback reference

This diagnostic uses two Windows SDK x64 executables and the system's current default
WASAPI render endpoint. It does not build or start Niconeon. It launches a fixed
sibling renderer with an in-memory 12-second, 48 kHz stereo tone and two markers.
Application Loopback captures only the suspended child's process tree after the
observer starts. No other process selector, microphone or device-wide capture is used.
The renderer has no console subsystem. The initial hosted control recorded a
console host in the Job, and the one-process requirement stays in place.
The binaries only write numerical statistics and Job metadata. PCM is never saved
by the Windows reference probe.

Run the unpacked QA package in an ordinary Windows session with an output endpoint:

```powershell
./run-reference.ps1 -OutputDirectory ./reference-results
```

The report keeps detected reference content, capture QPC timing, device position,
Job accounting and strict eligibility separate. A reference with audible-range
synthetic content and all-zero device positions is a useful diagnosis and still
fails the strict device-position check. The job trace uses a private I/O completion
port, verifies a PID's handle against that job, keeps only a basename and an
in-job parent association, and reconciles with final Job totals. Missing events or
short-lived identities are inconclusive. There are no settings or audio-service changes.

## Offline sequence controls

Use `python sequence.py --ffmpeg ffmpeg` to synthesize position-coded stereo frames
and run PCM, 48→44.1→48 kHz PCM and AAC plus resampling paths. The temporary files
contain generated tones only. An alignment pilot and numbered 20 ms slots end
with a distinctive trailer. The decoder samples the central 10 ms of each slot
and checks both channels at a fixed stride. The controls check actual changed
indices and the trailer. Signal detection at that resolution cannot certify
sub-slot changes or physical playback. The Windows reference generator still
uses the earlier two-marker fixed signal. The numbered sequence test is offline.
