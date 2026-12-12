# #65 Windows 文字画像比較の切り分け

この診断 ZIP を新しいフォルダーに展開し、その中で PowerShell 7 から起動する。既存の本体ランタイム ZIP 16598159981 は未展開のまま指定する。
入力は固定の合成文字列のみ。個人動画、通常アプリ、音声、ネットワーク、設定の変更を使わない。通常のフォント設定やキャッシュ設定は変更しない。
親キット 16602767027 の CPU・GL 実行ファイルと試験をそのまま含む。追加部分は AUDIT-SHA256SUMS と diagnostic.json を参照する。

~~~powershell
pwsh -NoProfile -File .\audit.ps1 -RuntimeArchive $RuntimeArchive
$Results = (Get-ChildItem -Directory observations-* | Sort-Object LastWriteTime -Descending | Select-Object -First 1).FullName
python -B .\audit.py $Results
~~~

**CPU が一つでも失敗したら不合格**。元の CPU 31 件を先に実行し、結果にかかわらず独立プロセスで数値診断を集める。
CPU 不合格時は GL を実行しない。ログには PIXEL_AUDIT JSON がある。Python がなければ新たにインストールする必要はない。
CPU 合格時は親キットの GL 両系統も実行する。元の厳格な比較を両方とも行う。判定 3 は不一致を表す。

~~~powershell
python -B .\window.py "$Results\timeline-gui.log" "$Results\timeline-worker.log"
python -B .\check.py "$Results\gui.log" "$Results\worker.log"
~~~

- CPU は旧版と同一の EXE。audit-full は同じ生成済み試験の各画像 QCOMPARE の直前に集計を挿入し、既存の全テストの後に対照を追加する。burst-1 と burst-2 は同じ関数を前のテストを含めず個別に実行する。最初の不一致で元のアサーションが止まるので、後続は未観測とする。
- gui-first / worker-first は実キャッシュが作った同じレシピを実ワーカーと GUI で交互に各 2 回描き、別の同期キャッシュとも比べる。GUI 側の幅測定は従来どおり。各行は先に actual、次に reference。first-cross / second-cross は worker 対 GUI、gui-repeat / worker-repeat は 2 回目対初回、ref-vs-gui は同期キャッシュ対最初の直接 GUI 描画。
- index 0–31 は元の混在文字列と連番、DPR 1.25。32–38 は ASCII、日本語、結合アクセント、アラビア語、絵文字、絵文字を除いた混在、元の 0 番。39–45 はこの 7 種の DPR 1。いずれも本番と同じ 24 px。フォント名や画素そのものは出力しない。
- rgba、a、rgb は各行の実画素だけの SHA-256。changed は異なる画素数。box は左上 x, y, 幅, 高さ。channels は R/G/B/A ごとの不一致数。deltaRange は不一致成分の actual − reference 最小・最大。coverage はアルファが 0 と正の間で変わった画素数。black / white は乗算済み RGBA を黒と白の不透明背景に等倍で重ねた場合に差の出る画素数。色管理、拡大縮小、実画面や GPU 出力は測らない。
- controls の陰性はアルファのみ、色のみ、透明時の不正な乗算済み色、色空間のみ、DPR、形式、寸法、論理寸法。別の行幅で余白だけが異なる場合と物理密度の属性だけが異なる場合も照合する。条件の緩和はない。別プロセス間のハッシュ差は追加の観察とし、独立した原因推定には使わない。
