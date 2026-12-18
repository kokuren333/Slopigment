# Slopigment2：分離済みの描画コア（初期シード）

公開元: [kokuren333/Slopigment @ 9e650a607b5412d8964dff4abe2e3225e5868966](https://github.com/kokuren333/Slopigment/tree/9e650a607b5412d8964dff4abe2e3225e5868966)。元リポジトリは変更していない。このシードはGUIアプリ、CLI、MCP、原稿変換ツールではない。

## そのまま残したもの

SOURCE-FILES.txt の全ファイルは元のGit blobと同一。Apache-2.0の LICENSE と著作権表示を維持した。

- Canvas / Stroke / LayerModel：疎なタイル、筆先（紙目含む）、筆圧・線幅・不透明度、塗布・Renderの土台。
- 搭載済みの brush / input / rendering モジュール、筆圧補正。機器の取り込みや時刻再生を追加したわけではない。
- 実装済みの色計算（色空間とRGBA16画素・合成プリミティブ、顔料近似）と実原稿のモノクロな編集コア（対象レイヤー、有効な一筆、Undo/Redo、メモリ内スナップショット）。
- 上記のみを対象にする既存単体試験9本。旧GUI・旧操作台帳を結びつける試験は引き継がない。実原稿の文書実装に不可分な、既存の局所的な候補画素の検証・採用メソッドはソースに残るが、旧CLIの合成提案・AI連携を移植したものではなく、新規入口では使っていない。

## 設計だけ残し、コードを入れなかったもの

- 保存・形式：編集可能な文書を版付きの形式に保持し、脱落を明示する。現行の製品SLPJは開く際に旧 integration::Session を生成し、CLIのシナリオも旧助手を要求する。旧統合を連れて来ないためSLPJのファイル保存・再読込は**未移植**。今回の復元試験はメモリ内のみ。
- 色付きの文書編集：色の算術と層画素の器は残したが、旧製品の彩色文書の一式は、旧GUIのPNG境界や提案を含む generation API への依存があるため保留。色対応の文書入口、色付き筆致、SLPJ互換性は未検証とする。
- 選択・マスク・変形：将来は対象と編集範囲を明示し、確定後に一度でUndoする。これらの仮実装、試作合成・変形コードは含めず、通常描画に必要な画素合成演算と区別する。
- 漫画・アニメーション・スプライト：ページやセルの意味は文書層へ。塗りの時間と動画の露出を分ける。旧モジュールは含めない。
- F8・Codex・ネットワーク・旧GUIウィジェット・旧操作台帳／メニュー・旧CLI実装は一切含めない。他と依存を共有しているという理由だけで取り込まない。

新規は CMakeLists.txt、README.ja.md、SOURCE-FILES.txt、verification/document_smoke.cpp。依存なしの実行入口は検証専用で、製品CLIの代替ではない。

## オフライン検証

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --no-tests=error --output-on-failure
```

document_smoke は合成原稿の2層で、新しい一筆が対照層を変えないこと、一度のUndoで画素が戻ること、別文書へのメモリ内復元で12,288サンプルが一致することを確認する。Windows/MSVC・実ペン・SLPJ・GUI・CLIはこのシードで未検証。
