<!-- SPDX-License-Identifier: Apache-2.0 -->
# Slopigment 第14段階　GUI とオフライン助手の操作契約

このページは単体助手を接続した時点の記録。[M1 のローカル共有](../generation/sharedsession/STATUS.ja.md) では起動中の Studio への接続と GUI 専用 7 操作を追加した。現行の件数は [対応状況](../../tools/assistant/COVERAGE.ja.md) を参照。

Linux で共通 C++20 と配布用の実行ファイルを検証した。第13段階の 原稿・ファイル・AI 作業欄 と単体描画を維持した。試験用の原稿と合成応答だけを使用。外部プロバイダーの呼出しは 0 件。

## M1 の統合範囲

単体版は CLI と MCP に 45 操作を公開する。`project.save` と `project.open` で編集可能な層順・不透明度・画素を別プロセスで再開できる。`proposal.accept` は独立したメモリ内原稿への合成提案用。任意のファイルパス、外部送信の同意、Studio の候補の採用は受け付けない。`brush.stabilization` で Studio と共通の補正量を指定できる。[操作例](../../AI-OPERATIONS.ja.md) と [接続範囲の現行台帳](../../tools/assistant/COVERAGE.ja.md) を参照。

`assistant_inventory` の全 375 項目は接続 136、部分 59、未接続 180。GUI はこのうち 254 項目で、接続 71、部分 39、未接続 144。[Codex MCP](../../APP-SERVER.ja.md) の管理、閲覧許可、閲覧と提案の許可は画面専用の 3 項目。[F8 作画](../../CREATIVE.ja.md)の 10 項目も画面専用で、送信・採用を CLI や MCP から代行できない。F8 の模擬画像生成は GUI 専用。原稿ごとに許可する[ローカル共有](../generation/sharedsession/STATUS.ja.md)は 4 操作に限定する。提案は GUI で本人が比較して採用するまで原稿を変えない。

以下は第14段階の履歴で、件数と未接続の範囲は当時のもの。

## 復帰後の修正

引継ぎ時の `ctest --test-dir build-local/pass14 --rerun-failed --output-on-failure -j2` で `assistant_unit`、`assistant_executable`、`assistant_examples`、`assistant_inventory`、`assistant_docs` の失敗を再現した。最初の診断は `undocumented GUI action: preview.aiMenu`。途中まで追加されていた画面側の定義と台帳、操作カタログに差があった。未記載項目を例外扱いせず、定義と台帳を照合して全 5 件を再検査した。

- [action_contract.hpp](../gui/action_contract.hpp) がボタン、物理キー、論理キー、デスクトップ部品、定数、公開範囲を持つ。[studio_actions.hpp](../gui/studio_actions.hpp) が作業画面、層行、`surface::Event / Input`、AI 欄を含めて列挙する。縮小の `ticks=-1` は有効な値。定数の省略とは区別する。
- `gui::App::actions()` は現在の入力面の `surface::Action`、対応定義、`ux::Id` を返す。層の行は完全な層 ID を保持する。選択ダイアログ中は空、変換中や入力捕捉中は別のボタンを開始できない。スナップショットに実行権限はない。通常のペン更新から台帳を検索しない。
- [catalog.cpp](../../tools/assistant/catalog.cpp) は共通の接続先を `Operation` の引数スキーマに照合する。同じ定義から実行、ヘルプ、MCP ツール、例、組込ガイドを作る。[inventory.json](../../tools/assistant/inventory.json) は独立に名称と不足を保持。重複、未記載、矛盾、説明漏れを拒否する。GUI 実装の文字列やソースのハッシュは判定に使わない。
- `layer.create / select / visible / lock / opacity` は GUI と助手で `ux::apply` を利用。後三者は省略可能な `layer` で非選択行を指定できる。`ifTarget.layer` は選択中の層。別の行を変更すると選択を復元して版が 3 進み、Redo を消す。同値の再指定は選択・版・Redo を維持する。
- 追加試験で、ロック以外の理由で編集できない層でも旧画面と助手の Undo が有効になる差を発見。履歴層が非表示・不透明度 0・ロック中なら、Studio と同様にボタン・キー・フォーカス移動で除外する。`workspace.key / control` は `unavailable`、直接の `history.undo` は `invalid_state`。層設定を Undo 履歴に追加しない。

## 分母と到達範囲

| 分母 | 接続 | 部分 | 未接続 |
| --- | ---: | ---: | ---: |
| 当初の GUI 87 件を取り出した回帰検査 | 51 | 16 | 20 |
| 前段階の GUI 93 件を取り出した回帰検査 | 51 | 16 | 26 |
| 生成追加前の GUI 220 件を取り出した回帰検査 | 70 | 35 | 115 |
| 生成追加前の AI パネル 23 件 | 0 | 4 | 19 |
| 現行 GUI 229 件 | 70 | 35 | 124 |
| 現行 GUI に含まれる AI パネル 32 件 | 0 | 4 | 28 |
| GUI、入力、設定、公開 API、要求項目の全 349 件 | 133 | 53 | 163 |

操作 ID は **42 件**。項目から操作への接続は 187 本。同一処理に届く複数の入口を含む。旧 GUI と他の全分類の従来件数を独立に検証した。[分類別の対応表](../../tools/assistant/COVERAGE.ja.md) に全分母を記載。

- 固定コマンド 54 個と動的な `Row` を照合。`CommandEnd / AssistantBase / PanelBase` は区間の印。固定のうち `ApplySettings / Composition / Lines / Values` は予約。表示されるボタンの確認にはファイルを使う別試験の `Replace / SaveCopy / ApplyInk` を含めた。
- GUI の未接続 124 件を `gui_only` 68、`unsupported` 52、`reserved` 4 に分ける。`catalog.coverage` の `access` で検索可能。どれも `status=unbound` で実行先なし。従来の `status` と引数省略時の挙動を維持。
- AI パネルの `Stop / Compare / Reject / Accept` は合成提案に限って部分対応。`Back / Close / Earlier / Later / Comment / CancelArea` は画面専用。`Text / Consult / Correct / TextOnly / Layer / Center / Model / Effort / Check / Send / Points / Edit / SelectArea` は助手から未対応。追加した `ImageOriginal / ImageComposite` は画面専用。`Generate / DocumentArea / PlacementArea / Transparent / ImageStop / ImageReject / ImageAccept` は未対応。いずれも実行先を公開しない。`workspace.control assistant` は表示切替のみ。`workspace.key activate` でも許可外の部品を実行できない。

## 呼出しと証拠

実行ファイルを単独でコピーし、空の作業ディレクトリで検査した。Release の助手プロセスには空の環境を渡した。次はリポジトリ直下から呼ぶ場合の同じコマンド。

```sh
app=build-local/tools/assistant/slopigment_assistant
"$app" capabilities
"$app" guide
"$app" search 筆圧
"$app" describe layer.lock
"$app" example layer.visible
"$app" run-example proposal.accept
"$app" call catalog.coverage '{"kind":"gui","access":"gui_only","limit":5}'
"$app" call catalog.coverage '{"query":"aiworkspace.Command","access":"unsupported"}'
```

末尾の検索は順に 68 件（次の offset は 5）と 20 件。`--jsonl` に渡す実行列は [非選択層の不透明度と履歴](../../AI-OPERATIONS.ja.md) と [一時道具と取消](../../INPUT-COVERAGE.ja.md) に掲載した。同じ列を MCP で実行し、前者は版 7、選択層 2、履歴対象 1、後者は所有者 7 の描画を取り消して初期状態に復帰した。

`--mcp` は標準入出力で `initialize(protocolVersion=2025-06-18)` → `notifications/initialized` → `tools/list` または `resources/list` と `resources/read(uri=slopigment://assistant/getting-started)` → `tools/call(name=op, arguments=args)`。[JSON-RPC の実行例](../../tools/assistant/README.ja.md)を含め、CLI と MCP の応答本文、構造化出力、エラーコード、復帰手順を比較した。`guide` と MCP のリソースの本文は一致し、`document.render` と `layer.visible` の組込例を両経路で実行した。

| 試験の段階 | 内容 |
| --- | --- |
| 単体 | `assistant_unit` で JSON・スキーマ、直接描画と合成筆跡 45 列を比較。`gui_contract_unit` で ID、別名、定数、欠落・重複・不正定義の拒否を確認。 |
| 契約 | `assistant_inventory / examples / docs / routes` で公開宣言、全 42 操作の説明・例・実行、全 349 項目の直接呼出し拒否、用語と件数を照合。実行結果のコピーに加えた Undo と Redo の入替、縮小の符号反転、AI ボタンの欠落・重複など従来 9 種と画像生成関連 3 種の誤りを独立に検出。 |
| 統合 | `gui_action_integration` で実際の `App` の両表示、AI ボタン 23 種と追加 9 種、捕捉喪失、別ポインター、変換中の抑止、メニュー、層ページ、キー解放、履歴の拒否と再開を検査。`assistant_input` は一筆 7 通知の全 64 分割、`assistant_routes` は不正な層 ID、版・選択の不一致、試し書き中・接触中の拒否も検査。 |
| オフラインのアプリ操作 | `studio_workflow` で手描き、確認、合成応答の比較・採否、PNG 16 bit・PSD の保存と読込、上書きの取消、遅延・重複応答を検査。`assistant_gui_parity` で GUI の観測と別プロセスの CLI・MCP の実行結果を比較。 |

### アプリと二つの実行経路の比較

[GUI の操作列](../../tools/assistant/tests/gui_trace.cpp) と [CLI・MCP の入力列](../../tools/assistant/tests/gui_parity.py) を別々に指定した。`test_gui_contract --routes` で GUI 229 件と入力元 7 件の全 236 件、`--samples` で直径 2・4・8・12・20・36 の各 41×41 画素と Undo・Redo を照合した。`--workflow` は 1920×1080 の文書を使い、CLI と MCP それぞれ 112 呼出し、31 時点で版、選択、層属性、道具、筆、履歴、描画中フラグ、各 17×17 の Gray16 を比較した。

- 一筆の中心は描画 32767、非表示 65535、不透明度 50% で 49151、別層に濃度 50% で加筆後 16384、消しゴム後 32767。対象外ポインターの取消で手元の一筆は消えず、捕捉喪失で復元した。スライダー確定後の直径 64、濃度 1%、不透明度 0 と 65535、淡い一筆とその Undo も一致した。
- F8 から依頼文を入力し `Edit → SelectArea → Ctrl+Enter` で確認。`Send` を押す前には依頼を取り出せない。`App::take_packet` の選択層 62×62 の α 全 3,844 値を `proposal.dispatch` と照合した。消しゴムの中心は透明でも縁の濃淡が残る。`App::reply` にローカルの描点を渡し、比較前の採用拒否、比較表示、明示採用、別層の Undo と新 ID での Redo を確認した。助手側は `proposal.prepare → dispatch → receive → compare → accept` を使用した。
- 全試験の初回は 65/66。追加した `gui_action_integration` が、離筆直後の `App::actions()` に描画前の Undo 状態が残ることを検出した。操作一覧の要求時だけ現在の履歴を参照するよう修正。再描画を挟まず Undo が有効になることと、別の一筆の確定時に Redo が無効になることを両表示で検査した。

## Linux Release の再現

CMake 4.2.3、GCC 15.2.0、Python 3.14.4。C++20、Release、助手は静的リンク。Python は試験側の標準ライブラリのみ。作業ファイルはこの複製内の `build-local/` に置いた。

```sh
mkdir -p build-local/tmp
export TMPDIR="$PWD/build-local/tmp"
cmake -S . -B build-local/pass14 -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON -DSLOPIGMENT_STUDIO=ON
cmake --build build-local/pass14 --config Release --clean-first -j2
cmake --build build-local/pass14 --config Release -j2
ctest --test-dir build-local/pass14 -C Release -j2 --no-tests=error --output-on-failure --output-junit release.xml
cmake -DCOMMON_ONLY=ON -P product/winrelease/check-ui.cmake
cmake -P product/winrelease/check-ui.cmake
```

修正後の全試験は **66/66 合格、無効 0、スキップ 0**。`before.xml` と `release.xml` の試験名を比較し、引継ぎ時の 64 件をすべて保持、`assistant_routes` と `gui_action_integration` の 2 件を追加した。共通コードとホストの UI 境界検査に合格。同じ `check_ui` を `tools/assistant` と `tools/assistant/tests` でも実行した。`uiqa_win32 --self-test` はメモリ上の検査であり、Windows 実行の証拠には含めない。

`ctest --test-dir build-local/pass14 -C Release -j2 --no-tests=error --output-on-failure --repeat until-fail:3 -R '^(assistant_routes|gui_contract_unit|gui_action_integration|assistant_gui_parity|studio_workflow)$'` でも 5 件が各 3 回合格。選択中の空の層を保護しても別の編集可能な層にある一筆を Undo・Redo できることを確認した。

### 追加構成

```sh
cmake -S . -B build-local/pass14/drawing -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON -DSLOPIGMENT_STUDIO=OFF
cmake --build build-local/pass14/drawing --config Release -j2
ctest --test-dir build-local/pass14/drawing -C Release -j2 --no-tests=error --output-on-failure --output-junit drawing.xml
cmake -S . -B build-local/pass14/sanitize -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DSLOPIGMENT_STUDIO=ON -DASSISTANT_STATIC=OFF -DCMAKE_CXX_FLAGS_DEBUG="-O0 -g1 -fno-omit-frame-pointer -fno-pie -fsanitize=address,undefined" -DCMAKE_EXE_LINKER_FLAGS="-no-pie"
cmake --build build-local/pass14/sanitize -j2 --target test_gui_contract test_studio_workflow test_gui slopigment_assistant assistant_unit
ASAN_OPTIONS=detect_leaks=0 UBSAN_OPTIONS=halt_on_error=1 ctest --test-dir build-local/pass14/sanitize -j2 --no-tests=error --output-on-failure -R '^(gui_contract_unit|gui_action_integration|assistant_gui_parity|assistant_unit|assistant_routes|assistant_docs|assistant_cli|assistant_workflow|assistant_mcp|portable_gui|studio_workflow)$' --output-junit sanitize.xml
```

Studio 無効の描画単体は **5/5 合格**。Debug の ASan・UBSan は対象 **11/11 合格**。リーク検査は無効。選択層と履歴層を入れ替えた条件を加えた後も、同じ構成で `test_gui_contract` を再ビルドし、`-R '^(gui_action_integration|assistant_routes)$' --output-junit updated.xml` の 2 件を再実行して合格した。

```sh
cmake -S . -B build-local/pass14/shipping -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF -DSLOPIGMENT_STUDIO=ON
cmake --build build-local/pass14/shipping --config Release -j2 --target slopigment_assistant product_gui
dir="$PWD/build-local/pass14/shipping/tools/assistant"
python3 -I -B -S tools/assistant/tests/acceptance.py docs "$dir/slopigment_assistant" "$dir"
python3 -I -B -S tools/assistant/tests/acceptance.py routes "$dir/slopigment_assistant" "$dir"
python3 -I -B -S tools/assistant/tests/gui_parity.py "$PWD/build-local/pass14/tools/assistant/test_gui_contract" "$dir/slopigment_assistant" "$dir"
```

試験ターゲットを無効にした構成で共通 GUI ライブラリと助手のビルドに成功。この助手実行ファイルを使った内蔵文書、誤経路、GUI との 31 時点の比較も合格。比較に使った GUI 試験プログラムは試験有効の Release から取得した。

## 合成入力の計測

`(cd build-local/pass14 && ./test_studio_workflow --bench-assistant)` で 1200×780 の共通画面を測定。各条件 130 通知の先頭 10 を除いた 120 更新について、入力から差分描画と `App::poll` までを計時した。数値はミリ秒で、各欄は中央値 / p95 / 最大値。

| 条件 | 100% | 305% |
| --- | --- | --- |
| 通常 | 0.014 / 0.020 / 0.033 | 0.028 / 0.032 / 0.041 |
| 合成の候補一覧あり | 0.014 / 0.016 / 0.022 | 0.027 / 0.032 / 0.050 |
| 合成依頼の待機中 | 0.014 / 0.016 / 0.022 | 0.028 / 0.032 / 0.042 |
| 初回の接触中に合成応答を受領 | 0.012 / 0.013 / 0.017 | 0.022 / 0.026 / 0.031 |

全 8 条件で全面描画、全面無効化、接触中の UI 再構築、文字計測、サムネイル更新はいずれも 0。最後の条件は等倍の第 64 通知で応答を渡した。拡大時は受領後。OS 表示、ペン機器、通信を含む遅延は測っていない。

助手は [層編集の 7 操作](../../AI-OPERATIONS.ja.md) を `--jsonl` と `--mcp` で別々に測定。[試験用ホスト](../../tools/assistant/tests/harness.py) の `Product.run` を `perf_counter_ns` で囲み、毎回起動、標準入出力、終了、空ディレクトリの検査を含めた。MCP は初期化要求と初期化完了通知も含む。各 24 回の先頭 3 回を除いた 21 回の中央値 / p95 は CLI **5.578 / 6.658 ms**、MCP **6.118 / 7.064 ms**。全回で最終状態を照合した。計測には使い捨ての `python3 -I -B -S build-local/pass14/bench_stdin.py` を使用した。単一環境の観測値で性能保証ではない。

## 未確認と不足

- GUI は共通の `App` に合成イベントを入力した。実ウィンドウ、フォント、IME、クリップボード、ファイル選択、アクセシビリティ、Windows・MSVC、実機の筆圧・遅延、実作品を用いた長時間の制作は未確認。
- CLI と MCP はプロセス内にそれぞれ 1 文書を持つ。動作中の GUI 原稿への接続、外部クライアントとの実運用、任意キー列、画面クリック、傾き・回転・時刻・タッチなどは扱わない。入力上限と記録・再生の条件は [入力範囲](../../INPUT-COVERAGE.ja.md) を参照。
- 助手の `document.export` はメモリ内の統合 8 bit グレー PNG。GUI の 16 bit PNG と PSD のファイル操作、再編集用の保存・再読込は助手未接続。マスク、漫画、アニメ、専用ドット絵なども未接続。組込ガイドは現在の 42 操作に対応し、これらの未実装工程や実サービスの実行例を含まない。
- 合成提案の描点と同意・比較・採否を検証した。模擬画像は GUI のみで検査した。実モデル、外部送信、利用枠、料金、外部での画像生成、作品全体の置換、実制作の品質は検証対象外。独立レビューと他 OS の判定は別途必要。
