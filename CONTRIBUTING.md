# Slopigment の開発に参加する

**Windows x64・MSVC で動くことがマージの必須条件です。** 開発者とエージェントは各自の環境で実装し、main 宛ての PR で提案します。統合担当が Windows で確認し、マージとリリースを行います。外部の担当者に配布用アカウントや共用サーバーの権限は必要ありません。

## 着手から PR まで

1. [現在の機能](FEATURES.ja.md) と [要件・受入条件](docs/ROADMAP.ja.md) を確認します。該当する Issue と PR を検索し、担当する要件 ID、基準コミット、対象ファイルと依存関係を Issue または Draft PR に記載します。
2. 自分のフォークをクローンし、最新の main を起点に `feat/ART-3-layer-rename` のようなブランチを作ります。1件の PR は独立して確認・取り消しできる単位にします。
3. 複数担当が同じ文書形式、操作 ID、ヘッダーを変更する場合は、先に入出力、失敗時の扱い、互換性を合意します。共通部分は小さな先行 PR にまとめ、利用側は依存 PR を明記します。並行中の他人の作業を上書きしないでください。
4. 自分の環境で変更対象を増分ビルドします。動作を再現する小さな合成入力で確認し、変更した操作と制限を文書に反映します。
5. PR に基準コミット、再現手順、期待値と結果、未確認の環境を記載します。Windows を使えない担当も提出できます。CI が保留・実行不可の場合は統合担当が同じコミットを Windows で検証し、結果を記録してからマージします。失敗・未確認のまま取り込みません。

## 実装方針

- 手描きの応答と原稿の保全を優先します。ペン入力中は通信、保存、モデルの読み込みを同期実行しません。AI を使わない描画・保存はオフラインで完結させます。
- 共通部分は C++20 と CMake。`modules/` は描画や入力などの機能、`product/` は原稿・UI・制作機能、`platform/` は OS 固有処理、`tools/assistant/` は助手の操作定義と変換を担当します。既存の境界に合わせて実装してください。
- GUI・CLI・MCP は共通の原稿操作と引数検証を使います。新操作には対応範囲と制限を明記します。送信同意・採用など人の判断を要する操作を外部から自動実行させません。
- 保存仕様を変更するときは旧版読込、未対応データ、破損・容量不足、復旧手順を示します。AI の提案は原画を保持し、却下時は履歴も変えません。
- 公開仕様から独立して実装し、Apache-2.0 で配布できるコードと作例を使います。外部依存は必要性、版、出所、ライセンス、再配布条件を記録してください。個人設定、認証情報、実作品、生成物、非公開資料は含めません。

## Windows での増分開発

Visual Studio の C++ デスクトップ開発環境、CMake 3.21 以上、Python 3.9 以上を用意します。リポジトリ直下の PowerShell で、初回と構成を変えたときに設定します。

```powershell
cmake -S . -B build-win -A x64 -DBUILD_TESTING=ON -DSLOPIGMENT_STUDIO=ON -DSLOPIGMENT_BUILD_PIGMENT=ON
```

たとえば F8 変更時には次の操作を使います。通常の手描き画面を確認する場合は `SlopigmentInk` をビルドして `build-win/Release/SlopigmentUI-S1.exe` を起動します。

```powershell
cmake --build build-win --config Release --target creative_flow creative_ui --parallel 4
ctest --test-dir build-win -C Release -R '^(creative_flow|creative_ui)$' --no-tests=error --output-on-failure
```

- 同じ作業ツリー・コンパイラ・構成でビルド先を維持します。作業ツリー間で CMakeCache.txt や中間ファイルをコピーしないでください。別 PC でビルドしたバイナリも PR に入れません。
- Linux の補助開発では `cmake -S . -B build-linux -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON` を使います。ccache がある場合は `-DCMAKE_CXX_COMPILER_LAUNCHER=ccache` を付けます。キャッシュは信頼できる同一開発環境のみに限定します。
- OS 固有のパス、文字コード、ファイル置換、プロセス起動は Windows 実装を用意します。日本語・空白を含むパス、IME、DPI、筆圧、ペンとマウスの二重入力は変更に応じて確認します。合成入力と実機の結果は分けます。

## 統合担当の確認

PR の Windows ジョブは x64 Release でビルドし、起動・カラー原稿・接続・F8・AI 結合を合成データで確認します。変更箇所の試験は担当者が別途記録します。外部 AI の実行や課金は CI に含めません。レビューでは依存順と競合、画面からの到達性、原稿の互換性、通信範囲を確認します。競合解消後は解消した箇所を再確認します。

配布前は統合した公開用ソースを Windows の新しいビルド先で構成し、全件を一度実行します。

```powershell
cmake -S . -B build-package -A x64 -DBUILD_TESTING=ON -DSLOPIGMENT_STUDIO=ON -DSLOPIGMENT_BUILD_PIGMENT=ON
cmake --build build-package --config Release --parallel 4
ctest --test-dir build-package -C Release --no-tests=error --output-on-failure -j 2
```

GUI と助手を同じフォルダーに配置し、通常起動、同梱ドキュメント、ZIP と SHA256 を確認します。障害が出た場合は原因と修正箇所に絞って再現し、変更のない構成での全件反復を避けます。
