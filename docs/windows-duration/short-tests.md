# 切替、シーク、一時停止、復帰の再現手順

## 対象と環境

[main の a7aaf4e](https://github.com/sh4869221b/niconeon-mygo/commit/a7aaf4e4fc1a34167892dec56ff0d8dd3a64ad01) に対する [Windows CI の 2 回目](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49761604291/attempts/2) が作った x64 ZIP を使った。1 回目は [2 倍から 1.5 倍への変更直後の画像計測で停止](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49761604291/job/153297625173) し、ZIP 作成まで進まなかった。1 回目のメディア時刻は 1.50 倍、映像の測定値は 1.73 倍だった。

- 一時環境は Windows Server 2025 Datacenter x64（10.0.26100）と Windows 11 Enterprise ARM64（10.0.26200）。後者でもアプリは x64 版。比較では Windows の版と CPU アーキテクチャの両方が変わるため、どちらが原因かは判別できない。
- 1 画面の自動操作。主な操作試験は 1920 × 1080、プレーヤーは 1060 × 720。Windows 標準のファイル選択と、ローカルファイルを渡す OLE ドロップを使用した。実際のエクスプローラーからの手動ドラッグや日本語入力は [#28](https://github.com/sh4869221b/niconeon-mygo/issues/28) の別項目。
- 展開は新しいフォルダーで行い、ZIP の SHA-256、`SOURCE.txt`、EXE の SHA-256 を照合。試験専用の `--profile-dir` でオフライン、1 倍速、無音の合成 MP4 と同名の合成コメントだけを用意した。テスト用の代替 EXE に置き換えていない。
- 当時の [操作試験のコード](https://github.com/sh4869221b/niconeon-mygo/tree/261602c8f48ef88321a7fd308e20c23c5dbf29f7/tools) と [動作条件を固定したワークフロー](https://github.com/sh4869221b/niconeon-mygo/tree/261602c8f48ef88321a7fd308e20c23c5dbf29f7/.github/workflows) は検証専用ブランチの履歴にある。テスト時の ZIP は GitHub の保存期限付き。後から同じコミットをビルドしても ZIP のファイル日時などは変わり得る。

## 同じプレーヤーでの操作

1. 16 秒の `testdata/silent.mp4` を「甲 A.mp4」「乙 B.mp4」「丙 C.mp4」に複製する。A には 0、5、10、15 秒に黄、シアン、黄、シアンの上固定コメントを置く。B の色は逆順、C は同名コメントなし。
2. 動画引数なしで起動し、標準ダイアログで A を開く。B → C → A → C → B → A → B → C → B → A → C → A の順で 12 回切り替える。3 の倍数回目は標準ダイアログ、他は OLE ドロップ。直前の状態は一時停止と再生中を交互にする。
3. 各動画で一時停止して先頭に戻り、5 → 10 → 15 → 10 → 5 → 0 → 5 秒に移動する。位置と動画中の数字を読み、固定コメントの色が対応すること、C で黄とシアンが両方とも消えることを確認する。最初の 3 本では一時停止中に最小化して戻す。この操作はスリープの項目とは分けた。
4. 再開して再生位置の進行を確認し、再生中にも 5 秒進めてから 5 秒戻す。1 倍速の進行を再計測する。
5. 通常のウィンドウ終了で閉じ、終了コード、PID、旧ウィンドウ、EXE と動画のファイル共有状態を調べる。同じ隔離プロファイルで再起動して C を開き、コメントが残っていないことと再生の進行を確認して再び閉じる。

| 結果 | [Server x64](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49765410473/job/153310476897) | [Windows 11 ARM64](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49765410473/job/153310476250) |
| --- | ---: | ---: |
| 切替成功 | 12/12 | 12/12 |
| 一時停止中の 5 秒操作 | 91 | 91 |
| 再生中の 5 秒操作 | 26 | 26 |
| 動画の秒数と弾幕の色が対応した画面 | 121/121 | 121/121 |
| 一時停止中の時刻が目標の ±20 ms 以内 | 107/107 | 13/107 |
| 最小化から復帰 | 3/3 | 3/3 |
| 通常終了と残存なし | 2/2 | 2/2 |

色と秒単位の数字が合っていた回にも、ARM64 の時刻には目標から 33.3333 ms の差があった。下記の 1 ms 判定を満たさない。生の時刻は [x64](a7aaf4e/x64/operations.txt) と [ARM64](a7aaf4e/arm/operations.txt) に残した。

## 連続切替と失敗時の回復

[組み合わせを揃えた試験](https://github.com/sh4869221b/niconeon-mygo/blob/c747c382dbcbc690620e1eeff3f5f44d1f52b88d/tools/recovery-29.ps1) では A から B → C → A → C → B → A を 16 回繰り返した。方向 6 通り × 再生中／一時停止 × 選択／ドロップの 24 通りをそれぞれ 4 回。同じ PID、同じウィンドウで 96 回とも初回操作で成功し、最後の再生と通常終了を確認した。[Server x64 のジョブ](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49766487436/job/153314121330) と [Windows 11 ARM64 のジョブ](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49766487436/job/153314121933) の数値は [x64](a7aaf4e/balanced-x64/recovery.csv) と [ARM64](a7aaf4e/balanced-arm/recovery.csv) にある。

ただし、別の順序で [ARM64 のメディア準備が失敗した回](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49765410635/job/153310476861) がある。読み込みを始めて約 20 秒後、診断プレビューは 6 回とも「最初の映像の読み込みで失敗」「START_TIMEOUT」を表示した。

- 4、14、16、20、32、44 回目。いずれも A または B の再生中に C をドロップした。この操作順では C、再生中、ドロップの条件が重なる。対照試験では再現せず、動画名やコメントの有無を原因とは特定できない。
- 6 回とも前の動画が自然終端に到達。元の動画を再生し、元の数字とコメントの色、進んだ時刻を確認した。同じ PID 8944、HWND 328476 のまま標準ダイアログで C を選び直し、再生と黄・シアンの消失を確認した。
- 44 回目の再選択後、独立したバージョン情報ウィンドウを試験が前面と確認できずに停止。この回は 96 回の完走にも正常終了にも数えない。[操作の抜粋](a7aaf4e/recovery-arm-first/recovery.txt) と [完了した段階の計測](a7aaf4e/recovery-arm-first/recovery.csv) を収録した。別の 96 回の試験では同じプロセスが所有するウィンドウを UI Automation で確認するようにした。
- [同一の初期手順を実行した Server x64](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49765410635/job/153310477571) では 96/96 回成功。先行版で一時停止時にも復帰を確認した記録は [初期試行](earlier-attempts.md) にある。

## 映像と弾幕の切替を別々に観測

別の合成 MP4 3 本を使い、A は赤い映像に黄色、B は青い映像にシアン、C は灰色にコメントなしとした。画面取得のスレッドは、同じ画像から背景と弾幕を別々に読み取る。新しい背景になった後で旧背景に戻っていないこと、新背景と旧色が同居していないことを調べた。

| 試験 | 変更 | 採取枚数 | 観測の最大間隔 | 旧色の混入 | 新映像後の旧映像への逆戻り |
| --- | ---: | ---: | ---: | ---: | ---: |
| [Server x64](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49765410447/job/153310476072) | 42 | 701 | 94 ms | 0 | 0 |
| [Windows 11 ARM64](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49765990880/job/153312427871) | 42 | 712 | 231 ms | 0 | 0 |

新しい映像に対して対応するコメントがまだ出ていない瞬間も記録している。[x64 全サンプル](a7aaf4e/transitions/transitions.csv) と [ARM64 全サンプル](a7aaf4e/transitions-arm/transitions.csv) の `-` が弾幕のない画面。フレーム間のすべての表示状態は未確認。ARM64 のジョブは終了直後の EXE の共有確認で失敗している。

[再生位置のキー操作だけを行った x64 試験](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49765410518/job/153310476511) で、操作後に位置を問い合わせず画面を観測した。7 操作とも 250 ms、750 ms では弾幕の方が先に変わり、映像は旧位置のままだった。1.5 秒、3.2 秒、5 秒、6.25 秒では対応する映像に更新された。[各時点の値](a7aaf4e/passive-x64/passive.csv) は採取時刻であり、描画速度の合否基準は設定していない。

## Home 後に同じ動画の 1 ms の弾幕が残る事例

1. `testdata/silent.mp4` に 1 ms で「ONE MS」（シアン）、5 秒で「FIVE」（黄）、5.001 秒で「FIVE PLUS 1」（シアン）が出る上固定コメントを置く。
2. 一時停止した後、スライダーの中央をクリックしてフォーカスを確認し、実際の Home キーを送る。入力から 925、1275、1900、3250、6250 ms 後に時刻と動画内のフレーム位置、弾幕の色を取得する。各ファイル 2 回。
3. 同じ H.264 パケットを FFmpeg で再エンコードせず別の MP4 に収め、同じ操作を行う。さらに並べ替えフレームなしで作成した対照動画も比較する。

```sh
ffmpeg -i testdata/silent.mp4 -map 0:v -c:v copy -movflags +negative_cts_offsets+faststart -map_metadata -1 signed-offsets.mp4
```

| 6.25 秒以降の観測 | [Server x64](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49765410477/job/153310476309) | [Windows 11 ARM64](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49765410477/job/153310476906) |
| --- | --- | --- |
| 元の MP4 | 2/2 とも 0 秒、コメントなし | 2/2 とも 33.3333 ms、「ONE MS」あり |
| 同じ映像を収め直した MP4 | 2/2 とも 0 秒、コメントなし | 2/2 とも 0 秒、コメントなし |
| 並べ替えなしの対照動画 | 2/2 とも 0 秒、コメントなし | 2/2 とも 0 秒、コメントなし |

[映像自体の検査](fixture-timing.json) では、元と収め直したファイルで 960 パケットすべてのハッシュ、長さ、表示時刻が一致する。元の MP4 は time_base 1/15360、編集リストの media_time と先頭の合成時刻オフセットがともに 512 tick（約 33.33 ms）。収め直した MP4 は符号付きオフセットを使い、ともに 0 tick になっている。復号時刻の表現にも差がある。特定のフィールドや OS の実装まで原因を絞り込んではいない。

- 同じ動画の先頭フレームでは、[ARM64 の元ファイル](a7aaf4e/clock-arm/original-home-6250.png) と [収め直したファイル](a7aaf4e/clock-arm/signed-offsets-home-6250.png) に差がある。[x64 の元ファイル](a7aaf4e/clock-x64/original-home-6250.png) と比較できる。各時点の時刻と色は [ARM64](a7aaf4e/clock-arm/marker.csv) と [x64](a7aaf4e/clock-x64/marker.csv) にある。
- 先行版 e9151c6 では、[ネイティブの追加観測](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49758536796/job/153287346234) でも元の MP4 は `Seek(0)` を直接要求した場合に 33.3333 ms が確定し、描画時刻も同じ値だった。[確認位置と描画時刻](e9151c6/native-arm.csv) を収録した。これは ZIP の起動試験と分けた補足データ。
- [#65](https://github.com/sh4869221b/niconeon-mygo/issues/65) の類似症状で、同じ動画の冒頭で時刻と弾幕がずれる。別ファイルの弾幕の混入とは区別した。全動画の時刻から一律に 33 ms を引くと、既に正しいケースも変わるため補正していない。

## 終了直後の共有違反の確認

[最初の ARM64 の確認](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49765990880/job/153312427871) では、42 回切り替えた後の終了コードは 0 で、元のウィンドウと同名プロセスは消失していた。直後に EXE を排他的に開く操作だけが失敗し、その回では何秒後に開けるかは未測定。

[時間を区切った再確認](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49766728330/job/153314943656) では、PID 7180 の終了直後、EXE に対して共有エラー 32 が 4 回記録された。[測定値](a7aaf4e/exit-attempt-arm/exits.csv) では最後の失敗が 117〜118 ms、次の成功が 212〜214 ms。その後 10 秒まで再発せず、A、B、C の動画はいずれも最初から排他的に開けた。保持元のプロセスは特定していない。[同じ試験の Server x64](a7aaf4e/exit-attempt-x64/exits.csv) では再現しなかった。これらの試行では 2 回目の終了後、再起動した 3 回目のプレーヤーが空のままになり、試験がそこで停止した。標準ダイアログに渡すパスに区切り文字が混在していたため、Windows 形式に統一し、ダイアログが実際に閉じたことも確認する試験を別に行った。

[終了と再起動の 5 回を完了した Server x64](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49767605728/job/153317900295) と [Windows 11 ARM64](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49767605728/job/153317898499) では、終了コードはいずれも 0。次の 5 条件それぞれで終了から 10 秒間に 14 回調べた。

| 終了時の状態 | Server x64 | Windows 11 ARM64 |
| --- | --- | --- |
| 42 回切替後、A を再生中 | 最初から全ファイル可 | EXE は 4 回共有エラー、213 ms の回から可 |
| 動画未選択 | 最初から全ファイル可 | 最初から全ファイル可 |
| C を再生中 | 最初から全ファイル可 | EXE は初回共有エラー、35 ms の回から可 |
| A を一時停止中 | 最初から全ファイル可 | 最初から全ファイル可 |
| B を再生中 | 最初から全ファイル可 | 最初から全ファイル可 |

[Server x64 の 70 回](a7aaf4e/exits-x64/exits.csv) と [Windows 11 ARM64 の 70 回](a7aaf4e/exits-arm/exits.csv) ではいずれも元のウィンドウと同名プロセスがなく、3 本の動画は毎回排他的に開けた。共有エラーが解消した正確な時刻は、直前の失敗から次の成功の間にある。常に終了直後から EXE を置換できるとは判定していない。
