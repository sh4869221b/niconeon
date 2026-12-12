# C++23 application architecture

`niconeon` is one Qt process and one application executable. There is no subprocess,
stdio transport, JSON-RPC dispatcher, duplicate protocol DTO, or service-style core boundary.

## Layers

- `domain`: value types, validated limits, runtime profile, basename video-ID extraction
- `comments`: asynchronous QNetworkAccessManager lifecycle, API JSON decoding, immutable sorted dataset, cursor, synthetic fixtures
- `filters`: ordered NG-first/regex-second matching and persistent-first mutation/Undo
- `storage`: thread-confined Qt SQL connections and existing profile/cache migration
- `app`: GUI ApplicationController and bounded asynchronous CommentService facade
- `playback` / `danmaku`: retained libmpv and sprite renderer integration
- `ui/qml`: layout, styling, visual state, dialogs, trivial display formatting, signal forwarding

QML contains no HTTP, JSON parsing, database access, player state machine, timeline,
regex matching, scheduling, QoS decisions or renderer ownership. Main.qml forwards
commands to ApplicationController; typed worker results never pass through QML/JSON.
The retained renderer takes a QVariant view adapter constructed in bounded GUI chunks.

## Thread and ownership table

| Owner | Owned resources/work | Boundary |
|---|---|---|
| GUI | ApplicationController, settings, presentation models, user commands, renderer controller | Lightweight state/notifications; no HTTP/large JSON/SQL/filter matching |
| Comment worker QThread | QNetworkAccessManager/replies/deadline, JSON decode, one timeline, FilterManager, two SQLite connections | Commands and typed result signals; all SQL created, used and destroyed here |
| Retained danmaku update worker | SoA simulation state | One bounded motion request through matching GUI acknowledgement |
| Qt Quick render thread | libmpv render context, FBO, textures/buffers, rendernode draw | No network/DB/JSON. mpv GL state reset before Quick composition |
| Future raster workers | Whole-comment raster / shaping | #65 blocking follow-up; existing GUI raster is explicitly not qualified |

Network and parsing/storage share one non-GUI worker in this migration. HTTP is asynchronous;
JSON and SQLite can delay other worker commands, but never synchronously execute on GUI/render.
This deliberately avoids a proliferation of unbounded background tasks. Future splitting
requires measurements and the same bounded admission contracts.

## New queue contracts

| Queue | Capacity / producer → consumer | Overflow / cancellation |
|---|---|---|
| Application commands/results | 32 admitted commands, GUI → comment worker → GUI acknowledgement | Mutations reject with visible busy error; admission released only after GUI acknowledgement, bounding queued results too |
| Latest open request | One coalesced pending open in GUI | Newer navigation replaces it even when command queue saturated. Old generation invalidates immediately |
| Latest runtime profile | One coalesced pending profile in GUI | Retained under saturation, admitted before subsequent ticks; shutdown discards it |
| Tick requests | One in flight + one pending latest tick | Coalesce pending position, retain seek flag; revision rejects old seek/visibility result |
| HTTP | One active reply, 1 MiB read buffer, 64 MiB accumulated response | Abort previous on new load; 15s total stage deadline (test injectable); oversize/error/redirect fail closed |
| Dataset | At most 250,000 comments / conservative 64 MiB serialized budget; 16 KiB text, 1 KiB IDs | Reject malformed/oversize dataset with error; cached fallback or empty dataset keeps local video alive |
| Worker tick batch | At most 32 input ticks / 250,000 output records | Explicit transactional failure before cursor commit; production facade emits single coalesced ticks |
| GUI render preparation | Two immutable result batches; at most 64 records converted per drain | Excess batch is dropped with perf/QoS accounting; pending data cleared on seek/hide/new video |

Filters are limited to 10,000 entries, patterns to 4 KiB and IDs to 1 KiB.
No arbitrary method-name or JSON parameter dispatch remains. Filter mutations preserve
persist-first ordering: a failed DB write cannot change in-memory filters or Undo.
Regex execution uses PCRE2 limits (100,000 match steps, 1,000 depth, 1 MiB interpreter heap).
Invalid/resource-exhausted matches are explicit errors, never silently treated as visible comments.
Tick processing checks cancellation between comments and regexes and limits each batch to
100,000 regex evaluations, independent of machine speed. A currently executing regex finishes
within its engine limits before the next check; this is not a hard real-time deadline. Cancellation, seek revision changes, and errors leave the
cursor unchanged and discard partial output. NG-user filtering still short-circuits regex work.

## Generations

- Every video load (including no-ID local video) advances the session generation
- A seek advances the tick revision, invalidates already queued output, resets visible renderer state
- Newest navigation is retained under queue saturation; stale HTTP/parser output cannot commit
- Video mapping, fetch and cache warnings carry the video generation. The GUI checks it
  again on delivery and counts stale warnings alongside stale results. Startup diagnostics
  and filter mutations belong to the application and survive a video switch.
- Pending render preparation is cleared on seek/hide/video switch
- An absolute seek restores comments at the fresh `time-pos` sampled after the latest
  request's successful libmpv command reply, seek start, and playback restart, in that order.
  Only a matching request ID can reconcile the overlay. One replaceable 5-second timer
  restores from the observed clock when completion is unavailable. A later completion of
  that request can replace the fallback if the landing differs. File changes and shutdown
  retire pending reconciliation.
- Existing renderer DPR/font/resource invalidation remains part of #65/#78 qualification;
  this document does not claim those old queues are fully bounded or async-raster compliant

## Motion ownership

The GUI owns row membership, edit stamps and render snapshots. Each frame carries its
own sync data to the simulation thread. The slot stays occupied through GUI receipt of
the matching sequence, including across a seek. Each row edited during that flight
rejects both old positions and old removals. Seek, reindexing, playback state, viewport
height and sprite metric resets invalidate the epoch, clear elapsed debt and require a
full replacement. Stale work checks the epoch before sync, between 128-row simulation
chunks and before publication. Cancellation acknowledges the old sequence with no
changes. A late GUI receipt independently checks the epoch. While empty, the GUI
clears elapsed debt and keeps pending removals or the full replacement marker for
the next live frame. An existing flight retains its slot until acknowledged.

The GUI folds up to 512 distinct edits by row. Remove survives reuse and precedes
the latest upsert. Edit 513 switches to a snapshot marker. The mailbox trial measured
a peak of 4,416 live rows on Windows. Its 4,608-row envelope leaves 192 spare rows
and limits a full request or response to 258,048 logical row bytes on Windows x64.
A delta carries up to 512 rows plus 512 integer removals. Headers, allocator overhead,
GUI state and worker indexes are separate. Above 4,608 active rows the existing local
simulation preserves every row until the outstanding request returns and a replacement
fits again. Automatic fallback applies the same 200 ms step cap as the worker.
GUI cost in that path needs qualification before adoption. Frame pacing and
the renderer's independent raster budget are unchanged. The optional `[perf-motion]`
line reports queue occupancy, peak payload bytes, coalescing, overflow, stale replies
and fallback frames since construction.

## Shutdown

Window close forwards to ApplicationController. It stops producers/timers, clears GUI
render backlog, atomically stops admission and invalidates generation. The worker skips
queued nonstarted commands. An active write can finish its transaction. The GUI
checks the stop flag on delivery of startup, filter and operation results, including
already posted signals. Command acknowledgements still release admission slots.
The comment worker aborts HTTP, destroys timeline/filter/SQL on its own thread,
then quits. Motion shutdown closes admission before interrupting the simulation and
requesting event loop exit. Neither worker captures the controller for cleanup.
Each QThread owner survives direct controller destruction. After the worker's finished
signal an application-owned join pool waits for native cleanup and schedules owner
deletion on the GUI thread. Its two slots are independent of unrelated global pool
work. Each owner has at most one outstanding join. A 100 ms wait slice returns an
unfinished join to the queue via the GUI event loop, allowing later owners to finish.
This slice is neither a shutdown deadline nor permission to delete an active owner.
The Qt event loop must remain active through both owner destructions. Only then may
ApplicationController signal readyToQuit, once. The 2-second watchdog warns without
reporting success or terminating a live thread. A permanently stalled worker leaves
shutdown pending. The top-level controller owns the application loop. If a separate
exit request ends dispatch before retirement, it closes admission and resumes Qt
dispatch until both owners are gone, preserving the first exit code. The normal close
path needs only one loop. The controller and Qt application stay alive throughout.
Each additional exit can cause another aboutToQuit notification. Worker lifetime
ends at owner destruction. An embedded caller that bypasses this entry point must
provide dispatch until retirement. No cleanup is promised after Qt itself is destroyed.

The mpv renderer retains shared state independently of QQuickItem lifetime. Render context
and callbacks are released by the render-thread owner before the final handle destruction.
Callbacks target a retained notifier with auto-disconnecting item connections, not a raw item.
First file loads are held until a render-ready notification and submitted asynchronously.

## Observability

`[perf-ui]` exposes admitted queue depth/high-water, stale results, coalesced ticks,
render backlog, emit drops/coalesces/over-budget and target profile. Existing renderer
frame-time/upload metrics are retained. Full per-queue byte/high-water/latency and shutdown
qualification across retained renderer paths remains #78.

## Explicit follow-ups / non-claims

The GUI raster cache distinguishes a registered key, a pending request, a baked image
awaiting transfer, and a raster delivered to the renderer's CPU cache. A single pending
transfer holds at most one raster batch. The pre-existing first-image allowance permits
an individually oversized raster. Pending live sprites near the visible exit take
precedence over other visible sprites, offscreen live sprites, and expired work; ties
are FIFO. An unreceived batch can yield to live work when none of its sprite IDs are
still active. Its keys can be requested again if restored. The frame timer observes
receipts and resumes draining during pause as
well as playback. Seek and visibility reset suspend ungenerated requests and can restart
them with the same IDs. Source and DPR changes clear requests, uploads, and receipts.

- #65: move retained GUI text raster to bounded workers; no GUI/render worker waits
- #78: all retained raster/update/upload/cache queues, cancellation and shutdown qualification
- #68/#73: high precision media clock and cursor scheduling optimization; a C++ 50ms polling timer remains for compatibility, with no IPC batch transport
- #74: compare production video integration options; current QQuickFramebufferObject remains baseline
- #61/#79/#80: deterministic positions, semantics and text architecture comparison
- #81–#85: measured 60fps/stability/platform/HDR/clean-distribution qualification

The revised #75 order is: #78 design → #59 → #65 → #78 final validation.
These gates are separate from C++ migration correctness and must not be auto-closed by it.

A GUI-owned handoff protects already baked near-exit images. Before the next
sync, pending near-exit images that fit alongside them can use spare space
or displace lower-priority images. Selection uses earliest exit first and FIFO
for equal deadlines. Displaced live keys keep their sprite ID and original
request order. A request too large for the remaining protected budget stays
queued for a later batch without blocking smaller eligible images.
At most eight images and 512 KiB are handed off together, except for a
single oversized leading image. Neither a stalled renderer nor a batch full
of protected images guarantees that every pending image will arrive before exit.

### Danmaku node rehydration

A live overlay takes CPU sprite uploads under a render-node consumer identity. A
controller binding change invalidates the node's CPU sprite and atlas mappings
because sprite IDs are controller-local. Binding-specific queued notifications
are applied only to the current binding. The node retains its existing graphics
resources through this mapping change.

Each binding gets a monotonically increasing consumer ID. A nonempty transfer
records its recipient under the same mutex as the batch. A newer empty sync
advances the live consumer without changing the earlier receipt. Superseded
consumers cannot withdraw a new batch. The next GUI raster pass, including
during pause, applies the receipt to its actual recipient before requesting
replacement images for active rows delivered elsewhere. Inactive keys retry
only on reuse. A receipt records CPU handoff. Drawing and presentation follow.

Recovery uses the existing queue, deadline ranking and single batch budget.
A replay and an ordinary request for the same sprite share one raster. When
several exits become pending together, a non-fitting exit after the leading
image stays queued while smaller imminent exits can use the remaining space.
Displaced images retain their pending order. The producer keeps no extra
image history. Source and DPR resets retire receipts with the raster keys.

This protocol models the application's single live overlay per controller. It
leaves inactive renderer cache byte bounds and same-node GL resource recovery
as separate concerns. Qt allows a retained render node to render after
`releaseResources()`. The node-replacement path does not qualify that path.
