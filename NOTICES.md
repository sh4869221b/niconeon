# 出典と第三者ライセンス

## Niconico Desktop MyGo からの流用

原作者側の依頼に基づき、[sh4869221b/niconico-desktop-mygo の v0.4.18](https://github.com/sh4869221b/niconico-desktop-mygo/tree/4a491beca97f3e2786b1ead1ea36210c37f03670)（コミット `4a491beca97f3e2786b1ead1ea36210c37f03670`）の次の部分を利用しています。上記のルートにアプリ全体のライセンス表記はありません。下記のライブラリの使用許諾はアプリ全体のライセンスを示すものではありません。

| 元のパス | この試作での利用 |
| --- | --- |
| `native_stream.go`, `catalog.go` | `comments.go` のゲスト動画情報・コメント要求、応答検証と `input.go` の ID 検証。認証、配信許可、動画配信処理を除外 |
| `bounded_read.go`, `native_comment_decode.go`, `native_comment_tokens.go` | 同名の読み取り上限、ブロック単位の解析、時刻順の安定ソート。配列の重複は拒否 |
| `comment_ng.go`, `native_comment_tokens.go` | 公開アカウントと動画別の匿名識別子の判定を参照。投稿者 ID は保持せず、`poster.go` でプロファイルごとの照合値に変換 |
| `internal/commenttext/text.go` | 同名の改行・空白・制御文字・表示長の処理 |
| `native_danmaku.go`, `native_danmaku_prewarm.go`, `native_display.go` | 同名の弾幕描画と先読み、文字サイズの定義。ローカル映像をコメント待ちにしないため、配信開始時の待機と専用計測バッチを除外 |
| `native_player.go`, `native_playback_rate.go`, `main.go` | `playback.go`, `app.go`, `main_windows.go` の MyGo ウィンドウ、動画の配置、描画、シーク、時刻表示、音量、速度、キー操作の一部 |
| `bounded_read_test.go`, `internal/commenttext/text_test.go`, `native_danmaku{,_bench,_paint,_prewarm}_test.go`, `native_player_view_test.go`, `native_playback_rate_test.go`, `native_danmaku_d3d11_windows_test.go` | 対応するテスト、合成デコーダーとオフスクリーンの検証方法。対象外の機能のケースを除外 |

ファイルの選択、ドロップ、ファイル名からの ID 判定、ローカル再生への接続、取得ジョブの切替、デモとパッケージはこの試作用に作成しました。Windows CI のアクション固定は `.github/workflows/ci.yml` を、起動テストでの操作対象の特定は `tools/releasecheck/official-login-smoke.ps1` の UI Automation 部分を参考にしています。

## MyGo とビルド依存関係

`github.com/egoist/mygo` [v0.11.1](https://github.com/egoist/mygo/tree/a6b1443931c10e6308c5fec726ec9544ee54bba5) の指定を、上記アプリの [dependencies/mygo](https://github.com/sh4869221b/niconico-desktop-mygo/tree/4a491beca97f3e2786b1ead1ea36210c37f03670/dependencies/mygo)（Git tree `fe092b3e7ccaacb41f988add71c026b75ba0c33d`）で置き換えています。Go がこのサブモジュールを直接取得し、`go.sum` で照合します。上流そのままの版とは異なり、`ui/video/mf_windows.go` と `mf_start_windows.go`、`ui/engine_video.go`、`ui/slider_scrub.go`、`ui/text_label.go`、`internal/text`、`internal/gpu/d3d11` 等の改修を含みます。

ライセンス本文と付随する特許許諾は同梱の `third_party/` にあります。プレーヤーの **右クリック → バージョン情報 → 依存ライセンス** でも、ビルド時に同じファイルから取り込んだ本文を読めます。

| 依存関係 | ファイル |
| --- | --- |
| MyGo（MIT） | mygo-LICENSE |
| Go 1.27.5（BSD-3-Clause） | go-LICENSE, go-PATENTS |
| github.com/ebitengine/purego v0.11.3（Apache-2.0） | purego-LICENSE |
| github.com/go-text/typesetting v0.3.5（Unlicense OR BSD-3-Clause） | go-text-typesetting-LICENSE |
| golang.org/x/image v0.48.0（BSD-3-Clause） | golang-x-image-LICENSE, golang-x-image-PATENTS |
| golang.org/x/net v0.65.0（BSD-3-Clause） | golang-x-net-LICENSE, golang-x-net-PATENTS |
| golang.org/x/text v0.45.0（BSD-3-Clause） | golang-x-text-LICENSE, golang-x-text-PATENTS |
| [Unicode データ](https://www.unicode.org/license.txt)（Unicode License v3） | Unicode-LICENSE |
| [Public Suffix List のソース](https://github.com/publicsuffix/list/blob/d6c92f1bbb7433e5db7b8405c25d4035fb8ff376/public_suffix_list.dat)（x/net/publicsuffix の生成元、MPL-2.0） | public-suffix-list-LICENSE |

Windows Media Foundation、Direct3D 11、DirectWrite、Win32 のファイル選択などは Windows にあるシステム機能を MyGo から呼び出します。Windows の DLL、コーデック、フォント、FFmpeg 本体は同梱しません。ニコニコの動画・取得コメントはテスト素材に含めていません。
