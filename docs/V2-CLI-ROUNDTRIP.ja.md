# Slopigment2：最初のオフラインCLI検証

既存の描画コアを持ち越す基準として、Windows/Linuxで共通のJSONL助手に対し、
難しい機能を増やす前に「Gペンで一筆 → 一度Undo → 保存 → 別プロセスで再読込」を確認する。
対象は ROADMAP の BR-01・ART-6・OFF-1 の一部。基準は Beta 3 の `d83e7f5`。

```sh
cmake -S . -B build-v2 -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON -DSLOPIGMENT_STUDIO=ON
cmake --build build-v2 --config Release --target slopigment_assistant
ctest --test-dir build-v2 -C Release -R '^assistant_v2_cli_roundtrip$' --no-tests=error --output-on-failure
```

Windows/MSVCでは新規ビルド先の構成時に `-A x64` を指定する。

検証用原稿は自作の100×64px。空白の原稿で検査が通ることを防ぐため、2枚の描画レイヤーに
互いに重ならない目印を描き、一方を非表示にする。幅を筆圧で変える標準Gペンで別位置に
弱→強→弱の一筆を描き、一度のUndoで全Gray16画素とレイヤー情報が戻ることを確認する。
標準入出力で受け取ったSLPJを別の助手プロセスで開き、画素とレイヤー情報が一致し、
非表示の目印も再表示できることを確認する。ネットワークや外部素材は不要。

新しい描画API、GUI/MCPとの同一性、実ペン、圧縮、保存をまたぐUndo履歴は検証しない。
