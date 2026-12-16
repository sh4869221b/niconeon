# #84　並べ替え直後に閉じたとき、どの行が保存されたか

**保存した先頭行が再起動時に変わって見える現象を、一覧が 2 件のときに再現した。** 全件が収まるので、並べ替えで 2 行目に移ったファイルも画面内に残る。128 件の中ほどでは、終了時に保存した先頭行と復元した単一選択を、それぞれ同じファイル ID で確認した。今回、位置や選択が失われた例は確認できなかった。

[初回の ZIP 検証とスクリーンショット](https://github.com/sh4869221b/niconeon-mygo/blob/b5100d1d5a24914c3abf8ccfd4822684c333e650/docs/panel-sort.md) ・ [未保存の位置と選択から始めた試験](https://github.com/sh4869221b/niconeon-mygo/blob/233995d89e5da989d27d3d59510347b3d1fd1dd8/docs/panel-live.md) ・ [関連する回帰試験の PR](https://github.com/sh4869221b/niconeon-mygo/pull/85)

## 配布物をそのまま使った結果

|実行した ZIP|128 件で保存先頭と再起動の初回表示が一致|画面外に移った選択をホイールだけで確認|2 件で保存先頭が再起動後の 2 行目に移動|
|---|---:|---:|---:|
|[公開版 v0.1.11](https://github.com/sh4869221b/niconeon-mygo/releases/tag/v0.1.11)|52/52|32/32|23/34|
|[#83 反映後の main のビルド](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49761604291)|26/26|12/12|24/34|

2 件の各試行では、両方が再起動直後に見えた。旧先頭から新先頭への変化を記録した 47 組のうち、31 組では終了要求直前に旧先頭を読み取れた。16 組は従来の試験と同じく方向ラベルだけを確認して閉じた。並べ替え後の表示を確認してから閉じた場合は、すでに画面に見えていた新先頭が保存された。[末尾付近では表示できる範囲で復元する仕様](https://github.com/sh4869221b/niconeon-mygo/blob/a77ef5454b817385d71323b1987f60d13b1d27b7/README.md#L67-L73) と一致する。

一方、外部からの最終読取りと**初回の保存**の間で先頭が異なる例が、公開 ZIP で 1 組、main の ZIP で 3 組あった。この 4 組は保存先頭と再起動時の先頭が一致した。どの時点で画面が更新されたかを、次の試験で切り分けた。

## 実ウィンドウの最終フレームと終了処理

公開版の元コミット [a77ef54](https://github.com/sh4869221b/niconeon-mygo/tree/a77ef5454b817385d71323b1987f60d13b1d27b7) と #83 反映後の [a7aaf4e](https://github.com/sh4869221b/niconeon-mygo/tree/a7aaf4e4fc1a34167892dec56ff0d8dd3a64ad01) に、[検証専用の起動処理](../tools/panel-frames/trace_windows_test.go) を追加してビルドした。各ジョブで製品の追跡ファイルに差分がないことを確認した。ここからの件数は上の ZIP 試験とは別集計。

[通常の受け渡しで 184 組](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49767787690) と [結果の受け渡しを制御した例を含む 40 組](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49768789945) の合計 224 組。8 件の独立した使い捨て Windows 環境で NTFS の合成ファイルと一時プロファイルを使用し、選択を確認する追加の起動を含めて 509 回の正常終了を確認した。

|アプリが終了要求を処理した時点|128 件|2 件|最終表示から保存へ|再起動時の先頭|
|---|---:|---:|---|---|
|並べ替えなし|8|8|元の先頭を保存|元の先頭|
|UI に結果を渡す前|4|4|旧先頭を保存|128 件は旧先頭、2 件は新先頭|
|結果を反映済み、次の描画前|57|80|旧先頭を保存|128 件は旧先頭、2 件は新先頭|
|新しい一覧を描画済み|35|28|移動後の先頭を保存|移動後の先頭|

- **224/224 組**で最後に描画を終えたフレームの先頭と選択が、正常終了後の `file-panel.json` と一致した。再起動時も、最初の一覧フレームと、外部から最初に読み取れた一覧の先頭・次の行が一致した。
- **128 件の 104/104 組**で保存先頭と再起動の初回先頭が一致した。単一選択は初回フレームの選択状態と、再び閉じた後のファイル ID まで維持された。画面外になった 61 組はもう一度起動してホイールだけで確認した。
- **2 件の 120 組中 84 組**で、閉じたときの先頭は再起動時に 2 行目にあった。84 組はすべて、方向を切り替えて新しい並びを描画する前に閉じた例である。どの組も両方の行が見えた。
- 描画済み 63 組のうち **15 組**では、終了要求を受けた時点でアプリが保持していた保存用の先頭（`b.place.Top`）はまだ旧行だった。終了処理で新しい最終表示行に更新し、ディスクにも同じ項目を書き込んだ。[通常の保存待ち 500 ms と終了時のスナップショット](https://github.com/sh4869221b/niconeon-mygo/blob/a77ef5454b817385d71323b1987f60d13b1d27b7/app_panel_state.go#L119-L150) を区別できる。

### 同じ初期位置からの比較

公開版のソースを使った 128 件の降順表示で、スクロール後に上端が 095、選択が 091 になるようにした。表では `.mp4` を省略した。選択は全例で 091 のまま。リンク先に同一試行のフレーム記録と保存内容を載せた。

|試行|最終描画|終了要求を処理したときの一覧|保存先頭|再起動時の初回描画|
|---|---:|---|---:|---:|
|[結果の受け渡しを保留](panel-frames/delivery-release-middle-03-hold-down.json)|095|095、並べ替え中|095|095|
|[結果反映後、次の描画前](panel-frames/delivery-release-middle-05-fast-down.json)|095|新しい行は未配置|095|095|
|[新しい並びを描画した後](panel-frames/delivery-release-middle-07-drawn-down.json)|080|080|080|080|

未配置の間は [一覧の可視範囲が空を返し](https://github.com/sh4869221b/niconico-desktop-mygo/blob/4a491beca97f3e2786b1ead1ea36210c37f03670/dependencies/mygo/ui/list.go#L486-L497)、[前の先頭項目が保持される](https://github.com/sh4869221b/niconeon-mygo/blob/a77ef5454b817385d71323b1987f60d13b1d27b7/app_panel_state.go#L79-L116)。2 件で同じ時点に閉じた [05-fast-down](panel-frames/delivery-release-two-05-fast-down.json) は、動画を先頭として保存した。再起動時、コメントが 1 行目、同じ動画が 2 行目だった。両方が収まるときの [上揃えの処理](https://github.com/sh4869221b/niconico-desktop-mygo/blob/4a491beca97f3e2786b1ead1ea36210c37f03670/dependencies/mygo/ui/list.go#L1788-L1815) と対応する。

## 外部から読み取った最後の行が古くなる場合

全 224 組中 32 組は方向ラベルだけを確認した対照試験。外部の UI Automation（UIA）で終了要求直前の行を読み取った 192 組のうち、13 組はアプリの最終フレームと異なった。以下の 2 例は、試験側の読み取り時刻により旧行と新行の両方が記録される仕組みを示す。時刻は方向切り替えの呼び出し開始からの経過 ms。

|観測点|[main・128 件・追加待ちなし](panel-frames/trace-main-middle-19-fast-down.json)|[公開版ソース・2 件・読取り後に 8 ms の待ちを指定](panel-frames/trace-release-two-41-gap-down.json)|
|---|---|---|
|先頭の UIA 読取り開始|16.779|8.365|
|UIA 読取り終了と戻り値|24.445、095|10.942、動画|
|終了要求を送る処理の開始～復帰|24.449～24.474|21.341～21.351|
|新しい一覧のフレーム終了|24.137、080|24.290、コメント|
|アプリで終了要求を処理|24.510|24.326|
|初回保存 → 再起動の初回表示|080 → 080|コメント → コメント|

- **追加待ちなしの 4 組**では、UIA が先頭の行を読み始めてから戻り値を得るまでに、新しい一覧のフレームが完了した。外部には旧行が返り、アプリは新しい行を保存した。
- **8 ms の待ちを指定した比較試験 32 組のうち 9 組**で差が出た。1 組は読取り中、4 組は読取り後から終了要求を送る前、4 組は終了要求を送る処理が戻った後からアプリの終了イベントまでに新しいフレームが完了した。

これらは同じ種類のずれを時刻付きで確認した例である。配布 ZIP で外部読取りと初回保存に差があった 4 組の内部時刻は測っていない。[以前の #31 の 8 回中 1 回](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49757057523/job/153282377877) も、当時の終了前の画面は記録されていない。個々の過去の試行がどの瞬間に閉じたかは確定できない。時点を変えて集めた試行の比率から日常使用での発生率を推定することもできない。

## 記録方法と全試行

- [MyGo の通常の描画](https://github.com/sh4869221b/niconico-desktop-mygo/blob/4a491beca97f3e2786b1ead1ea36210c37f03670/dependencies/mygo/ui/runtime.go#L986-L1045) と [再描画](https://github.com/sh4869221b/niconico-desktop-mygo/blob/4a491beca97f3e2786b1ead1ea36210c37f03670/dependencies/mygo/ui/runtime.go#L1265-L1275) では、描画結果を渡す `present` の後にフレーム統計を出力する。[標準の統計出力](https://github.com/sh4869221b/niconico-desktop-mygo/blob/4a491beca97f3e2786b1ead1ea36210c37f03670/dependencies/mygo/ui/framestats.go#L137-L179) を `MYGO_FRAME_STATS=all` で有効にし、その時の可視範囲と選択、[終了要求と終了後の状態](../tools/panel-frames/trace_windows_test.go#L38-L108) をアプリの UI スレッド上で記録した。フレーム終了はアプリが処理を終えた時点を指す。物理ディスプレイの走査やデスクトップ合成の完了は測っていない。
- 外部の [上端の読取り](../tools/panel-sort/Probe.cs#L257-L279) と [終了要求](../tools/panel-sort/Probe.cs#L204-L212)、アプリ内の記録を Windows の高分解能カウンターで揃えた。対応する合成ファイルの [独立した ID 一覧](panel-frames/file-identities.csv) はジョブごとに異なる。
- [保留試験](../tools/panel-frames/trace_windows_test.go#L107-L130) では並べ替え結果を UI に反映する処理を 1 件保留し、通常終了の後に呼び出した。8 組とも終了要求時に処理が未完了で、遅れて届いた結果でも保存位置は変化しなかった。
- CSV の `phaseAtClose` はアプリで終了要求を処理した時点、`externalTop` は外部から読んだ先頭、`lastFrameTop` と `lastFrameChoice` は最終フレームの先頭と選択。`previousPlace` と `closedPlace` は終了処理の前後のアプリ内の保存用先頭値、`closeLayout` はその時点で配置済みの一覧の先頭。未配置、未測定または選択なしは空欄。対照試験でフレーム時刻が負なら、計測開始前からその画面が静止していた。
- `firstFrameRestart` と `firstFrameChoice` は再起動時の最初の項目を含むフレームの先頭と選択、`firstUIARestart` と `secondRow` は外部から読めた最初の 2 行。`nextSave` は再度閉じた後の保存先頭。抜粋 JSON は時刻、終了までの各フレーム、画面からの読取り、フォルダーのパスを除いた設定の記録を集めたもの。

|検証用ビルド|128 件|2 件|
|---|---|---|
|[通常の受け渡し](https://github.com/sh4869221b/niconeon-mygo/tree/81b9129dc32a84d7b895dc0fa0b0c3508b358644)・公開版ソース|[42 組](panel-frames/trace-release-middle.csv) ・ [ログ](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49767787690/job/153318523484)|[50 組](panel-frames/trace-release-two.csv) ・ [ログ](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49767787690/job/153318523916)|
|通常の受け渡し・main|[42 組](panel-frames/trace-main-middle.csv) ・ [ログ](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49767787690/job/153318523942)|[50 組](panel-frames/trace-main-two.csv) ・ [ログ](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49767787690/job/153318523935)|
|[保留試験を含む比較](https://github.com/sh4869221b/niconeon-mygo/tree/b676d71fa72dda533fe5072c9f07c886cf8abc6a)・公開版ソース|[10 組](panel-frames/delivery-release-middle.csv) ・ [ログ](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49768789945/job/153321929855)|[10 組](panel-frames/delivery-release-two.csv) ・ [ログ](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49768789945/job/153321930249)|
|保留試験を含む比較・main|[10 組](panel-frames/delivery-main-middle.csv) ・ [ログ](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49768789945/job/153321930245)|[10 組](panel-frames/delivery-main-two.csv) ・ [ログ](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49768789945/job/153321930451)|

[集計元の検証用成果物 8 件の SHA-256](panel-frames/ARTIFACTS.sha256) を照合してから、保存ファイル、画面の記録、フレーム時刻の順序を再確認した。
