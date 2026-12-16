# Scoop での更新・削除と設定の引き継ぎ

[課題 #31](https://github.com/sh4869221b/niconeon-mygo/issues/31) の Windows x64 検証記録。2026-12-16 に GitHub Releases の v0.1.10 と v0.1.11 を使った。

**v0.1.10 で保存した 1.5 倍速、オフラインモード、本文の正規表現、NG 登録は、v0.1.11 への更新後も有効だった。** 通常の `scoop uninstall niconeon-mygo` では旧版を含むアプリ本体、コマンドとスタートメニューのショートカットが消えた。同じユーザーで再導入すると、アプリは AppData に残った設定を読み込み、ファイルパネルの表示・非表示も復元した。

## 試験結果

[最終試験の 5 ジョブ](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49757057523) はすべて合格。通常のインストール 12 回、更新 3 回、削除 7 回はすべて終了コード 0。意図してハッシュを不一致にした更新 2 回は終了コード 1 で止まり、旧版がそのまま使えた。

| ケースと実行ログ | 条件 | 確認結果 | 起動回数 |
| --- | --- | --- | ---: |
| [clean](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49757057523/job/153282377465) | v0.1.11 を新規導入。パネル表示時と非表示時にそれぞれ削除・再導入 | いずれも表示状態を復元。再度開いてもフォルダーと降順を保持 | 7 |
| [upgrade](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49757057523/job/153282377292) | 旧 2 アプリと同居。v0.1.10 から v0.1.11 へ直接更新 | 速度・本文フィルター・NG・オフラインを保持。更新後の初回再生は実測 1.51 倍 | 6 |
| [recovery](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49757057523/job/153282376740) | 旧 2 アプリと同居。新しく取得した ZIP を誤ったハッシュで照合 | 更新を拒否。旧版をコマンドとショートカットから起動。いずれも実測 1.50 倍。正しいハッシュで再試行に成功 | 8 |
| [roundtrip](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49757057523/job/153282379350) | v0.1.11 削除後に v0.1.10 を導入。キャッシュ済み ZIP を誤ったハッシュで照合 | 更新を拒否。旧版を両経路から起動。v0.1.11 へ更新し直すと、最初に保存したパネルを復元 | 8 |
| [timing](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49757057523/job/153282377877) | v0.1.11 の再導入後、昇順・降順を切り替えて即座に終了し、再起動する操作を 8 回反復 | フォルダー・表示・幅・並べ替えを維持。保存された先頭行には後述の変化あり | 21 |

ケースごとに独立した使い捨て VM を使用した。各ケースを通して同じ Windows 標準ユーザー、SID、既定のプロファイルと合成素材のパスを維持した。更新前・更新後・削除後・再導入後の比較では、アプリを閉じた状態でファイル名、SHA-256、最終更新時刻を照合した。設定の退避・コピー・手直しや `--profile-dir` は使っていない。

最終試験ではコマンド経由 19 回、スタートメニュー経由 31 回の計 50 回で正常終了。速度セレクターの 1.5 倍に対し、動画の再生位置の変化量を実経過時間（約 1.2 秒）で割った値は 1.47～1.52 倍だった。判定の許容差は ±0.12 倍。一時停止中の画面を 93 回確認した。

先行する [34 回の起動](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49755258657) と [50 回の起動](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49755856042) でも、全件が正常終了した。この 2 回はランナー側で Git を使い、試験スクリプトと動画だけを準備した。最終試験では準備段階にも Git を使わなかった。

3 回分の [Niconeon MyGo に対する Scoop 操作 72 件](scoop-lifecycle-operations.csv) と [実アプリ起動 134 件](scoop-lifecycle-observations.csv) を別々に記録した。前者の `scoop_exit` は Scoop の終了コード、後者の `app_exit` はプレーヤーの終了コード。各 CSV の `case` は上表のケース、`run_id` と `job_id` は GitHub Actions の識別子に対応する。

### 旧パッケージとの同居

`upgrade` と `recovery` の VM には、同じ bucket の [Qt 版 niconeon 0.0.21](https://github.com/sh4869221b/scoop-bucket/blob/f1fc55cc67f19bbda3d83d4372fdc484f8144106/bucket/niconeon.json) と [Niconico Desktop MyGo 0.4.18](https://github.com/sh4869221b/scoop-bucket/blob/f1fc55cc67f19bbda3d83d4372fdc484f8144106/bucket/niconico-desktop-mygo.json) を先にインストールした。

- Qt 版の `HKCU\Software\sh4869221b\Niconeon` に速度 2 倍、オフライン有効を設定。Roaming と Local の `sh4869221b\niconeon` 配下にデータベースとキャッシュの置き換えを検出する目印を置いた。データベース本体の動作は試していない。
- `%APPDATA%\NiconicoDesktopMyGo` に合成の `playback.json` と `library.json` を作成。どちらのアプリの設定も変わらず、各 EXE・コマンド・ショートカットの内容と参照先を維持した。旧 2 アプリ自体は起動していない。
- Niconeon MyGo の初回は 1 倍、オンライン、音量 50%、フィルター 0 件で始まった。動画 ID を含まない名前で、合成動画と同名のローカルファイルからコメントを読み込んだ。

## 配布物とマニフェスト

| 版 | `SOURCE.txt` と同じコミット | マニフェスト | Windows x64 ZIP の SHA-256 |
| --- | --- | --- | --- |
| [v0.1.10](https://github.com/sh4869221b/niconeon-mygo/releases/tag/v0.1.10) | [e93315c](https://github.com/sh4869221b/niconeon-mygo/commit/e93315c8a823f40333c990f6acb7c2b81ea40f24) | [fd9b90c](https://github.com/sh4869221b/scoop-bucket/blob/fd9b90c72f452ef617ef5e5ce95de5d7d6c6419f/bucket/niconeon-mygo.json) | `7844b680d39daf6fdc167ef8d483f67827b726f008dde8d057f3d05bc850aa9e` |
| [v0.1.11](https://github.com/sh4869221b/niconeon-mygo/releases/tag/v0.1.11) | [a77ef54](https://github.com/sh4869221b/niconeon-mygo/commit/a77ef5454b817385d71323b1987f60d13b1d27b7) | [f1fc55c](https://github.com/sh4869221b/scoop-bucket/blob/f1fc55cc67f19bbda3d83d4372fdc484f8144106/bucket/niconeon-mygo.json) | `1b569e5cbeb99ce5a71c3a1552a530e6b434c6406f238786d2483c7530fedc39` |

両版の EXE は未署名。各リリースの `SHA256SUMS.txt` と bucket にある ZIP の値を照合した。署名による発行元の保証はない。

Scoop の `niconeon-mygo` コマンドとスタートメニューの `Scoop Apps\Niconeon MyGo.lnk` は、どちらも `%USERPROFILE%\scoop\apps\niconeon-mygo\current\NiconeonMyGo.exe` を指す。更新前後に `current` のジャンクションが対象の版を指すこと、起動した EXE の SHA-256 が当該版の値と一致することを確認した。

## 設定の保存先

両版のマニフェストに `persist` の指定はない。このアプリは Windows のユーザー別 AppData に設定を書く。Scoop の `persist\niconeon-mygo` への退避や、再導入時に試験側で行うコピーは不要だった。

| ファイル | 何を確認するか |
| --- | --- |
| `%APPDATA%\NiconeonMyGo\settings.json` | 起動時の速度、オフラインモード |
| `%LOCALAPPDATA%\NiconeonMyGo\comment-filters.json` | 本文の正規表現 |
| `%LOCALAPPDATA%\NiconeonMyGo\ng-users.json` | 合成投稿者 1 人の NG。鍵や照合値をログに残さない |
| `%LOCALAPPDATA%\NiconeonMyGo\file-panel.json` | 表示、フォルダー、並べ替えの向き。[v0.1.11 から追加](https://github.com/sh4869221b/niconeon-mygo/commit/a77ef5454b817385d71323b1987f60d13b1d27b7) |

## ハッシュが合わない場合

[試験した Scoop の更新処理](https://github.com/ScoopInstaller/Scoop/blob/fdd8f6a77e42e9650a53b0a6f033b92f263e6dc5/libexec/scoop-update.ps1#L313-L360) は、まず新しい ZIP を取得して SHA-256 を照合する。一致しなければ対象のキャッシュを取り除き、旧版を削除する前に処理を止める。拒否した ZIP がキャッシュから消え、v0.1.11 の導入先も作られていないことを確認した。展開中やリンク切り替え後の失敗、停電時にも自動で戻せるという保証はない。

ローカルの `e4` bucket だけで v0.1.11 の `architecture.64bit.hash` を 64 文字の `0` に置き換え、URL はそのままにした。Scoop は `Hash check failed!` と上表の v0.1.11 の ZIP の SHA-256 を返した。拒否後も v0.1.10 のフォルダーと `current`、コマンド、リンク、アプリ設定を保持。修復をせず、誤ったハッシュのままで両方の経路から v0.1.10 を起動し、正常終了を確認した。その後、正式な内容をローカルに戻して同じ更新を行うと成功した。

[予備試験](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49753545681/job/153270606095) では、Windows PowerShell 5.1 で `powershell.exe -File bin\scoop.ps1 update niconeon-mygo` を直接呼ぶと、ハッシュ不一致の表示があっても外側のプロセスは 0 を返した。[試験用の呼び出し方](../tools/e4/scoop-command.ps1) で Scoop の `$LASTEXITCODE` を明示的に返すと失敗は 1、成功は 0。判定にはエラー表示と期待値・実測値、導入後のファイル、実際に起動した EXE のハッシュも使った。

## 再現条件

- [専用ワークフロー](../.github/workflows/e4-scoop.yml) と [試験スクリプト](../tools/e4/) を使用。GitHub ホストの Windows Server 2025 x64（ビルド 26100）上で、Windows 標準の PowerShell だけを使って試験スクリプト 5 本と動画 1 本を取得し、SHA-256 を検証した。ソースのチェックアウトはない。VM 側で一時ユーザーを作り、管理者グループに属さないことと Windows が返す既定のフォルダーを確認した。一時ユーザーの作成と削除はランナーが担当し、パッケージ操作とプレーヤーの起動には標準ユーザーの Windows PowerShell 5.1 を使った。
- [Scoop Core v0.6.0](https://github.com/ScoopInstaller/Scoop/tree/fdd8f6a77e42e9650a53b0a6f033b92f263e6dc5) を ZIP で用意し、ユーザーの `scoop\shims` を登録。隔離したローカル bucket に正式なマニフェストをバイト単位で複製し、Core と bucket の自動更新を避けるため最終更新時刻を設定。`aria2` は無効。実際のアプリ ZIP は公開 URL から Scoop が取得した。同じ版の再導入ではキャッシュから ZIP を読み、再度ハッシュを照合した。正式 bucket への書き込みはない。
- `scoop install e4/niconeon-mygo` → 旧版で設定 → ローカルのマニフェストを差し替え → `scoop update niconeon-mygo` → 現行版でパネルを保存 → `scoop uninstall niconeon-mygo` → `scoop install e4/niconeon-mygo`。各版で `current` の参照先、Scoop の導入記録、ZIP 内 18 ファイル（`third_party` の 13 ファイルを含む）、起動中の EXE と SID を確認した。
- コマンド経由では [合成 MP4](../testdata/silent.mp4) に日本語と空白を含む名前を付け、同名の `*.comments.json` に入れた合成コメント 3 件を使い、Windows UI Automation で操作。正規表現 `^予告[0-9]+$` で 0 秒の黄色い「予告31」、NG 登録で 10 秒の黄色いコメントが消え、5 秒の水色の「VISIBLE」が残ることをコメント一覧と実画面のカウンター・色で確認。スタートメニューからは引数なしで開き、同期デモを再生した。

### 開発ツールを使わない条件

最終試験のイメージは `win25-vs2026 20261207.335.1` と `win25-vs2026 20261213.340.1`、Windows PowerShell は `5.1.26100.33822` と `5.1.26100.34029`。ホストイメージには開発ツールがあらかじめ入っている。標準ユーザーの試験プロセスでは PATH を Scoop の shims、System32、Windows PowerShell、WMI に限定し、Go、Git、Visual Studio、C# コンパイラー、Python、Node.js、外部の展開ツール等 19 コマンドが解決できないことをチェックした。アプリのソースやビルド工程は使っていない。

一時ユーザーのプロセス開始記録にあったのは `powershell.exe`、`conhost.exe`、`attrib.exe`、同居試験の `Robocopy.exe`、Scoop の `niconeon-mygo.exe` とプレーヤーの `NiconeonMyGo.exe`。再生中に列挙したモジュールは、インストールした EXE と Windows 配下の DLL のみで、`d3d11.dll` と `mfplat.dll` を含んでいた。

[準備段階の試験](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49754747563) では、ユーザーの PATH に shims を未登録のまま Scoop を動かした際に `csc.exe` と `cvtres.exe` の起動を検出した。Scoop には [環境変数の変更を通知する際に Add-Type を使う処理](https://github.com/ScoopInstaller/Scoop/blob/fdd8f6a77e42e9650a53b0a6f033b92f263e6dc5/lib/system.ps1#L1-L29) がある。CSV に記録した 3 回の試験は、初期設定で shims を一時ユーザーの PATH に登録し、開発ツールの起動があれば試験を失敗させる条件で実施した。

### 並べ替え直後に終了した場合

[予備試験の 1 回](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49753545681/job/153270606727) では、並べ替え直後の終了と再起動を挟んで、アプリ設定の内容または更新時刻の比較が失敗した。Scoop の削除開始前で、差分のファイル名は記録していなかった。最終試験の `timing` 以外のケースでは、降順にしたあと、アプリが先頭行に動画名も保存したことを確認してから閉じた。

別途、[先行試験の `timing`](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49755856042/job/153278367978) で並べ替えボタンの表示変更を待ってすぐに閉じると、8 回中 8 回、再起動後に `file-panel.json` の `top.name` が変化した。昇順では「合成 動画.mp4」から「合成 動画.comments.json」へ、降順ではその逆に変わった。最終試験では同じ手順 8 回のうち 3 回目の昇順への変更時に限り、再起動後に先頭行が動画からコメントファイルへ変わった。各反復の間は Scoop 操作を行っていない。パネルの表示、フォルダー、幅、並べ替えの列と向きは維持され、他の設定 3 ファイルには変更がなかった。予備試験の差も同じ原因かは特定できていない。

## 次の公開版で確認すること

v0.1.10 はパネルの状態を保存しない。v0.1.11 で初めて書いた `file-panel.json` を、**v0.1.11 から次の公開版へ直接更新したとき**に引き継げるかは未検証。公開後に、同じ SID で表示・非表示の両方、フォルダー、並べ替え、速度、本文フィルター、NG、起動経路を再確認する。旧版を経由する往復試験とは区別する。

開発ツールが一切入っていない OS イメージでの動作は未確認。今回の範囲には、物理音声、複数モニター、実機の Windows 11、外部コメントの取得、`--purge`、公開前のビルド、正式 bucket への変更は含めていない。
