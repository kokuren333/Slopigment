# Slopigment2：AI-first 描画コアと CLI（実験版）

公開元: [kokuren333/Slopigment @ 9e650a607b5412d8964dff4abe2e3225e5868966](https://github.com/kokuren333/Slopigment/tree/9e650a607b5412d8964dff4abe2e3225e5868966)。旧製品のmainには入れていない。旧StudioのGUI・CLI統合を持ち込まず、独立したC++20コアとCLIを実装する。GUI、MCP、旧SLPJ原稿変換は未対応。

**AIから操作するには [CLIの説明](cli/README.ja.md) を参照。** レイヤー名、レイヤー付き [PSD書き出し](docs/PSD.ja.md)、独立した非表示・保護済み [参照画像の取り込み](docs/REFERENCE-IMAGE.ja.md)（PNG/JPEG/BMP）に対応。 Windows向けバイナリはWindows CIの実行結果を確認すること。

## そのまま残したもの

SOURCE-FILES.txt は初期シードに由来するファイル一覧。以後の機能追加で一部のファイルは変更されている。Apache-2.0の LICENSE と著作権表示を維持した。

- Canvas / Stroke / LayerModel：疎なタイル、筆先（紙目含む）、筆圧・線幅・不透明度、塗布・Renderの土台。
- 搭載済みの brush / input / rendering モジュール、筆圧補正。機器の取り込みや時刻再生を追加したわけではない。
- 実装済みの色計算（色空間とRGBA16画素・合成プリミティブ、顔料近似）と実原稿のモノクロな編集コア（対象レイヤー、有効な一筆、Undo/Redo、メモリ内スナップショット）。
- 上記のみを対象にする既存単体試験9本。旧GUI・旧操作台帳を結びつける試験は引き継がない。実原稿の文書実装に不可分な、既存の局所的な候補画素の検証・採用メソッドはソースに残るが、旧CLIの合成提案・AI連携を移植したものではなく、新規入口では使っていない。

## 乾式の色付き筆先

`core::Document::ink` から線形sRGBのpremultiplied RGBA16を使い、紙目の有無を問わずRound / Ink / Flat / Softで色を描ける。
着筆時の設定で色付きレイヤーを編集し、対応する紙目なしの丸い消しゴムは色成分とアルファを一緒に落とす。
他のレイヤーは変更せず、一筆は一回のUndo/Redo。途中の取消ではレイヤーの状態を戻す。
既存の乾式黒インク経路は維持。乾式に加えて、同一レイヤーのサンプルに基づく湿式丸筆を実装した（[制約と詳細](docs/WET-ROUND.ja.md)）。

`modules/core/module.cpp` は継承元から変更。`modules/core/dry_color.cpp` は
[公開元の彩色経路](https://github.com/kokuren333/Slopigment/blob/d83e7f53244461b1d0d8d56fb67fba93a4797b12/product/generation/chroma/paint.cpp)
から必要な範囲だけを移植し、旧アプリ統合は取り込まない。

## 設計だけ残し、コードを入れなかったもの

- 保存・形式：旧製品SLPJの保存・再読込は未移植。新コアの実験用SLCR v1により編集原稿を保存する。
- 旧製品のカラー原稿一式：旧GUIのPNG境界や提案を含む generation API に依存するため取り込まない。旧原稿とのファイル互換性は未対応。
- 選択・マスク・変形：旧実装は取り込まず、[新コアの選択編集](verification/SELECTION.ja.md) を実装した。任意角度の回転・拡大縮小は未対応。
- 漫画・アニメーション・スプライト：旧モジュールは含めない。[新規タイムライン](modules/animation/README.ja.md) はセル、露出、保護、SLAN保存、フレーム合成を実装。漫画ページ機能・動画出力・3D実描画は未対応。
- F8・Codex・ネットワーク・旧GUIウィジェット・旧操作台帳／メニュー・旧CLI実装は一切含めない。他と依存を共有しているという理由だけで取り込まない。

ビルドと検証に CMakeLists.txt、README.ja.md、SOURCE-FILES.txt、verification/ のスモークを使う。独立した `slopigment2` CLIと検証用の入口を提供する。

## オフライン検証

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --no-tests=error --output-on-failure
```

document_smoke は合成原稿の2層で、新しい一筆が対照層を変えないこと、一度のUndoで画素が戻ること、別文書へのメモリ内復元で12,288サンプルが一致することを確認する。CLIの実行経路はテストで検証する。Windows実機・実ペン・SLPJ・GUIは検証結果と機能範囲を区別する。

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

#### A4 / 600 DPI、1面の密なカラー試験（明示 opt-in）

通常の `Document` と `checkpoint::{save,open,encode,decode}` は従来の上限のまま。
A4 などの密な面を試す場合のみ、それぞれに `ColorCapacity::A4Dense` を明示する。
文書全体で RGBA 9,000 タイル、チェックポイントのワイヤとパディング込み
ピクセル配列はそれぞれ 288 MiB まで。スタンドアロン `Surface`、1接触のマスク上限、
Undo/Redo のサイズ・件数は別で、そのまま。ファイルだけでは上限は解除されない。
形式は同じ実験用 SLCR v1。大判の多数の密なレイヤー向けではない。

同じ 4961×7016 の面を実際の `Document::ink` で描画し、別プロセスで保存物を
開いて検査。密な方は Flat ブラシの110ストローク、1 Undo / 12 MiB の予算。
全 34,806,376 画素が期待した RGBA16 値、8,580 タイル、端のパディングはゼロ。
そのまま再編集して Undo も確認した。

ストリーム保存導入前の Linux VM / GCC 14.2 Release、各1回（ファイルキャッシュ未制御、一般性能・Wasm
・Windowsの値ではない）:

| 描画量 | 有効画素 / タイル | SLCRファイル | 描画 / 保存 / 読込 | 描画+保存 / 読込時の最大 RSS |
|---|---:|---:|---:|---:|
| 疎 | 6,901 / 4 | 131,153 B | 1 / 1 / 1 ms | 9,344 / 9,472 KiB |
| 1面密 | 34,806,376 / 8,580 | 278,493,969 B | 2,594 / 1,636 / 799 ms | 556,448 / 549,012 KiB |

この旧実装での保存・読込ピークには面のデータと連続したファイル入出力バッファが重なる。
デフォルトでは密なテストを登録しない（約 0.55 GiB RAM と 279 MB ローカル領域を使用）。
疎なケースと通常上限のテストはデフォルトでも実行する。密なテストの再現手順:

```sh
cmake -S . -B build-a4 -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON -DSLOPIGMENT_A4_DENSE_TESTS=ON
cmake --build build-a4 --parallel
ctest --test-dir build-a4 -C Release -R 'a4_' --output-on-failure
```

#### ストリーム保存

`checkpoint::save` は全体サイズ・タイル上限を先に検査した後、SLCR v1 を
64 KiB 作業バッファとレイヤーごとのタイル参照一覧で同じ親ディレクトリの一時ファイルへ
順次書く。失敗時に既存の保存先を置き換えない。 `encode` とビット列生成処理を共用し、
密/疎 A4 と透明 RGBA 上書きを含む混在レイヤーで旧実装とバイト一致を確認した。
`open` / `decode` は変更していないため、読込側には同じメモリ上の制約が残る。

同じ密な A4 のファイルを開いたプロセスから別々に fork し、各子で保存だけを実行。
Linux `wait4` で計測した子のピーク RSS は旧 548,104 KiB → 新 276,540 KiB
（約49.55%減、子が継承した面データ込み）。1回の保存は 1,056 → 659 ms
（キャッシュ未制御。性能保証ではない）。Windows・GUI・Wasm は未検証。

手動再現（`OLD` は旧ツリーの CMake ビルド成果物ディレクトリ、`build` は新版）:

```sh
c++ -std=c++20 -O3 -I . verification/stream_save_probe_linux.cpp "$OLD/libslopigment_seed.a" -o build/old-save-probe
c++ -std=c++20 -O3 -I . verification/stream_save_probe_linux.cpp build/libslopigment_seed.a -o build/new-save-probe
build/old-save-probe "$OLD/a4-dense.slcr" build/old-dense.slcr measure
build/new-save-probe "$OLD/a4-dense.slcr" build/new-dense.slcr measure
cmp build/old-dense.slcr build/new-dense.slcr
printf '%s' preserved > build/fault.slcr
build/new-save-probe "$OLD/a4-sparse.slcr" build/fault.slcr limit-write
test "$(cat build/fault.slcr)" = preserved
test -z "$(find build -maxdepth 1 -name '.slcr-stage-*' -print)"
```

故障注入は96 KiBのファイルサイズ上限を設定し、少なくとも1ブロックを書けた後に
書込エラーを起こす。既存先の中身と一時ファイルの掃除を確認した。
