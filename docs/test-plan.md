# Migration regression and qualification plan

CTest is the test entry point. Current build recipes and sanitizer constraints are in
[build-and-validation.md](build-and-validation.md).

## Automated migration coverage

- Domain: filename IDs, Unicode/limits, profile defaults/overrides, bounded synthetic fixtures
- SQLite: split DB roundtrip, legacy cache migration, concurrent NG schema migration, migrated WAL reads during writes, simultaneous fresh and legacy WAL setup, raw-row preservation, migration failure rollback, platform paths, corrupt data and restart
- Filters: NG-first ordering, regex validation, persistence-before-memory, duplicate sync under a writer lock, single-snapshot startup during NG/regex replacement, regex insertion with stale local capacity including rollback and Undo retention, duplicate/new/latest/single-use Undo, stale Undo after another instance replaces a row, DB failure, empty values and shared capacity under concurrent NG and regex writes
- Timeline: zero/exact time, first playing tick after a paused 0 ms poll, 1 ms ordering,
  normal/pause/backward/seek15s window, per-tick cap before coalesce, stable ordering, transactional bounds
- Fetcher: two-stage local mock HTTP, request DTO/headers, response validation, anonymous user, redirects/trust boundary, timeout/cancel/replacement
- Service: network/cache/none, saved filters during cache startup/migration failures, fail-closed when data DB or filters are unreadable, queue saturation, latest pending open, stale generation/revision, queued shutdown, repeated start/stop
- Controller: file URLs, speed presets/settings, visibility, runtime profile and shutdown. Paused
  seeks cover 150 ms forward and backward, same position, zero, superseded events, timeout,
  failure, and visibility changes. The OpenGL fixture also checks libmpv's landing signal.
- Qt Quick Test: complete Main.qml import/load, Settings/About/Filter open/close, visible and clickable NG Undo toast over the player at scale factors 1, 1.5 and 2, native C++ types and license resources
- Preserved renderer tests: spatial grid, text width/seek lag, NG rollback, sprite cache.
  The OpenGL regression counts 384 wide raster receipts across bounded syncs.
  The next wide sprite is visible in direct frame-image composition and excluded
  from the full atlas while all shelves remain active. The test checks seek
  clearing, repacked and newly inserted pixels against the direct reference,
  and both near-exit texts on the first sync with the worker enabled and disabled.
  Node recreation checks two paused rows sharing a raster against their original
  pixels. Controller swaps check that the previous binding cannot leak pixels,
  including after a repack. Delayed receipts, rapid replacements, replay under
  deadline pressure and re-entry after an oversized exit share the same batch tests.
  The controller test restores 64 + 2 comments and checks the first handoff
  before a 120 ms step at 1× or 60 ms at 3×. It covers shared text, FIFO retries,
  fully protected batches, multiple displacements at DPR 2, an oversized pending
  image, and invalidation across seek, source and DPR changes.
  The sprite cache checks byte-budget boundaries, FIFO deferral, progress with
  an oversized first image, and exact pixels at fractional DPR.
- Packaging: single application executable, required licenses, AppRun local paths and Unicode/spaced arguments

On Windows, repeat `danmaku_motion_queue_test` and the existing raster handoff,
NG drop, seek and service tests. Exercise 512/513 pending row edits, 4,608/4,609
live rows, a delayed duplicate acknowledgement, epoch invalidation mid-update and
a replacement row whose first result is a removal. Use the independent probe from
`a220e6ba1e142151f07c18dae418f5a2dcb37616` for the original negative controls.
The probe's old main arm must still reproduce the defects. Hold the motion queue
through the shutdown warning, destroy a controller before release, hold worker-owned
cleanup after finished, and deliver a previously queued reply after stop. Verify the
GUI still dispatches events, cleanup runs once, and readyToQuit follows both worker
owners in either order. Occupy the entire global pool with unrelated work and require
both owners to retire before releasing it. Hold two worker-owned child destructors
at once and verify that a third healthy owner can still retire. A finite gate does
not qualify a permanent stall.

## Windows application and OpenGL qualification

Run the Qt Quick views, application, graphics and playback checks on Windows.
For the OpenGL tests, build with `NICONEON_BUILD_UI_E2E=ON` and run the `opengl`
CTest label with `NICONEON_REQUIRE_OPENGL=1`. A skipped backend cannot qualify.
Linux development builds retain unit, packaging, dependency and static checks.

G1 manual steps on the final Windows bundle:

1. Initial auto-load of a deterministic local fixture without reopen; confirm media time advances
2. Read actual synthetic comment text on screen (not just active count/FPS)
3. Pause/resume, seek forward/back/zero/same timestamp, hide/show; check text/position/sync
4. Switch file/session while fetching/preparing; reject old work
5. Resize/DPR, Settings/About and picker cancellation, NG drag/outside drop/Undo
6. Close/restart, preserve settings/profile, no orphan subprocess
7. Record artifact hash, OS, Qt/mpv, renderer, GPU/driver and exact passed/unverified scope

## Separate qualification

The migration does not certify all #78 runtime contracts: GUI sprite raster and inherited
renderer caches/queues remain explicit #65/#78 work. 60fps is a target, not inferred from
CTest. Real Windows GPUs, high-refresh/HDR, 8h/24h soak,
10k random seeks and clean end-user distribution licensing belong to #81–#85/#75.

Sanitizer results must say whether address/undefined/thread/leak checks actually ran.
Uninstrumented Qt/system-library reports need diagnosis; do not blanket-suppress application races.
