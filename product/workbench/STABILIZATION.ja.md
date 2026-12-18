<!-- SPDX-License-Identifier: Apache-2.0 -->
# 手ぶれ補正の設計と検証

2026-12-17 JST。既定の Studio の **ツール設定 → 手ぶれ補正** と **制作パネル → ブラシ** で同じ強さを指定できる。初期値は 0% で、100% が最も強い。設定は同じ Studio ウィンドウで原稿を切り替えても保持し、新規起動時は 0% に戻る。保存ファイル、機器別の筆圧校正、送信範囲、同意の状態は変更しない。

## 実装前の判断

ART-2 の一筆を対象に、ゆっくり線を引くときの横ぶれを減らし、速く動かした筆先と折れ角を保つ。原稿上の位置だけを処理する。設定はブラシと消しゴムで共有し、整数 0〜100、初期値は 0。入力の同意や送信範囲、筆圧校正、履歴の単位には関与しない。

現状は Workbench がポインターを捕捉し、原稿座標に変換してから `InputFilter` に渡す。正圧の最初の点を直ちに描ける一方、細かな位置の変化もそのまま残る。過去数点の単純平均では速い移動で位置の遅れが増え、角を横切る。離筆後の一括修正では描きながら軌跡を確認できない。

そこで `Session::mapped_ink` の直前で、短い移動にだけ過去の位置を強く反映する。時刻のない入力で再現できるよう、直近の変位を速度の目安にする。出力の遅れに上限を設け、区間末尾は最後の有効な座標と筆圧に戻す。接触中は一人分の固定量の状態だけを持つ。既存の単色・カラー・混色・消去の描画器と取消処理を使う。外部の実装、係数表、追加依存は使わない。

## 反証する条件

- 同じ合成入力で 0 と補正ありの横ぶれ、進行方向の遅れ、急な方向転換、離筆前の進み方を測る。平均だけでなく最大の位置差も検査する。
- 最初の微弱な接触、同一点での加減圧、短い点、区間末尾、ゼロ圧、既知の軸の欠測、原稿外への移動、別の入力元、捕捉喪失と再開を分けて試す。
- 実際の表示から操作し、校正・濃度反映後の原稿画素、部分更新と全面更新、取消、Undo・Redo を照合する。設定だけでは原稿を変更しない。
- 補正 0 の比較用に、実装前の Release で 257×129 px の合成原稿を 4 条件、各 9 筆再生した。全画素、更新範囲、確定、履歴、版を再照合する。実機の時間と操作感は別評価とする。

## 手入力から原稿まで

1. `gui::App` が入力機器を確認し、[Workbench の入力処理](input.cpp)が捕捉中の入力元、ポインター、接続・接触・順序を検査する。`Layout::pixel_at` で原稿の画素に変換し、`InputFilter` が接触と筆圧を判定する。既定では校正後の筆圧に濃度を掛けてから位置を補正する。**編集 → 筆圧で線幅を変える** を有効にした場合は、校正済みの筆圧を保って位置を補正し、補間後の描点ごとに半径と濃度を別々に求める。消しゴムの濃度は 100%。筆圧反映を切ってもゼロ圧や既知の軸の欠測では描点を置かない。
2. 強さ 0 のときは従来どおり `Session::mapped_ink` に直接渡す。1〜100 では [`Stabilizer`](stabilizer.hpp) が正圧点の位置だけを調整する。最初の点と点描はその場で描き、後続の入力は待たない。接触と筆圧はそのまま通す。同じ位置での加減圧は補正位置を動かさずに反映する。
3. `PointerInput` に時刻はないため、直近の変位とその一つ前を足し、2 区間を通して進んだ距離 `d` を求める。距離は各軸の絶対値の大きい方を使う。1 回で 8 px 以上動いたら直ちに追従する。ただし 8〜15 px の移動で、前後の辺が同一直線上になく、`d` が直近 1 区間の長さより短い場合は横ぶれの可能性を考えて補正を保つ。縮小表示での細かな往復を速い移動と誤認しにくい。
4. ゆっくり動かすほど直前の補正位置を強く残す。基本の割合は `強さ × clamp(16 − d, 0, 12) / 1600` で最大 75%。2 区間分の変位を指数移動平均（新しい変位の重み 1/4）し、進行方向の成分だけ残す割合を 2/3 に減らす。これにより斜線でも横ぶれを抑えながら筆先に追従する。1/256 px 単位の整数で計算し、各軸で前の出力と現在の有効点の間に収め、遅れは最大 3 px に制限する。内積と外積で急な転換を判定し、直進後の角、短く明瞭な直角、速い折り返しでは元の頂点とその時点の筆圧を補って次の辺へ進む。
5. 離筆、ゼロ圧、既知の軸の欠測、原稿外への移動では、最後の有効な位置が未到達ならその点とそのときの筆圧を 1 回だけ補う。その後、元の区切りを描画器へ渡す。再開時は新しい位置から始める。離筆通知の座標は使わない。取消は端の補完をせず、一筆全体を復元する。捕捉終了時には位置と方向の状態を破棄する。
6. 補った点と現在の点は同じ `Session` に順番に渡し、変更範囲を合わせる。先の点が拒否されたら次の点は送らない。単色・カラー、通常塗り・ウェット混色、消しゴムは同じ入口を使う。離筆までに区間が分かれても履歴は一筆で 1 件。Undo・Redo は画素を復元し、変更後の補正値で再計算しない。

補正は 1 接触あたり一定量の状態だけを使う。履歴配列、待ち行列、動的確保、先読みはない。1 通知に対し通常のイベントに追加するのは最大 1 点。追加点までの距離は各軸 3 px 以内。これは補正処理の上限であり、既存の描画器が行う線分の走査、タイル確保、取消時の復元の費用は線の長さや範囲に依存する。

## GUI・CLI・MCP の操作定義

[ブラシ操作定義](../panels/brush/operations.json)の `brush.stabilization`（版 1）を使う。ローカル ID は 23。`value` は必須の整数 0〜100。0 を欠測と区別する。百分率で指定するため、拾う量や塗布量の 16 ビット値とは別の型定義 `strength` を参照する。

- 通常画面の固定スライダーとドックは同一のブラシ操作を表示する。固定欄では矢印で 1、`Shift` 併用で 5、`Home` と `End` で両端、`Enter` で確定する。ドックの `Activate` は次の 25% 刻みに進み、100% から 0% に戻る。どちらもドラッグ中は仮表示で、`Esc` で破棄できる。筆圧見本の固定軌跡は変えない。
- 絶対値の設定は `BrushPanel::execute` を使う。`Context` の `Session` と `Workspace` は同じ原稿を指す。`expected` には文書番号・版・選択層を渡す。`Busy` は筆圧待ち、捕捉、メニュー、ダイアログなどの終了後に再照会する。`Stale` なら最新の対象と設定を確認し、`Invalid` なら操作名、版、値、入力元を確認する。成功後は `Workspace::stabilization()` と `Tools::stabilization` が一致する。同じ値は `changed == false`。元の値に戻す場合も絶対指定する。
- `App::dock_json` では `{"version":1,"op":"dock.inspect"}` の応答に `tools.stabilization` が含まれる。ドック上の `controls[].invoke` は表示世代付きの決定操作。確定後の古い呼び出しは拒否される。描画中は値を変更できない。

次は既存の `context` と `tools` に対して、同じ書き込みスレッドでパネルを直接使う例。`Origin` は権限を付与しない。

```cpp
using namespace slopigment::studio;
dockui::brush_panel::BrushPanel brush;
const auto result = brush.execute(context, tools,
    {"brush.stabilization", context.target, Origin::Assistant, 65, 1});
```

| 入口 | `brush.stabilization` の対応状況 |
|---|---|
| 既定 Studio | 常設欄と制作パネルの両方で操作と原稿への反映を検証 |
| 共通 C++20 | `BrushPanel::execute` と `Workspace::set_stabilization` の絶対指定を検証 |
| プロセス内のドック | `dock.inspect` の値と `dock.activate` の刻み操作を検証。絶対値は C++ から指定 |
| 単体 CLI | `describe brush.stabilization` で型を確認。`--jsonl` の同一プロセスで設定、描画、再生 |
| 単体 MCP | `tools/list` と `tools/call` に版 1 を公開。CLI と同じ定義と引数検査 |
| Studio 共有 | 4 操作のみ。接続側から本人の設定変更、描画、採用はできない |

GUI の入口 `studio.stabilization` は `Access::Bound` で、実行先は `brush.stabilization`。共通の `SetStabilization` が対象・捕捉状態・値を検査する。`ifTarget` には必要に応じて `document.state` の `target` を渡す。現在値は `document.state` と `workspace.state` の `brush.stabilization` で確認する。

`pen.samples` は所有・順序・筆圧・原稿境界を確認し、設定が正なら GUI と同じ `Stabilizer::process` を通す。分割入力の間は一筆の状態を保ち、エラーで拒否した入力列を消費しない。`events[].tail` があるときは同じポインターの `move` として当該イベントの直前に描く。取消、切断、離筆で補正を終了する。`pen.last` は生入力なら補正前の配列を残す。`pen.ink` の座標には再適用しない。[実行例](../../tools/assistant/README.ja.md)を参照。

## 結果と限界

Linux、GCC 15.2、C++20 Release、合成入力で検証した。統合版の再現手順、全件数、対象外の検査は M1 の記録 を参照。以下の揺れと処理量の測定値は補正単体の開発時のもの。

| 追加試験 | 検証した内容 |
|---|---|
| [`workbench_stabilization`](tests/stabilization.cpp) | 強さと揺れ、離筆前の位置差、斜線、直角と折り返し、点描、同一点の加減圧、校正と濃度、区間の分離、別の所有者、捕捉喪失、取消、履歴、差分描画、補正 0 と `Stroke` の全画素一致 |
| [`dock_brush_studio`](../panels/brush/test_studio.cpp) | 既定の `App`、ドックを閉じたままの操作、二つの欄の同期、確定と取消、左右交換と高 DPI、古い呼び出しの拒否、縮小表示のマウス、機器の異なる同一番号のペン、単色・色・混色・消去の実画素、Undo・Redo、タイル境界と欠測後の混色 |

[`dock_brush`](../panels/brush/test.cpp) は従来の 13 操作と手ぶれ補正を照合し、二つのスライダーで整数 0〜100 の各値を検査する。[`assistant_stabilization`](../../tools/assistant/tests/stabilization_checks.py) は範囲・型・版・捕捉中の拒否、入力列の再送、離筆点、描画量の制限、設定と原稿の寿命を検査する。`assistant_gui_parity` は補正 0、50、100% の各強さで GUI の生入力と、単体 CLI・MCP の一括・分割入力の 32×16 画素、取消・再実行を比較する。

### 揺れと追従

1,000 点を 1 通知 1 px ずつ進め、中心からの横ずれの二乗平均平方根（RMS）を原稿 px で測った。交互入力は ±2 px を繰り返し、不規則入力は固定した疑似乱数列で −2〜2 px にした。最初の点と補った頂点・終点も横ずれに含めた。遅れは各通知の直後、離筆補完前の、進行方向に沿った入力位置と出力位置の差。高速側は 1 通知 12 px で同じ横ずれを与えた。

| 横ずれ | RMS 0% | RMS 50% | RMS 100% | 低速 100% の遅れ 平均 / 最大 | 高速 100% の遅れ 平均 / 最大 |
|---|---:|---:|---:|---:|---:|
| 交互 | 2.000 | 1.003 | 0.109 | 0.999 / 1 | 0 / 0 |
| 不規則 | 1.421 | 1.082 | 0.898 | 0.978 / 1 | 0 / 0 |

斜線は 6 方向で、進行方向への遅れと直交方向のずれを分けて測定した。低速の交互入力で補正後の横ずれの二乗和が元の 10% 未満、高速の各点が元の位置と一致した。縮小表示では、1 画面 px が原稿約 3 px に相当する条件でも横ぶれを抑えた。位置の遅れは通知間隔や表示倍率の影響を受け、時間への換算はできない。整数画素への丸めで、隣り合う設定値で同じ線になる場合がある。細かなジグザグと揺れの区別は近似である。

### 補正 0 と処理量

- 実装前に別途取得した Release の出力と照合した。257×129 px の単色、カラー、混色と濃度、筆圧反映オフの 4 条件で各 9 筆。消去、取消、ゼロ圧、欠測、原稿外を含む。各通知の結果・更新範囲・捕捉状態、各筆の全画素・Undo と Redo の件数・版を列にした **10,481,594 バイトが一致**した。個別比較用の出力は製品に含めない。継続試験には独立した `Stroke` との画素照合と実際の Studio での描画・履歴の照合を残した。
- 検証環境で `sizeof(Stabilizer)` は 40 バイト。継続試験では 64 バイト以下と単純コピー可能な型であることを検査し、原稿の両端を交互に使う 10 万点を通した。追加のローカル検査では全 101 段階、計 6,670,848 通知について、圧力、接触、位置の上限、区間端、取消、行き過ぎがないことを UndefinedBehaviorSanitizer 付きで照合した。
- `test_workbench --measure` で入力から CPU 上の保持バッファへの反映までを 5 回計測し、それぞれの中央値を取った。原稿 1920×1080 px、全体表示、直径 12 px、各条件 2,048 更新。筆ごとに UI 組み直し、文字計測、アイコン・見本・縮小図の生成、全面再描画は 0 回。値は負荷や実行順で変動する。補正による高速化を示す比較ではない。

| 画面 | 補正 0% p50 / p95 | 補正 100% p50 / p95 | 平均更新面積 0% / 100% |
|---|---:|---:|---:|
| 1080×710、96 DPI | 52.39 / 69.09 µs | 46.19 / 58.02 µs | 76 / 76 画素 |
| 2880×1822、192 DPI | 20.31 / 27.52 µs | 20.32 / 26.80 µs | 340 / 340 画素 |

実ペン、実ウィンドウ、Windows・macOS、フォントの実描画、OS キューと転送を含む遅延や描き心地は未検証。通信、外部サービス、実画像、認証情報は使わない。

## 再現手順

リポジトリのルートから実行する。単体構成のコマンドは Workbench の試験手順 を参照。次は Studio で実行した 61 件の対象。

```sh
mkdir -p build-local/tmp
export TMPDIR="$PWD/build-local/tmp" TMP="$PWD/build-local/tmp" TEMP="$PWD/build-local/tmp"
export PYTHONDONTWRITEBYTECODE=1
cmake -S . -B build-local/release -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_STANDARD=20 \
  -DCMAKE_CXX_STANDARD_REQUIRED=ON -DBUILD_TESTING=ON -DSLOPIGMENT_STUDIO=ON
cmake --build build-local/release --config Release -j2 --target \
  layer_model_test pressure_test canvas_test stroke_test test_core test_input test_brush \
  test_rendering test_desktop test_integration test_color test_qa test_surface test_ux \
  wave_wetbrush_test wave_latency_test image_chroma_test test_workbench \
  test_workbench_stabilization workbench_preview dock_brush_test dock_brush_studio_test \
  image_livepaint_test dock_host_test test_workbench_host test_gui test_gui_integration \
  test_studio_workflow uiqa uiqa_win32 dock_color_test dock_layers_test dock_selection_test \
  dock_sprite_test dock_manga_test dock_timeline_test wave_panels_test \
  slopigment_assistant test_gui_contract assistant_unit
ctest --test-dir build-local/release -C Release -j2 --no-tests=error --output-on-failure \
  -R '^(layers|pressure|canvas|stroke|studio_(core|input|brush|rendering|desktop|integration|color|qa|pressure_gaps)|portable_(surface|ux)|session_input_mix|wave_(wetbrush|latency)|image_chroma|workbench_(interaction|geometry|ink|raster|svg|stabilization|host)|dock_(brush|brush_studio|host)|image_livepaint|portable_gui(_integration)?|studio_workflow|uiqa_(surface|desktop|pen|selection|prompt|consent|review|workbench|f8|boundary|win32)|session_ownership|dock_(color|layers|selection|sprite|manga|timeline)|wave_panels|assistant_(unit|inventory|docs|routes|gui_parity|mcp|input)|gui_contract_unit|gui_action_integration)$'
build-local/release/product/workbench/test_workbench_stabilization
build-local/release/product/workbench/test_workbench --measure
cmake -DCOMMON_ONLY=ON -P product/winrelease/check-ui.cmake
cmake -P product/winrelease/check-ui.cmake
```

単体構成の未定義動作検査には次の設定を使った。

```sh
cmake -S product/workbench -B build-local/wb-ubsan -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_CXX_STANDARD=20 -DCMAKE_CXX_STANDARD_REQUIRED=ON -DBUILD_TESTING=ON \
  -DCMAKE_CXX_FLAGS="-fsanitize=undefined -fno-sanitize-recover=undefined"
cmake --build build-local/wb-ubsan --config Release -j2
ctest --test-dir build-local/wb-ubsan -C Release -j2 -R '^workbench_' --no-tests=error --output-on-failure
```
