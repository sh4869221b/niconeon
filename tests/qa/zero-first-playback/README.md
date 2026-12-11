# Zero first-playback Windows QA

This test opens the synthetic `sm90001.mp4` through `ApplicationController::openVideo`, using real libmpv and the
production fetcher, comment worker, overlay controller and Qt Quick OpenGL atlas. The Niconico fixture is served on loopback.
The test controls only the media position read by the comment scheduler and when the HTTP response is released. libmpv must
independently play the clip, swap a Qt frame and report a real paused seek landing at 0 ms.

Each arm runs single and 24-comment fixtures with distinct IDs at 0 ms and one adjacent ID at 1 ms. Preloaded data must
produce an empty replacing result followed by a paused 0 ms poll; then the first playing poll is at 1 ms. The delayed
response stays blocked through a playing poll at 0 ms, then reaches the app at 1 ms. The test compares exact timeline
receipts, GUI snapshot IDs and visible-geometry IDs attached to actual atlas GL draws. GL receipts are the union of
IDs submitted at least once. They do not measure pixel color, physical presentation or first-swap attendance.
The paused seek back to zero must leave the timeline, snapshot and a subsequent atlas swap empty.

The negative control expects exactly the two preloaded cases to lose all opening IDs and retain the 1 ms ID.
The delayed cases and all four paused seeks must pass in both arms. The fixed arm must deliver every ID in all four cases.

Unpack the QA artifact. Download the separately pinned runtime and clip archives listed in `source.txt`. Extract the clip
alone and keep its filename `sm90001.mp4`. From PowerShell:

```powershell
./run-windows.ps1 -RuntimeArchive ./runtime.zip -Clip ./clip/sm90001.mp4 -OutputDirectory ./zero-results
```

The default is three alternating pairs. Run with `-SoftwareOpenGL` on hosted CI. The runner hashes the inputs and executables,
uses a private process directory, INI QSettings and memory SQLite, disables Qt shader/QML disk writes and mpv user config,
and removes its temporary files. The clip has a 320×180, 30 fps video stream and a synthetic AAC track. Audio output is disabled.
No standard application executable is launched.

The controller-only diagnostic runs the same loopback fetch, timeline, GUI append and snapshot checks without exposing
a scene graph. Its media clock and zero-seek landing are controlled by the harness. Run the same launcher with
`-ControllerOnly` for this evidence. It does not require or validate video frames, GL submission or native seeking.
