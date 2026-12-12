# Windows worker shutdown and delayed motion checks

This is a QA overlay for #78. Keep the product checkout unmodified. The workflow compiles each immutable source archive with a deferred CMake test target. Each test uses a disposable profile or a controller with synthetic input. Service tests use an in-memory store. No desktop input or user files are needed.

## Reference arms

| Mode | Commit | What the test establishes |
| --- | --- | --- |
| UNCHANGED_MAIN | `03c080b5b08caac9446f4648b16967850efe7db4` | Enabled-worker reference for a long tick at both loads and the explicit worker-off control |
| MOTION_ONLY | `ca6f3d4a935b7f8bcca53fa1d42c8f6f0ca8fe16` | Previous candidate and required negative control for the long tick |
| FALLBACK_FIXED | `d691e229cdb524298630bea318c3ccc11c99f721` | Corrected geometry and re-entry, both release orders and direct controller destruction |
| HISTORICAL_RASTER | `fa1e0c6805feaeb1a3f97dd35f13fd67c5498173` | Historical three-thread witness before the #78 shutdown changes. Its result covers that old test slice only. See the historical arm in [run 48954873846](https://github.com/sh4869221b/niconeon/actions/runs/48954873846) |
| INTEGRATED_HEAD | Pending #65 decision | Only run against a pinned source that owns all three workers |

The diagnostic workflow intentionally checks for specific failures on the reference revisions. A green workflow means the controls behaved as specified. Inspect `observations.txt`, test logs and JUnit files to identify actual failures. Require three repetitions and zero skips. Do not count a hard timeout as a detected failure witness.

## Enable the three-owner matrix

1. On a QA branch, add the exact reviewed integrated SHA as `INTEGRATED_HEAD` in the workflow environment, append that name to `ARMS`, and check its Git tree alongside the other arms. Verify the expected #65 raster and #78 motion deltas first. Never stage an ad hoc product merge in the harness.
2. Use the same Qt, mpv, test source, CMake entry point and Windows plugin for all arms. The archive digest, workflow SHA and binary digests go in the evidence folder. Replace the pinned runtime only as a separate reviewed input if its artifact has expired.
3. The CMake argument is `-DJOIN_PROBE=INTEGRATED_HEAD`. It selects both `join_gates` and `join_gap`. Bind `rasterOwner()` to the actual owner in the integrated source and verify the test enables the selected production raster path. Update only that QA adapter if ownership changes. Missing, shared, idle or disabled worker paths must fail the probe. Never substitute a third test thread for the raster owner.
4. For each of three runs require exactly one result for each release order below and one direct-destruction row. Add explicit workflow count assertions for 18 normal and three destruction receipts. Retain the original negative controls. For the integrated source all eight motion rows and both Qt fixture hooks must pass.
5. Repeat the full Windows CTest suite and the existing seek, DPR, stale generation, late reply, interrupted chunk, warning threshold and held-paint controls. Attach exact source, runtime, test and workflow identities. If only one worker exists or failure occurs before the fault is armed, record the missing coverage.

### Worker cleanup sequence

C denotes the comment/network/storage worker, M motion and R raster. The test discovers C at its actual command dispatcher and obtains the other two from the controller. It verifies distinct running threads outside the GUI, holds the unrelated global pool, opens a native window and requests close twice through the controller. Each worker holds a deferred QObject deletion on its own thread after its `finished` signal. This is a deterministic cleanup barrier. Releasing one worker must allow that owner's QPointer to clear while the other gates remain held.

| Release first | Release second | Release last |
| --- | --- | --- |
| C | M | R |
| C | R | M |
| M | C | R |
| M | R | C |
| R | C | M |
| R | M | C |

While any cleanup remains pending, require GUI heartbeat progress, a visible window and zero quit notifications. Once all owners are gone require one quit notification and an accepted close. Repeated shutdown must preserve that count. Also destroy the controller with cleanup pending, release in RCM order and require all owners reclaimed with zero notifications. The global pool remains occupied through all checks. Gate expirations fail the test. The historical paint-destruction witness alone intentionally times out its internal 500 ms paint gate. Its independent GUI release callback can only run after synchronous destruction returns.

### Additional work-in-progress controls for the integrated build

- Hold one real worker inside its own operation while the other two retire. For C queue a memory-store operation. For M pause between 128-row chunks. For R pause at the selected before-paint hook. Verify cancellation, no new admission and no stale publication after stop. Repeat with a result and wake already posted. Require a live Qt event loop and one final close after cleanup.
- For each worker extend one finite hold past the 2 s warning. Require the warning, GUI heartbeat and pending status before release. A permanently stuck worker must remain pending. Never detach or force terminate it. Hold two cleanup paths past a join slice and show the third healthy owner retires independently.
- Directly destroy a controller while the raster paint gate is held. A separate GUI event queued before destruction must be able to release it before the gate watchdog. No callback may target the dead controller. Repeat with obsolete generation and render-consumer rebind. Check the no-raster-start and explicit motion-off variants separately.
- Measure close request through last owner destruction and window close independently. A finite CI watchdog detects a hang. It does not define a production deadline or imply leak/race qualification.

## Motion continuity

`gap.cpp` uses the existing controller and a 640×360 viewport at 1×. It calculates the timestamp of a text witness from the observed width and speed, so its right edge starts about 240 ms from the viewport boundary. It sets the previous tick timestamp to model a 16, 200 or 450 ms GUI interval. It does not edit row geometry, change the system clock, sleep the product or introduce pacing. At 200 ms of movement the witness still intersects the viewport. At 450 ms it has passed the culling threshold. Check every other identity, snapshot counts and the inferred elapsed step on a second row. On the fixed arm, the next 200 ms update retires the witness naturally. The following update must resume on the worker with all 4,608 other IDs. This tests geometry retirement, not presented pixels.

## Interpreting the real playback measurements

The physical kit `16607388074` used a one-time injected 4,608 or 4,609-row burst at the first position callback at or above 1,000 ms. Only the larger burst fades a witness at 2,500 ms. The 2–10 s measurement window includes re-entry. This fixture cannot establish a minute of steady fallback or ordinary timeline performance.

Keep cached media position, estimated target-to-trigger, measured trigger-to-GL and trigger-to-Qt-swap deltas separate. A busy slot on the first tick would support the delayed-ACK diagnosis. A normal unoccupied slot does not exercise that fault. Require matching runtime, input, viewport, actual GL IDs and successful retirement before comparing orders.

For steady playback retain the number of GUI ticks, reply callbacks, local ticks and swap intervals. Report `gui_tick_plus_reply_total_us / phase.gui_update_duration.count` as amortized GUI microseconds per tick. Report summed GUI callback elapsed time over the measured wall span separately. This is a wall-time fraction and includes descheduling. Use `gui_reply_duration.count` to show changes in work placement. Local ticks are already included in the tick sum. Never sum percentiles or treat amortized time as a frame percentile. For a genuine per-frame combined distribution, record each non-overlapping callback's start/end and assign it to a common time window before aggregating.

Compare native Qt swap and new-video swap counts, p95, p99 and long intervals per measured second in the same display mode. Record each order individually. A repeated deterioration in either work or swap delivery warrants investigation under matched sustained input. The eight short pairs cannot define a numerical daily-playback threshold. Hardware GL calls, Qt swap signals, visible scanout and audible continuity are separate outcomes.

## Manual qualification after #65

Use the exact integrated Windows build on the physical playback setup. Keep the runtime, fixture, profile, viewport and display mode matched. Compare application and viewport behavior on play, pause, seek and resume, source changes, resize or DPI changes, and normal window close using CUA. Check for the first visible comments, unexpected early culling, stale sprites and a responsive close. Repeat with the representative timeline workload. Keep the 4,608/4,609 synthetic boundary check as a separate result.

Check audible continuity independently using the synthetic audio pulses and a listener. Record the output endpoint and audible gaps or repeats separately from mpv A/V telemetry. Mark audio continuity unmeasured if no listener can verify it. Preserve GL identity and swap receipts for the same integrated revision. Apply the three-owner shutdown matrix above to that revision as well.
