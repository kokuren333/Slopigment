<!-- SPDX-License-Identifier: Apache-2.0 -->
# Slopigment 助手　単体利用と Studio へのローカル接続

`slopigment_assistant` は C++20 のオフライン実行ファイルです。Studio の原稿を操作対象にするには、本人が Studio の「ファイル」→「ローカル共有　MCP / CLI」で許可し、表示された ID を指定します。「原稿に戻る」を押してから `slopigment_assistant --session ID call live.state` で対象を確認します。MCP の標準入出力には `slopigment_assistant --session ID --mcp` を使います。許可中は同じ OS 利用者の接続先が表示範囲の画像を反復取得できます。切断と提案の比較・採用は Studio で行います。

接続前に `slopigment_assistant --live-tools` で JSON Schema と合成例を確認できます。[共有の手順・制限・試験](../../product/generation/sharedsession/STATUS.ja.md) と [機械可読な定義](../../product/generation/sharedsession/tools.json) を参照してください。共有先では `live.state`、`live.render`、`live.propose`、`live.cancel` の 4 操作に限定します。単体版の操作への切替、外部依頼、自動採用はありません。

## 単体モード（既定）

以下は `--session` を指定しない単体版の説明です。墨とカラー層を含む SLPJ 原稿を扱い、標準入出力だけを使います。起動時にソース、外部資料、Vault、設定ファイル、アカウントを探しません。通信、外部プログラム起動、OS への入力注入、ファイルの読書き、任意コード評価の入口はありません。組み込みの例はすべて合成データです。

**文書は 1 プロセスに一つです。** 連続編集には `--jsonl` または `--mcp` を使います。プロセスの終了時に文書、履歴、補正設定、未採用の提案を破棄します。統合 PNG には層や履歴を復元する情報がありません。

## 隔離ビルド

リポジトリ直下から実行します。必要なものは CMake 3.20 以降、C++20 コンパイラ、既存の Studio モジュールです。テストを有効にする場合だけ、独立した入出力検査とソース照合に Python 3.9 以降の標準ライブラリを使います。追加パッケージやダウンロードは不要です。

次の手順で共通 GUI、実行ファイル、試験をまとめてビルドします。作業用ファイルは `build-local/` に置きます。

```sh
cmake -S . -B build-local/release -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON -DSLOPIGMENT_STUDIO=ON
cmake --build build-local/release --config Release -j2
ctest --test-dir build-local/release -C Release -j2 --no-tests=error --output-on-failure
ctest --test-dir build-local/release -C Release -j2 -R '^assistant_inventory$' -V
```

実行ファイルだけが必要なら `-DBUILD_TESTING=OFF` とし、`slopigment_assistant` だけをビルドします。単一構成の例では `build-local/release/tools/assistant/slopigment_assistant` が配布物です。複数構成なら `tools/assistant/Release/` 以下を確認してください。Linux で静的リンクを試験し、利用できる場合は既定で有効にします。`-DASSISTANT_STATIC=OFF` はランタイムを動的リンクする検査用の選択肢です。

## 実行ファイルだけで試す

以下は POSIX シェルでの例です。実行ファイルを一つだけコピーし、別の空ディレクトリから起動します。`env -i` は環境変数を引き継がずに起動します。

```sh
mkdir -p build-local/package build-local/empty
cp build-local/release/tools/assistant/slopigment_assistant build-local/package/
(
  cd build-local/empty
  env -i ../package/slopigment_assistant --help
  env -i ../package/slopigment_assistant capabilities
  env -i ../package/slopigment_assistant search 筆圧
  env -i ../package/slopigment_assistant describe pen.samples
  env -i ../package/slopigment_assistant run-example document.render
)
```

以後の例ではリポジトリ直下から `app=build-local/package/slopigment_assistant` として使います。

```sh
app=build-local/package/slopigment_assistant
"$app" --help layer.opacity
"$app" call catalog.search '{"group":"pen","offset":0,"limit":2}'
"$app" call catalog.coverage '{"kind":"gui","status":"unbound"}'
"$app" call catalog.coverage '{"query":"傾き"}'
"$app" example history.redo
"$app" run-example proposal.accept
```

- `capabilities` はこの版で実行できる操作の ID と目的、上限、棚卸しの件数を JSON で返します。`catalog.search` は実行できる操作を対象にします。`catalog.coverage` は未対応も含むソースの入口を対象にします。`next` が整数なら次の `offset` に渡します。`counts` は常に絞り込み前の全体、`total` は条件一致数です。
- `describe ID` は版、引数と返値の JSON Schema、前提、権限、座標系、履歴、取消、競合、再試行、エラー、対応元、実行例を返します。`example ID` は入力可能な JSONL、`examples ID` は同じ列を配列で返します。`run-example ID` はその内蔵例だけを順に実行します。
- `call ID [JSON]` は単発の実行です。`--jsonl` では UTF-8 の一行ごとに `op`、任意の `version`（現在は 1）、`args`（省略時は空のオブジェクト）を送ります。応答は成功時に `ok,op,result`、失敗時に `ok,error` を持ちます。

### 描画、差分、取消、再実行

```sh
"$app" --jsonl <<'JSONL'
{"op":"document.create","args":{"width":32,"height":16}}
{"op":"layer.create"}
{"op":"brush.set","args":{"radius":1,"spacing":1}}
{"op":"pen.samples","args":{"ifTarget":{"document":1,"revision":1,"layer":2},"samples":[{"action":"down","x":3,"y":6,"pressure":512},{"action":"update","x":20,"y":6,"pressure":512}]}}
{"op":"pen.samples","args":{"samples":[{"action":"up"}]}}
{"op":"document.state"}
{"op":"document.render","args":{"region":{"left":10,"top":6,"right":11,"bottom":7}}}
{"op":"history.undo"}
{"op":"document.render","args":{"region":{"left":10,"top":6,"right":11,"bottom":7}}}
{"op":"history.redo"}
{"op":"document.render","args":{"region":{"left":10,"top":6,"right":11,"bottom":7}}}
{"op":"document.export"}
JSONL
```

この墨だけの例の 1 画素は `32767 → 65535 → 32767` と変わります。この場合、`document.render` は表示中の層を白地に合成した Gray16 を行優先で返し、描画途中の画素も見えます。`document.export` は描画停止中に限り 8 bit グレー PNG を `result.data` の Base64 で返します。パスは受け取りません。`view.render` は独立した 96 DPI の表示で移動・倍率を確認します。`workspace.render` は作業パネルと白い作業面を RGB 整数で返します。後者に原稿は含みません。

`target` は文書 ID、版、選択層 ID の組です。変更操作の `ifTarget` で照合できます。合成依頼の準備と採用では必須です。層の追加、ロック、表示、不透明度の変更は版を進め、Redo を消去します。選択変更は版だけが進みます。これらの設定は Undo できません。手描きと提案の採用は共通の履歴を使います。採用層は Redo で新しい ID になります。

`layer.visible`、`layer.lock`、`layer.opacity` の `layer` は操作する描画層 ID、省略時は選択層です。別の層を変更すると元の選択を復元し、版が 3 進みます。同じ値の指定は版を進めず Redo を保持します。`ifTarget.layer` には選択中の層を指定します。`undoLayer` が非表示、不透明度 0、またはロック中のとき、Undo は無効です。[実行例](../../AI-OPERATIONS.ja.md)も参照してください。

`catalog.coverage` の `access` で `bound`（接続）、`partial`（一部）、`gui_only`（画面専用）、`unsupported`（未対応）、`reserved`（予約）を区別できます。後三者は `status=unbound` です。画面の ID は検索用です。`bindings` から実行する操作を特定し、引数と制約を `describe` で確認してください。

### ペンを選び、設定を調整して描く

単体モードの `brush.profile` は、Studio と同じ標準ペンの初期値を出発点に、同じ描画エンジンで描きます。ペン種の指定だけで次の一筆のブラシ設定を読み直します。`profile` を省略すると指定した設定だけを変えます。値を何も指定しない呼出しは現在の設定を返します。CLI では `describe brush.profile`、MCP では `tools/list` で型と列挙値を確認できます。

| `profile` | ペン |
| --- | --- |
| `standard` | 標準 |
| `g` | Gペン |
| `fine` | 丸ペン |
| `pencil` | 紙目ありの鉛筆 |
| `airbrush` | ぼかし筆先のエアブラシ |
| `flat` | 横長の平筆 |

次の列を同じ `--jsonl` に渡します。MCP の `tools/call` では `op` が `name`、`args` が `arguments` です。

~~~jsonl
{"op":"document.create","args":{"width":64,"height":48}}
{"op":"workspace.control","args":{"control":"brush"}}
{"op":"brush.profile","args":{"profile":"pencil","radius":5,"grain":65,"ifTarget":{"document":1,"revision":0,"layer":1}}}
{"op":"pen.samples","args":{"samples":[{"action":"down","x":8,"y":10,"pressure":256},{"action":"update","x":39,"y":11,"pressure":960},{"action":"up"}]}}
{"op":"brush.profile","args":{"profile":"g","pressureOpacity":false}}
{"op":"pen.samples","args":{"samples":[{"action":"down","x":8,"y":33,"pressure":256},{"action":"update","x":39,"y":34,"pressure":960},{"action":"up"}]}}
{"op":"brush.profile","args":{}}
{"op":"document.render","args":{}}
~~~

- `radius` は半径 1〜1024 px。`spacing` は半径以下で、0 は自動です。`pressureWidth` を有効にすると実効間隔は 1 px で、返値の `effectiveSpacing` で確認できます。ペン種を指定したときは間隔を 0 に戻します。以前の `brush.set` を使う場合も半径・間隔は変更でき、間隔の省略時は従来どおり 0 です。
- `shape` は `round`、`ink`、`soft`、`flat`。`grain` と `stabilization` はそれぞれ 0〜100。真偽値の `pressureWidth` と `pressureOpacity` は太さと濃度への筆圧を独立に設定します。返値の `profile` は最後に選んだペン種であり、その後に値を変更しても変わりません。
- 設定だけでは画素、原稿の版、Undo・Redo は変わりません。着筆中、ゼロ圧での接触中、補正試し書き中は受け付けません。古い `ifTarget` を渡したときや値が不正なときも設定は変わりません。設定はプロセス中だけ保持します。
- 現在の道具は自動で切り替えません。`workspace.control` で `brush` を選んでから描きます。消しゴムは丸形・紙目なしのままで、筆圧の反映設定は共有します。`color.density` の全体濃度はプロファイル切替で変わりません。
- `deposition` は `uniform`（均一）または `buildup`（移動に応じて重ねる）。`wet`、`pickup`、`deposit` も設定できます。ウェット混色と重ね付きは併用できません。既定の標準ペンに限り、返値にこれら4項目がない場合は `uniform`、`false`、`0`、`65535` です。
- 操作対象は単体モードの原稿だけです。前景色は黒のまま。ウェット設定は選択層の既存色を拾うもので、前景色・色見本は変更しません。Studio の画面や `--session` の共有原稿に描いたり、ファイルを読んだりできません。

### AIが作ったペンを再ビルドなしで使う

1. [プリセット形式](../../docs/PRESETS.ja.md)に合わせた .slpreset の UTF-8 **本文**を `brush.register` の `preset` に文字列として渡します。原稿を開く前にも登録でき、ファイル名・URLは受け付けません。
2. `brush.presets` で標準6本と登録したペンの `id`、表示名、元の設定を確認できます。登録自体は選択中のペン・原稿・履歴を変えません。色見本を含めても適用せず、`ignoredColors` に件数を返します。
3. 同じプロセスで原稿を開き、`brush.profile` に `{"id":"登録結果の preset.id"}` を渡します。必要なら `radius` などを同じ引数で上書きし、`pen.samples` で描きます。指定を省くと現在の設定だけを調整します。
4. 元の設定が同じペンは名前や書式が異なっても同じ ID になり、最初の表示名を残します。一覧は最大12本の追加までで、ID を指定して選び直すと元の設定に戻ります。登録はプロセス終了で消えます。Studio でも使う場合は、同じ本文を .slpreset として保存して Studio から読み込みます。自動同期や保存は行いません。

### 手ぶれ補正を試す

`"$app" describe brush.stabilization` で版 1 の型を確認し、同じ `--jsonl` プロセスに次の行を渡します。MCP では `tools/call` の `name` と `arguments` に各行の `op` と `args` を指定します。

~~~jsonl
{"op":"document.create","args":{"width":32,"height":16}}
{"op":"brush.set","args":{"radius":1}}
{"op":"brush.stabilization","version":1,"args":{"value":100,"ifTarget":{"document":1,"revision":0,"layer":1}}}
{"op":"pen.samples","args":{"samples":[{"action":"down","x":2,"y":5,"pressure":512},{"action":"update","x":4,"y":7,"pressure":1024}]}}
{"op":"pen.samples","args":{"samples":[{"action":"update","x":6,"y":4,"pressure":600},{"action":"up"}]}}
{"op":"document.state","args":{}}
~~~

`value` は必須の整数で、0 が無補正、100 が最も強い設定です。上の例は一筆で版 1、`undoDepth` が 1 になります。最後の有効点 (6, 4) は `events` の `end` にある `tail` で確認できます。`tail` はそのイベントの直前に同じポインターで描いた区間端です。設定だけでは原稿の版と履歴を変えません。`document.state` の `brush.stabilization` が確定値です。同じプロセスで原稿を開き直しても保持し、ファイルには保存しません。

描画中やゼロ圧での接触中は `busy`、校正中は `calibrating` です。離筆、取消、校正終了後に再指定してください。`stale_target` の場合は状態を照会して対象を確認します。GUI の入口 `studio.stabilization` は台帳照会用です。`--session` で接続した Studio の設定をこの操作で変更することはできません。

### 入力の読み方

- `workspace.key` は論理キーを受け取ります。`down:false` は保持中の `hand`、`picker`、`temporary_eraser` を解放します。`activate` は `workspace.control` で直接呼べる部品に限定されます。[キー操作と取消の手順](../../INPUT-COVERAGE.ja.md)で合成入力を試せます。

- `pen.samples` は `PointerInput` 相当の古い順の配列です。`source` は `pen`（既定）または `mouse`、`pointer` は既定 1 で 0 も有効です。着筆 `down` と接触中の `update` は整数の `x,y` が必要です。文書の左上が原点で、右・下が正です。紙の外への移動は補間を切ります。紙外からの着筆は拒否します。
- ペンの `pressure` は 0〜1024 です。0 は実測ゼロ、省略と `null` は未報告です。既定で筆圧軸を想定します。未報告でも固定最大で描くには各接触点で `pressure_expected:false` を明示します。一度報告があった一筆での欠測とゼロは補間を切ります。マウスは筆圧と `in_range` を指定できません。
- `update` で `contact:false` にすると離筆、`in_range:false` は取消です。明示的な `up` と `cancel` に最終描点はありません。終了通知の座標は記録だけに使います。`pen.ink` は既に補正した `begin,move,end,cancel` と `sample`（0〜65535 の筆圧）を受け取ります。`end` に接触中の最終点を渡せます。`pen.samples` と一筆の途中で切り替えることはできません。
- `stamp` は省略または全 0 が旧形式です。採番するなら `connection,contact,sequence` はすべて正の 64 bit 符号なし整数で、接続、同一接続内の接地、同一接地内の通知順に増やします。接地後に古い通知を再送しても受理されません。採番開始後は同じ入力元で旧形式に戻せません。`disconnect` は所有中の `source` と `stamp.connection` だけで取り消し、次は新しい接続番号を使います。
- 一回の配列は一筆の一部または一筆全体です。離筆と取消は末尾に置きます。生入力は既存の `InputFilter::process_detailed` で判定し、補正した点を `Session::mapped_ink` に渡します。`pen.ink` の座標は補正済みとして手ぶれ補正を省き、同じ文書処理を通ります。`events` の `calibrated` は校正済み筆圧です。可変幅では描点ごとに濃度を計算するため、`sample.pressure` にも校正済み筆圧が入ります。補正済みの座標を `pen.ink` で再生する場合は、筆圧に元の校正済み値を指定してください。固定幅で濃度反映済みの `sample.pressure` や `tail.pressure` を使うと、濃度が二重に反映される場合があります。`pen.last` は直近に受理した入力一回分だけを保存します。`result.batch` を同じ設定・対象・直前状態に再送できます。長期の記録や再読込機能はありません。
- `pressure.control` で `start`、`pressure.line` で弱・中・強の各一筆、`pressure.preview` で別紙上の補正前後を確認し、`pressure.control` の `accept` で適用します。`reset` は再測定、`default` と `fixed` は候補、`cancel` は変更せず終了です。機器の区別には最大 16 組の合成トークンと方式だけを使います。

### 合成提案

`run-example proposal.accept` は、範囲と版を固定し、明示同意後に選択層の α だけをメモリに複製します。合成描点を受領し、原画と重ね合わせた結果を比較してから別の最上層に採用します。元の選択を維持します。`proposal.reject` で却下、`proposal.cancel` で中止できます。描画中は結果を受け取っても採用できません。着筆後は取消時も再比較が必要です。版が変わった提案は作り直します。外部の生成・講評・送信はありません。

## 標準入出力 MCP

`--mcp` は UTF-8 の一行一 JSON-RPC 2.0 です。ヘッダーや起動メッセージを出しません。各応答で標準出力をフラッシュします。`notifications/initialized` を含む通知には応答せず、通知での編集も行いません。`tools/list` は一ページです。`tools/call` の `name` と `arguments` は CLI の `op` と `args` に対応します。

```sh
"$app" --mcp <<'MCP'
{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-06-18","capabilities":{},"clientInfo":{"name":"synthetic","version":"1"}}}
{"jsonrpc":"2.0","method":"notifications/initialized"}
{"jsonrpc":"2.0","id":2,"method":"resources/list"}
{"jsonrpc":"2.0","id":3,"method":"resources/read","params":{"uri":"slopigment://assistant/getting-started"}}
{"jsonrpc":"2.0","id":4,"method":"tools/list"}
{"jsonrpc":"2.0","id":5,"method":"tools/call","params":{"name":"document.create","arguments":{"width":16,"height":8}}}
{"jsonrpc":"2.0","id":6,"method":"tools/call","params":{"name":"pen.samples","arguments":{"samples":[{"action":"down","x":3,"y":4,"pressure":512},{"action":"up"}]}}}
{"jsonrpc":"2.0","id":7,"method":"tools/call","params":{"name":"document.state","arguments":{}}}
MCP
```

応答の `content[0].text` に JSON が入ります。2025-06-18、2025-11-25 では成功時に `structuredContent` と一覧の `outputSchema` も返します。2024-11-05、2025-03-26 とのやり取りはテキスト形式です。未知の版には 2025-11-25 を提示します。対応はここに記したツール、固定リソース、`ping` に限ります。動的なツール、購読、バッチ要求は提供しません。

## 編集できる原稿を保存して開く

`examples project.open` は[手描き、層を隠す、保存、開く、加筆、Undo、再保存、再読込](../../AI-OPERATIONS.ja.md)の実行列を返します。CLI と MCP で同じ引数を使います。墨のみは SLPJ v2、カラー層を含む原稿は v3 です。v1 は元の全成分を復元できるときだけ取り込みます。透明部分の RGB を捨てる変換は拒否します。

1. `document.state` で `target` を読みます。初回の `project.save` は作業文書とは異なる非ゼロの `projectId` を指定します。次からは固定です。`ifTarget` を指定すると別の版を誤って保存することを防げます。
2. `data` を標準 Base64 で復号して順に連結します。`next` が整数なら同じ `ifTarget` と `offset=next` を指定して続けます。`next=null` の時点で総バイト数が `size` に一致することを確認します。非表示の画素や層名も含む作品データです。パス、入力記録、Undo・Redo、提案、同意やアカウントを含みません。
3. 同じプロセスで直近の保存内容を開くには、`project.open` の `savedTarget` に保存時の `target` を指定します。外部で保持した原稿を開くには、代わりに先頭から 49,152 バイト以下の片に分け、各片を Base64 化して `data` で渡します。先頭の `offset` は 0、続きは応答の `next`。最後以外は `final:false` にします。
4. 文書が既にある場合は全片に `replace:true` と現在の `ifTarget` が必要です。失敗時は既存の文書と履歴を保ちます。成功時は `opened:true`、新しい作業文書 ID、版 0 になります。先の文書には Undo で戻れません。再開後は `projectId`、`lastLayerId`、`dpi`、下から並ぶ `layers` の `id`、`name`、`color`、`opacity`、`visible`、`locked` を照合できます。

カラー原稿の `document.render` と `view.render` は `rgba16` に線形 sRGB の乗算済み RGBA を行優先の整数列で返します。文書表示の用紙は白で、`document.export` は用紙を除いた透過 PNG です。表示と PNG はレイヤー情報を持たないため、編集継続には SLPJ を使います。`color.pick` は従来の濃度調整です。

## 上限と復帰

| 対象 | 上限 |
| --- | --- |
| 入力 | 一行 262,144 バイト、文字列 65,536 バイト、数値 64 バイト、深さ 32、値 32,768 個 |
| 出力 | JSON 一応答 16 MiB |
| 文書 | 一辺 1〜4096 px、全体 4,194,304 画素、描画層 32 枚。各辺を 64 px 単位に切り上げた全描画層の合計 16,777,216 画素 |
| 描画 | 一回 1024 点、一筆 4096 点（終了を含む）。一筆の描画量は 64,000,000 以下 |
| 履歴 | 64 件、コアの予約量 128 MiB。上限内に収まるよう古い履歴を破棄 |
| 読み出し | 文書、画面部品、提案比較の各矩形は 65,536 画素まで。PNG は墨のみなら文書全体、カラーは 524,288 画素まで |
| SLPJ | 全体 130 MiB、タイル合計 128 MiB、各片は復号後 49,152 バイトまで。文書の寸法・層数上限も適用 |

描画量は接触中の正圧点ごとに、前の有効点からのマンハッタン距離を実効間隔で割った整数に 2 を足し、一辺 `2×半径+1` の正方形の面積を掛けて加算します。区切りの直後の距離は 0 です。通知を分割しても予算は一筆で共通です。

1. 不明な操作・項目・列挙値、型違い、重複キー、不正 UTF-8 を拒否します。`error.code`、`path`、`recovery` を確認します。`--jsonl` は失敗後も次行を受け付け、失敗が一件でもあれば終了値 1 です。引数の構文エラーは 2、ストリーム障害は 3 です。
2. 入力列の検査エラーなら、その回の先頭から未反映です。`document.state` で `drawing` と `pointer` を確認し、修正した一回分を再送するか `pen.cancel` で全区間を戻します。コアの履歴上限による `history_limit` では一筆を取り消します。`committed` は版が進んだかを示します。
3. `busy` なら先に離筆または取消、`stale_target` なら状態を取り直して意図を再確認します。`invalid_state` なら層のロック、表示、不透明度と履歴を調べます。
4. MCP では構文不正を `-32700`、要求不正を `-32600`、未知メソッドを `-32601`、未登録ツールや引数の形式不正を `-32602` で返します。登録済み操作の失敗は `isError:true` で、テキスト内に CLI と同じエラーが入ります。

[ソース棚卸しと検証結果](COVERAGE.ja.md) に集計基準、未接続項目、回帰検査を記載しています。実装・試験・文書は Apache-2.0 です。
