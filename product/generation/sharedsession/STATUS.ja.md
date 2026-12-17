<!-- SPDX-License-Identifier: Apache-2.0 -->
# M1　Studio で開いている原稿のローカル共有

このページは手動で接続する場合の説明と検証記録。接続 ID を扱わずに現在の窓から相談する手順は [Codex MCP の接続と切断](../../../APP-SERVER.ja.md) を参照。

Studio のウィンドウと原稿ごとに本人が共有を許可する。助手から手描きと同じ原稿の状態と表示範囲を確認し、手元の PNG を新しいレイヤーの候補として渡せる。**原稿を変えるのは Studio で比較した本人が「新しい層に採用」を実行したときだけ**。既定は共有オフ。自動採用、外部サービスの呼出し、ファイルの保存、ネットワーク待受は行わない。

## 起動と解除

1. リポジトリ直下をソースにして Studio と助手を同じ版でビルドする。Windows の複数構成では通常 `build-local/release/Release/SlopigmentUI-S1.exe` と `build-local/release/tools/assistant/Release/slopigment_assistant.exe` ができる。下記の操作例では実行ファイルのあるディレクトリを指定するか、コマンドを実行ファイルのパスに置き換える。

   ```sh
   cmake -S . -B build-local/release -DCMAKE_BUILD_TYPE=Release -DSLOPIGMENT_STUDIO=ON -DSLOPIGMENT_BUILD_PIGMENT=ON -DBUILD_TESTING=ON
   cmake --build build-local/release --config Release -j2 --target SlopigmentInk slopigment_assistant
   ```

2. Windows では通常の Studio を起動し、対象ウィンドウで「ファイル」→「ローカル共有　MCP / CLI」を選ぶ。許可中は同じ OS 利用者のアプリが表示範囲の画像を繰り返し取得・保持できる。信頼する接続先の場合に限り、内容を読んで「この原稿の共有を許可」を押す。確認画面を開いただけでは共有を開始しない。
3. 表示された 32 桁の小文字 16 進 ID を必要に応じて「ID をコピー」で取得し、「原稿に戻る」を押す。画面下部の「ローカル共有中」を確認する。別のウィンドウを選ぶときはそのウィンドウで許可し、別の ID を指定する。自動探索や直近の原稿への接続はない。
4. 同じ OS 利用者で下記のいずれかを実行する。例の `ID` は手順 3 の値に置き換える。MCP ホストから起動するときは実行ファイルを command に、`["--session","ID","--mcp"]` を args に指定する。ID を JSON 引数やツールの引数に入れない。

   ```sh
   slopigment_assistant --live-tools
   slopigment_assistant --session ID call live.state
   slopigment_assistant --session ID describe live.propose
   slopigment_assistant --session ID example live.propose
   slopigment_assistant --session ID --jsonl
   slopigment_assistant --session ID --mcp
   ```

5. 提案が届いたら「ファイル」→「共有を確認・切断」→「提案を比較」。現在の原稿と採用後の見え方、位置、寸法、版、選択層を確認する。「新しい層に採用」で最上段に 1 層を加え、元の選択層を保つ。Ctrl+Z と Ctrl+Y で取消と再実行ができる。「却下」は未採用の候補だけを破棄する。Esc や「原稿に戻る」は判断を保留する。比較画面の初期フォーカスは「原稿に戻る」。
6. 管理画面か比較画面の「切断して破棄」で共有を終了する。確認待ちの提案と転送途中の処理を破棄し、起動済みの助手からも次の接続を拒否する。原稿の切替成功時とウィンドウ終了時にも解除する。読み込みの失敗や切替のキャンセルなら元の原稿と許可を保つ。再許可で接続 ID と照合用の `scope` は両方変わる。すでに接続先に渡った画像や、手動でコピーした ID のクリップボード履歴は消せない。助手を終了しただけでは Studio 側の許可は続く。

`--session` を省略すると [単体モード](../../../tools/assistant/README.ja.md) の 45 操作と独立したメモリ内文書を使う。共有モードは下記の 4 操作に限定する。接続不能、エラー、切断のいずれでも単体文書への自動切替はしない。旧 GUI の `Presentation::Standalone` は共有の入口を持たない。

## 入出力と合成例

[tools.json](tools.json) は `--live-tools` の出力を整形したもので、各ツールの `inputSchema`、`outputSchema`、前提、主なエラー、`_meta.example` が入っている。実行、CLI 説明、ガイド、MCP の一覧は [tools.cpp](tools.cpp) の同じ定義を参照する。例の 2×2 画像はプログラムで作る。例中のゼロで埋めた `scope` は仮値なので、実行前に必ず `ifTarget` 全体と提案番号を実際の応答から入れ直す。

| ツール名 | 必須引数 | 成功時の主な値 |
| --- | --- | --- |
| `live.state` | `{}` | `target`、原稿の `width,height`、完全に画面内にある原稿矩形 `visible`、選択層を編集できるかを表す `editable`、固定紙を除く `layerCount`、`undoDepth,redoDepth`、確認待ち番号 `pending`（なければ null） |
| `live.render` | `ifTarget,region` | `target,region,width,height,mimeType,encoding,png`。表示中の層を不透明な白紙に合成。UI、ナビゲーター、非表示層、画面外の画素は含めない |
| `live.propose` | `ifTarget,region,png` | `target,region,proposal,status`。状態は `pending`。履歴と原稿は不変。確認待ちは共有ごとに 1 件 |
| `live.cancel` | `ifTarget,proposal` | `target,proposal,status`。状態は `cancelled`。対象の未採用提案だけを取り下げる |

- `ifTarget` は `live.state` が返した `target` をそのまま使用する。共有ごとの照合値 `scope`、文書 ID `document`、版 `revision`、選択層 ID `layer` の 4 項目が一致する必要がある。`scope` と接続 ID は異なる文字列。文書・層 ID と版・提案番号には整数を正確に保つパーサーを使う。
- `region` は原稿の左上原点で `{"left":959,"top":539,"right":961,"bottom":541}` のように指定する。右端と下端は含まない。両辺とも 1～256 原稿 px、現在の `visible` に全体が収まり、面積と固定紙を含む層数の積が 4,194,304 以下であること。ズームや移動の後は表示範囲を取り直す。画像は原稿解像度で返す。
- `png` は指定矩形と同寸の非インターレース RGBA8 PNG を標準 Base64 にした文字列。バイナリは 327,680 バイト以内。パス、URL、データ URL、改行、全透明画像は受け付けない。透過画素の隠れた色は破棄する。読み出しの MIME は `image/png`、`encoding` は `base64`。
- UTF-8 の JSON 1 行は最大 445,100 バイト。CLI の引数合計は従来どおり 262,144 バイトまでで、OS の上限もある。画像を含む要求はログやプロセス一覧への露出も避けられるよう、標準入力の JSONL か MCP を使う。余分なキーと重複キーは拒否する。

JSONL は 1 行に 1 要求。例の `op` と `args` を使い、`version` は 1。成功は `ok,op,result`、失敗は `ok,error` を返す。次は最初の照会。

```json
{"op":"live.state","version":1,"args":{}}
```

MCP は標準入出力の JSON-RPC 2.0。初期化後にツールを列挙し、例の `op` を `name`、`args` を `arguments` に渡す。ガイドは `resources/read` の `slopigment://studio/local-sharing` からも取得できる。

```jsonl
{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-06-18","capabilities":{},"clientInfo":{"name":"local-review","version":"1"}}}
{"jsonrpc":"2.0","method":"notifications/initialized"}
{"jsonrpc":"2.0","id":2,"method":"tools/list","params":{}}
{"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"live.state","arguments":{}}}
```

成功時はテキストの JSON と対応版の `structuredContent` が同じ内容を持つ。`live.render` は画像コンテンツも返す。ツールの実行エラーは `isError` と本文の `error.code,message,path,recovery` で確認する。未知のツールは JSON-RPC の `-32602`。通知だけでは操作は実行されない。

## 競合と失敗からの復帰

| 主なコード | 確認すること |
| --- | --- |
| `invalid_session`、`session_unavailable` | 許可の有無、選択したウィンドウの ID、同一利用者と実行時ディレクトリの設定を確認する。切断後は本人の再許可と新しい ID が必要 |
| `busy` | ウィンドウを表示する。ゼロ筆圧を含む接触を終え、スライダーの仮調整、メニュー、比較画面、ファイル操作、AI 相談などを終了して原稿に戻る |
| `stale_target`、`outside_view` | 共有、文書、版、選択層または表示範囲が変化した。状態と表示内容を取り直し、提案を再判断する。古い画像の版だけを差し替えて再送しない |
| `invalid_state`、`pending_proposal`、`stale_proposal` | 層の表示・保護・不透明度と確認待ちの番号を確認する。保留中は比較・却下か番号付きの取下げを行う |
| `invalid_png`、`empty_image`、`out_of_range`、`work_limit`、`input_limit` | PNG 形式、破損、透明度、寸法、座標、処理量を確認する。必要なら小さい範囲でやり直す |

要求は同期式で自動再送しない。通信が途切れた場合、次の要求の前に GUI と `live.state` の両方で結果を確認する。取下げと人による採用を区別する。取下げは採用後の Undo や作業中の筆の取消には使えない。MCP の非同期ジョブや進捗購読は提供しない。

## 実装と権限の境界

- [studio.cpp](studio.cpp) は既存の `gui::App` が所有する 1 個の `integration::Session` と Workbench を使う。閲覧中の別ファイル、プロンプト、設定、パス、レイヤー名、内部履歴の内容を共有しない。表示範囲はキャンバスと用紙が重なる部分から求める。白紙合成は `generation::composite` と従来の黒インク階調を使う。縮小画面でも原稿画素を返すため、画面のスクリーンショットとは解像度が異なる。
- [server.cpp](server.cpp) の通信スレッドは長さ付きの 1 要求と 1 応答を処理する。受信側で操作、版、引数、PNG を再検査し、PNG の復号・符号化は GUI の外で行う。イベントスレッドは `App::poll()` で対象と表示範囲を毎回照合し、最大 8,192 画素ずつ、64 画素ごとに約 1 ms を目安に処理を区切る。待ち時間の上限はサーバー側 4 秒、クライアント側 5 秒。通信スレッドに文書参照、書込み権限、入力イベントやプロバイダー呼出しの入口は渡さない。
- 受領通知のない提案は表示しない。読み取り途中の競合で部分画像は返さない。版や選択層が変わると提案を破棄する。許可には説明画面の描画、採用には当該番号の比較画像 2 枚の描画を要求する。GUI での採用時にもう一度照合し、[generation::accept](../chroma/session.cpp) を同じセッションに一度だけ適用する。保存・読込経路や外部依頼の同意条件は変えていない。
- [POSIX](../../../platform/sharedsession/posix.cpp) は両プロセスで同じ絶対パスの `XDG_RUNTIME_DIR` を使う。所有者専用で、最終要素のシンボリックリンクは不可。未設定時は macOS の利用者専用 `TMPDIR`、次に他者が書き込めない本人所有の `HOME` を親にする。明示された不適切な場所から共有一時ディレクトリへは退避しない。共有ごとに 0700 の専用ディレクトリ、0600 の待受 FIFO と要求ごとの往復 FIFO を作る。実 UID と実効 UID、所有者、種別、権限、リンク数を検査する。往復用の名前は接続時に外す。通常の切断で待受も削除する。異常終了時に残り得るのはディレクトリと FIFO の名前で、原稿や ID の台帳を通常ファイルに保存しない。
- [Windows](../../../platform/sharedsession/windows.cpp) は現在の利用者 SID に限定した DACL、最初のインスタンス限定、リモート拒否の名前付きパイプを使う。両端のプロセスの利用者 SID を照合し、待機中の I/O を終了時に中止する。いずれの OS も接続先の選択には OS の乱数から作る 128 ビットの ID を使う。同一 OS 利用者のプロセス同士をアプリ単位で隔離する仕組みはない。接続 ID が引数や履歴に残る場合もある。信頼できるローカルの相手に限り、作業後は解除する。

## 統合と検証

ルートの Studio と `product/winrelease` は同じ助手・画像処理の構成を使う。ホストでは `App::poll(window_visible)` が真を返す間はイベント処理を継続し、非表示・最小化中は引数を false にする。Windows の [preview.cpp](../../../preview.cpp) は既存タイマーで駆動する。許可中は助手からの要求がなくてもポーリングが続く。F8 での依頼・比較や描画、保存・読込中は新しい要求を `busy` で拒否する。

`live.render` と提案比較の原画は Workbench と同じ変換を使う。墨だけの原稿は Gray16、カラー層があれば白い紙上の線形合成を sRGB に変換する。採用後は RGBA 層が加わるため、元が墨だけの場合もカラー表示になる。提案の RGBA 画像と原稿の全層を含む SLPJ は別のデータで、接続モードには原稿ファイルを読み書きする操作がない。

単体助手の [操作台帳](../../../tools/assistant/COVERAGE.ja.md) は GUI 254 件を検査する。手動共有の 7 件、Codex MCP の接続管理と許可の 3 件、[F8 作画](../../../CREATIVE.ja.md)の 10 件はいずれも画面専用。[source_audit.py](../../../tools/assistant/tests/source_audit.py) は新規作成と原稿復元の `Session` コンストラクタを別々に照合する。後者の実行先は単体モードの `project.open`。未知の多重定義、引数変更、削除、予約名との衝突も検出する。

Linux、GCC 15.2、C++20 Release で実行。ビルド・試験の作業先は `build-local/` 以下。実作品や実プロバイダーを使わず、合成筆跡と合成 PNG で確認した。

```sh
cmake -S . -B build-local/release -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON -DSLOPIGMENT_STUDIO=ON
cmake --build build-local/release --config Release -j2 --target image_sharedsession_test test_gui_contract
ctest --test-dir build-local/release -C Release -j2 -R '^(image_sharedsession(_e2e)?|image_studio_e2e|assistant_inventory|assistant_docs|assistant_gui_parity|gui_contract_unit|gui_action_integration|assistant_mcp|assistant_bounds|uiqa_boundary)$' --no-tests=error --output-on-failure
cmake -P product/uiqa/portability.cmake
```

- `image_sharedsession` は実際の GUI 操作と IPC を組み合わせ、既定オフ、描画前からの押下、別ウィンドウ、非表示、同時提案、切断、破損フレーム、受領通知なし、転送中の入力・ズーム・版変更、比較前の採用拒否、フォーカス、Undo・Redo、層の非表示・保護を検査する。固定紙を含む 65 層で 256×256 px の要求を拒否し、小さな領域は読めることも確認した。
- 比較の画素を採用後の等倍キャンバスと照合した。白い絵具と白紙の上にそれぞれ半透明の黒を重ね、両方ともカラー原稿の表示値と一致することを確認した。
- `image_sharedsession_e2e` は試験用の入力駆動を持つ Studio と配布用助手を別プロセスで動かす。通常の `App` で合成筆跡を描き、JSONL・MCP で状態、合成画素、比較画像、採用前後の履歴、取下げ、古い ID の失効を確認する。標準ライブラリによる独立した PNG 検査を行う。試験用の操作は製品のツールにも IPC にも含まれない。`--live-tools` から整形した JSON を更新した場合は同試験で配布定義、例、`tools/list` と実呼出しの一致を再確認する。
- `image_studio_e2e` は端末内だけの F8 見本と共有を同じウィンドウで使う。補正した手描き、墨と色の表示、古い提案の破棄、共有提案の採用、PNG・PSD・SLPJ の書出し、再開時の許可失効を検査する。保存した全バイトを単体モードの CLI と MCP でも往復する。再現手順と全体の結果は M1 統合記録 を参照。

**未確認の範囲**　Linux で確認したのは共通 C++20 の実際の Studio 入力・描画・文書と POSIX IPC。Windows のビルド、名前付きパイプ、ネイティブウィンドウとクリップボード、macOS の FIFO、実ペン、実機負荷やピークメモリは未検証。Linux・macOS のネイティブ窓はこの変更で追加していない。試験用の `--studio` と `--workflow` は配布版の GUI 起動コマンドではない。
