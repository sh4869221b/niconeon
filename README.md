# Niconeon

Niconeon は、ローカル動画を再生しながらニコニココメントを時刻同期で弾幕表示する Windows / Linux 向けデスクトップアプリです。

## 構成

C++23 / Qt 6 の **単一プロセス・単一アプリケーション `niconeon`** です。
QML はレイアウト、見た目、操作の通知を担当し、再生制御・設定・コメント取得・SQLite・フィルタ・コメント放出は C++ が所有します。

- `src/app/`: ApplicationController、非同期 CommentService、エントリーポイント
- `src/domain/`, `src/comments/`, `src/filters/`, `src/storage/`: 型付きモデル、取得、timeline、NG/Undo、SQLite
- `src/playback/`, `src/danmaku/`: libmpv、既存 sprite/atlas renderer
- `src/ui/qml/`: View と presentation-only components
- `tests/`, `cmake/`, `packaging/`: Qt Test / Quick Test、CMake、単一アプリ配布

Rust、Cargo、Bazel、独立 core executable、stdio JSON-RPC は使用しません。

## 主な機能

- ローカル動画再生、Pause/Resume、Seek、音量、速度プリセット
- ファイル名の `sm` / `nm` / `so` + 数字からコメント取得
- NGユーザーのドラッグ登録、即時フェード、直近1件のUndo
- 正規表現フィルタ、SQLite永続化、取得失敗時のキャッシュfallback
- コメント表示切替、runtime profile (`high` / `balanced` / `low_spec`)、放出上限・同一内容coalesce
- 計測ログ、About / ライセンス表示

IDなし・コメント取得失敗・キャッシュ不正でも、有効なローカル動画の再生は継続します。
初回ロードは描画contextの準備完了まで保持し、手動で開き直す必要がない構成です。

## 開発

採用環境は C++23 対応 compiler、CMake 3.25+、Ninja、Qt 6.8+、同一 Qt build の GuiPrivate 開発ヘッダー（Debian: `qt6-base-private-dev`）、libmpv、pkg-config、Qt SQL SQLite driver です。GuiPrivate は renderer の render-target pixel size 取得だけに使い、Qt minor 更新時には rebuild と OpenGL 回帰テストが必要です。Windows UCRT64 は `qt6-base` package に同ヘッダーを含みます。
Linux はディストリビューションの開発依存を使い、Windows は MSYS2 UCRT64 を使用します。
Linux CIはDebian 13上でQt 6.12.0と公式セキュリティ修正をソースからbuildします。WindowsはMSYS2 UCRT64のQt 6.12.1を使用し、公式レシピを固定してQtBaseを再buildします。Qtの最低対応版6.8とは区別します。再現手順と対応ソースは[build-and-validation](docs/build-and-validation.md)を参照してください。

Linux CIのメディアSDKはFFmpeg 9.0.2、libass 0.17.5、LittleCMS 2.20もソースから構築し、対応ソースと実際の配布ライブラリを検証します。FFmpegの旧Sonic/ppなど上流で削除された機能は[更新時の互換性注意](docs/build-and-validation.md#latest-linux-media-sdk)を参照してください。

Linuxで通常利用する場合はAppImageを推奨します。Linuxの`*-binaries.zip`は依存ライブラリを同梱しない開発者向け成果物で、ビルド時と同一のQt 6.12 SDK（GuiPrivateのprivate ABIを含む）とメディアSDKが必要です。Debian 13標準のQt 6.8だけでは利用できません。

libmpv は補間テーブル初期化修正を含む公式 0.42.0 を使用します。Linuxではlibplaceboも公式7.387.0へ更新します。Meson はこれら外部依存の build に使い、アプリ本体は CMake で build します。

```sh
# Meson / curl / patch と libmpv・libplacebo の開発依存（下記build-and-validation参照）をインストール後:
scripts/deps/build_libplacebo.sh "$PWD/build/mpv-runtime"
export PKG_CONFIG_PATH="$PWD/build/mpv-runtime/lib/pkgconfig:${PKG_CONFIG_PATH:-}"
export LD_LIBRARY_PATH="$PWD/build/mpv-runtime/lib:${LD_LIBRARY_PATH:-}"
scripts/deps/build_mpv.sh "$PWD/build/mpv-runtime"
export NICONEON_LIBPLACEBO_SOURCE_DIR="$PWD/build/mpv-runtime/share/niconeon/libplacebo-source"
export NICONEON_MPV_SOURCE_DIR="$PWD/build/mpv-runtime/share/niconeon/libmpv-source"
cmake --preset linux-debug
cmake --build --preset linux-debug
ctest --preset linux-debug
./build/debug/niconeon

cmake --preset linux-release
cmake --build --preset linux-release
ctest --preset linux-release
```

Windows、Sanitizer、clang-format / clang-tidy、パッケージングの詳細は [build-and-validation](docs/build-and-validation.md) を参照してください。
`CMAKE_EXPORT_COMPILE_COMMANDS=ON` が既定で有効です。

## 設定・データ互換性

既存のNG/regex DBと分離済みコメントcache DBのパスを維持します。
NG登録ごとのUndoを識別するため、既存の `ng_users` には登録ID列を追加します。既存の登録は引き続き適用されます。
旧データDB内 `comment_cache` は、cache DBへのtransaction commit後に移行元tableを削除します。移行失敗時は元データを保持します。

- Linux: `$XDG_DATA_HOME/niconeon/niconeon.db` / `$XDG_CACHE_HOME/niconeon/comment-cache.db`（未設定時は標準HOME配下）
- Windows: `%APPDATA%/sh4869221b/niconeon/data/niconeon.db` / `%LOCALAPPDATA%/sh4869221b/niconeon/cache/comment-cache.db`
- UI設定は従来のQt organization/application (`sh4869221b` / `Niconeon`) を維持
- regex は `QRegularExpression` (PCRE2) に移行。一般的な既存patternとUnicodeは試験し、無効な保存patternを黙って破棄しません。Rust regex固有の構文との完全互換は保証しません

## 計測・再現

```sh
NICONEON_AUTO_VIDEO_PATH=/path/to/movie_sm9.mp4 \
NICONEON_SYNTHETIC_COMMENTS=ramp NICONEON_AUTO_PERF_LOG=1 \
NICONEON_AUTO_EXIT_MS=60000 ./build/release/niconeon
```

描画targetは既定60fpsです。`NICONEON_DANMAKU_RENDERER=atlas|frame_image`、`NICONEON_DANMAKU_WORKER=on|off`、`NICONEON_SIMD_MODE=auto|scalar|avx2` を維持しています。
60fpsの正式達成や実GPU性能はビルド成功・headless testから推定しません。

### 隔離 Windows 検証版の短いシーク

既存の一時停止シーク5ケースに短い前後シークを追加するには、検証専用の成果物を次の設定で起動します。
`sm90001.mp4` はローカルの24秒・720p・60fpsの合成動画を指定します。

```powershell
$env:NICONEON_QA_PROFILE = 'temporary'
$env:NICONEON_QA_SHORT_SEEK_SEQUENCE = '1'
$env:NICONEON_SYNTHETIC_COMMENTS = 'ramp'
$env:NICONEON_AUTO_VIDEO_PATH = 'C:\path\to\sm90001.mp4'
$probe = Start-Process .\niconeon.exe -Wait -PassThru -RedirectStandardError .\short-seek.log
Get-Content .\short-seek.log
$probe.ExitCode
```

短いシーク検証時はアプリが合成コメントを毎秒3件に固定します。7,250 ms と
7,400 ms を3往復し、要求 ID が一致する着地通知、安定した再生位置、シーク待機の終了、
描画スナップショットの固有 ID 一覧を照合します。期待件数は22、23、22件で、
`sm90001-dummy-7-1`（7,333 ms）は7,400 ms側だけに現れます。全12ケースが成功すると
`Niconeon QA short seek PASS round_trips=3` を記録して終了します。

## 移行と後続gate

この変更は [#59](https://github.com/sh4869221b/niconeon/issues/59) の移行です。
新規network/JSON/SQLite/filter処理は専有workerで実行し、queue上限・generation cancellation・停止処理を実装しています。
既存rendererのGUI raster・cache/queue上限を含む全runtime qualificationは [#65](https://github.com/sh4869221b/niconeon/issues/65) / [#78](https://github.com/sh4869221b/niconeon/issues/78) のblocking follow-upです。
media clock/cursor、production video/text方式、60fps性能、Windows実GPU、Wayland、HDR、長時間安定性の正式gateは [#75](https://github.com/sh4869221b/niconeon/issues/75) に従います。

[Architecture / ownership](docs/architecture.md) と [test plan](docs/test-plan.md) に検証範囲と残件を記載しています。

## ライセンス

自作ソースはMIT (`LICENSE`)、配布バイナリはGPL-3.0-or-later (`COPYING`) 条件です。
配布物には `LICENSE` / `COPYING` / `SOURCE_CODE.md` / `THIRD_PARTY_NOTICES.txt` を同梱します。
実際に同梱するQt/libmpvと推移依存のライセンス・対応ソース義務はリリースごとに確認してください。
