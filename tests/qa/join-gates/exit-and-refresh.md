# Standalone Windows checks after e7eb5bdd

Use product `51935e711e7e94a3c43b8f1f389600fcedecae65` (tree `4a9425e67817707f74ff663879aea9eed790150f`) on `fix/reuse-filter-validation-78`. Its parent is `033a17a863083f01fbc6c9271a52936dd0bd6114` (tree `e28db3987e988f73fcb017bba373801bfcd65803`) on `fix/exit-drain-78`, directly above `e7eb5bdd718daafbe3b4f8a2ce1cc4dfcfb04a47`. The [product and QA histories](README.md#standalone-review-and-integration-inputs) are separate.

## Exit before worker retirement

The native [negative control](https://github.com/sh4869221b/niconeon/blob/b82f7baf1c198153191569e2f1914d0e851a1500/tests/qa/live-owners/live.cpp) enters the actual Qt application loop with a Windows window, an isolated profile, in-memory SQLite and the default motion mode. It fills 32 command slots. Fifteen filter lists have already been emitted. The sixteenth operation is inside NG registration with its response in flight. Sixteen commands have yet to run. A 4,608-row motion request and reply are both live, each carrying 258,048 logical bytes. Another 513 edits require a single full replacement. The test rejects another admission and checks the sequence remains unchanged.

* On normal shutdown, 95bdd573 and e7eb5bdd each retire the two thread owners. The GUI emits one ready notification.
* For an independent Qt exit with code 37, either while running or while closing, the old entry point reaches controller destruction first. Both worker QObjects are destroyed and both threads signal finished. Both QThread owners remain, with no GUI turn left to start the joins. Each case failed three times on each revision. The test resumes dispatch **after** sampling to reclaim them. This isolates the difference between worker destruction and owner retirement.
* [033a17a8](https://github.com/sh4869221b/niconeon/commit/033a17a863083f01fbc6c9271a52936dd0bd6114) moves the top-level loop into ApplicationController. An independent exit closes admission and restores Qt dispatch until the ordinary ready notification follows both native joins. The first code is preserved. In main(), the controller, QML engine and Qt remain in scope. The native probe itself hosts a QWindow without the QML engine. Normal close uses one event loop. Direct destructors remain asynchronous. There is no synchronous thread join on the GUI, timeout-based success, or detached live worker.
* The [corrected probe](https://github.com/sh4869221b/niconeon/blob/3696a0f8f8b38149c85a5992a9d29c2bd6d550f8/tests/qa/live-owners/live.cpp) uses that production entry. A GUI timer requests a second exit with code 39 while both workers are held. Further GUI turns release the first worker and wait for that owner's QPointer to clear before releasing its peer. The two early-exit cases reverse the release order. Both still return 37 with zero owners outstanding, one ready notification and zero late publications. All 32 admissions are released, the weak motion frame reference expires and all watchdogs remain clear. The normal case returns 0. Each row passed three times on 033a17a8 and three times on 51935e71.

Each resumed application event loop can emit another aboutToQuit. Code consuming this signal must tolerate repetition. A permanently stalled owner remains pending. No test destroys Qt itself before completion. An embedded caller bypassing the supported entry must keep dispatch available. This does not establish OS forced-exit, full leak or race safety.

## Full-list work and following command latency

[The Windows probe](https://github.com/sh4869221b/niconeon/blob/f71f604bc9b4968b8a9419205a5c32ee404f2229/tests/qa/filter-reservations/reservations.cpp) compiles each real service from its own immutable source archive. Both arms share one hosted Windows runner per comparison. Each executes in a separate process in B/A/A/B order. Every observation starts from a fresh 10,000-entry local engine and a warm-up list request. The database holds either 10,000 NG users or 1,000 NG users and 9,000 distinct anchored regexes. The latter is a synthetic high cost case. One warm-up per case and process is excluded. There are 24 observations per arm and case.

* **known** submits a locally known ID with no peer edit.
* **duplicate** has a peer replace a row, then submits that new ID to the stale instance.
* **insert** has a peer delete a row, then registers an unseen ID to refill the database.

Rows show median / nearest-rank p95. Work is the first worker metacall's wall duration. M cycles counts millions of cycles from Windows QueryThreadCycleTime on that worker. To GUI runs from submission to the filter notification on the GUI thread. Next wait starts when the following list request is submitted and ends when it begins running. Next to GUI includes its service and delivery. Measurements use a common steady clock and exclude database creation, peer changes, startup and shutdown. These are command times. No QML rendering, GL, physical presentation, audio, CPU utilization percentage or user-visible lag is inferred. Keep comparisons within their own run.

### A = 95bdd573, B = e7eb5bdd

The faster old path returns 10,001 entries for both peer-edited cases. It cannot serve as a correct bounded implementation. The measured queue delay at 9,000 regexes motivates a separate narrow change. It does not establish a playback failure.

| Regexes and case | Product | Work ms | M cycles | To GUI ms | Next wait ms | Next to GUI ms |
| --- | --- | --- | --- | --- | --- | --- |
| 0-duplicate | 95bdd573 | 0.446 / 0.584 | 1.024 / 1.308 | 0.698 / 0.861 | 0.667 / 0.796 | 1.068 / 1.275 |
| 0-duplicate | e7eb5bdd | 11.995 / 14.893 | 27.408 / 33.681 | 12.294 / 14.967 | 12.254 / 14.944 | 12.672 / 15.343 |
| 0-insert | 95bdd573 | 0.956 / 1.052 | 1.998 / 2.230 | 1.238 / 1.328 | 1.197 / 1.296 | 1.603 / 1.726 |
| 0-insert | e7eb5bdd | 12.662 / 13.887 | 28.443 / 31.099 | 12.933 / 14.121 | 12.904 / 14.075 | 13.284 / 14.911 |
| 0-known | 95bdd573 | 0.370 / 0.438 | 0.826 / 0.995 | 0.630 / 0.708 | 0.601 / 0.664 | 1.050 / 1.216 |
| 0-known | e7eb5bdd | 0.371 / 0.423 | 0.857 / 0.947 | 0.550 / 0.651 | 0.527 / 0.620 | 1.004 / 1.193 |
| 9000-duplicate | 95bdd573 | 0.420 / 0.599 | 0.969 / 1.159 | 0.693 / 0.810 | 0.655 / 0.758 | 1.077 / 1.216 |
| 9000-duplicate | e7eb5bdd | 191.780 / 195.508 | 438.833 / 447.623 | 192.027 / 195.785 | 192.000 / 195.751 | 192.469 / 196.188 |
| 9000-insert | 95bdd573 | 0.934 / 1.339 | 1.969 / 2.831 | 1.210 / 1.625 | 1.173 / 1.588 | 1.573 / 2.035 |
| 9000-insert | e7eb5bdd | 184.451 / 193.672 | 421.928 / 442.872 | 184.689 / 193.940 | 184.668 / 193.915 | 185.223 / 194.323 |
| 9000-known | 95bdd573 | 0.317 / 0.363 | 0.725 / 0.834 | 0.541 / 0.608 | 0.518 / 0.584 | 0.973 / 1.042 |
| 9000-known | e7eb5bdd | 0.330 / 0.419 | 0.763 / 0.958 | 0.576 / 1.272 | 0.538 / 0.985 | 0.968 / 1.660 |

### A = e7eb5bdd, B = 51935e71

[51935e71](https://github.com/sh4869221b/niconeon/commit/51935e711e7e94a3c43b8f1f389600fcedecae65) still reads the full NG and regex lists in the same transaction. It shares the compiled vector only if every regex ID, pattern and creation timestamp matches in the same order. Any difference takes the full validation path. A failed validation rolls back before changing the active engine. There is no new cache or lookup by ID alone.

The second comparison retains the exact same test source. At 9,000 regexes, median worker time for a peer duplicate was 155.188 and 143.915 ms in the two reference processes versus 10.923 and 11.004 ms with reuse. For fresh insertions the corresponding medians were 143.435 and 145.137 ms versus 11.404 and 11.125 ms. The following command still waits for the full database read. The all-NG insertion p95 changed from 10.327 to 10.933 ms. There is no consistent all-NG speedup. Changed definitions still have to compile. These short local trials do not establish worst-case compilation time, lock duration, ordinary playback cost or a latency budget.

| Regexes and case | Product | Work ms | M cycles | To GUI ms | Next wait ms | Next to GUI ms |
| --- | --- | --- | --- | --- | --- | --- |
| 0-duplicate | e7eb5bdd | 9.693 / 10.059 | 25.068 / 25.988 | 9.995 / 10.227 | 9.964 / 10.191 | 10.306 / 10.570 |
| 0-duplicate | 51935e71 | 9.383 / 10.003 | 24.315 / 25.775 | 9.659 / 10.273 | 9.632 / 10.242 | 10.020 / 10.629 |
| 0-insert | e7eb5bdd | 9.708 / 10.327 | 24.793 / 26.506 | 10.003 / 10.465 | 9.981 / 10.436 | 10.372 / 10.865 |
| 0-insert | 51935e71 | 9.818 / 10.933 | 25.301 / 28.006 | 10.171 / 11.248 | 10.142 / 11.225 | 10.524 / 11.585 |
| 0-known | e7eb5bdd | 0.336 / 0.443 | 0.877 / 1.156 | 0.474 / 0.707 | 0.448 / 0.676 | 0.788 / 1.034 |
| 0-known | 51935e71 | 0.348 / 0.430 | 0.904 / 1.123 | 0.427 / 0.644 | 0.393 / 0.613 | 0.792 / 0.934 |
| 9000-duplicate | e7eb5bdd | 148.733 / 160.341 | 384.750 / 414.433 | 148.993 / 160.776 | 148.966 / 160.744 | 149.444 / 161.094 |
| 9000-duplicate | 51935e71 | 10.957 / 11.332 | 28.336 / 29.355 | 11.334 / 11.679 | 11.304 / 11.648 | 11.644 / 12.138 |
| 9000-insert | e7eb5bdd | 143.927 / 154.132 | 371.975 / 397.357 | 144.239 / 154.357 | 144.212 / 154.337 | 144.699 / 154.639 |
| 9000-insert | 51935e71 | 11.247 / 13.489 | 28.843 / 34.491 | 11.415 / 13.870 | 11.383 / 13.827 | 11.745 / 14.146 |
| 9000-known | e7eb5bdd | 0.387 / 0.444 | 0.998 / 1.140 | 0.622 / 0.740 | 0.595 / 0.706 | 0.930 / 1.095 |
| 9000-known | 51935e71 | 0.393 / 0.463 | 1.026 / 1.209 | 0.539 / 0.793 | 0.509 / 0.745 | 0.889 / 1.115 |

## Simultaneous work and release

A separate test holds the sixteenth registration immediately before it emits its list. The actual worker has posted fifteen full lists and fifteen acknowledgements. The GUI has consumed none. All 32 admissions remain occupied and the next request is rejected. In each arm, fifteen distinct NG list buffers hold 150,000 entries in 150,000 reserved QString slots. Sixteen commands are queued behind the held operation. The counter retains addresses only. On normal delivery the ordered addresses must match the worker's buffers and the admission depth must step from 32 through 1 before the last acknowledgement.

| Product | Normal delivery, buffers / entries / capacity | Stop while held, buffers / entries / capacity |
| --- | --- | --- |
| 95bdd573 | 32 / 320,017 / 320,017 | 16 / 160,001 / 160,001 |
| e7eb5bdd | 32 / 320,000 / 320,000 | 16 / 160,000 / 160,000 |
| 51935e71 | 32 / 320,000 / 320,000 | 16 / 160,000 / 160,000 |

The stop arm issues shutdown before releasing the active mutation. It finishes, sixteen unopened commands skip, and all 32 commands acknowledge. The GUI observes zero list publications. Both arms finish at depth zero with one worker retirement. A FIFO marker verifies production counts before GUI delivery. These counts cover the pending NG lists, including actual vector capacity. They exclude startup and visible state, string storage, Qt event overhead, and allocator retention. Address counts and retirement do not prove deallocation of every byte.

## Unresolved integration work

The reviewed #65 production SHA and the physical first-visible decision remain prerequisites. At the combined SHA verify all six release orders, hold painting and a queued raster result/wake across both normal and independent exit, recheck stale generation, seek, DPR and consumer rebind, and account for reservations through admission, paint, completion, delivery, upload and retained cache. Prove that no extra aboutToQuit causes a second cleanup or render-context lifetime error. Retain the [manual UI and audio checks](README.md#manual-qualification-after-65) and sustained playback comparison. These two-owner tests cannot settle any of those three-owner conditions.

## Provenance

The [first attempt at the exit control](https://github.com/sh4869221b/niconeon/actions/runs/48970242793) had a missing shell loop terminator. The [first load trial](https://github.com/sh4869221b/niconeon/actions/runs/48970400787) seeded an invalid regex timestamp lacking the required time and timezone. Those runs are excluded. The corrected fixture uses an RFC 3339 timestamp. Negative comparisons require the exact expected assertion failures, never an unrelated failure or timeout.

Use `python summarize_refresh.py <downloaded-zip> <sha256>` for either refresh comparison. The script verifies the supplied archive digest, case counts, expected row counts, order and stage totals. The Git sources were verified separately by matching the archive SHA-256 values with Git for Windows archive output and checking tracked product files before and after build and CTest.

The application builds used Qt 6.12.1, GCC 16.2.0 UCRT64, mpv 0.42.0 headers and the pinned runtime archive 16598159981. The recorded executable SHA-256 values are `02f097e022501cd430f3c0d026095fa78e8444414845d7c0a9f1e78bb5def414` for 033a17a8 and `f44aa6048b6245eeb4da80e8639440be16a60715a53ff64f4acd7051d88d6665` for 51935e71. The Windows compiler still reports the existing unused helper absoluteEnvironmentRoot in Store.cpp.

The Windows Release builds of both product commits each passed 19 CTest targets, with six targets repeated three times. The focused Qt reports include live and already-closing exit, both-active and single-peer-first retirement, and on 51935e71 the staged regex identity, rollback, duplicate and insertion checks. Both 158-file manifests match the product revisions with Windows checkout line endings accounted for. The standalone controller unit tests include the suite's existing explicit motion modes. The held two-owner probes require the native Windows platform and an unset motion override.

| Run / artifact | Scope | Workflow revision | Archive SHA-256 |
| --- | --- | --- | --- |
| [48970651917 / 16615700816](https://github.com/sh4869221b/niconeon/actions/runs/48970651917/artifacts/16615700816) | Expected failure 95bdd573 | `b82f7baf1c198153191569e2f1914d0e851a1500` | `014064ad7ad51646dd7ee608d7485aec74832f15e06956dfc631a8290e8ff554` |
| [48970651917 / 16614938457](https://github.com/sh4869221b/niconeon/actions/runs/48970651917/artifacts/16614938457) | Expected failure e7eb5bdd | `b82f7baf1c198153191569e2f1914d0e851a1500` | `ce86a07faf87199bf354c641dcc94ca799ae2209bf67e4da02238fd04b71f29b` |
| [48970856474 / 16615631460](https://github.com/sh4869221b/niconeon/actions/runs/48970856474/artifacts/16615631460) | 95bdd573 and e7eb5bdd latency | `f71f604bc9b4968b8a9419205a5c32ee404f2229` | `3c4812cf643cf74eb74ed4a848d450af1a6f6d525114f8d16423a188f26e16da` |
| [48971198715 / 16615876604](https://github.com/sh4869221b/niconeon/actions/runs/48971198715/artifacts/16615876604) | 033a17a8 application | `0d06cc099e4cce09f26c67ed99a7f75ba5b592bf` | `c49624f49b9dddc52786ab27034651636c3cfa48437bfa4fe4bc2130ff0172bb` |
| [48971255095 / 16615009126](https://github.com/sh4869221b/niconeon/actions/runs/48971255095/artifacts/16615009126) | 033a17a8 live owners | `3696a0f8f8b38149c85a5992a9d29c2bd6d550f8` | `e9afce25b2728f4ce760561933a5874a05ddb18b67ae14de1a698bc30b1c922a` |
| [48971435089 / 16615707275](https://github.com/sh4869221b/niconeon/actions/runs/48971435089/artifacts/16615707275) | e7eb5bdd and 51935e71 latency | `11b08ad81a7ac6a785f363db3da9e424edea9a3c` | `183ed48b9b739cb5c46fc4cd406b2e81f9e01a6770aa4d3ba94f813ec0ae3415` |
| [48971538732 / 16615466849](https://github.com/sh4869221b/niconeon/actions/runs/48971538732/artifacts/16615466849) | 51935e71 live owners | `095997b517cc572dcd15649eccd4a0c88d35db75` | `2df348f97177f549e43f9d042706b46d697d6e0c6d5520fa3fc5a897be8c5ead` |
| [48971460405 / 16615337538](https://github.com/sh4869221b/niconeon/actions/runs/48971460405/artifacts/16615337538) | 51935e71 application | `f4ad62378db1710b9b8c1d72dffc4904e3d2efec` | `aa8485352df4c914ce106cc50a209cd271e3b95c759ef0fe17879d99b30d4fa1` |
