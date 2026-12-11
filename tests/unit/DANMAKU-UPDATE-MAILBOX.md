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
