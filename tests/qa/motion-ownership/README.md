# Motion ownership control for #78

Windows-only diagnostic. The branch adds no targets to the app or its ordinary build.
The two processes compile the same probe. One links the unchanged controller from
`03c080b5b08caac9446f4648b16967850efe7db4`. The other links the historical
bounded-motion experiment `6f0856876b7442737d24e691492e228308127d27`
([previous Windows run](https://github.com/sh4869221b/niconeon/actions/runs/48859041621)).
The latter was built on an earlier renderer. Its original queue suite runs separately,
including 4,608-row overflow/re-entry, duplicate acknowledgement, SIMD cancellation
and delayed native cleanup. It is a feasibility control. Neither its fallback cost nor
an integration with #65 is qualified here.

Use the branch-scoped Windows workflow for the exact Release build and repetition.
It verifies the source trees, builds with UCRT64 and pinned Qt 6.12.1, and archives
the per-process Qt Test text, JUnit XML, source IDs, toolchain and SHA-256s. The tests
exercise real controllers, timers and worker threads under Qt offscreen. No player,
renderer benchmarking, profile, user data, or new frame pacing is involved.

- Gate the first dispatched worker call across ten real timer ticks. Mark the FIFO
  just before drag start and just after the last move. The difference excluding
  markers gives additional queued calls under stall. One fixed row per current
  drag call gives a logical payload lower bound, excluding Qt events, container
  allocations, setup, seek and result storage. The reference folds edits on the GUI
  side while a frame is outstanding. Zero extra queued calls still permits local state.
- Reset for seek, bind row zero to a different ID, then release. Require one old
  reply, no stale GUI mutation and two fresh replies. Check both commits. Current
  ignores the first fresh position and catches up on the second.
  Log the new frame's elapsed time to detect pre-seek time carried across epochs.
  Drain time includes all pending calls and test markers after release.
- Let the old reply reach the GUI queue before rebinding. Place a replacement
  just inside the cull threshold using an age within the 15 s seek window.
  When its first fresh reply removes the row, check for a retained GUI entry
  across three more empty worker responses. This measures ownership of an
  offscreen row and makes no inference about rendered pixels.
- Hold an actual completed cull for height 1. Restore height 480 before GUI
  delivery. Record whether the row survives. This isolates completion validity
  from the time the simulation finished.
- Close after drain or with a worker held. Current destruction calls quit/wait.
  The historical controller exposes an idempotent async stop. A queued GUI
  heartbeat releases the stall on return. An independent 750 ms rescue opens
  only the fixture gate if the GUI is blocked. Both paths must finish once,
  destroy the worker on its own thread and release the thread object. The 3 s
  check is a test budget. No running thread is deleted or force-stopped.

A green run requires reproduction of the current negative controls (linear queued
edits, stale viewport removal and GUI rescue) as well as the bounded reference
checks. It does not establish that main satisfies #78. Production integration
after #65 needs a matching per-flight ACK, coalesced row edits and generation
checks through GUI commit, plus stop admission, interrupt, asynchronous owner join
and application exit gated on actual cleanup. Any excess worker capacity policy
must preserve all visible rows. A permanent OS stall remains outside this test.
