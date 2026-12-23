# Slopigment2 CLI（実験版 0.4.1）

旧Studioを起動せず、clean-coreの Document を操作する実行ファイル。C++20/CMakeでネットワーク、Python、Qt、外部JSONライブラリ不要。Windows実機での状態はCI結果を参照。

## ビルド

    cmake -S . -B build -DBUILD_TESTING=ON
    cmake --build build --config Release
    ctest --test-dir build -C Release --output-on-failure

MSVCのマルチ構成なら build/Release/slopigment2.exe。Linuxなら build/slopigment2。

## AIからの操作方法

- 引数なし: UTF-8のコマンドを標準入力へ1行ずつ送る。各非空コマンドは標準出力に1行JSON（直ちにflush）。
- --script PATH: UTF-8スクリプトを実行。Windowsはワイド文字引数からファイルを開く。BOM/CRLF可。行は最大1MiB。
- PowerShellではUTF-8スクリプトファイルを作って、.\slopigment2.exe --script .\sample.txt と実行。パイプ時は送信側をUTF-8に設定する。
- 空白区切り。空白のあるファイル名は二重引用符で囲む。バックスラッシュはそのまま、引用符を含むファイル名は未対応。#からのコメントはトークン境界のみ。
- ok / line / command / document / revision / layer / undo / redo。エラーは ok:false と error。失敗してもセッションは続き、1件でも失敗すれば終了コード1。致命障害は2。複数操作の一括トランザクションではない。
- Undo/Redoは同じプロセス内。save/open時は原稿を保存・復元し、履歴は復元しない。open失敗時は既存文書を残す。
- saveは既存SLCRを更新する。exportは既存BMPを拒否（単一の書き手を前提）。

## 実行例

    new 640 360
    brush round 4 0 255 0 0 255 1 1 100
    stroke 20 40 8192 150 100 65535 300 40 4096
    layer-new
    brush ink 6 0 0 0 0 255 1 1 100
    stroke 48 150 4096 340 150 60000 590 220 8192
    info
    save "sample.slcr"
    export "sample.bmp"

後続プロセスで open "sample.slcr"、info、layer-select 2 など編集可能。

## コマンド

- new W H [standard|a4]: 各辺1..32768、初期DPI未設定。A4容量モードは明示。
- open PATH [standard|a4] / save PATH: 実験版SLCR v1（旧SLPJ非互換）。
- export PATH.bmp: 白紙上の可視層を合成した24bit sRGBプレビュー。編集原稿を変更しない。
- info: サイズ、容量モード、積層順ID、可視性、不透明度、ロック。
- layer-new / layer-select ID / layer-lock 0|1 / layer-visible 0|1 / layer-opacity 0..65535 / layer-name "UTF-8名"。ID0は固定紙。nameは空文字で解除、4096 UTF-8バイト以内。名前だけの変更はUndo履歴に追加せず、revisionを進める。ロック済み描画層でも名前の編集は可能（保護セルは不可）。infoのnameから確認。
- brush SHAPE RADIUS GRAIN R G B A WIDTH_PRESSURE OPACITY_PRESSURE DENSITY: round/ink/flat/soft/eraser、半径1..1024px、紙目0..100、RGBA各0..255（A1..255）、筆圧による線幅/濃度0/1、density 1..100%。eraserは紙目0、RGBA=0 0 0 255。
- stroke X Y PRESSURE [X Y PRESSURE ...] : 1..65536点、文書座標、0..65535校正済筆圧。先頭は正値。0筆圧は芯を切る。Document::inkにBegin/Move/Endを渡し一接触が一編集単位。
- undo / redo / pixel ID|composite X Y: premultiplied linear RGBA16値。ID指定時は可視性・不透明度前。

未対応: GUI・デバイス入力・MCP・画像生成モデル・SLPJ互換、漫画/3D。コア機能をCLIから公開する段階。


## 湿式丸筆・選択範囲

- wet PICKUP DEPOSIT: 0..65535。PICKUPが0なら乾式。正値なら同一層の元画素の色を接触点で拾い、筆の色を持ち運ぶ。Uniformの丸筆のみ。消しゴム・他形状は拒否。水の拡散や乾燥、顔料物理ではない。brushコマンドで乾式初期設定に戻る。
- select-edit ACTION TRANSFORM L T R B DX DY [MASK16_PATH]。ACTIONはmove/copy/erase、TRANSFORMはidentity/flip-x/flip-y/rot90/rot180/rot270。矩形は半開区間、画素数上限2097152。回転後の左上は(L+DX,T+DY)、画面外は切り捨て。eraseはidentityかつDX=DY=0。
- MASK16_PATHを省略すると矩形全体。指定する場合は左上から行優先、リトルエンディアンunsigned 16-bit値×矩形画素数。0は対象外、65535は完全選択、中間値は部分選択。サイズ不一致は編集せず拒否。マスクそのものは保存しない。
- 選択操作は現在の文書・選択層・リビジョンで実行し、変更があればUndo/Redo 1件。ロック/非表示層は拒否する。

例:

    brush round 3 0 0 0 255 255 1 1 100
    wet 32768 65535
    stroke 30 40 65535 70 40 65535
    select-edit copy rot90 20 20 80 60 200 0

補間と混色の詳細は docs/WET-ROUND.ja.md、選択は verification/SELECTION.ja.md を参照。

## タイムライン（SLAN v1、実験版）

- anim-new W H FRAMES FPS_NUM FPS_DEN / anim-open PATH [standard|a4] / anim-save PATH.slan。文書モードとタイムラインモードは排他的で、new/open/anim-new/anim-openの成功で前の作業状態を破棄する。必要なら先に保存する。
- anim-track-new ID background|character|effects / anim-cel-new ID [standard|a4]。IDは正の整数を呼び出し側が指定。
- anim-expose TRACK BEGIN END CEL / anim-clear TRACK BEGIN。露出時間は0始まり、半開区間。重複露出は拒否。
- anim-select TRACK FRAME で露出セルを選択。同じセルを繰り返し露出させると同一の原画を共有する。
- anim-protect CEL 0|1。保護セルへの描画・編集・露出変更を拒否。
- anim-info はタイムラインID・レイアウトrevision・全トラック/露出/セルID・保護状態を返す。再読込後のセル選択は明示する。
- タイムライン選択後、brush/wet/stroke/undo/redo/layer-* / info / pixel / export は選択セルに作用する。exportはセルのみのBMP。全トラック合成にはanim-frame-exportを使う。タイムラインのselect-editは未対応、saveではなくanim-saveを使用する。
- 例: anim-new 640 360 48 24 1 → anim-track-new 1 character → anim-cel-new 10 → anim-expose 1 0 24 10 → anim-select 1 12 → stroke 10 20 65535 100 50 8192 → anim-save sample.slan。

## 競合の防止（重要）

CLI、SLCR、SLANは**プロジェクト単一書き手**が前提。原稿ファイルの置換は複数プロセス間の競合検出やCASではない。同じファイルを複数プロセスで開いて上書きすると後者が先の更新を失わせ得る。保存前に外部排他を確保すること。

AIが非同期に計画を作る場合、info応答の識別子を保持し、同一セッション内で expect DOC REV LAYER COMMAND...（普通の文書）または anim-expect TL LAYOUT TRACK FRAME CEL DOC REV LAYER COMMAND...（タイムライン）を使う。stroke、select-edit、undo/redo、layer-*、save/exportの前に一致しなければ該当行を失敗とし、変更しない。明示ガードなしは現在選択中の対象へ実行される。識別子はセッションローカルで、他プロセスの同一性・排他を保証しない。

## フレーム合成プレビュー

- anim-frame-pixel FRAME X Y は指定フレームの合成済みpremultiplied linear RGBA16を返す。紙を含めないため空フレームは透明。
- anim-frame-export FRAME PATH.bmp は全トラックを背景→人物→効果順で合成し、白紙上に平坦化したBMPを行単位で出力する。選択セルのexportとは別。動画出力は未対応。

## レイヤー付きPSDの書き出し

    new 128 96
    layer-name "Background"
    brush round 5 0 255 100 0 255 0 0 100
    stroke 10 20 65535 110 20 65535
    layer-new
    layer-name "人物 線画"
    brush ink 3 0 0 0 0 255 1 1 100
    stroke 12 60 4096 90 70 65535
    save "原稿.slcr"
    export-psd "原稿.psd"

export-psd PATH.psd は原稿の編集層を別々のPSDレイヤーにする（固定白紙も書き出す）。8bit RGB/アルファへの変換であり、SLCRの16bit編集正本の代替ではない。標準PSDの寸法上限30000px、書き出し容量上限あり、既存ファイルの上書き拒否。名前、可視性、不透明度はレイヤー単位。タイムラインモードは選択セルのみで、全フレームのPSD束ではない。PSD読込、Photoshop/CSPの専用機能・レイヤー構造・互換性の全面保証は対象外。

CLIP STUDIO PAINTでは画像素材としての「読み込み」ではなく、PSDを文書として「開く」操作を選ぶ。レイヤー付きPSDの形式出力は検証対象だが、CSP実機動作までは未確認。

## 参照画像の取り込み

reference PATH X Y [top|above-paper] はローカル画像を編集原稿の独立した参照レイヤーとして取り込む。既定は紙の直上（above-paper）、topで最上部。元の選択レイヤーは保持し、JSONのreference_layerで新規IDを返す。参照層は初期状態では非表示・ロック済みで、描画に混ざらない。表示したい場合はlayer-select ID → layer-visible 1 → 元の描画レイヤーを再選択する。参照を直接描き変えるには明示的な解除が必要。PNG/JPEG（8bit RGBAへの復号）と24/32bit BI_RGB BMP対応。原稿に収まる画像のみ。描画・自動トレースではなく参照画像のデータ取り込み。タイムラインセルへの取り込みは未対応。
