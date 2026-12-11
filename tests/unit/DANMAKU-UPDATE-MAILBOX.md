# Isolated simulation mailbox experiment for #78

The test runs the existing `DanmakuUpdateWorker` in a `QThread` with a test-only
GUI endpoint. It never instantiates `DanmakuController` or a graphics backend.
The production application does not link or enable the prototype.

```powershell
cmake --preset windows-release -DNICONEON_BUILD_UPDATE_MAILBOX_PROTOTYPE=ON -DNICONEON_BUILD_APP=OFF
cmake --build --preset windows-release --target danmaku_update_mailbox_prototype_test
ctest --preset windows-release -R '^danmaku_update_mailbox_prototype_test$' --repeat until-fail:30
```

- The GUI keeps eight authoritative test row slots and coalesces edits by
  row. An earlier remove stays in the outgoing batch when the same number is
  reused, ahead of the latest upsert. Each batch has at most eight upserts
  and eight removes of fixed-size data. There is one queued, running, or
  unacknowledged frame and there are no per-edit Qt events. While it is in
  flight, the GUI stores only pending edit flags and at most 200 ms elapsed.
- An empty reset discards prior edits and elapsed time, invalidates the entire
  in-flight generation, and clears the worker before applying new data.
  Within a generation, per-row edit stamps protect both position updates and
  expiration. A retained or reused row is sent again before the next frame,
  including when the worker already removed the old incarnation internally.
- Qt semaphores hold either the worker queue or the real simulation result
  before publication. Stopping closes admission and requests interruption and
  event-loop exit without joining in the GUI action. Tests verify queued
  payload release, suppression after a running computation, rejection of a
  reply already posted to the GUI, and destruction in the owning QThread.

Eight slots are a test bound. Production integration still needs an explicit
row and byte policy, a bounded full transfer or documented rejection behavior,
application teardown that waits asynchronously for worker ownership to end,
and review of pause/rate/seek transition semantics. The prototype proves
cooperative stop at a reply boundary. It does not interrupt a stuck calculation
or establish real playback timing, GPU behavior, or issue-wide qualification.

## Opt-in controller integration on the QA branch

Configure with `NICONEON_BUILD_UPDATE_MAILBOX_PROTOTYPE=ON` and set the child
process environment variable `NICONEON_DANMAKU_WORKER=bounded`. Ordinary builds
and the default runtime do not select this path. The main-based patch is
independent of the #65 renderer QA branch.

The GUI remains authoritative for membership, row editing and snapshot
publication. The prototype's keyed coalescing contract now runs at the real
controller boundary. At most one typed Qt work item containing sync plus frame
is queued, computing or awaiting its exact acknowledgement. Upsert and remove
fold by numeric row key, keeping remove-before-upsert sticky until dispatch.
While a packet owns the slot, a row in the new delta rejects both that row's
old position/fade update and its old cull. Unrelated old results may still
advance normally. A full reset or a 513th distinct pending edit discards the
pending delta and advances the shared epoch, requiring an authoritative full
snapshot before reusing the worker. Empty resets can be sent while no comments
are active. Elapsed time is saturated at 200 ms while accumulating and cleared
on epoch change. Above 4,096 active rows the trial uses the existing synchronous
GUI simulation until a bounded full snapshot fits. It does not truncate the
active set or send an oversized worker command. This fallback's GUI cost has
not been qualified for production.

A request owns at most 4,096 fixed-size upserts (full snapshot) or 512 upserts
plus 512 integer removes (delta). A reply contains at most 4,096 row changes or
removes combined. The GUI stores up to 512 keyed edits or a reset marker. The
high-water metrics count logical payload bytes and records. Qt container and
allocator overhead, the existing GUI state and renderer storage, and OS
scheduling latency are separate. The existing CommentService queues are
unchanged by this simulation protocol.

The worker checks the epoch and stop flag between 128-row segments of real
scalar or AVX2 position updates and checks during mask and cull/fade work.
Cancellation discards the numerical reply and delivers an acknowledgement.
A partially updated old worker epoch is only reused after a full replacement.
A semaphore test stops after the first real numerical segment of a 384-row
frame, before the next segment, then invalidates the epoch or requests stop.
It verifies the exact processed boundary, no old position or cull output,
correct one-row replacement after epoch reset, owner-thread destruction and a
single thread finish. The fixed row caps bound the individual sync, sort and
allocation phases. This is cooperative cancellation at observed checkpoints,
not an absolute time bound for a defective allocator or OS thread.

The opt-in normal application shutdown stops simulation admission and timers,
requests interruption and quits the worker event loop asynchronously. The
application emits `readyToQuit` once after the service and the update owner
finish. The controller destructor retains its emergency join before destroying
the QThread. No `terminate` call is used.

### Windows targeted gates

```powershell
cmake --preset windows-release -DNICONEON_BUILD_UPDATE_MAILBOX_PROTOTYPE=ON -DNICONEON_BUILD_APP=ON
cmake --build --preset windows-release --target danmaku_update_mailbox_prototype_test danmaku_update_mailbox_controller_test application_controller_test
ctest --preset windows-release -R '^(danmaku_update_mailbox_(prototype|controller)_test|application_controller(_bounded_worker)?_test)$' -V
ctest --preset windows-release -R '^danmaku_update_mailbox_(prototype|controller)_test$' --repeat until-fail:30
```

The controller suite exercises a 20,000-dispatch burst with one in flight,
a stale cull versus remove/reuse of the same row or a viewport height change,
empty reset, oversized state fallback, pause/rate transitions with fade, and
close while a frame is queued
or running. The application suite runs both control and bounded worker modes,
including the existing #106 exact landing tests and an old-seek/source-switch/
hide-show regression using a loopback fixture. These headless tests cover the
controller contract. The G1 rendered text/position, real video/source switches,
resize/DPR, NG/Undo, and clean close/restart checks still require the final
native application artifact and hardware owner. Production admission remains
a separate decision after #65 and full #78 qualification.
