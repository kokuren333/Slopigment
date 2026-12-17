# 全操作のコード化と内蔵AIドキュメント

これは製品の完成条件であり現在の対応一覧ではない。制作アプリ内で人間が行える操作と入力をAIもコードで記述できるようにする。未対応を通知するだけでは完成としない。対象はアプリ内に限り、OSや外部アカウントの操作権限は追加しない。

## 単一の操作定義

すべての機能は版付きの操作定義を持つ。安定したID、目的、引数と戻り値のスキーマ、必須・既定・欠測、単位・座標系、対応機器、前提、変更対象、履歴・取消・再実行・競合・権限、エラーと復帰手順、実行可能な例を登録する。実行、CLIヘルプ、MCPのツール一覧と説明、組込ガイドを同じ定義から作る。別々の手書き一覧は合格としない。ビルドごとの対応範囲を取得できること。

## 発見から完成まで

ネット、開発用のソース、外部Vaultのない環境で、配布物だけからAIが最初の手順、機能検索、個別説明、入力例、状態照会、差分確認、失敗からの再開方法を取得する。全件の毎回注入は避け、検索・分野別一覧・個別取得・ページ分割を可能にする。利用者向け説明は日本語、安定IDと機械可読形式を併設する。付属例は新規作成、手描きに相当する直接描画、マスク、生成依頼、共同編集、保存、再読込、漫画、通常アニメ、ドット絵までを対象にする。ライブ生成が必要な例はオフライン検証用データと区別する。私有資料やKB本文は同梱しない。

## 操作と入力

- 高水準操作には文書、選択、色、ブラシ、層、マスク、変形、コマ、写植、セル、タイムシート、記録、設定、ドック、表示、AI依頼と取捨選択、保存と出力を含む。視覚的な状態をコードから読めるようにする。
- 低水準操作では接近、接触、座標、移動、離筆、取消、筆圧、傾き、回転、消しゴム、ボタン、キー、ホイール、タッチ、ジェスチャ、時刻、機器、補正前後と欠測を表現する。入力履歴の分割が変わっても同じ文書を再現できるようにする。OSへのイベント注入は不要。
- AI単独の一括処理は事前許可の範囲でGUIなしに完走できるようにする。共同制作では原画、作業中の筆、ユーザーの選択、送信範囲、許可と利用枠を守る。任意のコードをアプリ内で実行する経路は作らない。

## 検証

GUI操作、全入力項目、型付き操作、CLI実行、MCP一覧と実呼出、説明、例、再生・復元テストを突合する。分母を登録済みAPIだけにしない。未登録のGUI操作・入力も不足として数える。内部関数のみ、予約名のみ、モックのみの機能を対応済みとしない。未対応の操作・入力・説明は具体的な次の課題として残す。新規の未記載機能と既存対応の退行はテストで検出し、製品完成判定には不足ゼロが必要。実機と合成入力は別判定とする。

## 起動中の Studio を選ぶ場合

M1 の起動手順と検証結果に、Studio と助手を同じ版で組み合わせる手順、合成画素での再現試験、対応範囲を記載した。

**この窓で Codex を使う**　通常起動の「ファイル」→「Codex MCP　接続…」で説明を読み、「閲覧のみ許可して接続」か「閲覧と提案を許可して接続」を押す。接続 ID の入力や設定ファイルの編集は不要。「準備完了」後に原稿へ戻り、F8 で依頼を作る。OpenAI に送信できる内容を毎回確認し、「同意し送信」を押した依頼だけを実行する。比較・採用と「切断して破棄」は「ファイル」→「Codex MCP」から行う。[接続手順と権限](APP-SERVER.ja.md)を参照。模擬生成専用の起動時はこの接続を提供しない。

通常起動では、閲覧と提案を許可した接続で [F8 の作画](CREATIVE.ja.md) を選択できる。参考画像や可視層の合成を送信する場合は、毎回その画像を確認する。作画結果は F8 からも比較・採否を選べる。閲覧のみの接続は相談に限る。

**手動で共有する**

Studio の「ファイル」→「ローカル共有　MCP / CLI」で原稿ごとに明示許可する。画面に表示された ID を指定し、`slopigment_assistant --session ID --mcp` または `slopigment_assistant --session ID --jsonl` を起動する。GUI のカードを閉じて `live.state` を呼び、返された `target` 全体で `live.render`、`live.propose`、`live.cancel` の対象を固定する。可視層の表示範囲を原稿座標で各辺 256 px まで読み取れる。採用には GUI の比較と本人の操作が必要。切断すると接続 ID と確認待ちの提案が失効する。

単体版と接続時の操作集合は別々に取得する。共有の定義と合成例は `--live-tools`、MCP の `tools/list`、[tools.json](product/generation/sharedsession/tools.json) で照合できる。[接続、引数、復帰と検証](product/generation/sharedsession/STATUS.ja.md) を参照。

## M1 のオフライン助手

`slopigment_assistant guide` と MCP の `slopigment://assistant/getting-started` から同じ手順を取得できる。`catalog.search` で実行可能な操作を絞り、`catalog.describe` で型、前提、履歴、例、GUI との対応を確認する。単体モードで使える現在の操作は、取得した一覧で確認する。CLI の `--jsonl` と MCP の `tools/call` が同じ操作定義を使用する。MCP では各行の `op` を `name`、`args` を `arguments` に指定する。

`brush.presets` で単体モードのブラシ一覧、`brush.register` で確認済みのプリセット本文を登録、`brush.profile` の `id` で選択できる。Studio と同じ設定には同じIDが付くが、登録一覧は自動で同期せず、共有中の原稿・設定にも適用しない。

`catalog.coverage` には未接続の入口も含む。`id` は入口を識別する。実行時は `bindings[].operation` を呼び、`path` と `value` を参照して引数を組み立てる。値が `null` なら個別の説明と現在の状態を確認する。GUI の 255 件には同じ処理に届く複数のボタンやキーが含まれる。

| `access` | GUI 件数 | 助手からできること |
| --- | ---: | --- |
| `bound` | 71 | 指定条件で対応操作を実行 |
| `partial` | 39 | 説明の範囲のみ。例として合成提案の比較、採用、却下、中止 |
| `gui_only` | 89 | 画面内の移動、確認カード、Codex MCP の接続と許可、文字編集中の操作、生成画像の表示切替、F8 の作画方法と添付の選択など。助手の操作 ID なし |
| `unsupported` | 52 | Studio の編集メニューを経由する筆圧線幅切替、外部への送信、モデル選択、生成画像の採否、ファイル選択などは未対応 |
| `reserved` | 4 | 旧設定と旧題材の予約。現在のボタンとして公開しない |

### 手ぶれ補正を指定する

単体版でペン種と筆先・紙目・筆圧の割り当てを調整するには [`brush.profile` と作例](tools/assistant/README.ja.md#ペンを選び設定を調整して描く) を参照。Studio 共有の操作集合は変わらない。

単体モードでは原稿を作成後に `{"op":"brush.stabilization","version":1,"args":{"value":50}}` を送る。値は 0～100 の整数で、初期値 0 が無補正。GUI の入口 `studio.stabilization` と同じ範囲で、設定だけでは版と履歴は変わらない。変更は離筆後に行う。生の `pen.samples` は分割しても一筆の補正を引き継ぐ。補正済みの `pen.ink` はそのまま描く。`--session` から本人のブラシ設定は変更できない。

### 選択を変えずに別の層を編集する

次の各行を新しい `--jsonl` プロセスに渡す。筆跡のある層 1 の不透明度を変更してから、層 2 を選択したまま一筆を取り消し、復元する。

~~~jsonl
{"op":"document.create","args":{"width":32,"height":16}}
{"op":"pen.samples","args":{"samples":[{"action":"down","x":4,"y":6,"pressure":512},{"action":"up"}]}}
{"op":"layer.create","args":{}}
{"op":"layer.opacity","args":{"layer":1,"opacity":32768,"ifTarget":{"document":1,"revision":2,"layer":2}}}
{"op":"workspace.key","args":{"key":"undo"}}
{"op":"history.redo","args":{}}
{"op":"document.state","args":{}}
~~~

`layer.visible`、`layer.lock`、`layer.opacity` の `layer` は対象の層 ID。省略時は選択層を使う。`ifTarget.layer` は照合する選択層 ID。別の行を変更すると、選択、変更、選択の復元で版が 3 進む。同値なら版も Redo も維持する。上の最終状態は版 7、選択層 2、`undoLayer` は 1。`stale_target` を受けたら状態を読み直す。層設定の変更は Redo を消し、設定自体は Undo に積まない。

AI パネル 42 操作のうち 4 件が合成提案に部分対応する。外部送信の許可や接続を助手に引き継がない。接続中の F8 の作画・添付・採否は本人の画面操作に限る。未接続の F8「画像生成」は端末内の模擬処理専用。依頼の確認、透過と配置の指定、中止・比較・却下・新規レイヤーへの追加は GUI 内で行う。CLI・MCP の `proposal.*` からは実行できない。任意のファイル指定、実機入力、マスク、漫画、アニメなどの不足は[対応表](tools/assistant/COVERAGE.ja.md)と[試験記録](product/assistant/STATUS.ja.md)に残す。

### レイヤーを維持して保存し、加筆後に再度開く

次の例は新しいプロセスで実行する。`project.save` は非表示層も含むため、作品データの受け渡し先を確認する。初回の `projectId` は作業文書 ID と異なる正整数。作品 ID と層 ID は符号なし 64 ビットなので、JSON の読書きでも整数のまま保持する。既存文書を置換するときは毎回 `ifTarget` と `replace:true` が必要。読込成功時には新しい文書 ID を発行し、版 0、履歴なしで開始する。失敗時には表示中の文書を維持する。

~~~jsonl
{"args":{"height":16,"width":32},"op":"document.create","version":1}
{"args":{"samples":[{"action":"down","pressure":512,"x":4,"y":7},{"action":"update","pressure":900,"x":25,"y":9},{"action":"up"}]},"op":"pen.samples","version":1}
{"args":{},"op":"layer.create","version":1}
{"args":{"layer":1,"visible":false},"op":"layer.visible","version":1}
{"args":{"ifTarget":{"document":1,"layer":2,"revision":5},"projectId":71},"op":"project.save","version":1}
{"args":{"ifTarget":{"document":1,"layer":2,"revision":5},"replace":true,"savedTarget":{"document":1,"layer":2,"revision":5}},"op":"project.open","version":1}
{"args":{"samples":[{"action":"down","pressure":512,"x":4,"y":7},{"action":"update","pressure":900,"x":25,"y":9},{"action":"up"}]},"op":"pen.samples","version":1}
{"args":{},"op":"history.undo","version":1}
{"args":{"ifTarget":{"document":2,"layer":2,"revision":2}},"op":"project.save","version":1}
{"args":{"ifTarget":{"document":2,"layer":2,"revision":2},"replace":true,"savedTarget":{"document":2,"layer":2,"revision":2}},"op":"project.open","version":1}
~~~

`savedTarget` はプロセス内の直近の保存版を指す。プロセス外に保持するには `data` を片ごとに Base64 復号して連結する。`next` が整数の間、同じ `ifTarget` と `offset=next` で続きを取得する。別プロセスでは `project.open` に各片を順に渡す。最後の片以外は `final:false`。OS のパス、外部送信の同意、入力履歴、未採用の提案は原稿に含めない。

墨のみは SLPJ v2、カラー層があれば v3 を返す。`document.state` は層の順序、ID、名前、`color`、表示、ロック、不透明度と発行済み最大 ID を返す。`document.render` は白い紙上の合成を `gray16` または `rgba16` で返す。作例と上限は[助手の手順](tools/assistant/README.ja.md)を参照。
