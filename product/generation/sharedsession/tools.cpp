// SPDX-License-Identifier: Apache-2.0
#include "product/generation/sharedsession/tools.hpp"
#include "product/generation/sharedsession/transport.hpp"
#include "product/gui/png.hpp"
#include "tools/assistant/schema.hpp"
#include <array>

namespace slopigment::studio::sharedsession {
namespace schema = assistant::schema;
namespace {
constexpr string_view symbols = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
constexpr string_view instructions =
    "Studio の「ファイル」→「ローカル共有」で許可し、表示された ID を --session に指定します。"
    "「原稿に戻る」を押し、live.state の target 全体を ifTarget に渡します。"
    "例の ifTarget と提案番号は実際の応答に置き換えてください。"
    "矩形は左上原点の原稿 px、右端と下端を含みません。表示範囲内で各辺 1～256 px。"
    "提案は一度に 1 件。採用・却下・切断は Studio で行います。外部送信、保存、自動採用はありません。"
    "共有中は同じ OS 利用者の接続先が表示範囲の画像を繰り返し取得・保持できます。";
constexpr string_view format_help =
    "--live-tools または tools/list で入力形式を確認し、live.state で現在の対象を確認してください。";

Json binding() {
    auto target = schema::target();
    target["properties"]["scope"] = schema::text(id_size,id_size,"共有ごとに変わる照合用 ID。接続 ID とは別。");
    target["required"].list().emplace_back("scope");
    target["description"] = "live.state が返した共有範囲、文書 ID、版、選択層 ID の組。";
    return target;
}
} // namespace

string base64(std::span<const std::uint8_t> data) {
    string text;
    text.reserve(4*((data.size()+2)/3));
    for (std::size_t i=0; i<data.size(); i+=3) {
        const unsigned bits = (unsigned(data[i])<<16) |
            (i+1 < data.size() ? unsigned(data[i+1])<<8 : 0u) | (i+2 < data.size() ? data[i+2] : 0u);
        text += symbols[bits>>18];
        text += symbols[(bits>>12)&63];
        text += i+1 < data.size() ? symbols[(bits>>6)&63] : '=';
        text += i+2 < data.size() ? symbols[bits&63] : '=';
    }
    return text;
}

Json parse_frame(string_view s) {
    return assistant::parse_image_frame(s,max_frame,max_encoded);
}

Json validate(Json value, const Json& rule, string path) {
    try {
        return schema::checked(std::move(value),rule,std::move(path));
    } catch (assistant::Failure& e) {
        // The standalone catalog is deliberately unavailable in live mode.
        e.recovery = format_help;
        throw;
    }
}

std::span<const Tool> catalog() {
    static const auto definitions = [] {
        using namespace assistant::schema;
        const auto t = binding(), rect = region(32768,"表示内の半開矩形。各辺 1～256 原稿 px。");
        const auto id = counter(1,UINT64_MAX,"同じ共有の live.propose が発行した提案番号。");
        const auto size = integer(1,max_side);
        auto image = text(4,int(max_encoded),
            "非インターレース RGBA8 PNG の標準 Base64。改行・URL・パス・全透明不可。PNG は 327680 バイト以内、矩形と同寸。");
        image["contentEncoding"] = "base64";
        image["contentMediaType"] = "image/png";
        const Json target = Object{{"scope",string(id_size,'0')},{"document",1},{"revision",0},{"layer",1}};
        const Json area = Object{{"left",959},{"top",539},{"right",961},{"bottom",541}};
        const auto png = base64(gui::encode_rgba_png(gui::RgbaImage{2,2,
            {232,80,32,255, 0,0,0,0, 15,110,240,128, 30,180,120,255}}));
        return std::array{
            Tool{Kind::State,"live.state","共有中の Studio の寸法、版、選択層、表示範囲、履歴数と提案番号を確認する。",
                object(), record({{"target",t},{"width",integer(1,32768)},{"height",integer(1,32768)},
                    {"visible",region(32768)},{"editable",boolean()},{"layerCount",counter(1,UINT64_MAX,"固定紙を除く層数")},
                    {"undoDepth",counter(0,UINT64_MAX)},{"redoDepth",counter(0,UINT64_MAX)},{"pending",nullable(id)}}),
                Object{}},
            Tool{Kind::Render,"live.render","表示範囲内の可視層を白紙上に合成し、指定した原稿矩形だけを RGBA8 PNG で返す。",
                record({{"ifTarget",t},{"region",rect}}),
                record({{"target",t},{"region",rect},{"width",size},{"height",size},{"mimeType",choices({"image/png"})},
                        {"encoding",choices({"base64"})},{"png",image}}),
                Object{{"ifTarget",target},{"region",area}}},
            Tool{Kind::Propose,"live.propose","指定矩形に同寸の RGBA8 PNG を新規層として提案する。GUI で本人が比較・採用するまで原稿と履歴は不変。",
                record({{"ifTarget",t},{"region",rect},{"png",image}}),
                record({{"target",t},{"region",rect},{"proposal",id},{"status",choices({"pending"})}}),
                Object{{"ifTarget",target},{"region",area},{"png",png}}},
            Tool{Kind::Cancel,"live.cancel","同じ版の未採用提案を番号で取り下げる。手描き、採用済みの層、外部依頼には作用しない。",
                record({{"ifTarget",t},{"proposal",id}}),
                record({{"target",t},{"proposal",id},{"status",choices({"cancelled"})}}),
                Object{{"ifTarget",target},{"proposal",1}}}
        };
    }();
    return definitions;
}

const Tool* lookup(string_view name) {
    for (const auto& t : catalog()) if (name == t.name) return &t;
    return nullptr;
}

Json Tool::describe() const {
    Array errors{"session_unavailable","busy","unsupported_field","invalid_type","input_limit"};
    if (kind!=Kind::State) errors.insert(errors.end(),{"missing_field","out_of_range","stale_target"});
    if (kind==Kind::Render || kind==Kind::Propose) errors.insert(errors.end(),{"outside_view","work_limit"});
    if (kind==Kind::Propose) errors.insert(errors.end(),{"invalid_png","empty_image","pending_proposal","invalid_state"});
    if (kind==Kind::Cancel) errors.emplace_back("stale_proposal");
    return Object{{"name",name},{"description",description},{"inputSchema",input},{"outputSchema",output},
        {"annotations",Object{{"readOnlyHint",read_only()},{"openWorldHint",false},
                              {"destructiveHint",kind == Kind::Cancel}}},
        {"_meta",Object{{"version",1},{"example",Object{{"op",name},{"version",1},{"args",example}}},
            {"permission","Studio でこの原稿のローカル共有を明示的に許可"},
            {"precondition",kind==Kind::State ? "原稿に戻り、ペンを離す。" :
                "原稿に戻り、ペンを離す。live.state の target 全体が一致すること。"},
            {"errors",std::move(errors)},{"automaticRetry",false},
            {"history","ツールは履歴を変更しない。GUI での採用は 1 回の Undo で取消可能。"},
            {"recovery","busy なら離筆してカードを閉じる。stale_target なら状態を再取得し、内容を再確認する。"
                "通信が途切れたら Studio の共有と提案の状態を確認し、無条件に再送しない。"}}}};
}

Json capabilities() {
    Array tools;
    for (const auto& tool : catalog()) tools.push_back(tool.describe());
    return Object{{"version",1},{"mode","studio"},{"offline",true},{"autoAccept",false},
        {"providers",false},{"guide",guide_uri},{"instructions",instructions},
        {"limits",Object{{"side",max_side},{"pngBytes",max_png},{"frameBytes",max_frame},{"pending",1},
            {"layerSamples",max_layer_samples}}},
        {"tools",std::move(tools)}};
}

string guide() {
    string result(instructions);
    result += "\n\n- CLI  `slopigment_assistant --session ID call live.state`\n"
        "- JSONL  `slopigment_assistant --session ID --jsonl`\n"
        "- MCP  `slopigment_assistant --session ID --mcp`\n\n"
        "MCP の tools/call には例の op を name、args を arguments として渡してください。"
        "スキーマは --live-tools と tools/list から取得できます。";
    for (const auto& tool : catalog()) {
        result += "\n\n## ";
        result += tool.name;
        result += "\n\n";
        result += tool.description;
        result += "\n\n```json\n" + assistant::dump(tool.describe().at("_meta").at("example")) + "\n```";
    }
    return result;
}
} // namespace slopigment::studio::sharedsession
