<!-- SPDX-License-Identifier: Apache-2.0 -->
# Studio とオフライン助手の操作範囲

M1 で、共通 GUI の Studio・単体画面と SLPJ 対応のオフライン助手を調べました。実機の入力品質や各 OS の表示は未検証です。[検査記録](../../product/assistant/STATUS.ja.md) に実行条件を記載しています。

ローカル共有では、従来の GUI 220 件を残し、管理、許可、ID コピー、切断、比較、却下、採用の 7 件を画面専用として追加しました。以下は単体モードとの対応です。[接続モードの 4 操作](../../product/generation/sharedsession/STATUS.ja.md)は `--live-tools` で照会できます。

[Codex MCP](../../APP-SERVER.ja.md) の管理、閲覧許可、閲覧と提案の許可の 3 件も画面専用です。模擬生成、SLPJ、手ぶれ補正、手動共有を含む既存の 241 件の内訳を保ち、比較・採用・切断には既存の操作を使います。

[接続中の F8 作画](../../CREATIVE.ja.md) で 10 件を画面専用として追加しました。4 つの作画方法、原稿全体の指定、可視層の合成を添付する選択、参考画像の追加と 3 枠それぞれの削除です。既存の 244 件の内訳と新規分を独立に検査します。作画の許可・送信・採用を助手に委任する経路はありません。

実原稿の **編集 → 筆圧で線幅を変える**（BR-01a）は初期値オフ。濃度の筆圧反映とは独立して、ブラシと消しゴムに適用します。単体助手の可変幅は `brush.profile` から選べますが、Studio の編集メニューを遠隔操作するものではありません。既存の GUI 254 件と、この 1 件の未接続を分けて検査します。

筆先（`Brush.shape`）、紙目（`Brush.grain`）、付着方式（`Brush.deposition`）は単体 CLI・MCP の `brush.profile` に接続しています。標準ペンと登録情報の形式は Studio と共通です。単体の `brush.register` は本文だけを受け取り、一覧・設定変更はこのプロセスに限ります。[制作パネル](../../product/panels/brush/operations.json) の遠隔操作や原稿の共有接続は追加しません。

## 分母と照合

1. [action_contract.hpp](../../product/gui/action_contract.hpp) と [studio_actions.hpp](../../product/gui/studio_actions.hpp) が GUI の入口、操作 ID、入力パス、値、公開範囲を定義します。App::actions() は表示中の部品と有効状態を返します。層の行は表示番号が変わっても層 ID で追跡します。
2. [catalog.cpp](catalog.cpp) は同じ定義から CLI と MCP の入力候補、接続元、内蔵説明を作ります。[inventory.json](inventory.json) は別に日本語の名称と制限を持ちます。[source_audit.py](tests/source_audit.py) は公開型の宣言、実行結果、例、ヘルプを照合します。
3. 当初の GUI 87 件（接続 51、部分 16、未接続 20）と、ファイル・モデル関連の 6 件を含む前段階の 93 件（51、17、25。開く操作が部分対応に移行）も個別に検査します。従来の GUI 220 件（70、37、113）と AI パネルの既存 23 操作も照合します。以前の分母から外れた項目や接続数の減少を検出します。全項目の ID をそのまま操作名に使うと CLI と MCP の両方で拒否されます。

**実行可能な操作 ID は 48 件**。全 ID の個別ヘルプ、機械可読の説明、実行例、CLI 実行、MCP 一覧、MCP 呼出しを照合しました。下表の単位はソースや要求の項目です。一つの操作に複数の入口があるため、操作数と単純に比較できません。

| 分類 | 総数 | 接続 | 部分 | 未接続 | 分母 |
| --- | ---: | ---: | ---: | ---: | --- |
| `gui` | 255 | 71 | 39 | 145 | 下表のボタン・キー・イベント・入力欄 |
| `packet` | 20 | 19 | 1 | 0 | PointerInput 10、PacketStamp 3、InkEvent 3、Sample 4 |
| `value` | 13 | 10 | 1 | 2 | Source、Action、Event の列挙値 |
| `native` | 7 | 0 | 5 | 2 | Win32 のペン情報で読み出すメンバー |
| `settings` | 17 | 12 | 5 | 0 | Brush、TrialDevice、PressureCurve、Target、SessionOptions |
| `host` | 15 | 5 | 0 | 10 | desktop の Action。結果コードも残す |
| `session` | 31 | 22 | 5 | 4 | Session のコンストラクタと公開メソッド |
| `requested_input` | 10 | 0 | 1 | 9 | 要求文書から別途抽出した入力 |
| `requested_operation` | 11 | 0 | 2 | 9 | 保存・再読込のメモリ操作を含む制作機能 |
| `all` | 379 | 139 | 59 | 181 | 由来の異なる項目の合計 |

### GUI の内訳

| 入口 | 接続 | 部分 | 未接続 | 未接続の具体例 |
| --- | ---: | ---: | ---: | --- |
| `desktop.Control` | 12 | 6 | 6 | Prompt、Scope、Send、Progress、Recover、Results |
| `desktop.Key` | 11 | 1 | 3 | Compare、Reject、Recover |
| `preview` | 28 | 13 | 51 | 各メニュー、ファイル選択、IME、接続許可、依頼確認、旧設定の予約 |
| `aiworkspace.Command` | 0 | 4 | 38 | 作画方法、参考画像、自由文、利用枠確認、モデル、範囲指定、画像生成、送信、ページ送り |
| `workbench.Local` | 4 | 4 | 9 | 各欄の折り畳み、筆圧切替、濃度交換など |
| `studio` | 3 | 1 | 0 | 太さ・濃度・手ぶれ補正の確定値。ナビゲーターは移動のみ |
| `ux.Part` | 5 | 2 | 5 | 一覧のページ移動、設定表示など |
| `surface.Event / Input` | 0 | 0 | 12 | 画面座標の捕捉、移動、確定など |
| `gui.Key / Keys` | 8 | 8 | 21 | メニュー、編集欄、修飾・反復判定など |

GUI の未接続 145 件は画面専用（`gui_only`）89、助手では未対応（`unsupported`）52、予約（`reserved`）4 です。`catalog.coverage` の `access` で区別できます。単体助手の中止・比較・却下・採用は合成提案のみです。F8 の模擬画像生成、配置、採否、共有の許可と採用は Studio 側で操作します。単体助手から外部への送信はありません。Codex MCP の相談は Studio で毎回送信に同意する必要があります。墨のみの PNG は単体助手が 8 bit、GUI が 16 bit です。カラー原稿はどちらも透過 PNG を使います。ローカル共有の表示範囲は RGBA8 PNG で取得できます。

### 入力の内訳

- `PointerInput.source` はペンとマウスだけを受理します。`Touch` と `PromotedMouse` は明示的に拒否します。`Disconnect` は所有中の接続だけを扱います。生の `pressure` と欠測、`pressure_expected`、`in_range`、`contact`、`action`、座標、ポインター、三つの採番値を別々に検査します。
- `catalog.coverage` の `input` は、受理、記録、再生、画素への作用を別々に示します。`last_batch` は直近の成功した一回分、`same_context` は同じ初期条件での再入力、`ink` は描画値、`gate` は所有・順序・接触などの制御です。受理しても画素が変わらない場合があります。終了通知の記録だけに使う値や、補間を切るゼロもあります。
- OS からの実データ取得は全項目で未検証です。`sourceDevice` と `historyCount` は受け付けません。画面位置、ペン ID、接触と取消、筆圧の報告有無、生値は文書座標の合成入力で検査します。取得時刻、傾き 2 軸、回転、ペン先反転、ペンボタン、着筆前のホバー、タッチ、ジェスチャは未接続です。任意のキー列には対応せず、明記した論理キーだけを受け付けます。
- `Session::pointer` は物理クライアント座標を前提にし、切断を中継しません。文書座標の生入力は `InputFilter` と `mapped_ink` を使います。`Session::present`、`take_preview_damage`、`handoff` はツールに公開しません。範囲指定、版照合、比較、採用と Undo は同一の `Session` と `core::Document` を通ります。

### 再現方法

[隔離ビルド手順](README.ja.md) の `assistant_inventory` を `-V` で実行すると未接続・部分対応の ID と理由が出ます。実行ファイルだけの場合は `coverage` または次のように検索できます。

```sh
"$app" call catalog.coverage '{"kind":"packet"}'
"$app" call catalog.coverage '{"kind":"native","status":"unbound"}'
"$app" call catalog.coverage '{"kind":"gui","status":"partial"}'
"$app" call catalog.coverage '{"query":"aiworkspace.Command","access":"unsupported"}'
"$app" call catalog.coverage '{"kind":"gui","access":"gui_only","limit":5}'
"$app" call catalog.coverage '{"query":"rotation"}'
```

検査には直接描画コアと比較する合成筆跡 45 列、一筆 7 通知の全 64 分割、取消・切断・欠測・再送、異なる選択層を保つ Undo と Redo、提案の同意・対象版・範囲・比較・採否、機器別の三段階測定、PNG の展開・検査値・画素照合、不正 JSON 後の継続を含みます。測定性能、他 OS、実機、外部サービス、助手からのファイル指定、マスク、漫画、アニメ、専用ドット絵形式はこの試験で保証しません。

GUI 側の `studio_workflow` は合成入力による保存・閲覧・別名保存と提案の採否を検査します。プロバイダーへの接続や OS のイベント配送は試していません。


`assistant_project` は従来の v1・v2 と v3 の独立ベクトル、分割転送、作業 ID、置換許可、破損時の保持、提案の同意とプレビュー除外を検査します。`assistant_gui_parity` は GUI のプロジェクト読込と保存を通して一筆、取消、再実行を CLI・MCP と照合します。カラーの場合は保存列、表示合成の全成分と透過 PNG も一致することを確認します。`assistant_inventory` では両方のセッション生成経路と、表示が許可された比較用インクを読み取る `preview_ink` を独立に検査します。`project.open` はメモリ入力専用です。`product.save` と `product.reload` はファイル選択が GUI 内に限られるため部分対応です。
