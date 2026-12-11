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
| Retained danmaku update worker | SoA simulation state | One motion request and its acknowledgement; coalesced GUI edits |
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
| Danmaku motion | One queued or running request through GUI acknowledgement; up to 4,608 worker rows and 4,608 distinct pending GUI row edits | Latest GUI row state is sealed with the next frame. Remove precedes reuse. Beyond the edit bound, the next request rebuilds from current GUI rows. Beyond the row bound, the existing GUI simulation continues and the worker resyncs once it can represent the scene. |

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
- Pending render preparation is cleared on seek/hide/video switch
- An absolute seek restores comments at the fresh `time-pos` sampled after the latest
  request's successful libmpv command reply, seek start, and playback restart, in that order.
  Only a matching request ID can reconcile the overlay. One replaceable 5-second timer
  restores from the observed clock when completion is unavailable. A later completion of
  that request can replace the fallback if the landing differs. File changes and shutdown
  retire pending reconciliation.
- Existing renderer DPR/font/resource invalidation remains part of #65/#78 qualification;
  this document does not claim those old queues are fully bounded or async-raster compliant

## Shutdown

Window close forwards to ApplicationController. It stops producers/timers, clears GUI
render backlog, atomically stops admission and invalidates generation. The worker skips
queued nonstarted commands, aborts HTTP, destroys timeline/filter/SQL on its own thread,
then quits. The GUI event loop stays alive until the worker signals completion; normal
close does not synchronously wait. A bounded 2-second destructor fallback exists for
emergency teardown, retaining a still-running owner rather than destroying its QThread.

The motion worker uses a separate interruption request. It skips queued work after stop
and checks for interruption between blocks of at most 128 rows during simulation. The
normal quit signal waits asynchronously for both worker owners. Direct destruction of
the motion controller stops admission and leaves the running thread owned by its Qt
completion path. A zero-deadline join checks native cleanup before deleting the
thread object. If cleanup remains in progress, a per-thread one-shot retries during
shutdown so the GUI never enters the thread object's implicit blocking destructor.

Only the matching motion acknowledgement releases the request slot. A generation
change skips old queued work or stops its computation at a block boundary. The old
request acknowledges without publishing geometry, and the next request rebuilds
from the GUI. Per-row edit stamps protect changes made after dispatch within the
same generation. The first GUI fallback tick starts at the last published position
and uses the current tick's elapsed time. Uncommitted worker time is discarded on that
transition so recently admitted rows or new fades do not inherit historical time.
The row envelope bounds the worker transport and simulation. GUI simulation above
that envelope and operating-system scheduling still determine frame and stop latency.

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

- #65: move retained GUI text raster to bounded workers; no GUI/render worker waits
- #78: all retained raster/update/upload/cache queues, cancellation and shutdown qualification
- #68/#73: high precision media clock and cursor scheduling optimization; a C++ 50ms polling timer remains for compatibility, with no IPC batch transport
- #74: compare production video integration options; current QQuickFramebufferObject remains baseline
- #61/#79/#80: deterministic positions, semantics and text architecture comparison
- #81–#85: measured 60fps/stability/platform/HDR/clean-distribution qualification

The revised #75 order is: #78 design → #59 → #65 → #78 final validation.
These gates are separate from C++ migration correctness and must not be auto-closed by it.
