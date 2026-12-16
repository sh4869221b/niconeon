# Windows 11 での日本語入力と動画の切り替え

[課題 #28](https://github.com/sh4869221b/niconeon-mygo/issues/28) の自動試験では、**100%・150% とも、最初の Enter で「日本語」が確定し、動画と停止位置は変わらなかった**。本文フィルターに登録されたのは 2 回目の Enter を押したときだった。

Windows 11 ARM64 上で x64 版を動かした結果であり、[Windows 11 x64 の実機での手入力](#windows-11-x64-実機で残る確認) は未確認。動画を起動引数で指定したときに、[再生準備がタイムアウトすることがある](#ファイルを開く経路による違いと未解決の現象)。

## 対象と方法

2026-12-16 に [main の e514aef](https://github.com/sh4869221b/niconeon-mygo/commit/e514aef215dde64bc23bef10ff5678ecd03f2049) から作成した [x64 ZIP](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49731680469) を使った。タイムアウトの追加診断を除き、展開した EXE をそのまま実行した。

- [Windows 11 での入力試験](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49738617205/job/153221662983#step:7:1) には、GitHub の一時 VM（Windows 11 Enterprise ARM64 ビルド 26200）を使用した。画面は 1 台、1920 × 1080。プレーヤーを倍率ごとに起動し、ウィンドウが 100% では 96 DPI、150% では 144 DPI であることを確認した。
- [入力試験の手順](https://github.com/sh4869221b/niconeon-mygo/blob/011fe1123496a9685e1633b9c4cacae71841e992/tools/windows-input-smoke.ps1) では、引数なしで EXE を起動し、保存先をプロセスごとに分離した。「動画を開く」の標準ダイアログで、日本語名のフォルダーから「夜の街　第一話 ＃１.mp4」を開いた。動画 2 本は [合成 MP4](../testdata/silent.mp4) のコピー。
- 5 秒台で一時停止し、ファイルパネルで別の「春の庭 第二話.mp4」を 1 回クリックして選択。再生が切り替わらないことを確かめてから、「メニュー → 本文フィルター」を開いた。

### 日本語名の展開先からの起動

[Windows 11 ARM64](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49742823176/job/153235304038#step:6:1) と [Windows Server 2025 x64](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49742823176/job/153235304574#step:6:1) では、ZIP を「動画プレーヤー 試用 96　＃１」などのフォルダーへ展開し、エクスプローラーで EXE を開いた。両倍率とも親プロセスの ID はエクスプローラーと一致し、引数はなく、実行パスは選択した EXE と一致した。Ctrl+O から日本語名の動画を開くと時刻が進み、ウィンドウを閉じたときの終了コードは 0 だった。

起動前の EXE アイコンに「夜の街　第一話 ＃１.mp4」をドロップする場合も試した。[Windows 11 ARM64](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49743724036/job/153238222319#step:6:1) と [Windows Server 2025 x64](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49743724036/job/153238222617#step:6:1) の両倍率で、[エクスプローラーから渡された引数の照合](https://github.com/sh4869221b/niconeon-mygo/blob/a91b2600d36f6ede879d2eae6595cecb89855379/tools/windows-input-launch.ps1) に合格した。引数は動画の正確なパス 1 件、元ファイルの内容は変わらず、再生時刻が進み、終了コードは 0 だった。

### 標準ダイアログで取り消した場合と確定した場合

[確認用 ZIP](windows-input/test-movies.zip) を Windows で展開し、2 本ともファイル名と SHA-256 を照合した。1 本目を一時停止し、Ctrl+O から 2 本目のパスを貼り付けて Esc で取り消した。再クリックなしでプレーヤーに戻り、動画と停止位置は変わらなかった。再び Ctrl+O で同じパスを貼り、Enter で開くと 2 本目に切り替わった。

| Windows 11 ARM64 | 取り消し前後の停止位置 | 確定後の 2 本目の再生位置 |
| --- | --- | --- |
| [100%](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49745901902/job/153245348777#step:6:1) | 0.8210948 秒で一致 | 0.082 秒 → 0.612 秒 |
| [150%](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49746256774/job/153246501711#step:6:1) | 0.9346762 秒で一致 | 0.490 秒 → 1.013 秒 |

最初に 100% から 150% へ切り替えて試した回は、150% の 1 本目を開いた後に Windows Terminal が前面に出た。試験を中断し、150% は新しい VM の初回起動から確認した。[Windows Server 2025 x64](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49745278480/job/153243297265#step:6:1) でも両倍率で取り消しと確定を確認した。

## 入力中・変換中・確定後を区別する

Microsoft 日本語 IME に仮想キーで `nihongo` と入力し、Space で変換した。各段階で入力欄の画像と、Windows UI Automation で読んだ確定済みの文字列を照合した。ここでの日本語入力に貼り付けは使っていない。

| 操作と判定 | 100% | 150% |
| --- | --- | --- |
| 一時停止して別の動画を選択 | [停止](windows-input/96-paused.png) → [選択](windows-input/96-selected.png) | [停止](windows-input/144-paused.png) → [選択](windows-input/144-selected.png) |
| 読みを入力。欄内に「にほんご」、その近くに候補。確定値は空 | ![100% の読みと候補](windows-input/96-1-preedit.png) | ![150% の読みと候補](windows-input/144-1-preedit.png) |
| Space で変換。下線付きの「日本語」、確定値は空、登録 0 件 | [変換中](windows-input/96-2-conversion.png) | [変換中](windows-input/144-2-conversion.png) |
| Enter で確定。下線が消え、確定値は「日本語」、登録 0 件 | [確定後](windows-input/96-3-commit.png) | [確定後](windows-input/144-3-commit.png) |
| もう一度 Enter。画面と保存ファイルに「日本語」が 1 件だけ | [登録後](windows-input/96-4-submitted.png) | [登録後](windows-input/144-4-submitted.png) |
| 以下のクリップボード試験で末尾に空白と m を入力 | [入力後](windows-input/96-clipboard.png) | [入力後](windows-input/144-clipboard.png) |
| 入力前と Esc 後の停止位置 | 5.516748 秒で一致 | 5.3934949 秒で一致 |
| ドロップ後の 2 本目の再生位置 | 0.087 秒 → 0.485 秒 | 0.092 秒 → 0.446 秒 |

最初の Enter の前後で画像に差が出た範囲は、両倍率とも入力欄の中だけだった。プレーヤーは同じ動画の一時停止を示し、まだ `comment-filters.json` はなかった。2 回目の Enter で初めてファイルが作られた。Esc で閉じた後も 2 本目の選択は残った。

[Windows Server 2025 x64 の補足試験](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49741876081/job/153232241017#step:7:1) も Microsoft 日本語 IME を使用。両倍率とも最初の Enter で「日本語」が確定して登録は 0 件、2 回目で 1 件となり、クリップボード・ドロップ・一覧での Enter も通過した。Server の 100% では読み入力後と Space 後の画像が同一だったため、この回の変換中の見た目までは判定できない。上の表の画像はすべて Windows 11 のもの。

## クリップボードとフォーカス、エクスプローラー

1. 「本文フィルター」を開き直し、`^予告　春の空・🌸[0-9]+$` を Ctrl+V、Ctrl+A、Ctrl+C、Ctrl+X、Ctrl+V で往復。コピーと切り取りの直前にクリップボードを別の値に書き換え、取り出した文字列が全角空白・絵文字を含めて元と完全に一致することを確認した。
2. Tab と Shift+Tab で「追加」と入力欄を往復。End、Space、M は欄内で処理され、Esc で破棄した後は「メニュー」にフォーカスが戻った。保存した式、動画、停止位置、消音状態、選択中の行は変わらなかった。
3. Windows のエクスプローラーで 2 本目を選択した。[自動マウス操作](https://github.com/sh4869221b/niconeon-mygo/blob/011fe1123496a9685e1633b9c4cacae71841e992/tools/windows-input-desktop.ps1) でその行から映像上へドラッグして離すと、タイトルが 2 本目に変わって時刻が進んだ。元ファイルの SHA-256 は一致した。

### 入力欄を開いたまま表示倍率を切り替える

[Windows 11 ARM64](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49746945645/job/153248749368#step:6:1) と [Windows Server 2025 x64](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49746945645/job/153248750013#step:6:1) で実施した。「本文フィルター」に `表示倍率　日本語・🌸` を貼り付け、保存せずに [同じウィンドウで表示倍率を変更](https://github.com/sh4869221b/niconeon-mygo/blob/eac51986267fb62d1f47926456a5e2d0f9d54b6d/tools/windows-input-launch.ps1) した。IME の変換中に倍率を変える操作は未確認。

| Windows 11 の画面 | 入力欄の幅 × 高さ | 「追加」までの間隔 |
| --- | ---: | ---: |
| [100%](windows-input/live-initial.png) | 576 × 32 px | 8 px |
| [150%](windows-input/live-larger.png) | 864 × 48 px | 12 px |
| [100% に復帰](windows-input/live-restored.png) | 576 × 32 px | 8 px |

各倍率で貼り付けた文字列と入力欄のフォーカスを保ち、Tab と Shift+Tab で「追加」と入力欄を往復できた。Esc で閉じると「メニュー」にフォーカスが戻り、フィルターは保存されなかった。Windows 11 の停止位置は 3.6099372 秒のままだった。

## 一覧にフォーカスを置いたときの対照試験

2 本目をドロップした後、ファイルパネルで 1 本目を選択した。選択だけでは 2 本目が続き、一覧にフォーカスを置いて Enter を押すと 1 本目の再生が始まった。[Windows 11 ARM64](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49741084601/job/153229679842#step:6:1) と [Windows Server 2025 x64](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49740733042/job/153228522913#step:6:1) の両倍率で確認した。Windows 11 の [100%](windows-input/96-deliberate-enter.png) と [150%](windows-input/144-deliberate-enter.png) の画像はこの対照試験で撮影した。

### エクスプローラーでの起動から一覧の Enter まで

Windows 11 ARM64 の新しい VM で、設定の保存先を変更せず、エクスプローラーから EXE を引数なしで開いた。1 本目を開き、一時停止と別の動画の選択、IME 変換・確定、クリップボードとフォーカスの確認、2 本目のドロップ、一覧の Enter、正常終了までを [同じプロセスで連続して試した](https://github.com/sh4869221b/niconeon-mygo/blob/4d8e83800c8a8486e69939f087cdc7910a29971d/tools/windows-input-launch.ps1)。

- [100% の初回](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49743156420/job/153236384528#step:7:1) は Ctrl+O の標準ダイアログを自動操作した。言語切り替えの途中で前面が変わり、入力欄に戻ってから文字を打った。編集前後の停止位置は 5.5447513 秒。終了コードは 0 だった。
- [150%](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49746181368/job/153246258696#step:7:1) は Ctrl+O から標準ダイアログにパスを貼り、Enter で開いた。再クリックは不要で、編集前後の停止位置は 5.5390941 秒。終了コードは 0 だった。
- [100% で標準ダイアログにパスを貼った再試験](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49747419019/job/153250306766#step:7:1) は 1.35 秒で再生が始まった。編集前後の停止位置は 5.4033115 秒で、ドロップで 2 本目に切り替わった。その後、一覧で 1 本目を選択して Enter を押しても、試験の待ち時間内に 1 本目の再生を確認できなかった。終了時点で Windows Terminal が前面、2 本目は再生終了。キー送信時のフォーカス移動と動画準備のどちらが関係したかは、この回の記録からは分からない。

この切り替えを調べるため、[Enter の直前直後の前面プロセス、選択行のフォーカス、準備中表示を記録](https://github.com/sh4869221b/niconeon-mygo/blob/5a0c4a1449d5ffe70261b33f4078bd3d6780ef3a/tools/windows-input-smoke.ps1) した。入力言語を切り替えず、100% でドロップ後に 2 本の動画を一覧から交互に選び、毎回 Enter を 1 回だけ押すと、[Windows 11 ARM64](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49749307498/job/153256480039#step:6:1) と [Windows Server 2025 x64](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49749307498/job/153256479649#step:6:1) とも 4 回すべてでタイトルが切り替わり時刻が進んだ。

[100% で IME を含めて再確認した回](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49749153358/job/153255969912#step:7:1) は、Ctrl+O で最初に選んだ動画を 1.33 秒で再生した。入力欄の再クリックは不要で、編集前後の停止位置は 5.4022176 秒。ドロップ後、一覧の Enter の直前と直後にプレーヤーが前面で、選択行にフォーカスがあった。送信から 174 ミリ秒後の観測で、タイトルが 1 本目の「再生中」に変わり、その後も時刻が進んだ。終了コードは 0。先の 1 回の失敗原因は未特定。

## Windows 11 x64 実機で残る確認

実際のキーボードで変換を確定したときのフォーカスと、候補の位置や読みやすさを確認する。個人データのないテスト用 PC で、[アプリの成果物](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49731680469/artifacts/16969012795) に含まれる `NiconeonMyGo-win-x64.zip` と [確認用の無音動画 2 本](windows-input/test-movies.zip) を別々に展開する。動画は同じ映像なので、切り替えはファイル名と再生時刻で判断する。1 画面の 100% と 150% で以下を 1 回ずつ試す。

1. エクスプローラーから EXE を開く。「動画を開く」で「夜の街　第一話 ＃１.mp4」を再生して一時停止。ファイルパネルの「春の庭 第二話.mp4」を 1 回クリックし、1 本目の停止が続くことを確認する。
2. 「メニュー → 本文フィルター」の入力欄で日本語 IME をオンにし、`nihongo`、Space と打つ。「にほんご」と変換中の「日本語」が欄内に表示され、候補が入力位置の近くで読めること。Enter を 1 回押すと「日本語」が一度だけ確定し、登録件数・停止中の動画・時刻が変わらないこと。
3. この文字列を Ctrl+A、Ctrl+X、Ctrl+V で戻す。Tab と Shift+Tab で「追加」と欄を往復し、Esc で閉じる。「メニュー」にフォーカスが戻り、停止位置と選択が保たれること。
4. エクスプローラーから 2 本目を映像にドロップし、2 本目が再生されること。一覧で 1 本目を選ぶだけでは再生が変わらず、一覧にフォーカスを置いて Enter を 1 回押すと 1 本目に戻ること。

起動引数のタイムアウトを切り分けるときは、手順 1 の起動時に 1 本目を EXE アイコンへドロップする。タイムアウトしたらアプリを閉じずに Ctrl+O で同じ動画を開き直し、初回と再選択の成否を分けて記録する。

記録は OS ビルドと各倍率の合否、失敗した場合の操作と現象だけでよい。個人の画面やファイルの提出は不要。

## ファイルを開く経路による違いと未解決の現象

[同じ合成動画を新しいプロセスで開く試験](https://github.com/sh4869221b/niconeon-mygo/blob/35d4c184f02e8d0865b1183a4f3151325e0c0da7/tools/windows-input-paths.ps1) では、ファイル名がタイトルに出て再生位置が進むことを確認した。各 OS で 2 つの倍率と 2 つの経路を組み合わせ、日本語名と英数字名の順を入れ替えて各 2 回試した。次の表はこの比較だけの成功数を示す。

| 実行環境 | 標準ダイアログ・日本語 | 標準ダイアログ・英数字 | 起動引数・日本語 | 起動引数・英数字 |
| --- | ---: | ---: | ---: | ---: |
| [Windows 11 ARM64 上の x64 版](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49740328602/job/153227224324#step:6:1) | 4/4 | 4/4 | 4/4 | 2/4 |
| [Windows Server 2025 x64](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49740016462/job/153226200097#step:6:1) | 4/4 | 4/4 | 4/4 | 4/4 |

- Windows 11 側の 2 回の失敗は 100% と 150% で各 1 回。英数字名の起動引数で、プレーヤーが前面にある状態で再生準備がタイムアウトした。どちらも同じ倍率・同じ経路でもう 1 回は成功した。両 OS の試験では入力前にプレーヤーの前面を確認し、Windows 11 側では先にウィンドウを画面内へ配置した。
- [起動引数と試用プロファイルを使った Windows 11 ARM64 の比較](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49739598849/job/153224879806#step:6:1) では、日本語パスの 100% と英数字パスの 150% で各 1 回「動画の準備がタイムアウトしました」と表示された。前者では初回案内が前面、後者ではプレーヤーが前面だった。日本語名や特定の倍率に起因するとは判断できない。
- [Windows 11 ARM64 の Ctrl+O 試験](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49741209728/job/153230089404#step:6:1) では、起動引数での再生開始は 12 回中 10 回成功。100% の英数字名と 150% の日本語名で各 1 回タイムアウトしたが、**どちらもアプリを閉じずに Ctrl+O で同じファイルを選び直すと再生できた**。残る 10 回も Ctrl+O で別の日本語名の動画を開けた。この試験の合格は再選択・切り替えの結果であり、最初の失敗は集計に残している。[Windows Server 2025 x64 の同じ試験](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49741659378/job/153231538483#step:6:1) は最初の再生と Ctrl+O の両方で 12 回とも成功した。
- [エクスプローラーからの起動と標準ダイアログを組み合わせた別の 100% 試験](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49746181368/job/153246258181#step:7:1) では、日本語のパスが正確に入力され、プレーヤーが前面に戻った後も、試験側の 20 秒の待ち時間が終わるまで「準備中」のままだった。アプリのエラー表示までは観測できていない。上の表はこの回を含まない。
- [予備試験](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49736995498/job/153216364453#step:6:1) で 150% のときに [操作部は 0:05、映像内の数字は 04](windows-input/earlier-144-paused.png) となった。入力を始める前からの差で、操作前後の再生位置は 5.0794049 秒のままだった。

<details>
<summary>予備試験で止まった箇所と試験方法の変更</summary>


- [最初の IME 試験](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49737313891/job/153217410673#step:7:1) は 100% で成功した。150% では入力言語の切り替え中に前面ウィンドウが変わったため、試験を中断した。その時点では切り替わった先を特定できなかった。以降は入力言語とフォーカスがそろうまで待ち、前面のプロセスを記録した。表に掲載した IME 試験では、どちらの倍率でも入力欄の再クリックは不要だった。
- [本文フィルターの対照試験の初回](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49740733042/job/153228523519#step:6:1) は、100% でファイル選択後の試験側の待ち時間を過ぎても「準備中」だった。150% は SearchHost が前面にあり、別のウィンドウをクリックしないよう中断した。標準ダイアログを開く前にプレーヤーを画面内に配置し、前面かどうか確認するようにした。標準ダイアログが 8 回とも成功したのは、その条件をそろえて比較した回。
- エクスプローラーから起動し、標準ダイアログに試験側からファイル名を設定した回では、[100%](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49743156420/job/153236384528#step:7:1) は言語切り替え中に `wsl` プロセスが前面に出た。入力欄へ戻ってから文字を打ち、一覧の Enter まで完了。[150%](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49743156420/job/153236384016#step:7:1) は再生開始後にプレーヤーが前面に戻らず、文字入力前に中断した。
- ファイル名欄の [フォーカス設定](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49744658692/job/153241266831#step:7:1) と [値の取得](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49745609437/job/153244397225#step:6:1) に Windows UI Automation を使った回は、Windows 11 の標準ダイアログで `SetFocus` が失敗し、別の回では `ValuePattern` を取得できなかった。どちらもプレーヤーでの文字入力前に試験が止まった。以後は [実際にフォーカスのあるファイル名欄とその値を照合](https://github.com/sh4869221b/niconeon-mygo/blob/5245c1b48a9e551df0563a718ed5de6f45d33a24/tools/windows-input-launch.ps1) してから Enter または Esc を送った。

</details>

### タイムアウト時に分かったこと

起動引数・標準ダイアログ・映像へのドロップは [同じファイル選択処理](https://github.com/sh4869221b/niconeon-mygo/blob/e514aef215dde64bc23bef10ff5678ecd03f2049/app.go#L157-L189) を通る。今回のエラーは、ローカルファイルを開いてから [映像の準備状態を確認する箇所](https://github.com/sh4869221b/niconeon-mygo/blob/e514aef215dde64bc23bef10ff5678ecd03f2049/app.go#L327-L340) で表示される。待ち時間は [ウィンドウが表示されている時間で 20 秒](https://github.com/sh4869221b/niconeon-mygo/blob/e514aef215dde64bc23bef10ff5678ecd03f2049/playback.go#L90-L109)。

[Windows 11 ARM64 の診断試験](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49742092741/job/153232928582#step:7:1) には、[タイムアウトした時点だけ状態を出力する一時ビルド](https://github.com/sh4869221b/niconeon-mygo/blob/eafa79824a7d47f667823bc2f44ac79216c41222/tools/windows-input-diagnose.ps1) を使った。上の配布用 EXE の試験件数とは別に集計した。12 回中 1 回、150% の英数字名で次の状態を観測した。

- ウィンドウは前面にあり、表示時間は 20.022 秒。動画の長さは 16 秒と判明していた。
- 再生位置は 0 秒、映像サイズは 0 × 0。`Ready=false`、`Preparing=true` で、プレーヤーが最初の映像を受け取る前に待ち時間を超えた。続けて同じプロセスで同じファイルを Ctrl+O から開くと、0.211 秒から 0.941 秒まで進んだ。

入力やパスの処理が原因である証拠は得られていない。最初のフレームが届かない理由と、Windows 11 x64 実機での再現有無は未確定。配布用のコードに変更は加えていない。

<details>
<summary>検証したファイルの SHA-256</summary>

| ファイル | SHA-256 |
| --- | --- |
| NiconeonMyGo-win-x64.zip | `5c49f1298687dcfa2668f6cd3209fdae4564a7e0d48587eebd75570449ac687c` |
| NiconeonMyGo.exe | `ad1839fc89aacd18416faf3ad43e9ad3b7d2d4a2bd58f20f013df97665f62764` |
| testdata/silent.mp4 | `00ef83586e440c59e7946d94490c2d5b64933dfbe795e82a87a314e24bf57ec1` |
| test-movies.zip（上の MP4 を日本語名で 2 本収録） | `a3c87e7d9f046737c7e9381abe728ec3240a954370ca529c2293e05aa5caaa4d` |
| [Windows 11 の画面 14 枚を収めた ZIP](https://github.com/sh4869221b/niconeon-mygo/actions/runs/49738617205/artifacts/16971154485) | `2be12ef6d371d50f3542452b66d065b70775122a96a63998dc67ad5e664fedb9` |

このページで参照したアプリと画面の GitHub Actions 成果物は 14 日間保存される。表の各画像と確認用の動画 ZIP はこの検証用ブランチに保存した。アプリの保存期限を過ぎた場合は [e514aef のビルド手順](https://github.com/sh4869221b/niconeon-mygo/blob/e514aef215dde64bc23bef10ff5678ecd03f2049/README.md#開発) を参照し、再ビルドした EXE の SHA-256 を記録する。

</details>
