# Slopigment2：分離済みの描画コア（初期シード）

公開元: [kokuren333/Slopigment @ 9e650a607b5412d8964dff4abe2e3225e5868966](https://github.com/kokuren333/Slopigment/tree/9e650a607b5412d8964dff4abe2e3225e5868966)。旧製品のmainには入れていない。このシードはGUIアプリ、CLI、MCP、原稿変換ツールではない。

## そのまま残したもの

SOURCE-FILES.txt の全ファイルは元のGit blobと同一。Apache-2.0の LICENSE と著作権表示を維持した。

- Canvas / Stroke / LayerModel：疎なタイル、筆先（紙目含む）、筆圧・線幅・不透明度、塗布・Renderの土台。
- 搭載済みの brush / input / rendering モジュール、筆圧補正。機器の取り込みや時刻再生を追加したわけではない。
- 実装済みの色計算（色空間とRGBA16画素・合成プリミティブ、顔料近似）と実原稿のモノクロな編集コア（対象レイヤー、有効な一筆、Undo/Redo、メモリ内スナップショット）。
- 上記のみを対象にする既存単体試験9本。旧GUI・旧操作台帳を結びつける試験は引き継がない。実原稿の文書実装に不可分な、既存の局所的な候補画素の検証・採用メソッドはソースに残るが、旧CLIの合成提案・AI連携を移植したものではなく、新規入口では使っていない。

## 乾式の色付き筆先

`core::Document::ink` から線形sRGBのpremultiplied RGBA16を使い、紙目の有無を問わずRound / Ink / Flat / Softで色を描ける。
着筆時の設定で色付きレイヤーを編集し、対応する紙目なしの丸い消しゴムは色成分とアルファを一緒に落とす。
他のレイヤーは変更せず、一筆は一回のUndo/Redo。途中の取消ではレイヤーの状態を戻す。
既存の乾式黒インク経路はそのまま。ウェット指定と色拾いは着筆時に拒否する。選択・保存・GUI/CLIの追加ではない。

`modules/core/module.cpp` は継承元から変更。`modules/core/dry_color.cpp` は
[公開元の彩色経路](https://github.com/kokuren333/Slopigment/blob/d83e7f53244461b1d0d8d56fb67fba93a4797b12/product/generation/chroma/paint.cpp)
から乾式に必要な範囲だけを移植し、旧アプリ統合やウェット混色を取り込まない。

## 設計だけ残し、コードを入れなかったもの

- 保存・形式：編集可能な文書を版付きの形式に保持し、脱落を明示する。現行の製品SLPJは開く際に旧 integration::Session を生成し、CLIのシナリオも旧助手を要求する。旧統合を連れて来ないためSLPJのファイル保存・再読込は**未移植**。今回の復元試験はメモリ内のみ。
- 旧製品のカラー原稿一式：旧GUIのPNG境界や提案を含む generation API に依存するため取り込まない。カラー原稿の保存・ファイル互換性は未対応。
- 選択・マスク・変形：将来は対象と編集範囲を明示し、確定後に一度でUndoする。これらの仮実装、試作合成・変形コードは含めず、通常描画に必要な画素合成演算と区別する。
- 漫画・アニメーション・スプライト：ページやセルの意味は文書層へ。塗りの時間と動画の露出を分ける。旧モジュールは含めない。
- F8・Codex・ネットワーク・旧GUIウィジェット・旧操作台帳／メニュー・旧CLI実装は一切含めない。他と依存を共有しているという理由だけで取り込まない。

ビルドと検証に CMakeLists.txt、README.ja.md、SOURCE-FILES.txt、verification/ のスモークを使う。依存なしの実行入口は検証専用で、製品CLIの代替ではない。

## オフライン検証

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --no-tests=error --output-on-failure
```

document_smoke は合成原稿の2層で、新しい一筆が対照層を変えないこと、一度のUndoで画素が戻ること、別文書へのメモリ内復元で12,288サンプルが一致することを確認する。Windows/MSVC・実ペン・SLPJ・GUI・CLIはこのシードで未検証。

`dry_color_document` は合成原稿で色付き丸筆と紙目付き鉛筆の同一レイヤーでの交差・別タイル、消去、Undo/Redo、取消、他レイヤーが変化しないことを確認する。Ink / Flat / Soft は各筆先の乾式マスクに対応する色、塗布と積み重ね、筆圧・紙目、タイルまたぎ、取消・Undo/Redoを追加検証する。

### 実験用コア checkpoint (SLCR v1)

`modules/core/checkpoint.hpp` の `checkpoint::{encode,decode,save,open}` は、
描画中でないドキュメントの疎な編集レイヤーを保存し、コアから再編集するための実験用 API。
Studio の `.slpj` ではない。交換形式や将来バージョンとの互換性は約束しない。
書き出した画像や変換済みの sRGB8 ではなく、Gray16 と線形 premultiplied RGBA16
のネイティブなサンプルを保持する。全面透明でも対応する Gray16 を隠す RGBA
タイルは省略しない。履歴専用の上書き前の Gray16 タイルは保存しない。

- 紙は暗黙。編集レイヤーの順番・ID・名前・可視性・ロック・不透明度、選択 ID、
  最終発行レイヤー ID、DPI、リビジョンを保持する。ファイルからドキュメント ID
  は復元せず、呼び出し側が一意な非ゼロの新規 ID を渡す。Undo/Redo 履歴は新規。
- 数値は LE。ヘッダー: `SLCR` + `01 00 00 00`, 幅・高さ u16, DPI u32,
  リビジョン・選択 ID・最終レイヤー ID 各 u64, 紙を除いたレイヤー数 u16。
  続いて下から上に ID u64, 可視/ロック/RGBA 層フラグ u8（bit 0/1/2）,
  不透明度 u16, 名前バイト数 u16, UTF-8 名, タイル数 u32。
  各タイルは列・行 u16, 種類 u8（0=Gray16、1=RGBA16）, その後クリップした
  実領域の走査順チャンネル値 u16（RGBA は R,G,B,A 順）。書き出し時のタイル順は行、列。
- 1〜32768px/辺、1024 編集レイヤー、名前 4096 バイト、ファイル 160 MiB、
  タイルのクリップ前ピクセル配列総量 256 MiB、全レイヤー合計 RGBA タイル 4096。
  新しいドキュメントを公開する前に形、型、重複、RGB≤A、末尾を検証する。
  チェックサムや認証はないため、有効値に化けた破損は検出できない。
- ファイル操作は `.slcr` のみ。保存先と同じ親ディレクトリで一時ファイルを作り、
  書き込み・close の成功後に rename する。停電時の fsync 耐久性は対象外。
  ネットワーク共有、Windows 実機、GUI/CLI/MCP 接続は未検証。
- `ctest -R color_checkpoint --output-on-failure` は別々のプロセスで、3 レイヤーの
  生成、再オープンとバイト一致の再保存、再編集と Undo/Redo、破損入力の拒否を検証する。
