# Review of Windows application teardown at 51935e71

Product `51935e711e7e94a3c43b8f1f389600fcedecae65`, tree `4a9425e67817707f74ff663879aea9eed790150f`. The [previous uninstrumented build and two-owner negative control](exit-and-refresh.md) are still the baseline. The new workflows add QA entry points to pinned Git archives on Windows. No product edits are part of these trials.

## Application lifetime

The [native probe](https://github.com/sh4869221b/niconeon/blob/d0180083eabdf6b0ba7221fbb77c92fafb0527ff/tests/qa/live-owners/live.cpp) substitutes the executable entry point using deferred CMake setup. It builds the real application target, QML resources, controller, storage, fetcher, motion worker and player type. One process per trial runs the Windows Qt platform with the software Qt Quick backend, Fusion controls and a fresh temporary settings and database directory. The original motion mode is left unset. The real Main.qml window must exist and be visible before shutdown. These tests cover Qt and owner lifetimes. The separate physical playback checks still need a real OpenGL render context, media and audible output.

The [product entry](https://github.com/sh4869221b/niconeon/blob/51935e711e7e94a3c43b8f1f389600fcedecae65/src/app/main.cpp#L45) calls [ApplicationController::exec](https://github.com/sh4869221b/niconeon/blob/51935e711e7e94a3c43b8f1f389600fcedecae65/src/app/ApplicationController.cpp#L507) once at top level. A direct Qt exit can precede worker retirement. The controller closes admission and resumes Qt dispatch as long as an owner remains. No worker join runs on the GUI. The ready predicate requires both owner QPointers to have cleared. The original exit code survives repeated requests.

The repository has no production source handler for aboutToQuit. The probe adds listeners for counting and for deliberately reentering shutdown. A direct nested Qt exit with code 43 from the first notification and a queued request with code 39 while replies are held are distinct trials. All retain the first independent exit code 37. The first close from the window is vetoed by Main.qml. Repeating close and calling shutdown during the ready callback must be idempotent. No trial recursively calls the top-level C++ exec method. That would violate its documented entry-only contract.

| Scenario, three separate processes per row | aboutToQuit per run | Exit code | Close request to loop return in ms |
| --- | --- | --- | --- |
| Repeated window close | 1 | 0 | 2, 4, 3 |
| Fifteen results posted, one mutation active, sixteen requests queued and a live motion reply, release C then M | 3 | 37 | 30, 18, 19 |
| Same with M then C | 3 | 37 | 28, 20, 20 |
| HTTP request accepted but unanswered | 2 | 37 | 3, 2, 2 |
| SQLite writer lock held | 2 | 37 | 2,080, 2,100, 2,105 |
| Direct nested Qt exit from aboutToQuit | 3 | 37 | 3, 3, 2 |

The server is an isolated loopback fixture. It reads the synthetic request, never replies and never initiates disconnect. The worker must have an active QNetworkReply before exit. Its destruction is counted before application teardown. The request deadline is 60 seconds. The SQLite case uses another connection with BEGIN IMMEDIATE. The measured worker command must be in progress 100 ms after it entered dispatch. The other connection retains the lock through loop return. The worker reports failure once after its configured 2,000 ms busy timeout. The GUI receives no late error or list updates. The three initial lock trials recorded 164, 156 and 156 timer callbacks while closing.

The [ordered I/O probe](https://github.com/sh4869221b/niconeon/blob/9a7e567fc3d814e9f31a92b56269375cb2408491/tests/qa/live-owners/live.cpp) leaves aboutToQuit as a passive observer. It holds a real motion publication for C-first retirement, or C's finished callback for M-first retirement. Only GUI progression and the first owner's destruction permit release of the peer. The test never releases a database lock or answers HTTP to enable shutdown.

| Stalled I/O | Exit path | Retire | aboutToQuit | First code | GUI timer counts | Close to return ms |
| --- | --- | --- | --- | --- | --- | --- |
| socket | window | CM | 1, 1, 1 | 0 | 1, 2, 1 | 12, 34, 13 |
| socket | window | MC | 1, 1, 1 | 0 | 1, 1, 1 | 13, 10, 6 |
| socket | exit | CM | 2, 2, 2 | 37 | 1, 1, 1 | 14, 18, 16 |
| socket | exit | MC | 2, 2, 2 | 37 | 1, 1, 1 | 12, 12, 12 |
| writer | window | CM | 1, 1, 1 | 0 | 155, 159, 158 | 2059, 2057, 2037 |
| writer | window | MC | 1, 1, 1 | 0 | 160, 161, 157 | 2123, 2101, 2119 |
| writer | exit | CM | 2, 2, 2 | 37 | 165, 155, 165 | 2058, 2103, 2091 |
| writer | exit | MC | 2, 2, 2 | 37 | 160, 153, 165 | 2049, 2093, 2090 |

In these tables CM and MC describe the order in which the comment and motion thread owners retired. All 42 processes saw exactly one ready signal. At that instant the two worker QObjects were gone, both thread QPointers were clear and the service queue depth was zero. The observer of the final QThread destruction can run after the controller's own callback. Both owner observers had run before loop return. No watched filtersChanged, operationFailed, opened or renderSnapshotChanged reached the GUI after the stop request.

The window and QML engine were still live at return. Their destruction preceded that of the controller. QGuiApplication was destroyed last. The executable writes its receipt only after that scope ends. There is no extra event pump after controller.exec(). Timings stop at loop return and exclude the later stack unwinding. All time limits in the probes are failure guards.

These observations support retaining 51935e71. They show that an unanswered HTTP request or a busy SQLite writer did not require external assistance to close. Qt dispatch is needed while the application still exists. An aboutToQuit listener must tolerate repetition. The observations give no deadline for a permanently hung native operation or an unresponsive driver. The controller deliberately keeps ownership until actual completion. This experiment makes no guarantee for forced process termination or teardown that bypasses the application loop.

## Changed regexes, capacity and Windows process counters

The [paired fixture](https://github.com/sh4869221b/niconeon/blob/1f2f03f0fffe5232c9daee121a60f1db1dd8dd64/tests/qa/filter-reservations/reservations.cpp) compares the first bounded implementation e7eb5bdd with 51935e71. Each case uses eight fresh processes per product, B/A/A/B repeated four times on one Windows host. Each process starts with 1,000 NG users and 9,000 short anchored regexes. A peer opens one NG slot. The peer leaves regexes unchanged, changes only the last pattern, changes every pattern, or corrupts only the last one. IDs are unchanged. The service inserts a new NG user and queues 31 list commands. The 33rd request must fail. The QA thread withholds delivery through a FIFO fence and samples Windows process counters while the worker runs. Application code has no such hold.

Work, next-command wait and time to the fence are median / maximum in ms. The fence includes all 32 commands. It cannot be read as a GUI delivery time. Other columns are medians in MiB. Vector capacity counts reserved QString and RegexFilter element storage only, excluding shared text bodies and allocator overhead. Windows PrivateUsage is process private committed memory. WorkingSetSize (WS) is resident process memory, including shared pages. Each delta subtracts a per-process sample after warm-up and the peer edits. The peak private value is the highest sample seen through the fence. Sampling every requested 2 ms can miss short peaks. Retired means after the service owner is destroyed, while the test process and peer are still alive. Neither residual process pages nor vector counts measure leaks.

| Case | Product | Work ms | Next wait ms | All posted ms | Vector MiB | Peak private Δ MiB | Pending WS Δ MiB | Pending private Δ MiB | Retired private Δ MiB |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| same | e7eb5bdd | 184.54 / 190.48 | 184.58 / 190.52 | 191.60 / 197.48 | 11.72 | 26.62 | 26.07 | 26.62 | -13.40 |
| same | 51935e71 | 14.82 / 16.93 | 14.87 / 16.97 | 22.29 / 24.50 | 11.72 | 11.32 | 11.43 | 11.32 | -19.88 |
| last | e7eb5bdd | 185.00 / 186.95 | 185.04 / 187.01 | 192.17 / 195.53 | 11.72 | 26.66 | 26.09 | 26.66 | -13.74 |
| last | 51935e71 | 186.60 / 188.38 | 186.66 / 188.42 | 193.68 / 195.51 | 11.72 | 26.62 | 26.13 | 26.62 | -13.53 |
| all | e7eb5bdd | 189.64 / 199.71 | 189.72 / 199.77 | 196.84 / 207.06 | 11.72 | 26.76 | 26.12 | 26.76 | -13.63 |
| all | 51935e71 | 189.52 / 208.82 | 189.57 / 208.93 | 197.30 / 216.30 | 11.72 | 26.71 | 26.08 | 26.71 | -13.65 |
| invalid | e7eb5bdd | 194.43 / 253.35 | 194.57 / 253.40 | 202.07 / 262.83 | 11.35 | 26.08 | 23.30 | 23.39 | -13.55 |
| invalid | 51935e71 | 194.24 / 268.82 | 194.29 / 268.86 | 202.42 / 278.79 | 11.35 | 25.98 | 23.29 | 23.39 | -13.65 |

Successful runs held 32 lists with 320,000 logical entries across 64 vectors. That is 32 snapshots of a 10,000-entry list. It does not imply 320,000 independent strings. The invalid case held 31 lists, 310,000 entries and 62 vectors. In that case the transaction rolled back and the service still returned its previous validated snapshot. Every run released its reservations and retired the owner. Negative deltas at retirement include the release of objects already live at the baseline.

The optimization reuses an unchanged regex set. Even one changed pattern intentionally requires complete revalidation. That accounts for the remaining wait of about 187 ms for the next command with one edit. The largest individual observed wait was 268.86 ms, with a malformed final pattern. These observations are specific to this workload and host. They do not bound pathological pattern costs or demonstrate a new correctness regression. The 32-request occupancy and withheld deliveries are stress conditions. None of the timings measure physical playback.

To reproduce the table with Python 3, save the original Actions ZIP unchanged and run the following command from this QA checkout.

```text
python -X utf8 tests/qa/join-gates/memory_summary.py receipt.zip 8c761d2890ca0c68a00110351053f2ac431aba4822e70dcdfd1d0e07dc68a623
```

The script checks the archive digest and integrity, pinned revisions and source archive hashes, 64 test reports, logical payload and service retirement assertions. [The initial QA build](https://github.com/sh4869221b/niconeon/actions/runs/48972643264) had an include-order error in the Windows memory probe and yielded no data. The fix was confined to QA.

## Read-only NG separation review

Current main is `03c080b5b08caac9446f4648b16967850efe7db4`. The NG-specific changes are [e7eb5bdd](https://github.com/sh4869221b/niconeon/commit/e7eb5bdd718daafbe3b4f8a2ce1cc4dfcfb04a47) followed by [51935e71](https://github.com/sh4869221b/niconeon/commit/51935e711e7e94a3c43b8f1f389600fcedecae65). Across their combined seven paths the Git blobs on main match the parent of e7eb5bdd, and the blobs at e7eb5bdd match the parent of 51935e71. Only these two commits in the range touch those paths. The scope consists of FilterEngine.cpp/.hpp, FilterManager.cpp, Store.cpp/.hpp, filter_manager_test.cpp and application-contracts.md. The domain types and SQLite schema are unchanged. The optional parameters retain ordinary source calls. No main code takes a pointer to either changed method. A clean source rebuild is necessary given the C++ signature changes.

The narrower series therefore looks separable at source level. The count fix is a prerequisite for the reuse optimization. It would leave main's own shutdown and GUI result delivery behavior intact. No commits were applied to main or to a trial copy of main. Windows qualification of such a future series must include the full engine replacement, duplicate under lock, shared capacity, rollback and Undo cases, plus queue occupancy with main’s own service implementation.

## Handoff and immutable Windows receipts

[Activation and negative controls](README.md#enable-the-three-owner-matrix) cover both standalone orders today. The integrated gate still requires a reviewed raster implementation, an exact combined product SHA and tree, and confirmation of the raster owner adapter. All six orders with a real third owner, active paint cancellation, pending raster results and wakes remain untested on a combined product. Physical UI, presentation and audio qualification remain separate. No new product change was justified by these runs.

The workflow revision identifies the QA overlay. The source pins identify the products. Each SHA-256 below covers the downloaded Actions ZIP.

| Run / artifact | Scope | Workflow revision | Archive SHA-256 |
| --- | --- | --- | --- |
| [48972519260 / 16616337095](https://github.com/sh4869221b/niconeon/actions/runs/48972519260/artifacts/16616337095) | Main.qml shutdown | d0180083eabdf6b0ba7221fbb77c92fafb0527ff | 07f8fa897745913d0d170b5e3b5f67aca9d2d9b29789af626ca60ea4ed397db2 |
| [48973154218 / 16616442433](https://github.com/sh4869221b/niconeon/actions/runs/48973154218/artifacts/16616442433) | Ordered I/O exit | 9a7e567fc3d814e9f31a92b56269375cb2408491 | d49ce46328713becf247c5b1354bb14e2fbc87d6a319f66bf3d0549c17a7001c |
| [48973105149 / 16615823468](https://github.com/sh4869221b/niconeon/actions/runs/48973105149/artifacts/16615823468) | Changed regexes | 1f2f03f0fffe5232c9daee121a60f1db1dd8dd64 | 8c761d2890ca0c68a00110351053f2ac431aba4822e70dcdfd1d0e07dc68a623 |
| [48972835041 / 16616079154](https://github.com/sh4869221b/niconeon/actions/runs/48972835041/artifacts/16616079154) | Two-owner gate | 8a2e5a5aa8e5d8e441f37e1625286f6a3e0ae24e | 32a568d24489f93545b18e47b9cb1dc7cd9261b1f7e1b16e4c480be18ca298da |
