# Windows #59 合成音・アプリ経路専用 QA

GitHub の ZIP を照合後、新しい空のフォルダーへ展開する。PowerShell 7 と Python 3.10 以上。
同じリポジトリの Actions 成果物 16591721216（直接対照）と 16543439574（DLL）の外側 ZIP を
展開先の親フォルダーに置く。ファイル名は下記の例。各出力先は未作成にする。

```powershell
pwsh -NoProfile -File .\run-app-clock.ps1 -ClockArchive ..\16591721216.zip -OfflineOnly -OutputDirectory ..\offline
pwsh -NoProfile -File .\run-app-clock.ps1 -ClockArchive ..\16591721216.zip -RuntimeArchive ..\16543439574.zip -OutputDirectory ..\app
```

2行目は同じデジタル試験の後、通常の音量で既知の合成音を2本再生する。
音量を変更せず、終了まで操作しない。既存の直接 WASAPI 対照が必要な場合だけ、
16591721216 を別の空フォルダーへ展開し、そこで次を実行する。

```powershell
pwsh -NoProfile -File .\run-clock.ps1 -OutputDirectory ..\direct
```

両方とも 160×90、30 fps、12 秒、PCM16 stereo 48 kHz。アプリは自動終了タイマー18秒、
捕捉上限24秒、外側の監視36秒。1本ごとに検証用アプリを自動起動する。
Niconeon の QML・通常のファイルオープン・libmpv の WASAPI 経路を通り、既定の製品 EXE は起動しない。
テスト専用の一時 INI とメモリ DB を使い、Qt/QML ディスクキャッシュと mpv 設定の読み込みを無効にする。
アプリと検証された子だけの Job に限定。任意の PID や入力、本体設定変更、端末全体の録音、
マイク取得、デバイス音量の変更なし。捕捉サンプルは有限のメモリだけに保持する。
生成済み素材と実行ファイルは作業用領域から終了時に除去する。結果はローカルに保つ。

## 判定

- `app-results.json` の `pair_identified` は両試行、左右共に全180枠（各20 ms）と末尾が一致、
  正常列を異常列と区別し、Job と WASAPI が確認できた場合だけ真。
  clean は 0～179、fault は 99 を1回除き 141 を1回追加した同長の列。
  終了コード0はこの内容識別のみ。未一致時は出力された統計と各試行の記録を確認する。
- `marker_spacing_exact` は 400/5360/10800 ms の目印の相対間隔と左右の位置。
  `late_wasapi_covered` は後半のプロパティ通知の範囲。
  `qpc_intervals_checked` は番号区間と目印間のパケット QPC。各判定は独立。
- `app.*.legacy.strict_audio_continuity_gate` は既存の判定をそのまま記録する。正規の
  conhost が存在しても単一プロセスとは数えない。デバイス位置の全ゼロと捕捉側
  IAudioClock の E_NOINTERFACE は取得不能。アプリの描画側音声時計は取得しない。
  直接レンダラーの時計は別試行でのみ有効。識別成功でデバイス位置や物理出力を補わない。
- CI 用 `-PlayerSmoke` は別モード。通常と同様に自動選択した OpenGL で正常素材のみを開き、
  再生位置と一時設定を検査する。音声の捕捉・合格判定は行わない。
