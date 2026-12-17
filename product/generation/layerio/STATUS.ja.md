<!-- SPDX-License-Identifier: Apache-2.0 -->
# 透過 PNG とレイヤー付き PSD

Studio の「ファイル → PNG 書き出し」と「ファイル → PSD 書き出し」で採用済みの色と手描きの両方を出力する。Ctrl+S は[編集用 SLPJ の保存](../colorproject/STATUS.ja.md)。画像を書き出した後も、原稿の未保存状態を保つ。
公開入口は `product/gui/export.hpp` の `gui::encode_png(session.document())` と
`gui::encode_psd(session.document())`。採用前の提案や画面の表示バッファは保存対象に含めない。

## 何を保存するか

| 形式 | 画素と属性 |
|---|---|
| PNG 自動 | カラー層があれば固定白紙を除外。透明な黒から可視層を下から順に線形光で通常合成する。不透明度は一度だけ掛ける。実際に描いた白は残る。単色だけの原稿では従来の白紙込み Gray16 を使う。 |
| PNG 背景指定 | C++ の `PngBackground::Transparent` は単色にも使える。`WhitePaper` は `generation::composite` の白紙込みの値。PNG は常に一枚の画像で、層や履歴は保存しない。 |
| カラー PSD | PSD v1、RGB 各 8 ビット、無圧縮、通常合成。用紙以外の全層を非表示・不透明度ゼロも含めて記録する。層順、表示、名前、ID（`lyid`）、独立した画素 α と層不透明度を保存する。空の名前には ID を使った表示名を付ける。 |

PNG の RGB は非乗算。作業中の線形・乗算済み RGBA16 に全画素が完全に戻る場合だけ sRGB8 を使う。
それ以外は線形 RGB16 と α16 にし、`gAMA` と `cHRM` で伝達特性と原色を示す。
`read_linear_rgba_png` で作業値を照合できる。`read_rgba_png` は 8 ビット表示用。
`encode_rgba_png` に直接渡した非乗算 RGBA8 は α が 0 の RGB も含めて保持する。
原稿からの保存で復元できるのは採用後の画素まで。採用時に失われた透明部の RGB や、低い α での変換前の色は復元できない。

カラー PSD では RGB を sRGB に変換し、画素 α と層不透明度をそれぞれ最寄りの 8 ビット値に丸める。
統合画像は保存した層の値から再合成し、白を混ぜずに RGB と透過面を格納する。
独自の追加情報 `8BIM/Slrg` の値 1 でこの合成方式を識別する。既存の単色 PSD と
`psd::Document` の既定値は従来の白マット付き統合画像を維持する。
色管理や合成方式の異なるソフトでの表示一致は未確認。

## 原稿とファイルの保護

- ペン接触中の出力を拒否する。文書の所有スレッドで `layerio::capture` が層の属性と必要なタイルだけを複製する。全面タイルは `core::LayerPixels::visit_tiles`、端は `generation::layer_pixel` で読み、カラー化した層に残る未着色の墨も含める。保存用セッションは作らない。
- GUI では切り離した画素の変換、書き込み、再読込を保存処理側で行う。一時ファイルの全バイト、PNG の全作業画素、PSD の再合成結果と各層の画素・属性を検査してから公開する。PSD は新規ファイル限定。PNG の置換には既存の確認操作を使う。
- カラー PSD と新しい文書向け API では、保持できないロック、指定解像度、32 ビットを超える ID、UTF-16 で 255 単位を超える名前を拒否する。非ゼロの画素 α や層不透明度が単独で 0 に丸まる場合も拒否する。該当画素のエラーには層 ID と原稿上の座標を含める。単色の既存 GUI と旧スナップショット API はロックを含めず、従来の 8 ビット丸めを維持する。
- 通常以外の合成、クリッピング、マスクを指定した PSD 出力は拒否する。調整、塗りつぶし、ベクトルマスク、追加チャンネルなどを検出した読込結果は原本付き閲覧専用。追加チャンネルの用途は推定しない。CMYK、RGB 各 8 ビット以外の色深度、PSB、未対応の圧縮は理由を表示する。
- PNG は最大 16,777,216 画素。走査線とファイルはそれぞれ 64 MiB までで、無圧縮のため画素数内でも超過し得る。PSD は各辺 30,000 px、32,767 層まで。全層と統合画素、ファイル、切り離すタイルの各予算は既定で 256 MiB。履歴や作業バッファを含むプロセス全体の上限ではない。

## 検証

Linux、GNU C++ 15.2、C++20、Release、並列度 2。新規テストは Release でも各 `CHECK` を実行する。
合成した少数の画素だけを使い、生成結果に相当する入力は `generation::fit` と `generation::accept` で原稿へ置いた。
外部サービス、実画像、ネイティブのファイル選択画面、他社アプリは使用していない。

```sh
cmake -S . -B build-local -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
cmake --build build-local --config Release -j2 --target image_layerio_test
ctest --test-dir build-local -C Release -j2 -R '^image_layerio$' --output-on-failure
```

| 試験 | 照合した結果 |
|---|---|
| `generated_over_ink` | 黒い手描きの上に赤 α128 を置くと RGBA8 で (188, 0, 0, 255)。透明部の青は (0, 0, 255, 64)、余白は (0, 0, 0, 0)。実際に描いた白、元の二層、取消と再実行も確認。 |
| `png_samples`、`alpha_precision` | 非乗算の符号値、sRGB 指定、線形ガンマと原色座標、切断・破損の拒否、α16 全 65,536 値での作業画素の完全一致。 |
| `normal_overlap` | α8 と層不透明度の全 65,536 組で、透明または青の下地と赤を合成。独立した整数計算、白紙込みの合成、PNG と PSD の統合値を照合。 |
| `hidden_and_opacity`、`ink_promotion`、`detached_and_mono` | 非連続 ID、日本語名、非表示層だけの改変の検知、消し跡、タイル境界、保存開始後の変更、単色への取消。 |
| `preview_difference`、`profile_identity` | 6 画素中 (1, 1) の緑だけに 7 を加え、絶対差の合計と最大が 7、成分平均が 7/24。合成方式の情報を除去・重複させた場合や透過面の矛盾も検出。 |
| `guardrails`、`unsupported_features` | 変換で消える筆跡、容量と ID の境界、非表示の未対応属性を拒否。統合値が同じでも再編集できないファイルは再出力を止め、原本を保持。 |
| `studio_checks` | 既定の `App` と同じセッションで最下行に合成入力を置いた。保存中の取消、PNG 置換と中止、PSD 別名複製、既存ファイル保護、エラー後の未保存状態を実ファイルで確認。 |

既定の Release で関連 23 件がすべて合格した。上記 1 件のほか、
`image_chroma`、`image_placement`、`studio_psd`、`studio_color`、`studio_bridge`、`studio_core`、
`studio_integration`、`layers`、`canvas`、`stroke`、`portable_gui`、`portable_gui_files`、
`portable_gui_integration`、`studio_workflow`、`workbench_host`、`dock_layers`、
`assistant_inventory`、`assistant_export`、`assistant_examples`、`assistant_unit`、
`assistant_cli`、`assistant_mcp` を実行した。

追加で `build-local/sanitize` に Release を構成し、AddressSanitizer と UndefinedBehaviorSanitizer を有効にして
`image_layerio`、`studio_psd`、`portable_gui_files`、`image_placement`、`image_chroma` の 5 件すべてが合格した。リーク検査は含めていない。

## Studio との統合

画像生成の模擬操作を統合した版では、原稿と小画像をカラーで表示する。ファイルメニューと確認文は原稿に合わせて切り替わる。`image_generationui` は比較後に見本を採用し、取消・再実行後のカラー層を選んで手描きし、実際に書き出した PNG と PSD を再読込する。透明部分、色、筆跡、PSD の層順と ID を検査した。

## 残る制限

- `image_layerio` は Studio のファイルメニューから書き出し、既存ファイルと出力値を確認する。`image_colorproject` はカラー層を選択した状態で保存し、再開後の合成と層を比較する。
- 既存の PNG 閲覧画面は不透明なグレー専用。カラー・透過を失う入力は理由を表示して止める。PSD 閲覧の統合プレビューは RGB 表示のみで、α は各層で確認する。同寸ファイルに対する重ね合わせ機能が単色層専用のため、可視のカラー層が選択されている場合は単色層の選択を案内する。
- PSD は 16 ビットの原稿保存形式ではない。丸めによる色差や、薄い層を重ねたときの統合値の差が生じ得る。ICC 変換、特色分版、調整・ベクトル・塗りつぶし層の編集、外部ソフト間の互換性検証は未実施。PNG も線形のタグを無視する表示系では明るさが異なり得る。
- CLI・MCP の `document.export` はカラー原稿の透過 PNG をメモリで返す。返答の上限に合わせて 1 回 524,288 画素まで。PSD の書き出しは GUI と C++ から利用できる。
