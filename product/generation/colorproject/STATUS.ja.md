<!-- SPDX-License-Identifier: Apache-2.0 -->
# M1 カラー原稿の保存・再開と共通コマンド

2026-12-17 JST。非公開。手描きの線と、採用済みの透過カラー層を同じ `integration::Session` で編集・保存・再開できる。試験の画素列、入力、応答はすべて合成データ。画像生成、外部プロバイダーへの通信、実原稿の使用は行わない。

[GUI の操作](../../projectui/STATUS.ja.md) ／ [SLPJ のバイト配置](../../slpj/FORMAT.ja.md) ／ [独立した互換ベクトル](../../slpj/format.json) ／ [CLI・MCP の操作列](../../../AI-OPERATIONS.ja.md)

## 保存する内容

- 編集層がすべて黒インクの場合は従来と同じ v2。カラー層を一枚でも含めば v3。カラー層が空・非表示・不透明度ゼロの場合も層の種類を維持する。v1 の画素は非乗算 RGBA8 で、編集形式への変換前後で全成分が一致するものを読み込む。復元できない色は読込を拒否し、元のファイルを保持する。汎用の `project::decode` は透明部を含む v1 を扱う。
- v3 は 64×64 のタイルごとに黒インクの α16 または線形 sRGB の乗算済み RGBA16 を書く。端だけ実寸に切り詰め、画素の値を丸めない。墨の層を部分的に着色したときは、未変更の墨とカラーで置換した範囲を区別する。消去済みのカラータイルも保持し、Undo 用に残した古い墨は書かない。
- 用紙は固定白。合成前の層順、安定 ID、最後に発行した ID、選択 ID、UTF-8 名、表示、ロック、不透明度、寸法、DPI、作品 ID を保存する。画面用の白紙合成と画像書出しは別経路。採用前の候補・送信同意・プロンプト・入力履歴を含めない。
- 復号時は長さ、版と形式の組合せ、予約ビット、層とタイルの件数、ID、名前、座標と順序、乗算済み色の各成分 ≤ α、タイル別と全体の CRC を検査する。入力を参照する固定長の索引で検査を済ませてから層とタイルを確保する。端の 1 画素にも墨 8 KiB、カラー 32 KiB を課す。カラーは全層合計で 4,096 タイルまで。CRC は偶発的破損の検出用。
- `core::Document::snapshot()` の単色用契約を維持した。混在文書の保存には `slpj::freeze` または下記の `Save` を使う。[tiles.cpp](tiles.cpp) は確定したタイルだけを所有権の独立したスナップショットに複製する。

## Studio と助手の接続

[commands.hpp](commands.hpp) の `slopigment::studio::colorproject` と CMake の `product_slpj` を利用する。CLI/MCP の `project.save` と `project.open` は登録済み。GUI はローカルで選んだパスを扱い、助手は標準入出力でバイト列を扱う。両者は同じ SLPJ を受け渡せる。ライブ接続では [共有を許可した Studio の原稿](../sharedsession/STATUS.ja.md) を参照し、単体プロセスに自動複製しない。

1. GUI は編集中のセッションと現在の `Target` を使う。`Save{target, project_id, limits}.freeze(doc, out)` を所有スレッドで実行する。成功したら同じコマンドの `encode(*out, bytes)` を切り離して実行できる。同期処理なら `encode(doc, bytes)` も使える。出力確定後に対象を再検査し、同じ版のときだけ保存済みにする。
2. 空の `slpj::Opened candidate` を用意し、`Open{target, limits, options}.prepare(bytes, candidate)` で新しい作業文書 ID のセッションを準備する。作業中のセッションや保存サービスが入った引数は、切替確認前に置換しないよう拒否する。空のホストなら `Target{}` を渡す。既存の原稿を置換する場合は許可を得て、所有スレッドで `check(&doc, replace)` を再実行する。候補の準備と検査が成功した場合だけ参照を差し替え、旧文書に属する比較状態・文書参照・保留入力を破棄する。読込失敗時は作業中の原稿と履歴をそのまま使う。
3. `generationui` は開き直したセッションに確認画面を結び直し、明示的な採用後に `generation::accept(session, placement)` を一度だけ呼ぶ。成功時に `Workspace::sync(result.damage)` で更新する。保存のための再生成や合成画像からの作り直しは不要。再開後の画面は `generation::composite` と確認中だけ有効な `Session::preview_ink` を使う。`colorproject::display` が同じ合成を実装している。
4. [共有中の 4 操作](../sharedsession/STATUS.ja.md) では本人の比較と採用を経てから新しい層を追加する。ファイルの書き出しは Studio で行う。原稿を切り替えると以前の共有 ID と提案は失効する。送信範囲、入力中の文章、依頼、比較状態、同意は復元しない。

CLI と MCP の初回保存時は作業文書 ID と異なる `projectId` を指定する。`savedTarget` は同一プロセス内の直近の保存内容を指定する。別プロセスに渡すときは `data` を各片ごとに Base64 復号し、`next` 順に連結する。非表示層を含むため取扱いに注意する。既存の原稿を置換する場合は全片に `replace:true` と現在の `ifTarget` が必要。1 片 49,152 バイト、全体 130 MiB、タイル 128 MiB、一辺 4,096、合計 4,194,304 画素、32 層まで。64 の倍数に丸めた各層の総面積は 16,777,216 画素まで。[GUI の上限](../../projectui/STATUS.ja.md)とは異なる。

## 回帰試験

四隅への手描きとカラー追筆は 257×129、1920×1080、4096×4096、32768×32768 の各寸法で、ファイルとタイル本体の予算を各 1 MiB として検査する。最後の大きさは疎なコーデック専用で、GUI の表示上限を超える。Studio と単体表示では同じウィンドウで 1×1、32768×1、1×32768、4096×4096 を順に開き、画面への描画、最大 u64 の ID を持つカラー層へのペン入力、Ctrl+S、Ctrl+O、全バイトの一致を確認する。各原稿には既存の手描きがあり、再開後も下の層の α が保たれる。

再開後の 97×73 の原稿では選択したカラー層の α だけが確認後の依頼に入ること、下の手描きや指定範囲外の色を含まないこと、比較中に保存できないこと、却下後に元の原稿を再編集できることを確認する。

| 登録名 | 照合内容 |
|---|---|
| `image_colorproject` | 手描き → 透過色の別層採用 → 選択して 16 ビットで追筆 → 取消・再実行 → 保存 → 再開。全層の全画素、全属性、合成、再保存バイトを照合。切れた端、空の層、同じタイルへの保存中の追筆、再開後に画面へ渡す描画結果、低い α、墨の部分着色と消去、非表示・ロック、重複名、大きな ID、破損、期限切れの操作も検査 |
| `slpj_roundtrip / slpj_invalid / storage_host` | v1・v2・v3、切詰め、CRC を再計算した異常入力、4,096 枚と 4,097 枚の境界、メモリ確保の故障注入、保存と明示的な復旧候補 |
| `slpj_workbench / image_layerio` | Ctrl+S・Ctrl+O、保存中の編集、取消・競合、未保存の保護、PNG・PSD 書出しと画像確認。既存の PSD への上書きは拒否 |
| `assistant_project / assistant_gui_parity` | 同一の合成原稿を GUI・CLI・MCP で読み、筆圧付き加筆、取消と再実行、RGBA16 合成、カラー PNG と SLPJ の全バイトを比較。独立に組み立てた 65,536 通りの α と非中性色を分割転送。最大の u64 まで連続する 3 個の ID を区別し、ID の発行限界で次の層を追加しても原稿が変わらないことを検査 |
| `assistant_inventory / assistant_routes / gui_action_integration` | 既存の公開操作と GUI の各入口、ヘルプ、スキーマ、CLI と MCP の接続、非公開操作の拒否 |

```sh
cmake -S . -B build-local/release -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
cmake --build build-local/release --config Release -j2
ctest --test-dir build-local/release -C Release -j2 --no-tests=error --output-on-failure -R '^(image_colorproject|image_layerio|slpj_.*|storage_host|assistant_(inventory|project|gui_parity|routes)|gui_action_integration)$'
ctest --test-dir build-local/release -C Release -j2 --no-tests=error --output-on-failure
cmake -P product/winrelease/check-ui.cmake
cmake -DCOMMON_ONLY=ON -P product/winrelease/check-ui.cmake
cmake -P product/uiqa/portability.cmake
```

統合版の `image_studio_e2e` では、手ぶれ補正、着色、F8 と共有で採用した 2 枚の透過層を含む原稿を、実ファイルと標準入出力の両方で再開した。

## カラー原稿単体の開発時の検証結果

Linux、GCC 15.2.0、CMake / CTest 4.2.3 の Release で対象 11/11、ルート全件 100/100、UI 境界の通常・共通専用、助手を含む移植性検査に合格した。配布用の入口 `cmake -S product/winrelease -B build-local/winrelease -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON` からのビルドと全件も 69/69 合格。ドックを含まない構成でカラー表示・保存・再開を確認した。通常ビルドでは `image_colorproject`、`slpj_workbench`、`image_layerio`、`assistant_project` を `--repeat until-fail:3` でさらに各 3 回実行し、12/12 合格した。

独立した部品も同じ Release と `-j2` で検査した。ルートに `-DSLOPIGMENT_STUDIO=OFF -DBUILD_TESTING=ON` を指定した構成は 5/5、`cmake -S product/workbench -B build-local/bench-component -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON` の単体構成も 5/5 合格した。

通常の配布構成も `cmake -S . -B build-local/dist -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF`、`cmake --build build-local/dist --config Release -j2 --target product_gui slopigment_assistant` でビルドした。この実行ファイルに対し、試験機から `assistant_project` と `assistant_inventory` のブラックボックス検査を実行し、両方合格した。

ルートの試験構成と配布構成に対する追加の独立照合では Python 標準ライブラリでヘッダー、CRC、墨・カラーの混在タイル、紙上の合成期待値を組み立てた。幅と高さの端数は各 1〜64 を一巡し、最大 u64 の層 ID、重複した多言語名、透明タイル、非表示・ロック層、空のカラー層を含めた。64 原稿で CLI と MCP それぞれ 595,328 画素と再保存後 4,932,928 バイトがすべて一致した。配布物に Python は不要。

### メモリ検査

上記の通常ビルドとは別に、AddressSanitizer、UndefinedBehaviorSanitizer と標準ライブラリの表明を有効にし、GUI・コーデック・CLI・MCP・台帳を含む 9/9 に合格した。通常設定での追加実行では、この環境で LeakSanitizer が試験スレッドに接続できず、終了時の検査で権限エラーになった。このため次の追加実行ではリーク検出だけを外した。リーク検出器での判定は未確認。`slpj_invalid` のメモリ確保失敗の注入、失敗前後の確保数の照合、旧セッションと両履歴の確認はどちらの構成でも実行する。

```sh
cmake -S . -B build-local/checked -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON -DASSISTANT_STATIC=OFF \
  -DCMAKE_CXX_FLAGS='-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer -fno-pie -D_GLIBCXX_ASSERTIONS' \
  -DCMAKE_EXE_LINKER_FLAGS='-no-pie -fsanitize=address,undefined'
cmake --build build-local/checked --config Release -j2 --target slpj_roundtrip slpj_invalid image_colorproject_test slpj_workbench image_layerio_test slopigment_assistant test_gui_contract
ASAN_OPTIONS=detect_leaks=0 ctest --test-dir build-local/checked -C Release -j2 --no-tests=error --output-on-failure -R '^(slpj_roundtrip|slpj_invalid|slpj_workbench|image_colorproject|image_layerio|assistant_project|assistant_inventory|assistant_gui_parity|gui_action_integration)$'
```

### 未検証の項目

Linux の共通 C++20 が対象。Windows・macOS の実機、実ペンの筆圧、外部プロバイダー、外部画像編集ソフトとの互換、電源断時の永続性は未検証。
