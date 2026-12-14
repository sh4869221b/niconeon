# Niconeon MyGo

Windows x64 のローカル動画に、ニコニコ動画の公開コメントを重ねる試作プレーヤーです。H.264 / AAC の MP4 を基準にしています。M4V も MOV も選択でき、対応形式は Windows の Media Foundation と導入済みのデコーダーに依存します。

## 試用 ZIP

1. [Windows x64 prototype の成功した実行](https://github.com/sh4869221b/niconeon-mygo/actions/workflows/windows.yml)で、対象コミットを確認し、Artifacts の **NiconeonMyGo-win-x64** をダウンロードします。GitHub へのサインインが必要です。保存期間は 14 日です。
2. ダウンロードした外側の ZIP を新しいフォルダーに展開します。中にある `NiconeonMyGo-win-x64.zip` と `SHA256SUMS.txt` を同じ場所に置き、その場所で PowerShell を開きます。
3. 次の操作で照合し、内側の ZIP を未使用のフォルダーに展開します。

```powershell
$zip = '.\NiconeonMyGo-win-x64.zip'
$line = (Get-Content .\SHA256SUMS.txt -Raw).Trim()
if ($line -notmatch '^([0-9a-fA-F]{64})  NiconeonMyGo-win-x64\.zip$') { throw 'Invalid checksum file' }
if ((Get-FileHash $zip -Algorithm SHA256).Hash -ne $Matches[1]) { throw 'SHA-256 mismatch' }
Expand-Archive -LiteralPath $zip -DestinationPath .\NiconeonTrial
Get-Content .\NiconeonTrial\SOURCE.txt
```

`SOURCE.txt` が実行対象のコミットと一致することを確認してください。EXE は未署名です。照合はファイルの整合性を確認するためのものです。発行元や配布経路が確認できない場合、Windows が起動をブロックした場合は起動を中止してください。

## 初回の確認手順（NUCBOX など）

他の利用と重ならない時間に、ZIP を展開したフォルダーから **NiconeonMyGo.exe** を起動します。インストールや管理者権限は不要です。設定・履歴・ログイン情報の読み書きは行いません。MyGo のアプリ名も既存アプリと別です。Windows の標準ファイル選択画面の履歴などは OS の設定に従います。

1. 初期画面には「動画を開く」と「同期デモ」が表示されます。開始時は等速、音量 50%、消音なし、弾幕オンです。端末の音量を先に下げてください。
2. **同期デモ** を押すと、同梱の `sync.mp4` を通信なしで再生します。16 秒間、中央の数字が毎秒変わり、短い音が鳴ることを確認します。黄色の上固定が 0 秒・8 秒、白の下固定が 1 秒・5 秒・9 秒・13 秒に出ます。3 秒・11 秒から水色などのコメントが右から左へ流れます。
3. 4 秒付近で一時停止し、数字・弾幕の位置が止まることを確認します。停止したまま 1 秒へ戻すと上固定が再表示されます。再開後、速度を **2×** にしても動画の秒数に対して同じ位置に表示されます。弾幕をオフにすると映像と音だけが続きます。
4. **開く** またはドロップで普通に `sync.mp4` を開くと合成コメントは消えます。ID なしでも再生でき、動画ID欄が表示されます。公開コメントを試す場合だけ、視聴できる公開動画の ID（例 `sm9`）を入力して「コメント取得」を押します。件数が出たら先頭へ戻してください。取得したコメントが最初の 16 秒にない場合もあります。
5. ファイル名での取得は、同期デモのコピーを `テスト [sm9].mp4` のようにして試せます。通信できない場合や対象動画が利用できない場合も動画は継続し、取得エラーと「再取得」が表示されます。取得中に ID のない別ファイルを開いても、古いコメントは表示されません。
6. 別の動画や実際の音声出力も確認し、閉じて再起動すると初期状態に戻ります。再生エラーの場合は動画形式、Windows のメディア機能、音声出力先を確認してください。

## 操作と通信

- 「動画を開く」または Ctrl+O、1 本のファイルのドロップ、起動引数のローカルパスに対応します。ネットワーク URL、UNC パス、プレイリストは対象外です。
- 再生・停止は映像クリックか Space、消音は M。シークバーはドラッグして離すと確定します。バーにフォーカスすると左右で 5 秒、Page Up / Down で 30 秒、Home / End で先頭・末尾へ移動できます。速度は 0.5×～2× です。変更できない場合は表示中の速度を維持します。
- ファイル名の `sm`、`nm`、`so` とそれに続く整数を検出し、再生開始後にゲストで動画情報と公開コメントを取得します。ファイル本体やファイル名、保存先は送信しません。異なる ID が複数ある場合や数字だけの場合は自動取得しません。「ID 変更」から訂正できます。
- 日本語向けの応答から最大 15,000 件を表示します。動画時刻を基準に、流れるコメントは記録時刻の 1 秒前から 4 秒間、上下固定は記録時刻から 3 秒間表示します。混雑時の重なりや装飾には公式プレーヤーとの差があります。
- ログイン、検索、動画の配信取得、コメント投稿、外部コメントファイルの読み込みはありません。

## 開発

配布用ビルドは `mygo_nowebview` と `mygo_noinspector` を指定して WebView2 ローダーと UI インスペクターを除外します。Go 1.27.5、Windows x64、PowerShell 7 を使用します。MyGo の固定先と流用範囲、第三者ライセンスは [NOTICES.md](NOTICES.md) に記載しています。

```powershell
$env:CGO_ENABLED = '0'
go test -mod=readonly -tags 'mygo_nowebview,mygo_noinspector,mygo_danmaku_render' -count=1 -v ./...
go vet -mod=readonly -tags 'mygo_nowebview,mygo_noinspector,mygo_danmaku_render' ./...
./tools/package.ps1
```

通常のテストはニコニコに接続しません。Windows CI では実ファイルのデコード・D3D11 の描画結果・時刻同期と、展開した EXE の起動を検証します。音声出力先がない場合は音声付きのケースだけをスキップし、同じ映像の無音版を検証します。物理モニターやスピーカーの出力は実機で確認してください。合成素材の再生成には Python 3 と FFmpeg を使い、`python tools/generate_sample.py` を実行します。
