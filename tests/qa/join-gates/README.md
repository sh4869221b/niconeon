# Windows worker shutdown and delayed motion checks

This is a QA overlay for #78. See the [Windows application lifetime and memory evidence](lifetime.md) and [pinned three-owner workflow](#enable-the-three-owner-matrix). Keep the product checkout unmodified. The workflow compiles each immutable source archive with a deferred CMake test target. Each test uses a disposable profile or a controller with synthetic input. Service tests use an in-memory store or a disposable synthetic database. No desktop input or user files are needed.

## Standalone review and integration inputs

The original standalone [product tree](https://github.com/sh4869221b/niconeon/tree/95bdd573426da261370a54acf33d0e61d7e3de76) on `fix/stop-publication-78` is `7933380ec6ab5002ef52120874ec0ea25b36a2a6`. The base is `03c080b5b08caac9446f4648b16967850efe7db4` (tree `2ae1d420804f79167bc4b0e494cf17ed77120672`). For the corrected candidate use the [eleven-commit range](https://github.com/sh4869221b/niconeon/compare/03c080b5b08caac9446f4648b16967850efe7db4...51935e711e7e94a3c43b8f1f389600fcedecae65) once. It includes all of `fix/motion-ownership-78` through d691e229. Commits seven and eight change only the service, its unit tests and the architecture contract. The ninth is the [filter snapshot correction](#checks-after-the-eight-commit-handoff). The last two commits cover [early application exit and full-list latency](exit-and-refresh.md). The cumulative range leaves sprite cache, render node, QML and the playback backend unchanged.

| Product history in application order | Purpose |
| --- | --- |
| `493214cb009674a73d0e7dacbf766fb3b4c0df68` | Bound motion flights, protect reused rows and preserve all active IDs |
| `b7de1ffc6fb8e2399ea62383439c54e62a30851d` | Retire comment and motion workers off the GUI and notify once |
| `e46fc58e00ccb88ac2c8f4dfe822de224bab4735` | Keep the in-flight interruption regression in the product test suite |
| `878b802f06f8bdb6d48045e5fd65e2ca8c5b7b2e` | Isolate joins from unrelated pool saturation and yield after a 100 ms slice |
| `ca6f3d4a935b7f8bcca53fa1d42c8f6f0ca8fe16` | Keep an empty tick from consuming the next live slot |
| `d691e229cdb524298630bea318c3ccc11c99f721` | Preserve the 200 ms step cap in automatic fallback only |
| `f7593b206882c32d9efb6017b2dc0361c788554c` | Gate comment publications on GUI delivery while still draining acknowledgements |
| `95bdd573426da261370a54acf33d0e61d7e3de76` | Check the video generation again when a queued warning reaches the GUI |
| `e7eb5bdd718daafbe3b4f8a2ce1cc4dfcfb04a47` | Limit filter snapshots after another connection replaces rows in a full engine |
| `033a17a863083f01fbc6c9271a52936dd0bd6114` | Keep dispatch available through retirement after an independent application exit |
| `51935e711e7e94a3c43b8f1f389600fcedecae65` | Reuse validated regexes when a full NG refresh finds the same ordered definitions |

<details>
<summary>QA exclusions by branch, oldest first (62 unique commits before this documentation update)</summary>

Shared ancestors appear once, under the earliest listed branch that contains them. These revisions contain instrumentation, test workflows, fixtures or notes. Some branch points contain older product code. A successful workflow head does not identify the product under test. The present handoff note also stays on the QA branch. The historical `6f085687` prototype and `fa1e0c68` raster witness are references only.

```text
qa/motion-aggregate-78
  e89cac3a2103722edfece39c1ef0099b2b2e2686
  188fd1d15f054020f75313c6cdd5e4dc65c40c59

qa/motion-callbacks-78
  884206df726fe3c38928ee4956f7637e0a14eab5
  7ca6571147481fcf4b998bb73ef2ed32db38c849
  a131a19831391031482e93082a071d9f80359a4d

qa/motion-candidate-03c
  e565fd518022f7f08ebc8be6a829e5f8277ffb9e
  55872f8bc9b5b4c5c870e7757e3805c81915d40c
  fcbe4751b86fdf1da9d5fd9e438337a85212ab80
  3c5ddd8ab573891295e07fa79d937f7ffc34f9ba
  c1c79c225d728f6ad46f6a0bebf13e4dbe3b0aae
  e2d4803e11c047abdcdfb77363e915434206f94f
  f3edf1d424a48aaba17af06bd2491dd8f58bb847
  81a2d0e4c97c46b9bce80235279c21d7024c6869
  4a5eb352e9bd7a078b6f8192b8a17b7477221cea
  4d3f5a0181cb3a01de03369723af992d0049eccb
  da4bd7d4f4570d676abeb12b81c8776a554be7be
  0d06cc099e4cce09f26c67ed99a7f75ba5b592bf
  f4ad62378db1710b9b8c1d72dffc4904e3d2efec

qa/motion-direct-78
  15fa3fb92e874808939cce5b954d6a5fce48a294
  5d82736f49c845d6efbf4bb3c027d43c36fbd71b

qa/motion-entry-78
  0acabc6f3c1261d6dfd518c69c49c4a5d98f9ebf
  d5dcef69fca64599b8e56f25e146b1dbb32f1910
  f3ed758e2ac1f769a22f79c7f8fb488c6688ddf8

qa/motion-join-gates-78
  92afc99803a4e2a6cc49ef5c5370f26167c635a0
  a7a3b616f98907b50f687f9e309778348830e080
  31efe44156ba9ee970119b46613b941876c1efde
  8e09e360db58dace463921b45ecb19f879a9f12b
  2a7a46177de45f6f07d4921879ef264cd713b5c8
  5bcbc7733fe3871bdc2a7c3eb62308065e3c3e57
  0ff9321a97182f7f31b56b69cbfa5f9193d5356e
  e61f4d93bced99fc187d3835674e284969d47b17
  bef4717ef18a8bb6f388bd1fcfd0148aa752bf55
  c905473bdeadef04df6557b31be53dd6e737657f
  9995fc4cb4ad5425247c8322d6b1b79aee6c5a46
  76a3d6c2003d3e9d86ad442ed037c724c0fbfc8b
  9fe6e7306b25c76561d6987bcf4b211fa04122e5

qa/motion-native-78
  7d619c7ce779661e04c438f1433a25c2998e57cd
  be804fa1f66cc7e03d338df3387c238bc6ad2371
  b4a87a52fbcc06df7061805b46f7d5a934d3d462
  4ced6ffbb9430072183a4d921fb90b2504053dd1
  c224092201576224ff9ed56e43cb41da3fdf3276

qa/motion-ownership-03c
  3d09afc33b62903d4b8032b35363b767b01d97d7
  a220e6ba1e142151f07c18dae418f5a2dcb37616

qa/motion-postloop-78
  0b777af657c63cdf265bc7780822bea3c726f992
  b82f7baf1c198153191569e2f1914d0e851a1500
  3696a0f8f8b38149c85a5992a9d29c2bd6d550f8
  095997b517cc572dcd15649eccd4a0c88d35db75

qa/motion-refresh-78
  d6a2c65d2e6be2c7595d06734e18476c0923d149
  f71f604bc9b4968b8a9419205a5c32ee404f2229
  11b08ad81a7ac6a785f363db3da9e424edea9a3c

qa/motion-stress-78
  e39efc608d997255157ab45cd8ceec002256392d
  66b1cd8615e6afc2f69c401f40481899d0933fa3
  a911eabf81b1281ebea7efb164590879b1c934e2
  d809921ce4de59f4296ec7eca43a42f297ec9a0d
  5c1f52eaa0f0ca308141fae8853800843330e47a
  4d7313b3c4c2f2dbeb5fad1928c78bce2c8ffa48

qa/motion-lifetime-78
  d0180083eabdf6b0ba7221fbb77c92fafb0527ff
  9a7e567fc3d814e9f31a92b56269375cb2408491

qa/motion-ng-memory-78
  44fbcb5937049bf8d2183989b55f5c95a1301597
  d88d2f6915476b393cc9e0d19d0b92c5313d8f51
  1f2f03f0fffe5232c9daee121a60f1db1dd8dd64

qa/motion-three-78
  8a2e5a5aa8e5d8e441f37e1625286f6a3e0ae24e
```

</details>

### Windows receipts by product revision

| Product | Windows run and retained artifact | Scope |
| --- | --- | --- |
| 03c080b5 | [48932246426 / Windows job 150497087803](https://github.com/sh4869221b/niconeon/actions/runs/48932246426/job/150497087803) | Main CI passed 18/18, including QML scales 1.5 and 2 |
| Main and 6f085687 | [48941743862 / 16603176821](https://github.com/sh4869221b/niconeon/actions/runs/48941743862/artifacts/16603176821) | Original queue and row reuse witnesses |
| e46fc58e | [48943832582 / 16603699015](https://github.com/sh4869221b/niconeon/actions/runs/48943832582/artifacts/16603699015) | Full regression and interruption |
| 878b802f | [48946957902 / 16604782685](https://github.com/sh4869221b/niconeon/actions/runs/48946957902/artifacts/16604782685), [48947606665 / 16605881647](https://github.com/sh4869221b/niconeon/actions/runs/48947606665/artifacts/16605881647) | Global pool saturation, direct destruction and duplicate quit controls |
| ca6f3d4a | [48951703638 / 16606808518](https://github.com/sh4869221b/niconeon/actions/runs/48951703638/artifacts/16606808518), [48951363368 / 16607406729](https://github.com/sh4869221b/niconeon/actions/runs/48951363368/artifacts/16607406729) | Delayed acknowledgement, sparse snapshots and repeated 4,608/4,609 crossings |
| Main, 878b802f and ca6f3d4a | [48951944157 / 16607388074](https://github.com/sh4869221b/niconeon/actions/runs/48951944157/artifacts/16607388074) | Native kit for prior physical trials. The two service updates and the fallback cap change came later. |
| d691e229 | [48955656949 / 16608154900](https://github.com/sh4869221b/niconeon/actions/runs/48955656949/artifacts/16608154900), [48956226079 / 16609516102](https://github.com/sh4869221b/niconeon/actions/runs/48956226079/artifacts/16609516102) | GUI movement cap, retirement and re-entry, both cleanup orders |
| f7593b20 | [48957621952 / 16609787633](https://github.com/sh4869221b/niconeon/actions/runs/48957621952/artifacts/16609787633) | Live and closing publications, held real operations, warning and independent retirement as detailed below |
| f7593b20 | [48959490454 / 16610034648](https://github.com/sh4869221b/niconeon/actions/runs/48959490454/artifacts/16610034648) | Exact application build, 19/19 CTest targets and seven focused targets three times |
| Main and f7593b20 | [48959284107 / 16610711460](https://github.com/sh4869221b/niconeon/actions/runs/48959284107/artifacts/16610711460), [48959682252 / 16610329612](https://github.com/sh4869221b/niconeon/actions/runs/48959682252/artifacts/16610329612) | Command admission and empty callback checks, then the stale warning witness on both revisions |
| Main, f7593b20 and 95bdd573 | [48960079803 / 16611590279](https://github.com/sh4869221b/niconeon/actions/runs/48960079803/artifacts/16611590279) | Same probe source, each revision run three times with the expected old warning count required |
| 95bdd573 | [48960809192 / 16611111726](https://github.com/sh4869221b/niconeon/actions/runs/48960809192/artifacts/16611111726) | Full product regression, 19/19 and seven targets three times, plus the named warning test |

### Service review

[Command admission](https://github.com/sh4869221b/niconeon/blob/95bdd573426da261370a54acf33d0e61d7e3de76/src/app/CommentService.cpp#L312) belongs to the GUI. Each [executed or skipped command](https://github.com/sh4869221b/niconeon/blob/95bdd573426da261370a54acf33d0e61d7e3de76/src/app/CommentService.cpp#L153) posts an acknowledgement. Closing suppresses publication and removes pending latest values. It leaves acknowledgements connected so slots drain normally. A skipped tick can bypass its result callback during terminal close. Its scheduling flag cannot admit more work after stop. The service has no restart operation.

The [paired probe](https://github.com/sh4869221b/niconeon/blob/884206df726fe3c38928ee4956f7637e0a14eab5/tests/qa/comment-callbacks/callbacks.cpp) observed depths 32 through 1 at successive invalid-regex failure callbacks, then the same depths for 32 successful snapshots. Each cycle rejected its 33rd command. An old session was replaced, a prior revision discarded, and two coalesced ticks retained the seek. One empty replacement at cursor 249 ms and a reentrant ordinary empty response at 250 ms were delivered. The latter still held its own slot. It admitted 31 more commands and closed at depth 32 with a profile and tick pending. Depth was zero inside `stopped`. These are supported error returns and cooperative cancellation. An uncaught C++ exception across Qt dispatch, out-of-memory termination and a lost event loop were outside the trials.

A video fetch error could outlive its session. The [reproduction](https://github.com/sh4869221b/niconeon/blob/7ca6571147481fcf4b998bb73ef2ed32db38c849/tests/qa/comment-callbacks/callbacks.cpp#L15) uses a rejected test endpoint without network access. It delivers a live fetch warning, then switches to another local video immediately before the second queued result reaches the GUI. Main and f7593b20 each published the obsolete warning three times in three trials, despite correctly rejecting the old open result. [95bdd573](https://github.com/sh4869221b/niconeon/blob/95bdd573426da261370a54acf33d0e61d7e3de76/src/app/CommentService.cpp#L272) checks the originating video at the GUI for mapping, fetch and cache warnings. Startup warnings and application-wide filter results retain their separate lifetime. The [product regression](https://github.com/sh4869221b/niconeon/blob/95bdd573426da261370a54acf33d0e61d7e3de76/tests/unit/comment_service_test.cpp#L46) uses the same delivery boundary.

[Three-arm comparison][callbacks] on Windows Server 2025 (Qt 6.12.1, GCC 16.2.0) verified that the probe source matched the original witness. Each revision passed both admission and empty result controls three times. Each reported one live warning per repetition. Main and f7593b20 again delivered one stale warning per repetition. The correction delivered zero obsolete warnings and zero operation failures after reentrant stop in all three runs. The invalid-regex backlog may be skipped before execution, so this last count complements the forced old failure in the [active operation test][active]. The callback-only build directly links the selected service and domain sources. The separate application build below verifies the complete tree.

Workflow `a131a19831391031482e93082a071d9f80359a4d` produced [artifact 16611590279](https://github.com/sh4869221b/niconeon/actions/runs/48960079803/artifacts/16611590279), SHA-256 `3cb38f8dad69f40a0717a739ec8b13beed0b0d95a4dc30ac99ccd08f5f10cf9b`. Recreate each service source digest with `git -c core.autocrlf=true archive <commit> src | sha256sum` in Bash. All three matched on independent verification. The corrected archive has SHA-256 `60c9a17b1ade9d99e1594d3d382dc1ec1ed5e67ddfe8518e67f97d0d642392e1`.

### Application checks and excluded attempts

The [accepted Windows job](https://github.com/sh4869221b/niconeon/actions/runs/48960809192/job/150589329476) used QA workflow `4d3f5a0181cb3a01de03369723af992d0049eccb` to build product `95bdd573426da261370a54acf33d0e61d7e3de76`. The downloaded [evidence archive](https://github.com/sh4869221b/niconeon/actions/runs/48960809192/artifacts/16611111726) has SHA-256 `cc4abcc7f74d41d958e647c745bfacde3bfcf1edbbf259d1705b4acfb613d174`. The recorded Release executable SHA-256 is `103b160330871477cd6b5f67005573954569c44dbcef924cddb0021e210b57ee`. The artifact contains test evidence only.

The verified JUnit reports show zero failures or skips. All 18 Windows targets from main remain present and `danmaku_motion_queue_test` brings the total to 19. The focused log contains 21 passes across motion, NG drop, retained raster handoff, timeline, comment service, service regression and application controller. A separate Qt file report records the new warning test. All eight commit and tree pairs in `source.txt` match the local Git range.

The product workflow checks out the explicit source commit, compares its tree and immediate parent, checks the allowed delta and records the SHA-256 of each tracked file before installing the SDK. It checks the manifest again after building and after CTest. The 158 entries match Git blobs or the equivalent Windows checkout with CRLF on 124 text files. The only differences between f7593b20 and 95bdd573 are `src/app/CommentService.cpp`, `tests/unit/comment_service_test.cpp` and `docs/architecture.md`.

The Windows build uses the pinned Qt 6.12.1 UCRT64 SDK and mpv 0.42.0 headers, with libmpv from runtime artifact `16598159981`, SHA-256 `98c4769418822036ace740e22b3354fa0dc4f4c31b84d2f7068bc976cd8bac43`. QML runs offscreen with the software backend. OpenGL E2E, physical scanout and audio are outside this run.

Three QA failures are excluded from the passing receipts. [48958940260](https://github.com/sh4869221b/niconeon/actions/runs/48958940260) compared a Git for Windows checkout with MSYS Git and stopped on line endings before CTest. [48960079530](https://github.com/sh4869221b/niconeon/actions/runs/48960079530) expected a different CTest summary string. [48960155857](https://github.com/sh4869221b/niconeon/actions/runs/48960155857) passed both CTest phases but the later direct Qt invocation left a zero-byte redirected text file. The final recipe uses CTest exit status, JUnit files, the individual run records and Qt's explicit file reporter.

## Checks after the eight-commit handoff

Keep [95bdd573](https://github.com/sh4869221b/niconeon/tree/95bdd573426da261370a54acf33d0e61d7e3de76) as the immutable pre-fix witness. The separate product branch `fix/comment-snapshot-bound-78` adds [e7eb5bdd](https://github.com/sh4869221b/niconeon/commit/e7eb5bdd718daafbe3b4f8a2ce1cc4dfcfb04a47), tree `746f4686e0163e65da68ff0b4884fcb2ecc5e594`. Only FilterManager, Store, their test and the in-process contract change. The earlier eight commits are already ancestors. The worker shutdown code and all renderer files are identical on both revisions.

### Counted comment result entries

The service admits up to 32 outstanding commands. Each command producing a filter snapshot also needs a finite result size. One connection can repeatedly replace an NG row while another retains the removed user and adds a newly observed one. SQLite stays at or below 10,000 rows while the second engine grows across replacements. Publishing the full local list multiplies this growth by up to 32 pending callbacks.

The [Windows witness](https://github.com/sh4869221b/niconeon/blob/e89cac3a2103722edfece39c1ef0099b2b2e2686/tests/qa/filter-reservations/reservations.cpp) seeds a temporary database with 9,998 NG users and one regex. An insertion through the real service fills the last slot. A second connection removes 32 rows and either replaces them or leaves them free. The service admits 32 registrations and refuses the next command. A test-only marker on the worker proves all 32 are posted before the GUI processes any response. Both cases check Undo and owner reclamation before asserting the bound. [48968519815 / 16613963704](https://github.com/sh4869221b/niconeon/actions/runs/48968519815/artifacts/16613963704) required both original failures in each of three repetitions.

| Branch under test | Duplicate from peer, peak / sum | Fresh inserts, peak / sum |
| --- | --- | --- |
| 95bdd573 | 10,032 / 320,528 | 10,032 / 320,528 |
| e7eb5bdd | 10,000 / 320,000 | 10,000 / 319,504 |

The [paired check](https://github.com/sh4869221b/niconeon/actions/runs/48968963083/artifacts/16614975507) at QA revision `188fd1d15f054020f75313c6cdd5e4dc65c40c59` required both old failures and both corrected passes on each of three iterations. The source archive digests for `src` match both product revisions. A green comparison workflow includes expected red cases for the old code.

On the corrected revision, a user unknown to a full local engine causes a validated reload in the duplicate read transaction or the writer transaction. The prior engine and Undo survive a failed refresh. A read-only duplicate keeps the prior Undo. A successful new registration receives a fresh token. Fresh insert snapshots run from 9,969 through 10,000. The 320,000 bound counts logical filter entries in the 32 admitted results. Allow separately for the startup snapshot (up to 10,000), the GUI model, shared backing storage and the worker's active and staged engines. These counts cannot establish an aggregate process memory cap. The [follow-up trials](exit-and-refresh.md) measure revalidation cost, subsequent command delay, simultaneous occupancy and early application exit.

### Live owner destruction and remaining raster work

The [two-owner probe](https://github.com/sh4869221b/niconeon/blob/5d82736f49c845d6efbf4bb3c027d43c36fbd71b/tests/qa/live-owners/live.cpp) holds both real workers inside signal dispatch after they have posted their results. It fills the 32 comment slots, submits 4,608 motion rows, then records 513 edits while the reply is still outstanding. There must be one motion sequence and a pending full replacement. The [request captured by the queued call](https://github.com/sh4869221b/niconeon/blob/e7eb5bdd718daafbe3b4f8a2ce1cc4dfcfb04a47/src/danmaku/DanmakuController.cpp#L1531) stays alive while the worker signals its reply. A 258,048-byte request and a 258,048-byte reply can coexist. This is 516,096 logical row bytes across both directions at that observation, excluding allocator slack, indexes, snapshots and GUI state. The two directions have separate payload limits.

The native Windows test invokes shutdown twice or directly destroys a still-live controller without a prior stop. An independent GUI event queued before destruction releases the first held worker. Watchdog expiry fails the test. The other owner stays pending until explicitly released. Both orders require zero post-stop publications and exactly one ready notification for normal shutdown or zero after direct destruction. The Qt event loop stays alive for final reclamation. No production timeout releases ownership.

[Windows run 48969247490](https://github.com/sh4869221b/niconeon/actions/runs/48969247490) used QA revision `5d82736f49c845d6efbf4bb3c027d43c36fbd71b`. Both product archives matched Git. Both revisions passed all four cases three times. All calls returned within the first elapsed millisecond. This measures the synchronous call only. In all 24 cases the independent GUI event ran after return and both thread objects eventually cleared. [48968780420](https://github.com/sh4869221b/niconeon/actions/runs/48968780420) failed during compilation because the QA source lacked a timer header and provides no teardown result.

The [join helper](https://github.com/sh4869221b/niconeon/blob/e7eb5bdd718daafbe3b4f8a2ce1cc4dfcfb04a47/src/runtime/WorkerThread.hpp) starts the native join in a private pool after the Qt finished signal. It retries a timed slice without abandoning the owner. A permanently stuck worker must remain pending. These trials require the Qt event loop to keep running and cannot establish cleanup after it exits.

For the reviewed integrated head, repeat with the actual raster worker held inside painting and a separately posted result or wake. Direct destruction must return before the independent GUI release event. The closing controller cannot retain live callbacks. Charge each raster allocation across pending, in-flight, completed, delivered-but-unconsumed and upload stages until the last relevant owner releases it. Count transitions, shared buffers and concurrent replacements explicitly. Verify seek, DPR, rebind, cancellation and close release each reservation exactly once, including stale, failed and oversized work. Measure cache retention separately. Apply the six real owner orders below and retain the physical UI, GL and audio checks. No raster owner exists in these two standalone revisions.

### Windows receipts for the snapshot correction

The following SHA-256 values cover the downloaded evidence archives. Each row links the actual workflow run and artifact. QA commits are excluded from product integration.

| Windows run / artifact | Product under test | SHA-256 |
| --- | --- | --- |
| [48968519815 / 16613963704](https://github.com/sh4869221b/niconeon/actions/runs/48968519815/artifacts/16613963704) | 95bdd573, original witness | `bd58a48efc9bc497b3ff3c650948cbcc590014692c3d97bf35158f79e4d4c17f` |
| [48968963083 / 16614975507](https://github.com/sh4869221b/niconeon/actions/runs/48968963083/artifacts/16614975507) | 95bdd573 and e7eb5bdd, counted filter results | `62fc648170aca0edfe491087fd3417a924c21244fc204510e7f925faaf3dcb3a` |
| [48969247490 / 16614688252](https://github.com/sh4869221b/niconeon/actions/runs/48969247490/artifacts/16614688252) | 95bdd573, held comment and motion operations | `7612bbd2cd173f8067ab6f01bccc93a6a56b89d31378f7262e8aaa96e3f11b7f` |
| [48969247490 / 16614882220](https://github.com/sh4869221b/niconeon/actions/runs/48969247490/artifacts/16614882220) | e7eb5bdd, held comment and motion operations | `a35f51a0809d47b82d0ec892b4f0c503e201e456fb1f2a8f3506be9e84b562c0` |
| [48969002051 / 16614408150](https://github.com/sh4869221b/niconeon/actions/runs/48969002051/artifacts/16614408150) | e7eb5bdd, Release application and regression tests | `1d7a0bf9498f5ec2b89f6eb481ceb841805c13b7fd8a83621460be8565ae661f` |

[Job 150615264452](https://github.com/sh4869221b/niconeon/actions/runs/48969002051/job/150615264452) at QA revision `da4bd7d4f4570d676abeb12b81c8776a554be7be` built the uninstrumented product. The nine commit/tree pairs and 158 tracked files match Git after accounting for Windows line endings on 124 files. The recorded Release executable SHA-256 is `1b56eecc588fcdf02bf3306860380dd08f7f14415ef8d3014109fafe46f59027`. All 19 CTest targets passed. Motion, filter manager, store, comment service, service regression and application controller each passed three additional times. The focused Qt report covers both NG paths and the existing valid and invalid regex snapshot cases, with zero failures or skips. No physical playback or audio result is implied.

## Reference arms

| Mode | Commit | What the test establishes |
| --- | --- | --- |
| UNCHANGED_MAIN | `03c080b5b08caac9446f4648b16967850efe7db4` | Enabled-worker reference for a long tick at both loads and the explicit worker-off control |
| MOTION_ONLY | `ca6f3d4a935b7f8bcca53fa1d42c8f6f0ca8fe16` | Previous candidate and required negative control for the long tick |
| FALLBACK_FIXED | `d691e229cdb524298630bea318c3ccc11c99f721` | Corrected geometry and re-entry, both release orders and direct controller destruction |
| HISTORICAL_RASTER | `fa1e0c6805feaeb1a3f97dd35f13fd67c5498173` | Historical three-thread witness before the #78 shutdown changes. Its result covers that old test slice only. See the historical arm in [run 48954873846](https://github.com/sh4869221b/niconeon/actions/runs/48954873846) |
| INTEGRATED_HEAD | Pending #65 decision | Only run against a pinned source that owns all three workers |

The [historical motion workflow](https://github.com/sh4869221b/niconeon/blob/9fe6e7306b25c76561d6987bcf4b211fa04122e5/.github/workflows/worker-join-gates.yml) intentionally checks for specific failures on the reference revisions. A green workflow means the controls behaved as specified. Inspect `observations.txt`, test logs and JUnit files to identify actual failures. Require three repetitions and zero skips. Do not count a hard timeout as a detected failure witness.

## Active operation shutdown on Windows

The [Windows workflow](../../../.github/workflows/active-shutdown.yml) runs a [Qt probe](../active-shutdown/active.cpp) that exercises the real comment and motion owners together. It opens a native test window, uses a temporary settings directory, in-memory SQLite and synthetic data, and calls the production shutdown entry twice. The timer and queue assertions run before either test gate releases. A healthy peer must retire while its sibling is still busy. Every successful close requires both owner pointers to clear and one quit notification.

* With taps OFF the build uses the pristine product archive. Test setup queues markers after a comment operation and a real motion frame. The test deliberately withholds GUI delivery until both markers return. A live control accepts the NG update, fades the matching row, advances an unrelated row and receives a playback result. The close cases require queued tick and motion replies to leave the overlay untouched.
* With taps ON the [staging script](../active-shutdown/stage.py) adds one observation call after a successful in-memory INSERT before commit, after appending a timeline record, and after one 128-row movement chunk. Each case stops inside one real operation. Each barrier has a 10 s failure escape. The test holds it past the 2 s warning and checks the exact owner's warning, ongoing GUI timer delivery and pending status. A timer sample demonstrates event processing and leaves frame pacing unqualified.
* The two comment holds fill all 32 slots. Check post-stop rejection before and after draining, zero outstanding commands, exactly one active checkpoint, and successful retirement of the other owner. The raw worker signal count distinguishes a completed write from a GUI publication. A cancelled tick contributes one stale receipt. A motion interruption must prevent the second chunk and frame publication.
* The workflow pins the archive trees and logs product, wrapper, runtime and binary identities. The two baseline failures must have the specified publication cause. A timeout, a different failure or a skip fails the workflow. The follow-up must pass both modes and all focused CTest cases. See the source records, per-case text and JUnit reports, before/after tap digests and observations in the artifact.

### Results for the comment and motion owners

[Run 48957621952][active] used [QA e61f4d93](https://github.com/sh4869221b/niconeon/tree/e61f4d93bced99fc187d3835674e284969d47b17/tests/qa/active-shutdown), Qt 6.12.1, GCC 16.2.0 and Windows Server 2025. [Artifact 16609787633](https://github.com/sh4869221b/niconeon/actions/runs/48957621952/artifacts/16609787633) has SHA-256 `7b0dc200f903bd0ec5296cb726adcbdd64fdb99851ae1a3a25976fde9f44bf72`.

| Product | Posted NG result | Held insert | Other observations |
| --- | --- | --- | --- |
| [d691e229](https://github.com/sh4869221b/niconeon/blob/d691e229cdb524298630bea318c3ccc11c99f721/src/app/CommentService.cpp#L246) | 3/3 late GUI mutations | 3/3 late GUI mutations | All six produced a filter change, row fade and new overlay snapshot. The GUI had already requested shutdown. |
| [f7593b20](https://github.com/sh4869221b/niconeon/blob/f7593b206882c32d9efb6017b2dc0361c788554c/src/app/CommentService.cpp#L241) | 3/3 suppressed | 3/3 suppressed | All six raw write successes arrived at the worker probe. The closing GUI received zero NG or filter publications. Live controls retained NG, fade, motion and playback. |

Across nine finite holds on f7593b20 the healthy owner cleared in 50–56 ms as observed by GUI polling. The test counted 221–225 GUI timer callbacks per hold, including the wait after release. Each case observed the named 2 s warning, one final quit signal and zero pending commands. The test elapsed counter includes deliberate holds and a final 50 ms observation period. It cannot estimate normal exit latency. Eight focused CTest targets passed three times on the pristine follow-up, including the [new startup and mid-notification shutdown tests](https://github.com/sh4869221b/niconeon/blob/f7593b206882c32d9efb6017b2dc0361c788554c/tests/unit/comment_service_test.cpp#L95).

For the integrated revision, keep the original baseline as a failure control. Pin the combined source and tree, review its delta, and update the workflow's follow-up comparison accordingly. Adapt the probe's current owner checks to include the actual raster owner in the final join condition. Require healthy C and M retirement while R is held and healthy R retirement while either C or M is held. Reuse the pre-paint and queued-wake controls below under the same warning and admission checks. Ensure the selected raster path actually ran.

### Issue #78 acceptance evidence

The table follows the [issue criteria](https://github.com/sh4869221b/niconeon/issues/78). Each receipt belongs to the named revision. The two-owner controls leave production qualification open until [#65](https://github.com/sh4869221b/niconeon/issues/65) has been integrated and the physical controls below have run.

| Criterion | Covered evidence | Remaining work |
| --- | --- | --- |
| GUI and render thread isolation | [Comment operations](https://github.com/sh4869221b/niconeon/blob/d691e229cdb524298630bea318c3ccc11c99f721/src/app/CommentService.cpp#L13) and [motion](https://github.com/sh4869221b/niconeon/blob/d691e229cdb524298630bea318c3ccc11c99f721/src/danmaku/DanmakuUpdateWorker.cpp#L12) run on distinct non-GUI owners in the [active trials][active]. | [Current GUI raster work](https://github.com/sh4869221b/niconeon/blob/d691e229cdb524298630bea318c3ccc11c99f721/src/danmaku/DanmakuController.cpp#L665) requires #65 and integrated render-thread verification. |
| Bounded cross-thread queues | [32-command ingress](https://github.com/sh4869221b/niconeon/blob/95bdd573426da261370a54acf33d0e61d7e3de76/src/app/CommentService.cpp#L312), [motion limits](https://github.com/sh4869221b/niconeon/blob/d691e229cdb524298630bea318c3ccc11c99f721/src/danmaku/DanmakuMotionMailbox.hpp#L13), [Windows regression][suite], [capacity evidence][boundary], [pending filter entry counts](#counted-comment-result-entries) and [simultaneous work](exit-and-refresh.md#simultaneous-work-and-release). | Verify integrated raster requests, results, upload traffic and retained cache bytes, including high water and cancellation. |
| Overflow and backpressure documented | [Queue contracts and motion policy][contracts], [slot accounting][callbacks], [saturation and latest-value tests](https://github.com/sh4869221b/niconeon/blob/d691e229cdb524298630bea318c3ccc11c99f721/tests/unit/service_regression_test.cpp#L51), [Windows regression][suite]. | Add the selected #65 policies for in-flight bytes, coalescing, retry and invalidation. |
| Reject stale results | [Video warning and empty reply controls][callbacks], [seek revisions](https://github.com/sh4869221b/niconeon/blob/d691e229cdb524298630bea318c3ccc11c99f721/tests/unit/service_regression_test.cpp#L129), [motion sequence and epoch tests](https://github.com/sh4869221b/niconeon/blob/d691e229cdb524298630bea318c3ccc11c99f721/tests/unit/danmaku_motion_queue_test.cpp#L113), [Windows regression][suite] and [late-publication trials][active]. | Repeat on the integrated SHA with result and wake already queued, including genuine raster cancellation. |
| Switch, seek and DPR safety | [Delayed network replacement](https://github.com/sh4869221b/niconeon/blob/d691e229cdb524298630bea318c3ccc11c99f721/tests/unit/service_regression_test.cpp#L160) and [existing raster handoff suite][suite]. | Run the integrated worker during source changes, seek, DPR/font invalidation and render consumer replacement. Verify visible pixels. |
| Join ordering and cleanup | [Two-owner join order and direct destruction][boundary], [held cleanup and late reply tests](https://github.com/sh4869221b/niconeon/blob/d691e229cdb524298630bea318c3ccc11c99f721/tests/unit/danmaku_motion_queue_test.cpp#L175), [active owner cancellation][active], [direct destruction with live replies](#live-owner-destruction-and-remaining-raster-work) and [early Qt exit](exit-and-refresh.md#exit-before-worker-retirement). | All three real owners, all six orders, held paint, direct destruction, queued wake and dedicated leak/race checks remain open. A permanent stall remains pending. |
| Render path avoids worker waits | [Current ownership design][contracts]. The [active trials][active] exercise GUI liveness during worker holds. | Inspect and measure the integrated Qt Quick render thread during each stall with real GL. |
| Depth, high-water and cancellation metrics | [Motion counters](https://github.com/sh4869221b/niconeon/blob/d691e229cdb524298630bea318c3ccc11c99f721/src/danmaku/DanmakuController.cpp#L2019), [service counters](https://github.com/sh4869221b/niconeon/blob/d691e229cdb524298630bea318c3ccc11c99f721/src/app/CommentService.hpp#L51) and [active shutdown receipts][active]. | Verify all raster and upload metrics, execution duration, completion latency and end-to-end shutdown timing on the integrated revision. |
| Thread ownership table | [The current table][contracts] names the GUI, comment, motion and Qt Quick render owners. | Replace the provisional raster entry with the adopted #65 ownership and lifetime. |

[callbacks]: https://github.com/sh4869221b/niconeon/actions/runs/48960079803
[contracts]: https://github.com/sh4869221b/niconeon/blob/95bdd573426da261370a54acf33d0e61d7e3de76/docs/architecture.md#thread-and-ownership-table
[suite]: https://github.com/sh4869221b/niconeon/actions/runs/48960809192
[boundary]: https://github.com/sh4869221b/niconeon/actions/runs/48956226079
[active]: https://github.com/sh4869221b/niconeon/actions/runs/48957621952

## Enable the three-owner matrix

On `qa/motion-three-78`, [workflow 8a2e5a5a](https://github.com/sh4869221b/niconeon/blob/8a2e5a5aa8e5d8e441f37e1625286f6a3e0ae24e/.github/workflows/worker-join-gates.yml) builds one pinned product archive at a time. [Run 48972835041](https://github.com/sh4869221b/niconeon/actions/runs/48972835041/artifacts/16616079154) validated the unmodified 51935e71 source with two real owners, using the normal motion setting. It includes both orders, direct destruction and a deliberately premature ready signal, each repeated three times. The fixture detected the injected signal synchronously with the final native cleanup held. Only the genuine notification after retirement could approve the window close. The [receipt validator](validate.py) also rejected five malformed records per repetition. It rejects an order omission, duplicate, early notification, undetected injected fault and a mismatched owner count. These tests leave the three-owner gate open.

1. Wait for a reviewed production raster revision and resolution of #65's first-visible decision. Review its integration with the chosen #78 history against then-current main separately. Ensure the real controller closes admission for all three workers and includes the actual raster owner in the ready predicate. Review repeated aboutToQuit behavior against [the native lifecycle trials](lifetime.md).
2. Pin `RASTER_REFERENCE` to that reviewed raster SHA, `INTEGRATED_HEAD` to the reviewed combined product commit and `INTEGRATED_TREE` to its Git tree in the workflow environment. A partial set fails. All three empty selects only STANDALONE_HEAD. The recipe verifies the pinned Git objects, the integrated tree and a changed danmaku source path. It does not prove source equivalence for a squash or apply any patch. Verify component diffs explicitly when selecting the integrated head.
3. On the same QA branch confirm `rasterOwner()` in [gates.cpp](gates.cpp) resolves the production owner and that the stimulus reaches the reviewed raster path. The provisional adapter expects a controller member named `m_rasterWorker`. If its representation or lazy startup differs, adapt the probe to that reviewed API and prove it services real painting. No override is used to force an opt-in worker mode. Missing or non-distinct owners and workers that never start fail. Thread identity alone cannot prove actual paint work.
4. A push of the workflow or probe paths to `qa/motion-three-78` runs the workflow. It builds `join_gates` with `JOIN_PROBE=INTEGRATED_HEAD` when pinned, and runs the six orders below plus direct destruction and an injected early signal three times. Require three `VALID arm=INTEGRATED_HEAD` receipts with six normal results each, one destruction result, one injected detection and five negative receipt checks. Each JUnit report must have ten passing cases including both fixture hooks. Verify the source archive, test source, Qt, mpv and binary identities. If the pinned runtime artifact expires, repin it as a separate reviewed input.
5. This workflow focuses on cleanup ordering. The earlier motion continuity evidence and the [historical early-close and held-paint reference](https://github.com/sh4869221b/niconeon/actions/runs/48954873846) remain separate. On the reviewed integrated SHA also run the full Windows regression, motion gap controls, active cancellation, held paint, real result/wake, session and DPR invalidation, consumer rebind and the physical checks below. Include both window close and independent exit with I/O outstanding. Do not infer leak or race freedom from the order check.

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

Keep cached media position, estimated target-to-trigger, measured trigger-to-GL and trigger-to-Qt-swap deltas separate. A busy slot on the first tick would support the delayed-ACK diagnosis. All eight physical pairs reported an idle first tick. The controlled delayed acknowledgement remains a separate fault. In the two later 4,609-row pairs, onFrame p95 moved from 0.301 to 1.244 ms and from 0.286 to 1.501 ms. Corresponding Qt swap p95 moved from 17.703 to 17.380 ms and from 17.522 to 18.290 ms. That variation leaves steady overload and daily playback open. Require matching runtime, input, viewport, actual GL IDs and successful retirement before comparing orders.

For steady playback retain the number of GUI ticks, reply callbacks, local ticks and swap intervals. Report `gui_tick_plus_reply_total_us / phase.gui_update_duration.count` as amortized GUI microseconds per tick. Report summed GUI callback elapsed time over the measured wall span separately. This is a wall-time fraction and includes descheduling. Use `gui_reply_duration.count` to show changes in work placement. Local ticks are already included in the tick sum. Never sum percentiles or treat amortized time as a frame percentile. For a genuine per-frame combined distribution, record each non-overlapping callback's start/end and assign it to a common time window before aggregating.

The [native recorder](https://github.com/sh4869221b/niconeon/blob/c224092201576224ff9ed56e43cb41da3fdf3276/tests/qa/motion-playback/MotionPlaybackQa.cpp#L374) stores duration samples. Its existing arrays cannot reconstruct joint per-swap costs. For the next paired capture, use this QA-only procedure on both arms.

1. Use the existing `motionqa::now()` steady clock in microseconds. Keep bounded per-thread samples for GUI `onFrame` and `handleWorkerFrame` entry and return, and the direct `frameSwapped` time. Capture across both window edges. Preserve the original trigger, time origin and phase. Reject overflow, missing boundaries or a clock reversal.
2. Offline, for each complete consecutive swap interval wholly inside the measured phase, intersect the union of the two GUI callback streams with that half-open interval. Sum the covered microseconds. Split work spanning swaps and keep zero-work intervals. The sum must equal the union duration clipped to the first and last included swaps.
3. Report interval and callback counts, combined wall time p50/p95/p99 and total, and keep separate tick, reply and swap statistics for each order. This measures GUI occupancy between Qt swaps. It cannot attribute a callback to pixels on a monitor.

Compare native Qt swap and new-video swap counts, p95, p99 and long intervals per measured second in the same display mode. Record each order individually. A repeated deterioration in either work or swap delivery warrants investigation under matched sustained input. The eight short pairs cannot define a numerical daily-playback threshold. Hardware GL calls, Qt swap signals, visible scanout and audible continuity are separate outcomes.

## Manual qualification after #65

Use the exact integrated Windows build on the physical playback setup. Keep the runtime, fixture, profile, viewport and display mode matched. Compare application and viewport behavior on play, pause, seek and resume, source changes, resize or DPI changes, and normal window close using CUA. Check for the first visible comments, unexpected early culling, stale sprites and a responsive close. Repeat with the representative timeline workload. Keep the 4,608/4,609 synthetic boundary check as a separate result.

Check audible continuity independently using the synthetic audio pulses and a listener. Record the output endpoint and audible gaps or repeats separately from mpv A/V telemetry. Mark audio continuity unmeasured if no listener can verify it. Preserve GL identity and swap receipts for the same integrated revision. Apply the three-owner shutdown matrix above to that revision as well.
