// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "stroke.hpp"
#include <string>

namespace slopigment::studio::aiworkspace {
// Additional, per-turn consent. No IPC credential enters a draft or a turn.
struct McpScope {
    Bounds visible;
    bool proposals{};
};

// The confirmation and the transmitted request must use the very same text.
inline std::string mcp_directions(bool proposals) {
    std::string prefix =
        "絵の相談に日本語で具体的に、300字以内で答えてください。"
        "slopigment の live.state で対象を確認し、必要な表示部分だけ live.render で参照できます。";
    prefix += proposals ?
        "作者が希望した場合だけ live.propose で新規層の画像を提案し、live.cancel で取り下げられます。採用は作者が行います。" :
        "閲覧のみです。提案や取り下げは禁止です。";
    return prefix + "他のツール、コマンド、ファイル操作、通信、画像生成は禁止。"
        "最終回答は指定のJSONの advice に文章のみ。\n作者の入力\n";
}

inline std::string mcp_confirmation(McpScope grant) {
    const auto b = grant.visible;
    return std::string(grant.proposals ? "MCP 閲覧と画像提案（採用は本人のみ）" : "MCP 閲覧のみ") +
        "\nこの依頼で OpenAI に送信できる範囲\n"
        "原稿の寸法・文書番号・版・選択層番号・層数・履歴数・共有範囲の照合値・提案番号、"
        "可視層を白紙に合成した画像（各辺256 pxまで繰り返し取得）。"
        "\n原稿の左 " + std::to_string(b.left) + " 上 " + std::to_string(b.top) + " から " +
        std::to_string(b.right-b.left) + "×" + std::to_string(b.bottom-b.top) + " px の表示部分に限定。"
        "\nCodex App Server 経由で以下の指示と依頼文、回答形式、ツール定義・入出力を送信します。";
}
} // namespace slopigment::studio::aiworkspace
