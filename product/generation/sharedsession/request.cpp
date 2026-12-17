// SPDX-License-Identifier: Apache-2.0
#include "product/generation/sharedsession/request.hpp"
#include <algorithm>
#include <array>

namespace slopigment::studio::sharedsession {
namespace {
using assistant::fail;
[[noreturn]] void invalid_png() {
    fail("invalid_png","指定矩形と同寸の RGBA8 PNG が必要です。","args.png",
         "幅と高さ、色形式、PNG の破損と Base64 の形式を確認してください。");
}

std::vector<std::uint8_t> unbase64(string_view value) {
    static constexpr auto digits = [] {
        std::array<int,256> table{};
        table.fill(-1);
        constexpr string_view alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        for (int i=0; i<64; ++i) table[static_cast<unsigned char>(alphabet[i])] = i;
        return table;
    }();
    if (value.empty() || value.size()%4 || value.size() > max_encoded) invalid_png();
    const auto padding = value.ends_with("==") ? 2u : value.ends_with('=') ? 1u : 0u;
    const auto count = value.size()/4*3-padding;
    if (count > max_png) invalid_png();
    std::vector<std::uint8_t> data;
    data.reserve(count);
    unsigned bits{}, remaining{};
    for (unsigned char c : value.substr(0,value.size()-padding)) {
        if (digits[c] < 0) invalid_png();
        bits = (bits << 6) | unsigned(digits[c]);
        remaining += 6;
        if (remaining >= 8) {
            remaining -= 8;
            data.push_back(std::uint8_t(bits>>remaining));
        }
    }
    if (data.size() != count || (bits & ((1u<<remaining)-1))) invalid_png();
    return data;
}

gui::RgbaImage image(string_view value, int width, int height) {
    const auto bytes = unbase64(value);
    // Check the *actual first IHDR* before invoking the general PNG reader.
    // The reader then validates CRCs, exact scanline budget, filters and end.
    constexpr std::array<std::uint8_t,16> header{137,80,78,71,13,10,26,10,0,0,0,13,'I','H','D','R'};
    const auto word = [&](int i) {
        return (std::uint32_t(bytes[i])<<24) | (std::uint32_t(bytes[i+1])<<16) |
               (std::uint32_t(bytes[i+2])<<8) | bytes[i+3];
    };
    if (bytes.size() < 33 || !std::equal(header.begin(),header.end(),bytes.begin()) ||
        word(16) != unsigned(width) || word(20) != unsigned(height) ||
        bytes[24]!=8 || bytes[25]!=6 || bytes[26] || bytes[27] || bytes[28]) invalid_png();
    gui::RgbaImage result;
    try { result = gui::read_rgba_png(bytes); }
    catch (const std::invalid_argument&) { invalid_png(); }
    bool any{};
    for (std::size_t i=0; i<result.rgba.size(); i+=4) {
        if (result.rgba[i+3]) any = true;
        else result.rgba[i] = result.rgba[i+1] = result.rgba[i+2] = 0;
    }
    if (!any) fail("empty_image","全透明の提案です。","args.png","内容のある RGBA8 PNG を指定してください。");
    return result;
}
} // namespace

Request decode(string_view data, string_view session) {
    const auto frame = parse_frame(data);
    if (!frame.object() || frame.obj().size()!=4 || !frame.has("session") ||
        !frame.has("op") || !frame.has("args") || !frame.has("version") || !frame.at("session").text() ||
        frame.at("session").str()!=session || frame.at("version")!=Json(1) || !frame.at("op").text())
        fail("invalid_request","共有 ID またはプロトコルが一致しません。",{},"Studio の ID と版を確認してください。");
    const auto* tool = lookup(frame.at("op").str());
    if (!tool) fail("unknown_operation","未登録の操作です。","op","--live-tools で確認してください。");
    // The GUI never trusts proxy-side validation. No paths or command strings.
    const auto args = validate(frame.at("args"),tool->input);
    Request result;
    result.kind = tool->kind;
    if (tool->kind == Kind::State) return result;
    const auto& t = args.at("ifTarget");
    result.expected = {t.at("document").u64(),t.at("revision").u64(),t.at("layer").u64()};
    result.scope = t.at("scope").str();
    if (tool->kind == Kind::Cancel) {
        result.number = args.at("proposal").u64();
        return result;
    }
    const auto& r = args.at("region");
    const int x=r.at("left").as_int(), y=r.at("top").as_int();
    const int right=r.at("right").as_int(), bottom=r.at("bottom").as_int();
    const int w=right-x, h=bottom-y;
    if (w<=0 || h<=0 || w>max_side || h>max_side)
        fail("out_of_range","矩形の辺の長さが範囲外です。","args.region","各辺を 1～256 px にしてください。");
    result.area = {x,y,right,bottom};
    if (tool->kind == Kind::Propose) result.image = image(args.at("png").str(),w,h);
    return result;
}
} // namespace slopigment::studio::sharedsession
