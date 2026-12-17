# Slopigment ベータ版 機能と操作の一覧

初めて使う方は [最初の一枚](README.md) から始めてください。ここでは原稿に反映される操作、パネル内の試作、助手から使える操作を分けています。


## 手描きと原稿

制作パネルは Ctrl+D で開きます。スプライト・漫画・タイムラインの下書きは原稿とは別に扱います。SLPJ への保存は想定していません。

| 入口 | 操作と制限 | 用途 |
| --- | --- | --- |
| 紙と原稿 | 固定の白紙と透明な描画層。原稿情報・寸法の確認。任意サイズの新規作成は主画面で確認できず。 | 基本操作 |
| ブラシ B・消しゴム E | 筆圧付きの線、固定圧のマウス、描画中の表示。ブラシ太さ2〜64 px、6段階の見本。 | 基本操作 |
| 濃度・スポイト・X | インク濃度1〜100％、12見本、直前の濃度との交換。スポイトは濃度専用。 | 基本操作 |
| 筆圧調整 P | 弱・中・強の試し書き、補正前後の確認、Rで再測定、Dで既定値、Enterで適用、Escで取消。 | 基本操作 |
| 描画履歴 | Ctrl+Zで取消、Ctrl+Yで再実行。Escで描画中の線を中止。レイヤー設定の全操作が履歴に残るわけではない。 | 基本操作 |
| 表示・移動 | Spaceで一時的に手のひら、ホイールで拡縮、全体・等倍、ナビゲーター移動、矢印移動、Homeで中央。 | 基本操作 |
| 画面配置 | Tabで左右欄の開閉、左右入替、各欄の折り畳み、F10メニュー、F6・Shift+F6で項目移動。 | 基本操作 |
| レイヤー | Ctrl+Shift+Nで新規、選択、表示、ロック、不透明度、一覧移動。白紙は固定。 | 基本操作 |
| Ctrl+D | 7タブ。Ctrl+Shift+Dで既定配置、Ctrl+F6で原稿とパネルを移動。幅240〜480 DIP、狭い場合は専用表示。 | 基本操作 |
| ペンの選択・調整 | Ctrl+D → ブラシ。標準・Gペン・丸ペン・鉛筆・エアブラシ・平筆と最大12本の登録ブラシ。筆先、紙目、線幅・濃度への筆圧反映を変更。初期化は選択中の 1 本のみ。 | 基本操作 |
| ブラシ・色のプリセット | ファイル→開くで .slpreset。ブラシは共有ルールでIDを付けて登録。色は色タブで選択。原稿・履歴は変更しません。単体助手は本人や実行側が渡したプリセット本文のみ登録します。 | 基本操作 |
| 手ぶれ補正 | ツール設定とブラシ欄から0〜100％。初期値0。線・カラー・ウェット混色・消しゴムに共通。 | 原稿 |
| 一筆の塗り重ね | 「均一」（既定）または「蓄積」。蓄積は一筆の経路が重なった箇所を濃くし、移動が止まっている間は濃くしません。ウェット混色と排他。 | 原稿 |
| 色・ブラシ | 色相、彩度、明度、不透明度、前の色、試し塗り。ウェット混色、拾う量、塗布量を次の一筆に反映。 | 原稿 |
| 合成の試し表示 | 通常・乗算・スクリーン、マスク、クリッピングを比較。保存される設定ではない。カラー原稿ではこのドックに制限あり。 | 試し表示 |
| 投げ縄 | 縮小原稿で仮選択、追加、除外、交差、取消、選択用の履歴。描画のクリップは未接続。選択層がカラーの場合は制限あり。 | 試し表示 |
| スプライト | 独立した1〜128pxのドット絵、色表、コマ複製、透明保護、反復・影・明度比較。最大8コマ。 | 下書き |
| 漫画 | 1ページ最大256コマ。分割・結合、間隔、読順、注目枠、見開きと縦読みの確認。 | 下書き |
| タイムライン | 24コマ・24fps初期値。単色層の原画・中割り、再使用、保持・配分。実時間再生と動画出力は未接続。 | 下書き |
| 原稿を開く・別名保存 | Ctrl+O、Ctrl+Shift+S。カラーSLPJ v3、単色v2、再現できる旧形式。選択層・順序・ロック・不透明度を復元。Undo履歴は再読込時にリセット。 | 原稿 |
| PNG・PSDの受け渡し | カラーPNGは紙を除外、単色は紙込み。PSDはRGB8。読込・確認と原稿への変換には形式制限あり。カラー・透過PNGの一般読込は対象外。 | 原稿 |
| 保護 | 閉じる際の保存確認、保存中の追筆、破損・競合・旧形式の検査。再読込失敗時は現在の原稿を維持。電源断時の復旧保証なし。 | 原稿 |
| 画素・描画処理 | 疎なタイル、16bit濃度、線形sRGB・乗算済みRGBA16、筆圧・入力履歴、合成、筆跡再現、遅延の合成入力試験。 | 内部 |
| 独立した試作 | 変形プレビュー、濃淡選択、ドックの再配置、タイムラプス再現と試験フレーム出力。製品の通常メニューから完結することは未確認。 | 内部 |
| 制作機能 | 原稿レイヤーの改名・削除・並べ替え・結合、永続マスク、任意回転や自由変形、塗りつぶし、カラースポイト、一般的なPSD往復編集、ICC校正は主画面で一通り使える状態を確認できず。 | 制限あり |

Ctrl+S は SLPJ 保存です。画像が必要なときは「ファイル」から PNG または PSD を書き出してください。

## AI アシストと共有

1. [接続手順](APP-SERVER.ja.md) に従い、ファイルメニューから Codex MCP 接続を開きます。絵を見せるだけなら閲覧のみ、加筆候補が必要なら閲覧と提案を選びます。
2. F8 で相談か作画を選びます。相談では文章や修正の指示を受け取れます。作画の対象や添付の上限は [AI 制作ガイド](CREATIVE.ja.md) に記載しています。
3. 送信前に原稿の範囲と添付を確認します。ブラシ加筆は返された筆跡をアプリで描き、画像の修正・背景・白紙からの作画は画像生成を使います。生成用の通信は原稿共有用 MCP と分かれています。
4. 目の修正なら対象を囲み、元絵と候補を比較します。背景は人物の下に置くため、人物の周囲に透明な部分が必要です。採用すると別レイヤーになり、Ctrl+Z で取り消せます。
5. 原稿を変更した後は対象を確認して依頼し直してください。共有を終えるときは接続を停止します。

実サービスでの生成品質は未検証です。自作プロンプトをショートカットで呼び出すクイックアシストは [今後の計画](README.md#ロードマップ) です。

## 開いている原稿

ライブ MCP は原稿を共有した間だけ使います。候補の採用は本人が画面で行います。

| 分類 | 操作 ID | 内容 | 範囲 |
| --- | --- | --- | --- |
| ライブMCP | live.state | 共有中の Studio の寸法、版、選択層、表示範囲、履歴数と提案番号を確認する。 | 閲覧 |
| ライブMCP | live.render | 表示範囲内の可視層を白紙上に合成し、指定した原稿矩形だけを RGBA8 PNG で返す。 | 閲覧 |
| ライブMCP | live.propose | 指定矩形に同寸の RGBA8 PNG を新規層として提案する。GUI で本人が比較・採用するまで原稿と履歴は不変。 | 提案 |
| ライブMCP | live.cancel | 同じ版の未採用提案を番号で取り下げる。手描き、採用済みの層、外部依頼には作用しない。 | 提案 |

## 制作パネル

操作 ID は内部制御も含みます。すべてが独立したボタンとして並ぶわけではありません。

| 分類 | 操作 ID | 内容 | 範囲 |
| --- | --- | --- | --- |
| ブラシ | brush.pen.default | 標準の円形ペンを選択。各ペンの変更は作業中のみ保持 | Studio の操作ID。単体助手の対応操作は brush.profile (id) |
| ブラシ | brush.pen.g | 筆圧で太さが変わる線画用Gペンを選択 | Studio の操作ID。単体助手の対応操作は brush.profile (id) |
| ブラシ | brush.pen.fine | 細い丸ペンを選択 | Studio の操作ID。単体助手の対応操作は brush.profile (id) |
| ブラシ | brush.pen.pencil | 紙目と筆圧濃度のある鉛筆を選択 | Studio の操作ID。単体助手の対応操作は brush.profile (id) |
| ブラシ | brush.pen.airbrush | 外周をぼかすエアブラシを選択 | Studio の操作ID。単体助手の対応操作は brush.profile (id) |
| ブラシ | brush.pen.flat | 横長の平筆を選択 | Studio の操作ID。単体助手の対応操作は brush.profile (id) |
| ブラシ | brush.pen.imported | 登録ブラシ欄の中央に表示された候補を選択。未登録時は無効 | Studio の操作ID。単体助手の対応操作は brush.profile (id) |
| ブラシ | brush.library.previous | 1つ前の登録ブラシを表示。現在のペンは切り替えない | Studio の制作パネルのみ |
| ブラシ | brush.library.next | 1つ次の登録ブラシを表示。現在のペンは切り替えない | Studio の制作パネルのみ |
| ブラシ | brush.pen.reset | 選択中のペンだけを初期値または読込時の値に戻す | Studio の操作ID。単体助手の対応操作は brush.profile (id) |
| ブラシ | brush.grain | 原稿座標に固定した紙目の強さ。0で無効 | Studio の操作ID。単体助手の対応操作は brush.profile (grain) |
| ブラシ | brush.pressure.width | 太さに筆圧を反映。編集メニューと同期 | Studio の操作ID。単体助手の対応操作は brush.profile (pressureWidth) |
| ブラシ | brush.pressure.opacity | 濃度に筆圧を反映。編集メニューと同期 | Studio の操作ID。単体助手の対応操作は brush.profile (pressureOpacity) |
| ブラシ | brush.shape.round | 円形の筆先を選択 | Studio の操作ID。単体助手の対応操作は brush.profile (shape) |
| ブラシ | brush.shape.soft | 外周をぼかした筆先を選択 | Studio の操作ID。単体助手の対応操作は brush.profile (shape) |
| ブラシ | brush.shape.flat | 横長の平筆を選択 | Studio の操作ID。単体助手の対応操作は brush.profile (shape) |
| ブラシ | brush.shape.ink | 細い入り抜きに対応するインク筆先を選択 | Studio の操作ID。単体助手の対応操作は brush.profile (shape) |
| ブラシ | brush.deposition.uniform | 一筆の重なりは最も濃い部分を採用（従来の標準） | Studio の操作ID。単体助手の対応操作は brush.profile (deposition) |
| ブラシ | brush.deposition.buildup | 動いた距離に応じて一筆の重なりを塗り重ねる。静止中は増えず、ウェット混色とは排他 | Studio の操作ID。単体助手の対応操作は brush.profile (deposition) |
| ブラシ | brush.preview.crossing | 見本だけを濃度70%の一筆の交差に切り替え、塗り重ねの違いを表示 | Studio の制作パネルのみ（単体助手の CLI・MCP には未接続） |
| ブラシ | brush.size.px2 | 原稿と見本の太さを2 pxにする | 見本と実原稿を区別 |
| ブラシ | brush.size.px4 | 原稿と見本の太さを4 pxにする | 見本と実原稿を区別 |
| ブラシ | brush.size.px8 | 原稿と見本の太さを8 pxにする | 見本と実原稿を区別 |
| ブラシ | brush.size.px12 | 原稿と見本の太さを12 pxにする | 見本と実原稿を区別 |
| ブラシ | brush.size.px20 | 原稿と見本の太さを20 pxにする | 見本と実原稿を区別 |
| ブラシ | brush.size.px36 | 原稿と見本の太さを36 pxにする | 見本と実原稿を区別 |
| ブラシ | brush.preview.vary | 見本の線の両端で筆圧を下げ、現在の筆圧設定で描く | 見本と実原稿を区別 |
| ブラシ | brush.preview.opacity | 見本の半径を固定し、筆圧による濃さの変化を比べる | 見本と実原稿を区別 |
| ブラシ | brush.preview.constant | 見本の全区間を同じ筆圧にする | 見本と実原稿を区別 |
| ブラシ | brush.preview.pressure | 見本に与える補正済みの模擬筆圧の上限を決める。0なら塗らない | 見本と実原稿を区別 |
| ブラシ | brush.wet | 1で選択層から混色。0で前景色の通常合成に戻す | 見本と実原稿を区別 |
| ブラシ | brush.pickup | 入力中心で拾う割合。筆圧と選択層の着筆前の画素アルファで変化する。層の表示不透明度は含めない。通常時は無効 | 見本と実原稿を区別 |
| ブラシ | brush.deposit | 前景色に掛ける塗布量。通常・混色とも0で塗布を止める | 見本と実原稿を区別 |
| ブラシ | brush.stabilization | 次の一筆から手ぶれ補正の強さを変更する。0でオフ。ブラシと消しゴムで共有し、原稿座標だけを補正する | 見本と実原稿を区別 |
| 色 | dock.color.set | 前景色を指定 | 原稿と見本 |
| 色 | dock.color.hue | 色相だけを変更 | 原稿と見本 |
| 色 | dock.color.sv | 彩度と明度を指定 | 原稿と見本 |
| 色 | dock.color.saturation | 彩度だけを変更 | 原稿と見本 |
| 色 | dock.color.value | 明度だけを変更 | 原稿と見本 |
| 色 | dock.color.opacity | 不透明度を変更 | 原稿と見本 |
| 色 | dock.color.swap | 現在色と前の色を交換 | 原稿と見本 |
| 色 | dock.color.state | 現在色、前の色、試し塗りを取得 | 原稿と見本 |
| レイヤー | layer.create | 最上部に透明な描画層を作成して選択 | 合成は試し表示 |
| レイヤー | layer.select | 描画先を選択 | 合成は試し表示 |
| レイヤー | layer.visible | 行の表示を指定 | 合成は試し表示 |
| レイヤー | layer.lock | その層への描画を保護。透明ピクセル保護ではない | 合成は試し表示 |
| レイヤー | layer.opacity | 層の不透明度を指定 | 合成は試し表示 |
| レイヤー | layer.page | 選択を保ったまま一覧を移動 | 合成は試し表示 |
| レイヤー | layer.preview.source | 試し表示の入力を切り替える | 合成は試し表示 |
| レイヤー | layer.preview.mode | 上の層の合成方法を比較 | 合成は試し表示 |
| レイヤー | layer.preview.mask | 元のインクを保ち上の層の見える範囲を試す | 合成は試し表示 |
| レイヤー | layer.preview.clip | 下層の有効な透明度を保って合成。白紙は対象外 | 合成は試し表示 |
| 選択 | selection.tool.lasso | 投げ縄を使う | パネル内のみ |
| 選択 | selection.tool.draw | 選択を残して描画に戻る | パネル内のみ |
| 選択 | selection.mode.replace | 新しく囲み直す | パネル内のみ |
| 選択 | selection.mode.add | 囲んだ部分を選択に加える | パネル内のみ |
| 選択 | selection.mode.subtract | 囲んだ部分を選択から除く | パネル内のみ |
| 選択 | selection.mode.intersect | 重なる部分だけを選ぶ | パネル内のみ |
| 選択 | selection.view.page | 縮小原稿に全体を表示する | パネル内のみ |
| 選択 | selection.view.detail | 選択の周囲も含めて拡大表示する | パネル内のみ |
| 選択 | selection.stage | 現在のモードで選択を仮更新する | パネル内のみ |
| 選択 | selection.undo | 選択を一つ戻す | パネル内のみ |
| 選択 | selection.redo | 戻した選択をやり直す | パネル内のみ |
| 選択 | selection.clear | 選択解除をプレビューする | パネル内のみ |
| 選択 | selection.cancel | 仮選択を破棄する | パネル内のみ |
| 選択 | selection.apply | 選択範囲を確定する | パネル内のみ |
| 選択 | selection.review | 指定した窓の選択と輪郭を読む | パネル内のみ |
| スプライト | sprite.enter | インクと別の文書を作成、または保持中の文書を再開 | 独立した下書き |
| スプライト | sprite.leave | 文書と履歴を保持してインク側に戻る | 独立した下書き |
| スプライト | sprite.tab | 描画、色表、寸法、コマ、確認の順。寸法欄を離れると未適用の候補を破棄 | 独立した下書き |
| スプライト | sprite.palette.select | 番号を選びスポイトを解除。0 は消去 | 独立した下書き |
| スプライト | sprite.grid | 拡大時の画素境界を切り替える | 独立した下書き |
| スプライト | sprite.magnify | 描画欄で打点周辺の画素を拡大。打点を移動すると表示が追従する | 独立した下書き |
| スプライト | sprite.protect | 透明を保護。空白への描画と消去を防ぐ | 独立した下書き |
| スプライト | sprite.picker | 次の接触で色番号を採る | 独立した下書き |
| スプライト | sprite.cursor | キーで打つ画素を指定 | 独立した下書き |
| スプライト | sprite.pick | 選択コマの一画素から色番号を取得 | 独立した下書き |
| スプライト | sprite.stroke | 1..4096 点を選択番号でつなぎ一筆に確定。文書内の整数座標対のみ。確認中と採色待ちには実行不可 | 独立した下書き |
| スプライト | sprite.palette.reorder | 各位置に入れる元の番号を6整数で指定。0を固定した全単射。全コマの見た目を維持 | 独立した下書き |
| スプライト | sprite.palette.remap | 元の番号ごとの移動先を6整数で指定。0を固定した全単射。全コマの見た目を維持 | 独立した下書き |
| スプライト | sprite.palette.color | 全コマ共通の一枠だけを変更。番号と透明枠は維持 | 独立した下書き |
| スプライト | sprite.size.draft | 寸法欄で変更後の幅と高さを指定 | 独立した下書き |
| スプライト | sprite.resize | 全コマを最近傍で一度だけ拡縮 | 独立した下書き |
| スプライト | sprite.frame.duplicate | 選択コマを直後に独立複製し選択。最大8コマ | 独立した下書き |
| スプライト | sprite.frame.select | 編集対象のコマを切り替える | 独立した下書き |
| スプライト | sprite.proof.shadows | 確認表示のみ。2は元色、1は濃影を薄影へ、0は両方を地色へ寄せる | 独立した下書き |
| スプライト | sprite.proof.tile | 同じコマを縦横に3回反復し、対辺で表示色の異なる位置の数を表示 | 独立した下書き |
| スプライト | sprite.proof.luminance | 同じ配置を線形輝度の無彩色で確認 | 独立した下書き |
| スプライト | sprite.proof.actual | 確認表示で画面1画素に文書1画素を対応させる | 独立した下書き |
| スプライト | sprite.undo | 直前の編集を取り消す | 独立した下書き |
| スプライト | sprite.redo | 取り消した編集をやり直す | 独立した下書き |
| 漫画 | manga.page | 紙面でコマや区切りを選択・ドラッグで編集 | 下書き |
| 漫画 | manga.undo | 下書きの変更を元に戻す | 下書き |
| 漫画 | manga.redo | 下書きの変更をやり直す | 下書き |
| 漫画 | manga.compare | 候補と変更前の下書きを切り替える | 下書き |
| 漫画 | manga.cancel | 候補を破棄 | 下書き |
| 漫画 | manga.commit | 候補を下書きに反映 | 下書き |
| 漫画 | manga.mode.edit | コマ割りを編集 | 下書き |
| 漫画 | manga.mode.reading | 読み順を確認 | 下書き |
| 漫画 | manga.mode.guides | 配置ガイドを表示 | 下書き |
| 漫画 | manga.mode.preview | 枠線だけをプレビュー | 下書き |
| 漫画 | manga.select.panel | 次のコマを選択 | 下書き |
| 漫画 | manga.select.division | 次の区切りを選択 | 下書き |
| 漫画 | manga.direction | 自動読順の左右を切り替える | 下書き |
| 漫画 | manga.split.rows | 選択コマを上下に分割 | 下書き |
| 漫画 | manga.split.columns | 選択コマを左右に分割 | 下書き |
| 漫画 | manga.position.decrease | 分割位置を 5% 分戻す | 下書き |
| 漫画 | manga.position.increase | 分割位置を 5% 分進める | 下書き |
| 漫画 | manga.gutter.decrease | コマ間を 0.5 mm 狭める | 下書き |
| 漫画 | manga.gutter.increase | コマ間を 0.5 mm 広げる | 下書き |
| 漫画 | manga.gutter.normal | コマ間を初期幅にする | 下書き |
| 漫画 | manga.gutter.wide | コマ間を初期幅の 3 倍にする | 下書き |
| 漫画 | manga.division.backward | 区切りを上または左へ移動 | 下書き |
| 漫画 | manga.division.forward | 区切りを下または右へ移動 | 下書き |
| 漫画 | manga.merge | 区切りの両側のコマを結合 | 下書き |
| 漫画 | manga.reading.start | 番号を隠して読み順の記録を始める | 下書き |
| 漫画 | manga.reading.visit | 紙面で指したコマの順を記録 | 下書き |
| 漫画 | manga.reading.reveal | 読み順の記録を終えて番号を表示 | 下書き |
| 漫画 | manga.guide.mark | 紙面で注目部分を囲む | 下書き |
| 漫画 | manga.guide.spread | 見開きの中央を確認 | 下書き |
| 漫画 | manga.guide.vertical | 縦読みの画面境界を確認 | 下書き |
| 漫画 | manga.guide.clear | 注目部分の枠を消す | 下書き |
| 漫画 | manga.guide.left | 注目部分を左へ移動 | 下書き |
| 漫画 | manga.guide.right | 注目部分を右へ移動 | 下書き |
| 時間軸 | timeline.setup | 作成前のコマ数と再生速度を設定する。 | 下書き |
| 時間軸 | timeline.opening | 現在の絵を始点として記録する。解除時は remember を false にして記録中の絵番号を照合する。 | 下書き |
| 時間軸 | timeline.create | 現在の作画層を終点に使い、両端を原画にする。始点の記録がない場合は両端で同じ絵を使う。 | 下書き |
| 時間軸 | timeline.select | コマを選択する。原稿の選択層は変わらない。 | 下書き |
| 時間軸 | timeline.key | 未定のコマに現在の絵を割り当てる。既存の中割りならその絵を原画にする。 | 下書き |
| 時間軸 | timeline.inbetween | 現在の作画層の絵を新しい中割りとして取り込む。保持中の差し替えは不可。 | 下書き |
| 時間軸 | timeline.protect | 既存の中割りを手修正済みとして固定する。 | 下書き |
| 時間軸 | timeline.reuse | 同じ表の絵を指定コマで再使用する。独立した中割りとして数える。 | 下書き |
| 時間軸 | timeline.blank | このコマで作画層を意図的に非表示にする。 | 下書き |
| 時間軸 | timeline.pending | 割り当てを外す。空白から作画に戻す前にも使う。 | 下書き |
| 時間軸 | timeline.hold | 保持元自身も含め、同じ絵を見せる範囲を指定し直す。短縮分は未定になる。 | 下書き |
| 時間軸 | timeline.retime | 区間の総尺を維持して絵の表示時間を再配分する。区間内の未定は保持となる。 | 下書き |
| 時間軸 | timeline.review | 選択コマの前後に表示する確認用のコマ数を変える。 | 下書き |
| 時間軸 | timeline.undo | この層の露出表の変更を1件取り消す。 | 下書き |
| 時間軸 | timeline.redo | 取り消した露出表の変更を1件やり直す。 | 下書き |
| パネル管理 | dock.describe | 仕様を照会 | 内部の制御命令 |
| パネル管理 | dock.inspect | 表示状態を取得 | 内部の制御命令 |
| パネル管理 | dock.open | 開く | 内部の制御命令 |
| パネル管理 | dock.close | 閉じる | 内部の制御命令 |
| パネル管理 | dock.select | タブを選ぶ | 内部の制御命令 |
| パネル管理 | dock.width | 幅を指定 | 内部の制御命令 |
| パネル管理 | dock.reset | 既定に戻す | 内部の制御命令 |
| パネル管理 | dock.restore | 表示状態を復元 | 内部の制御命令 |
| パネル管理 | dock.activate | 現在の部品を操作 | 内部の制御命令 |

## 単体の助手

同梱の slopigment_assistant.exe が公開する操作です。単体助手の作業領域と Studio で開いた原稿は別です。

| 操作 ID | 用途 | 種別 |
| --- | --- | --- |
| catalog.capabilities | この実行ファイルの操作一覧、上限、対応範囲を取得する。 | 読取 |
| catalog.search | 操作 ID、説明、入力名から検索し、分野とページで絞る。 | 読取 |
| catalog.describe | 引数、返値、制約、失敗時の対応と実行例を取得する。 | 読取 |
| catalog.example | 新しいプロセスで順に実行できる例を取得する。 | 読取 |
| catalog.guide | オフラインでの始め方を読む。 | 読取 |
| catalog.coverage | 入力と GUI の操作ごとに接続先、画面専用、未対応、予約を検索する。 | 読取 |
| document.create | 白紙と描画層 ID 1 を持つ単色文書を一つ作る。 | 操作 |
| document.state | 文書、版、全層、選択、筆、履歴、測定、提案を照会する。 | 読取 |
| document.render | 表示層を紙に合成し、指定範囲を墨のみなら gray16、カラーなら rgba16 で返す。途中の筆も含む。 | 読取 |
| document.export | 確定した表示層を PNG に統合し Base64 で返す。墨のみは 8 bit グレー、カラー原稿は用紙を除く透過 PNG。ファイル作成なし。 | 読取 |
| project.save | 確定原稿を SLPJ に保存して Base64 で返す。墨のみは v2、カラー層があれば v3。 | 操作 |
| project.open | 直近の保存版または Base64 の SLPJ を新しい文書 ID で開く。v1 は無損失で移せる原稿に限る。 | 操作 |
| layer.create | 透明な最上層を追加し選択する。 | 操作 |
| layer.select | 既存の描画層を ID で選択する。 | 操作 |
| layer.visible | 指定層を表示・非表示にする。選択は維持する。 | 操作 |
| layer.lock | 指定層をロックまたは解除する。選択は維持する。 | 操作 |
| layer.opacity | 指定層の不透明度を変える。0 の層には描けない。 | 操作 |
| history.undo | 直近の一筆または合成提案の採用を一件戻す。 | 操作 |
| history.redo | 取り消した一筆または合成提案の採用を一件復元する。 | 操作 |
| brush.set | ブラシと消しゴムで共有する半径と間隔を設定する。 | 操作 |
| brush.stabilization | 次の一筆から手ぶれ補正を設定する。ブラシと消しゴムの生入力に適用。 | 操作 |
| color.density | 黒インクの濃度を指定する。消しゴムは常に 100%。 | 操作 |
| color.pick | スポイトで合成画素を読み、1〜100% の濃度にする。 | 操作 |
| pen.samples | 生のペン筆圧またはマウスの一筆を順に渡す。ゼロ・欠測は補間を切る。 | 操作 |
| pen.ink | 補正済み 16 bit の描画点を渡す。手ぶれ補正は再適用しない。生入力と一筆の途中で混用できない。 | 操作 |
| pen.cancel | 捕捉を解除し、途中の全区間を着筆前に戻す。 | 操作 |
| pen.last | 最後に受理した生入力または補正済み入力の一回分を取り出す。 | 読取 |
| pressure.control | 別紙の筆圧測定を開始・再測定・既定値選択・固定・適用・取消する。 | 操作 |
| pressure.line | 筆圧調整の別紙に一筆を測定する。判定は status で返す。 | 操作 |
| pressure.preview | 試し書き用 256×128 の補正前後の α16 を行優先で読む。 | 読取 |
| workspace.state | メモリ上のパネル、可視部品、道具、フォーカスと表示値を調べる。 | 読取 |
| workspace.render | ドット UI の部品と白い作業面を指定範囲で読む。原稿は含まない。 | 読取 |
| workspace.control | 道具選択、太さ・濃度の巡回、左右配置、パネル、履歴、表示リセットを実行する。 | 操作 |
| workspace.key | 論理キーを押す。一時道具は down を偽にして元へ戻す。 | 操作 |
| workspace.resize | メモリ上の作業領域の寸法と DPI を変える。 | 操作 |
| view.pan | 表示原点を相対移動する。文書座標は不変。 | 操作 |
| view.wheel | 表示倍率をホイールで 25% 刻み、25〜400% の範囲で変える。 | 操作 |
| view.render | 移動・倍率を適用した表示の左上を gray16 または rgba16 で確認する。 | 読取 |
| proposal.prepare | 選択層の矩形に対してオフラインの合成編集を準備する。 | 操作 |
| proposal.dispatch | 同意後に指定層の範囲だけを α16 としてメモリに複製する。外部送信なし。 | 操作 |
| proposal.receive | 合成結果として元の対象 ID と有限の描点列を渡す。自動採用なし。 | 操作 |
| proposal.compare | 原画と合成提案の画素を並べて返す。旧版の採用は不可。 | 操作 |
| proposal.accept | 比較した合成提案を明示的に最上層へ採用する。 | 操作 |
| proposal.reject | 受領した合成提案を破棄する。 | 操作 |
| proposal.cancel | 進行中の合成依頼を中止する。 | 操作 |

## GUI と単体助手の対応

接続区分は助手から呼び出せる範囲です。画面の完成率を示す数値ではありません。キーや同一操作の別入口も含みます。

| 入口 | 内容 | 単体助手 | 対応する操作・制約 |
| --- | --- | --- | --- |
| desktop.Control.Canvas | 紙にフォーカス | 接続 | workspace.control  |
| desktop.Control.Brush | ブラシを選択 | 接続 | workspace.control  |
| desktop.Control.Eraser | 消しゴムを選択 | 接続 | workspace.control  |
| desktop.Control.Hand | 手のひらを選択 | 接続 | workspace.control  |
| desktop.Control.Picker | スポイトを選択 | 接続 | workspace.control  |
| desktop.Control.Size | 太さを巡回 | 接続 | workspace.control  |
| desktop.Control.Undo | 戻す | 接続 | workspace.control  |
| desktop.Control.Redo | やり直す | 接続 | workspace.control  |
| desktop.Control.Panels | 作業パネルの開閉 | 接続 | workspace.control  |
| desktop.Control.Color | 単色濃度を巡回 | 接続 | workspace.control  |
| desktop.Control.Navigator | 表示を原点・等倍に戻す | 接続 | workspace.control  |
| desktop.Control.Layers | 対象層メニュー | 部分接続 | layer.select 層の操作のみ。ポップアップは開かない。 |
| desktop.Control.LeftHand | 左右を入れ替える | 接続 | workspace.control  |
| desktop.Control.Assistant | 助手パネルの開閉 | 部分接続 | workspace.control 配置のみ。外部依頼の自動作成なし。 |
| desktop.Control.Prompt | 依頼設定 | 未対応 |  外部の設定画面なし。 |
| desktop.Control.Scope | 送信内容の確認 | 未対応 |  外部送信の下書きなし。 |
| desktop.Control.Send | 外部送信 | 未対応 |  通信・外部プロセスは対象外。 |
| desktop.Control.Progress | 進捗表示 | 未対応 |  外部ジョブの進捗なし。 |
| desktop.Control.Cancel | 依頼を中止 | 部分接続 | proposal.cancel 合成依頼のみ。外部ジョブは扱わない。 |
| desktop.Control.Recover | 状態照合 | 未対応 |  切断した外部ジョブなし。 |
| desktop.Control.Results | 講評を読む | 未対応 |  外部の回答なし。 |
| desktop.Control.Compare | 原画と提案を比較 | 部分接続 | proposal.compare 合成提案の画素比較のみ。表示切替なし。 |
| desktop.Control.Reject | 提案を却下 | 部分接続 | proposal.reject 合成提案のみ。 |
| desktop.Control.Accept | 提案を別層に採用 | 部分接続 | proposal.accept 合成提案のみ。 |
| desktop.Key.Next | 次のフォーカス | 接続 | workspace.key  |
| desktop.Key.Previous | 前のフォーカス | 接続 | workspace.key  |
| desktop.Key.Activate | フォーカス先の実行 | 部分接続 | workspace.key 直接実行に対応した部品のみ。 |
| desktop.Key.Escape | 一時道具を解除して紙へ | 接続 | workspace.key  |
| desktop.Key.Panels | パネル表示 | 接続 | workspace.key  |
| desktop.Key.Brush | ブラシ | 接続 | workspace.key  |
| desktop.Key.Eraser | 消しゴム | 接続 | workspace.key  |
| desktop.Key.Hand | 一時手のひら | 接続 | workspace.key  |
| desktop.Key.Picker | 一時スポイト | 接続 | workspace.key  |
| desktop.Key.TemporaryEraser | 一時消しゴム | 接続 | workspace.key  |
| desktop.Key.Undo | 取消 | 接続 | workspace.key  |
| desktop.Key.Redo | 再実行 | 接続 | workspace.key  |
| desktop.Key.Compare | 比較キー | 未対応 |  画面キーは未接続。 |
| desktop.Key.Reject | 却下キー | 未対応 |  画面キーは未接続。 |
| desktop.Key.Recover | 照合キー | 未対応 |  画面キーは未接続。 |
| preview.fileMenu | ファイルメニュー | 画面専用 |  ファイル選択・終了確認は GUI 内。 |
| preview.editMenu | 編集メニュー | 画面専用 |  メニューを開く操作は GUI 内。履歴は history.undo と history.redo。 |
| preview.layerMenu | レイヤーメニュー | 画面専用 |  メニューを開く操作は GUI 内。行は layer.select で指定。 |
| preview.viewMenu | 表示メニュー | 画面専用 |  メニューを開く操作は GUI 内。 |
| preview.aiMenu | AI メニュー | 画面専用 |  相談・編集依頼への画面内の移動。 |
| preview.helpMenu | 操作ガイドを表示 | 画面専用 |  画面の案内専用。助手の手順は catalog.guide。 |
| preview.previous | 前ページ | 画面専用 |  表示中の一覧・確認内容の移動。 |
| preview.next | 次ページ | 画面専用 |  表示中の一覧・確認内容の移動。 |
| preview.back | 戻る・読み込み中止 | 画面専用 |  表示中の画面を閉じるか開いている処理を中止。 |
| preview.settings | 依頼設定・候補再読込 | 未対応 |  助手に接続設定や候補取得はない。 |
| preview.effort | 推論強度を選択 | 未対応 |  外部モデルの強度選択なし。 |
| preview.applySettings | 旧設定の適用 | 予約 |  旧 ID を予約。現行のボタンなし。 |
| preview.field | 依頼文の編集欄 | 未対応 |  助手で自由文の依頼を作成しない。 |
| preview.line | 修正線を依頼 | 未対応 |  修正線の依頼なし。 |
| preview.applyText | 送信内容の確認へ | 未対応 |  外部依頼の確認なし。 |
| preview.discard | 保存せず閉じる | 画面専用 |  未保存の終了確認は GUI 内。 |
| preview.saveClose | SLPJ 保存して閉じる | 画面専用 |  終了時の保存確認は GUI 内。 |
| preview.replace | SLPJ・PNG 置換を確認 | 画面専用 |  既存ファイルの置換は GUI 内。 |
| preview.size2 | 太さ 2 px | 接続 | brush.set  |
| preview.size4 | 太さ 4 px | 接続 | brush.set  |
| preview.size8 | 太さ 8 px | 接続 | brush.set  |
| preview.size12 | 太さ 12 px | 接続 | brush.set  |
| preview.size20 | 太さ 20 px | 接続 | brush.set  |
| preview.size36 | 太さ 36 px | 接続 | brush.set  |
| preview.undo | 戻す・Ctrl+Z | 接続 | history.undo  |
| preview.redo | やり直す・Ctrl+Y・Ctrl+Shift+Z | 接続 | history.redo  |
| preview.save | SLPJ 保存・Ctrl+S | 部分接続 | project.save 助手は原稿のメモリ保存と Base64 返却。既存ファイルの置換なし。 |
| preview.saveAs | SLPJ 別名保存 | 部分接続 | project.save 助手は原稿バイト列の返却のみ。ファイル名・保存先の指定なし。 |
| preview.png | PNG 書き出し | 部分接続 | document.export 助手はメモリ内で PNG を返す。墨のみは 8 bit。ファイル選択は対象外。 |
| preview.layerNew | 新規層・Ctrl+Shift+N | 接続 | layer.create  |
| preview.layerSelect | 層選択 | 接続 | layer.select  |
| preview.visibility | 表示と非表示 | 接続 | layer.visible  |
| preview.lock | ロックと解除 | 接続 | layer.lock  |
| preview.opacity25 | 不透明度 25% | 接続 | layer.opacity  |
| preview.opacity50 | 不透明度 50% | 接続 | layer.opacity  |
| preview.opacity75 | 不透明度 75% | 接続 | layer.opacity  |
| preview.opacity100 | 不透明度 100% | 接続 | layer.opacity  |
| preview.trialStart | 試し書き開始・P | 接続 | pressure.control  |
| preview.trialMeasure | 弱・中・強の試し書き | 接続 | pressure.line  |
| preview.trialSheets | 補正前後の試し書き表示 | 部分接続 | pressure.preview TrialSession の測定格子のみ。実画面の表示は未検証。 |
| preview.trialReset | 測り直し・R | 接続 | pressure.control  |
| preview.trialDefault | 既定値・D | 接続 | pressure.control  |
| preview.trialAccept | 適用・Enter | 接続 | pressure.control  |
| preview.trialCancel | 試し書き取消・Esc | 接続 | pressure.control  |
| preview.toolBrush | ブラシ・B | 接続 | workspace.key  |
| preview.toolEraser | 消しゴム・E | 接続 | workspace.key  |
| preview.temporaryHand | 一時手のひら・Space | 接続 | workspace.key  |
| preview.panels | 退避・Tab | 接続 | workspace.key  |
| preview.pixelPanels | ドット UI・F6 | 画面専用 |  描画モードの切替なし。 |
| preview.pan | 手のひらドラッグ | 部分接続 | view.pan 表示原点の移動のみ。画面座標変換・端の制約は異なる。 |
| preview.wheel | ホイール拡縮 | 部分接続 | view.wheel 助手は 25% 刻み。Studio のポインター中心の倍率・層リスト送りとは異なる。 |
| preview.picker | 紙から濃度を採取 | 接続 | color.pick  |
| preview.pen | 筆圧付きの描画 | 部分接続 | pen.samples 合成入力のみ。Windows での実測なし。 |
| preview.history | 結合されたペン履歴 | 部分接続 | pen.samples 古い順の配列に限る。OS 履歴の取り込みなし。 |
| preview.mouse | 主ボタンで固定濃度の描画 | 部分接続 | pen.samples 合成入力のみ。互換マウスの自動判別なし。 |
| preview.cancel | 作業中の一筆の取消・Esc | 接続 | pen.cancel  |
| preview.capture | 捕捉・フォーカス喪失 | 部分接続 | pen.cancel 描画の取消のみ。OS の監視や試し書き中断なし。 |
| preview.focusLost | フォーカス喪失 | 部分接続 | pen.cancel 描画の取消のみ。一時道具・変換中の文字や画面の復帰なし。 |
| preview.resize | 画面寸法・DPI 変更 | 部分接続 | workspace.resize Workspace 内の配置のみ。OS ウィンドウなし。 |
| preview.text | 依頼文に確定文字を入力 | 画面専用 |  画面のエディター内のみ。 |
| preview.preedit | 変換中の文字を表示 | 画面専用 |  未確定文字は GUI 内に保持。 |
| preview.commit | 文字変換を確定 | 画面専用 |  画面のエディター内のみ。 |
| preview.endComposition | 文字変換を取り消す | 画面専用 |  画面のエディター内のみ。 |
| preview.areaDrag | 依頼範囲のドラッグ | 画面専用 |  画面上の範囲選択のみ。助手の合成提案は文書の矩形を直接指定。 |
| preview.fullLayer | 送信範囲を選択層全体に変更 | 未対応 |  外部依頼は対象外。 |
| preview.center | 中央だけに変更 | 未対応 |  外部依頼は対象外。 |
| preview.topic1 | 構図・バランス | 予約 |  旧 ID を予約。現在は自由文。 |
| preview.topic2 | 線の流れ | 予約 |  旧 ID を予約。現在は自由文。 |
| preview.topic3 | 明暗 | 予約 |  旧 ID を予約。現在は自由文。 |
| preview.model | モデルの選択 | 未対応 |  モデル列挙なし。 |
| preview.draft | 依頼の下書き | 未対応 |  外部依頼は対象外。 |
| preview.confirm | 送信の最終確認 | 未対応 |  外部依頼は対象外。 |
| preview.poll | 外部応答を受領 | 未対応 |  外部依頼は対象外。 |
| preview.openFile | 原稿を開く・PNG・PSD を閲覧 | 部分接続 | project.open 助手はSLPJ の直近の保存版または Base64 のみ。 |
| preview.importFile | PNG・PSD を原稿として開く | 未対応 |  助手からの PNG・PSD 読込は未対応。 |
| preview.switchDocument | 原稿切替を確認 | 画面専用 |  切替確認の画面操作は GUI 内。 |
| preview.saveCopy | 別名で保存 | 未対応 |  ファイルへの保存は未接続。 |
| preview.export | PSD 書き出し画面 | 未対応 |  PSD 書き出しは未接続。 |
| preview.writePsd | PSD 書き出しを確定 | 未対応 |  PSD の保存先を指定できない。 |
| preview.reloadModels | モデルを再取得 | 未対応 |  外部モデル一覧を取得しない。 |
| preview.applyInk | 選択層の加筆を画像に反映 | 未対応 |  外部画像への加筆は未接続。 |
| preview.shareMenu | ローカル共有の管理画面 | 画面専用 |  Studio のファイルメニューから開く。 |
| preview.shareStart | この原稿の共有を許可 | 画面専用 |  本人が範囲と権限を読んで GUI で許可する。 |
| preview.shareCopy | 接続 ID のコピー | 画面専用 |  本人が GUI で明示的にコピーする。 |
| preview.shareStop | 切断して提案を破棄 | 画面専用 |  GUI で共有の許可を解除する。 |
| preview.shareReview | ローカル提案を原稿と比較 | 画面専用 |  Studio で原稿と合成結果を並べて確認する。 |
| preview.shareReject | ローカル提案を却下 | 画面専用 |  GUI で本人が却下する。送信側の取り下げとは別。 |
| preview.shareAccept | ローカル提案を新しい層に採用 | 画面専用 |  GUI での比較と本人の明示採用が必要。 |
| preview.mcpMenu | Codex MCP の接続・状態確認 | 画面専用 |  Studio のファイルメニューから本人が開く。 |
| preview.mcpView | 閲覧のみ許可して接続 | 画面専用 |  本人が GUI でこの原稿の閲覧を許可する。外部送信は依頼ごとに別途確認。 |
| preview.mcpPropose | 閲覧と提案を許可して接続 | 画面専用 |  本人が GUI で画像提案と取り下げも許可する。採用には比較と本人の操作が必要。 |
| preview.close | 終了と保存確認 | 画面専用 |  GUI 終了ダイアログなし。 |
| aiworkspace.Command.Text | 自由文を編集 | 未対応 |  助手には相談・依頼文の入力欄がない。 |
| aiworkspace.Command.Consult | 自由相談 | 未対応 |  回答を依頼する経路なし。 |
| aiworkspace.Command.Correct | 修正線 | 未対応 |  修正線を依頼する経路なし。 |
| aiworkspace.Command.TextOnly | 文章のみ | 未対応 |  相談の添付設定なし。 |
| aiworkspace.Command.Layer | 選択層全体を添付 | 未対応 |  外部添付なし。 |
| aiworkspace.Command.Center | 中央だけを添付 | 未対応 |  外部添付なし。 |
| aiworkspace.Command.Model | モデルを切り替える | 未対応 |  外部モデルの取得・指定なし。 |
| aiworkspace.Command.Effort | 推論強度を切り替える | 未対応 |  モデルの強度指定なし。 |
| aiworkspace.Command.Check | 内容・宛先・利用枠を確認 | 未対応 |  外部送信の準備なし。 |
| aiworkspace.Command.Back | 下書きに戻る | 画面専用 |  確認・結果画面から戻る操作。 |
| aiworkspace.Command.Send | 最終ページで同意して送信 | 未対応 |  助手から外部送信できない。合成提案の同意とは別。 |
| aiworkspace.Command.Close | AI パネルを閉じる | 画面専用 |  画面を閉じる操作。進行中の依頼は維持。 |
| aiworkspace.Command.Stop | 依頼を中止 | 部分接続 | proposal.cancel 助手は合成依頼の中止のみ。外部処理の停止なし。 |
| aiworkspace.Command.Earlier | 確認・結果の前ページ | 画面専用 |  パネル内のページ移動。 |
| aiworkspace.Command.Later | 確認・結果の次ページ | 画面専用 |  パネル内のページ移動。 |
| aiworkspace.Command.Compare | 提案と原画を切り替える | 部分接続 | proposal.compare 合成提案の画素比較のみ。画面の切替なし。 |
| aiworkspace.Command.Reject | 結果を却下 | 部分接続 | proposal.reject 合成提案のみ。回答の破棄は対象外。 |
| aiworkspace.Command.Accept | 比較後に別層に採用 | 部分接続 | proposal.accept 合成提案のみ。画面の依頼を採用する権限はない。 |
| aiworkspace.Command.Comment | 講評を開閉 | 画面専用 |  結果画面の表示のみ。 |
| aiworkspace.Command.Points | 指摘点 | 未対応 |  指摘点を依頼する経路なし。 |
| aiworkspace.Command.Edit | 選択層への編集依頼 | 未対応 |  外部への加筆依頼なし。合成描点の受領とは別。 |
| aiworkspace.Command.SelectArea | 添付範囲を指定 | 未対応 |  外部添付の矩形を選択する経路なし。 |
| aiworkspace.Command.CancelArea | 添付・配置範囲の指定を中止 | 画面専用 |  範囲指定画面を閉じる操作。 |
| aiworkspace.Command.Generate | 画像生成（模擬） | 未対応 |  助手から画面の模擬処理は開始できない。 |
| aiworkspace.Command.DocumentArea | 文書全体に配置 | 未対応 |  生成画像の配置先を文書全体にする操作なし。 |
| aiworkspace.Command.PlacementArea | 生成画像の配置範囲を指定 | 未対応 |  端末内の配置矩形を選ぶ操作なし。 |
| aiworkspace.Command.Transparent | 透過背景を依頼 | 未対応 |  生成時の透過指定なし。 |
| aiworkspace.Command.ImageStop | 画像生成を中止 | 未対応 |  画面の模擬処理を止める権限なし。 |
| aiworkspace.Command.ImageOriginal | 配置前を表示 | 画面専用 |  画像生成プレビュー内の表示切替。 |
| aiworkspace.Command.ImageComposite | 配置後を表示 | 画面専用 |  画像生成プレビュー内の表示切替。 |
| aiworkspace.Command.ImageReject | 生成画像を却下 | 未対応 |  画面に届いた画像の破棄は対象外。 |
| aiworkspace.Command.ImageAccept | 生成画像を新規レイヤーに追加 | 未対応 |  画面の生成画像を採用する権限なし。 |
| aiworkspace.Command.Paint | ブラシ加筆を選ぶ | 画面専用 |  提案を許可した Studio の F8 で本人が選択。送信同意は別途必要。 |
| aiworkspace.Command.Retouch | 範囲修正を選ぶ | 画面専用 |  F8 の作画用。本人が修正する矩形を指定する。 |
| aiworkspace.Command.Background | 背景を選ぶ | 画面専用 |  F8 で既存層の下に置く提案を選択。採用には比較と本人の操作が必要。 |
| aiworkspace.Command.Canvas | 全体作画を選ぶ | 画面専用 |  F8 で白紙を含む原稿全体への作画を選択。自動送信なし。 |
| aiworkspace.Command.Document | 作画範囲を原稿全体にする | 画面専用 |  本人が矩形指定を解除する。原稿画像の添付は別指定。 |
| aiworkspace.Command.Composite | 作画用に可視層の合成を添付・解除 | 画面専用 |  F8 で本人が選んだ範囲だけを合成し、送信前に確認する。 |
| aiworkspace.Command.Attach | 参考画像を追加 | 画面専用 |  本人がファイル選択で PNG・JPEG を選ぶ。助手にファイルアクセス権はない。 |
| aiworkspace.Command.Remove1 | 参考画像 1 を外す | 画面専用 |  この下書きから先頭の画像を外す画面操作。 |
| aiworkspace.Command.Remove2 | 参考画像 2 を外す | 画面専用 |  この下書きから 2 枚目の画像を外す画面操作。 |
| aiworkspace.Command.Remove3 | 参考画像 3 を外す | 画面専用 |  この下書きから 3 枚目の画像を外す画面操作。 |
| workbench.Local.FoldBrush | ブラシ欄を開閉 | 画面専用 |  Studio の欄ごとの開閉。 |
| workbench.Local.FoldInspector | 設定欄を開閉 | 画面専用 |  Studio の欄ごとの開閉。 |
| workbench.Local.FoldNavigator | ナビゲーターを開閉 | 画面専用 |  Studio の欄ごとの開閉。 |
| workbench.Local.Fit | 原稿全体を中央に表示 | 画面専用 |  画面の表示領域に合わせる操作。 |
| workbench.Local.Actual | 等倍表示 | 部分接続 | workspace.control 助手は等倍・原点へ戻す。画面中央への配置なし。 |
| workbench.Local.ZoomOut | 縮小 | 部分接続 | view.wheel 助手は 25% 減。Studio の倍率・中心位置とは異なる。 |
| workbench.Local.ZoomIn | 拡大 | 部分接続 | view.wheel 助手は 25% 増。Studio の倍率・中心位置とは異なる。 |
| workbench.Local.Pressure | 筆圧反映の切替 | 未対応 |  筆圧補正の測定と一時的な筆圧切替は別。 |
| workbench.Local.SwapTone | 直前の濃度に戻す | 未対応 |  助手に濃度履歴の交換操作なし。 |
| workbench.Local.DocumentInfo | 原稿情報を確認 | 部分接続 | document.state 寸法・層・履歴件数のみ。履歴の予約バイト数は返さない。 |
| workbench.Local.Opacity | 選択層の不透明度を指定 | 接続 | layer.opacity  |
| workbench.Local.PageUp | 層一覧の上のページ | 画面専用 |  画面内の行送り。助手は全層を列挙。 |
| workbench.Local.PageDown | 層一覧の下のページ | 画面専用 |  画面内の行送り。助手は全層を列挙。 |
| workbench.Local.Tone | 濃度見本を選択 | 接続 | color.density  |
| workbench.Local.Eye | 指定行の表示を変更 | 接続 | layer.visible  |
| workbench.Local.Lock | 指定行の保護を変更 | 接続 | layer.lock  |
| studio.size | 太さスライダーの確定値を半径で指定 | 接続 | brush.set  |
| studio.density | 濃度スライダーの確定値を百分率で指定 | 接続 | color.density  |
| studio.stabilization | 手ぶれ補正スライダーの確定値を百分率で指定 | 接続 | brush.stabilization  |
| studio.navigator | ナビゲーター内を移動 | 部分接続 | view.pan 表示原点を相対指定。縮小図のクリック・ドラッグ変換なし。 |
| ux.Part.Desktop | デスクトップ部品を識別 | 画面専用 |  表示部品の種別。個々の操作は desktop.Control を参照。 |
| ux.Part.Create | 透明層を追加 | 接続 | layer.create  |
| ux.Part.Select | 行の層を選択 | 接続 | layer.select  |
| ux.Part.Eye | 行の目で表示を変更 | 接続 | layer.visible  |
| ux.Part.Lock | 行の鍵で保護を変更 | 接続 | layer.lock  |
| ux.Part.Less | 不透明度を下げる | 部分接続 | layer.opacity 助手は絶対値。5 ポイント刻みの相対操作なし。 |
| ux.Part.Opacity | 不透明度の確定値を指定 | 接続 | layer.opacity  |
| ux.Part.More | 不透明度を上げる | 部分接続 | layer.opacity 助手は絶対値。5 ポイント刻みの相対操作なし。 |
| ux.Part.PageUp | 前の層一覧へ | 画面専用 |  画面の行送りのみ。 |
| ux.Part.PageDown | 次の層一覧へ | 画面専用 |  画面の行送りのみ。 |
| ux.Part.Details | 層の設定を開く | 画面専用 |  小画面の表示切替。 |
| ux.Part.Back | 層設定から戻る | 画面専用 |  小画面の表示切替。 |
| surface.Event.Down | 部品を押す | 画面専用 |  画面内の捕捉開始。文書座標の着筆とは別。 |
| surface.Event.Up | 部品から離す | 画面専用 |  同じ部品と所有者での確定は画面内。 |
| surface.Event.Move | 画面上を移動 | 画面専用 |  画面内のホバー・ドラッグ。 |
| surface.Event.Cancel | 部品の押下を取り消す | 画面専用 |  画面の捕捉のみ。筆跡の取消は pen.cancel。 |
| surface.Event.Next | 次の有効部品へ | 画面専用 |  画面内の巡回。論理キーの順序とは異なる。 |
| surface.Event.Previous | 前の有効部品へ | 画面専用 |  画面内の巡回。論理キーの順序とは異なる。 |
| surface.Event.Activate | フォーカス先を実行 | 画面専用 |  現在の画面内だけで決定。 |
| surface.Event.Escape | 表示を閉じる・元の位置に戻る | 画面専用 |  画面内の取消とフォーカス復帰。 |
| surface.Input.kind | 画面のイベント種別 | 画面専用 |  surface.Event の画面内配送。 |
| surface.Input.x | 画面 X 座標 | 画面専用 |  表示 px の当たり判定。 |
| surface.Input.y | 画面 Y 座標 | 画面専用 |  表示 px の当たり判定。 |
| surface.Input.pointer | 画面の捕捉元 ID | 画面専用 |  部品を押したポインターの識別。 |
| gui.Key.Other | 未割当キー | 未対応 |  割り当てた論理キーのみを受理。 |
| gui.Key.Tab | パネル退避・項目移動 | 部分接続 | workspace.key パネル開閉のみ。確認画面の移動なし。 |
| gui.Key.Enter | 決定・改行・Ctrl+Enter で確認 | 部分接続 | workspace.key 対応部品の実行のみ。確認画面への移動・同意なし。 |
| gui.Key.Escape | 取消・モーダルを閉じる | 部分接続 | pen.cancel 一筆の取消のみ。画面の復帰なし。 |
| gui.Key.Space | 一時手のひら・決定 | 部分接続 | workspace.key 一時道具の押下と解放のみ。 |
| gui.Key.Back | 前の文字を消す | 画面専用 |  依頼文の編集のみ。 |
| gui.Key.Delete | 次の文字を消す | 画面専用 |  依頼文の編集のみ。 |
| gui.Key.Left | 左移動・値を減らす | 画面専用 |  画面・編集欄の状況に依存。 |
| gui.Key.Right | 右移動・値を増やす | 画面専用 |  画面・編集欄の状況に依存。 |
| gui.Key.Up | 上移動・値を減らす | 画面専用 |  画面・編集欄の状況に依存。 |
| gui.Key.Down | 下移動・値を増やす | 画面専用 |  画面・編集欄の状況に依存。 |
| gui.Key.Home | 先頭・最小値・中央へ | 画面専用 |  画面・編集欄の状況に依存。 |
| gui.Key.End | 末尾・最大値・中央へ | 画面専用 |  画面・編集欄の状況に依存。 |
| gui.Key.PageUp | 前のページへ | 画面専用 |  表示中の一覧・本文の移動。 |
| gui.Key.PageDown | 次のページへ | 画面専用 |  表示中の一覧・本文の移動。 |
| gui.Key.F6 | 項目移動・逆順は Shift | 画面専用 |  Studio のフォーカス順。単体画面ではドット表示切替。 |
| gui.Key.F8 | 自由入力・画像生成・処理状況・結果 | 未対応 |  外部依頼の画面なし。 |
| gui.Key.F10 | メニューに移動 | 画面専用 |  画面のメニューバー内のみ。 |
| gui.Key.A | Ctrl+A で全選択 | 画面専用 |  依頼文の編集のみ。 |
| gui.Key.B | B でブラシ | 接続 | workspace.key  |
| gui.Key.C | Ctrl+C でコピー | 画面専用 |  画面のクリップボード操作。 |
| gui.Key.D | D で試し書きを既定値に戻す | 接続 | pressure.control  |
| gui.Key.E | E で消しゴム | 接続 | workspace.key  |
| gui.Key.N | Ctrl+Shift+N で新規層 | 接続 | layer.create  |
| gui.Key.P | P で試し書き | 接続 | pressure.control  |
| gui.Key.R | R で再測定 | 接続 | pressure.control  |
| gui.Key.S | Ctrl+S で SLPJ 保存 | 部分接続 | project.save 助手は SLPJ のメモリ保存。キーや保存先は指定できない。 |
| gui.Key.V | Ctrl+V で貼り付け | 画面専用 |  画面のクリップボード操作。 |
| gui.Key.X | 濃度交換・Ctrl+X で切り取り | 未対応 |  助手には濃度履歴もクリップボードもない。 |
| gui.Key.Y | Ctrl+Y で再実行 | 接続 | history.redo  |
| gui.Key.Z | Ctrl+Z で取消。Ctrl+Shift+Z は preview.redo | 接続 | history.undo  |
| gui.Key.O | Ctrl+O で開く | 部分接続 | project.open 助手はSLPJ のメモリ読込。キーやファイルは指定できない。 |
| gui.Keys.key | 画面に渡すキー | 部分接続 | workspace.key 助手は列挙された論理キーのみ。 |
| gui.Keys.ctrl | Ctrl 修飾 | 画面専用 |  画面のショートカット内で解釈。 |
| gui.Keys.shift | Shift 修飾 | 画面専用 |  画面の逆順・範囲選択・ショートカット。 |
| gui.Keys.repeat | キーの反復判定 | 画面専用 |  画面の連続実行抑止。 |
| gui.Keys.down | 押下・解放 | 部分接続 | workspace.key 解放は一時手のひら・一時スポイト・一時消しゴムだけ。 |

## 内部処理と要件

接続区分は助手から呼び出せる範囲です。画面の完成率を示す数値ではありません。キーや同一操作の別入口も含みます。

| 入口 | 内容 | 単体助手 | 対応する操作・制約 |
| --- | --- | --- | --- |
| desktop.Action.Ignored | 無効の応答 | 未接続 |  状態値。操作 ID なし。 |
| desktop.Action.Handled | 内部処理済みの応答 | 未接続 |  状態値。操作 ID なし。 |
| desktop.Action.AdjustSize | 太さ変更要求 | 接続 | workspace.control  |
| desktop.Action.Undo | 取消要求 | 接続 | workspace.control  |
| desktop.Action.Redo | 再実行要求 | 接続 | workspace.control  |
| desktop.Action.ChooseColor | 濃度選択要求 | 接続 | workspace.control  |
| desktop.Action.Navigate | ナビゲーション要求 | 接続 | workspace.control  |
| desktop.Action.ChooseLayer | 層選択要求 | 未接続 |  メニューへの要求を発行しない。 |
| desktop.Action.ReviewResults | 結果表示要求 | 未接続 |  外部依頼の画面なし。 |
| desktop.Action.Send | 助手の Send 要求 | 未接続 |  画面経由の依頼は未接続。 |
| desktop.Action.Cancel | 助手の Cancel 要求 | 未接続 |  画面経由の依頼は未接続。 |
| desktop.Action.Recover | 助手の Recover 要求 | 未接続 |  画面経由の依頼は未接続。 |
| desktop.Action.Compare | 助手の Compare 要求 | 未接続 |  画面経由の依頼は未接続。 |
| desktop.Action.Reject | 助手の Reject 要求 | 未接続 |  画面経由の依頼は未接続。 |
| desktop.Action.Accept | 助手の Accept 要求 | 未接続 |  画面経由の依頼は未接続。 |
| preview.pen.pointerId | ペン ID | 部分接続 | pen.samples 合成番号のみ。 |
| preview.pen.ptPixelLocation | 画面位置 | 部分接続 | pen.samples 文書座標だけを受理。 |
| preview.pen.sourceDevice | 入力機器ハンドル | 未対応 |  実機ハンドルは受理しない。 |
| preview.pen.pointerFlags | 接触・取消フラグ | 部分接続 | pen.samples 論理値と操作種別だけを受理。 |
| preview.pen.historyCount | 結合履歴の個数 | 未対応 |  履歴配列長から算出。ネイティブ情報なし。 |
| preview.pen.penMask | 筆圧の報告有無 | 部分接続 | pen.samples 値の省略・null に限定。 |
| preview.pen.pressure | 生筆圧 | 部分接続 | pen.samples 合成 0〜1024 のみ。 |
| input.PointerInput.source | 入力元 | 部分接続 | pen.samples ペンとマウスのみ。 |
| input.PointerInput.pointer | ポインター番号 | 接続 | pen.samples  |
| input.PointerInput.action | 通知種別 | 接続 | pen.samples  |
| input.PointerInput.x | 文書 X 座標 | 接続 | pen.samples  |
| input.PointerInput.y | 文書 Y 座標 | 接続 | pen.samples  |
| input.PointerInput.in_range | 検出範囲内 | 接続 | pen.samples  |
| input.PointerInput.contact | 先端接触または主ボタン | 接続 | pen.samples  |
| input.PointerInput.pressure | 補正前筆圧と欠測 | 接続 | pen.samples  |
| input.PointerInput.pressure_expected | 筆圧軸の有無 | 接続 | pen.samples  |
| input.PointerInput.stamp | 取得時の識別番号 | 接続 | pen.samples  |
| input.PacketStamp.connection | 接続番号 | 接続 | pen.samples  |
| input.PacketStamp.contact | 接地番号 | 接続 | pen.samples  |
| input.PacketStamp.sequence | 取得連番 | 接続 | pen.samples  |
| contract.InkEvent.event | 補正済みイベント | 接続 | pen.ink  |
| contract.InkEvent.pointer | ポインター番号 | 接続 | pen.ink  |
| contract.InkEvent.sample | 描画点 | 接続 | pen.ink  |
| slopigment.Sample.x | 文書 X 座標 | 接続 | pen.ink  |
| slopigment.Sample.y | 文書 Y 座標 | 接続 | pen.ink  |
| slopigment.Sample.pressure | 補正後の筆圧 | 接続 | pen.ink  |
| slopigment.Sample.contact | 接触 | 接続 | pen.ink  |
| input.Source.Pen | 合成ペン | 接続 | pen.samples  |
| input.Source.Mouse | 合成マウス | 接続 | pen.samples  |
| input.Source.PromotedMouse | ペン由来の互換マウス | 未接続 |  未対応として拒否。 |
| input.Source.Touch | タッチ | 未接続 |  未対応として拒否。 |
| input.Action.Down | 接地 | 接続 | pen.samples  |
| input.Action.Update | 更新 | 接続 | pen.samples  |
| input.Action.Up | 離筆 | 接続 | pen.samples  |
| input.Action.Cancel | 取消 | 接続 | pen.samples  |
| input.Action.Disconnect | 所有接続の切断 | 部分接続 | pen.samples アクティブな所有者の切断に限定。 |
| contract.Event.Begin | 着筆 | 接続 | pen.ink  |
| contract.Event.Move | 移動 | 接続 | pen.ink  |
| contract.Event.End | 離筆 | 接続 | pen.ink  |
| contract.Event.Cancel | 取消 | 接続 | pen.ink  |
| slopigment.Brush.radius | 半径 | 接続 | brush.set  |
| slopigment.Brush.spacing | 間隔 | 接続 | brush.set  |
| slopigment.Brush.eraser | 消しゴム | 接続 | workspace.control  |
| input.TrialDevice.token | 合成機器トークン | 接続 | pressure.control  |
| input.TrialDevice.method | 取得方式 | 接続 | pressure.control  |
| slopigment.PressureCurve.points | 三つの補正点 | 部分接続 | pressure.line 測定から作成。任意の値を直接指定できない。 |
| slopigment.PressureCurve.fixed | 固定筆圧 | 接続 | pressure.control  |
| contract.Target.document | 文書 ID | 接続 | pen.samples  |
| contract.Target.revision | 版 | 接続 | pen.samples  |
| contract.Target.layer | 選択層 ID | 接続 | pen.samples  |
| api.SessionOptions.viewport | 初期の表示領域 | 部分接続 | workspace.resize 作成後の変更のみ。 |
| api.SessionOptions.left_handed | 初期の左右配置 | 部分接続 | workspace.control 作成後の切替のみ。 |
| api.SessionOptions.brush | 初期ブラシ | 部分接続 | brush.set 作成後の mapped_ink 用のみ。 |
| api.SessionOptions.pressure | 初期補正 | 部分接続 | pressure.control 作成後の外側の InputFilter 用のみ。 |
| api.Session.Session | 文書セッションを生成 | 接続 | document.create  |
| api.Session.SessionRaster | 画素から新しい文書セッションを生成 | 接続 | project.open  |
| api.Session.document | 文書参照 | 接続 | document.state  |
| api.Session.workspace | 配置・操作状態 | 接続 | workspace.state workspace.render  |
| api.Session.resize | 配置変更 | 接続 | workspace.resize  |
| api.Session.activate | 部品の実行 | 部分接続 | workspace.control 許可した部品のみ。 |
| api.Session.key | キー入力 | 部分接続 | workspace.key 許可したキーのみ。 |
| api.Session.mapped_ink | 補正済み点の描画 | 接続 | pen.ink  |
| api.Session.set_visible | 表示切替 | 接続 | layer.visible  |
| api.Session.set_opacity | 不透明度設定 | 接続 | layer.opacity  |
| api.Session.pointer | 物理クライアント座標の入力 | 未接続 |  文書座標から InputFilter と mapped_ink を使う。 |
| api.Session.capture_lost | 捕捉喪失 | 接続 | pen.cancel  |
| api.Session.undo | 履歴取消 | 接続 | history.undo  |
| api.Session.redo | 履歴再実行 | 接続 | history.redo  |
| api.Session.create_layer | 層を追加 | 接続 | layer.create  |
| api.Session.select_layer | 層を選択 | 接続 | layer.select  |
| api.Session.set_locked | ロック設定 | 接続 | layer.lock  |
| api.Session.take_preview_damage | 比較の再描画範囲の取得 | 未接続 |  比較領域を明示的に合成する。 |
| api.Session.render | 文書を合成 | 接続 | document.render  |
| api.Session.preview_ink | 比較を許可した描点を確認用の表示に重ねる | 接続 | proposal.compare  |
| api.Session.proposals | 依頼管理器の参照 | 接続 | proposal.prepare  |
| api.Session.prepare | 依頼の準備 | 部分接続 | proposal.prepare 合成編集のみ。 |
| api.Session.present | 依頼を画面に結び付ける | 未接続 |  ヘッドレスの比較に限定。 |
| api.Session.status | 対象の照合 | 接続 | proposal.compare  |
| api.Session.dispatch | 範囲の複製 | 部分接続 | proposal.dispatch 合成編集のみ。 |
| api.Session.receive | 結果の受領 | 部分接続 | proposal.receive 合成の描点列のみ。 |
| api.Session.preview | 比較を準備 | 接続 | proposal.compare  |
| api.Session.accept | 別層へ採用 | 接続 | proposal.accept  |
| api.Session.reject | 結果を却下 | 接続 | proposal.reject  |
| api.Session.cancel | 依頼を中止 | 接続 | proposal.cancel  |
| api.Session.handoff | 文書外へ提案を引き渡す | 未接続 |  外部引渡しなし。 |
| intent.hover | 接近のみの通知 | 未接続 |  着筆前のホバー列は扱わない。 |
| intent.tiltX | X 傾き | 未接続 |  入力型に軸がない。 |
| intent.tiltY | Y 傾き | 未接続 |  入力型に軸がない。 |
| intent.rotation | 軸回転 | 未接続 |  入力型に軸がない。 |
| intent.tip | 物理ペン先・反転 | 未接続 |  道具の消しゴム選択に限定。 |
| intent.buttons | ペンボタン | 未接続 |  Session に pen_button の中継なし。 |
| intent.keys | 任意キー・修飾キー | 部分接続 | workspace.key 論理キーの一部のみ。 |
| intent.time | 取得時刻 | 未接続 |  連番は時刻を表さない。 |
| intent.touch | タッチ点 | 未接続 |  未対応。 |
| intent.gestures | ジェスチャ | 未接続 |  未対応。 |
| product.selection | 選択領域 | 未接続 |  選択編集なし。 |
| product.mask | マスク | 未接続 |  マスク層なし。 |
| product.transform | 変形 | 未接続 |  表示変更だけ。 |
| product.comic | 漫画のコマ | 未接続 |  編集用のページ・コマなし。 |
| product.text | 写植 | 未接続 |  組版なし。 |
| product.animation | セル・タイムシート | 未接続 |  動画編集なし。 |
| product.sprite | ドット絵 | 未接続 |  専用形式・パレットなし。 |
| product.save | 再編集できる原画の保存 | 部分接続 | project.save SLPJ を返却。ファイルへの保存は呼出側。 |
| product.reload | 再読込 | 部分接続 | project.open SLPJ のメモリ読込。寸法・層数・容量に上限あり。 |
| product.live | 外部の生成依頼 | 未接続 |  外部送信・課金なし。 |
| product.dock | ドック配置 | 未接続 |  固定パネルの開閉に限定。 |
