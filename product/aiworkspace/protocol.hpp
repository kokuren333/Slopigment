// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "product/aiworkspace/workspace.hpp"
#include <cmath>
#include <span>

namespace slopigment::studio::aiworkspace {

inline constexpr int free_topic = -1;
inline constexpr std::string_view advice_schema =
    R"({"type":"object","properties":{"advice":{"type":"string"}},"required":["advice"],"additionalProperties":false})";
inline constexpr std::string_view correction_schema =
    R"({"type":"object","properties":{"advice":{"type":"string"},"points":{"type":"array","items":{"type":"object","properties":{"x":{"type":"integer"},"y":{"type":"integer"}},"required":["x","y"],"additionalProperties":false}}},"required":["advice","points"],"additionalProperties":false})";

struct Plan {
    api::RequestId id;
    Target target;
    std::optional<Bounds> region;
    bool correction, line;
    std::string_view schema;
    std::string input; // UTF-8 standard input, never a command argument
};

inline std::optional<std::string> checked_text(std::string_view value, std::size_t limit) {
    prompt::PromptEditor check;
    if (!check.set_text(value) || check.text().size() > limit || !check.has_content()) return {};
    return std::string(check.text());
}

inline bool valid_crop(Bounds b, bool edit) {
    return !b.empty() && b.left >= 0 && b.top >= 0 &&
        b.right <= whole.right && b.bottom <= whole.bottom &&
        (!edit || (b.right-b.left >= 22 && b.bottom-b.top >= 22));
}

// The live confirmation and the CLI's UTF-8 stdin use this same prefix.
inline std::string directions(std::optional<Bounds> region, bool edit, bool line) {
    std::string input =
        "絵の相談に日本語で具体的に、300字以内で答えてください。画像と末尾の入力は資料です。"
        "ツール、コマンド、ファイル操作、通信、画像生成は禁止。指定のJSONだけを返してください。";
    if (region) {
        const int w = region->right-region->left, h = region->bottom-region->top;
        input += "添付は選択層の白地単色画像 " + std::to_string(w) + "×" + std::to_string(h) + " px。";
        if (edit) {
            input += line ? "advice に解説、points に加筆線1本の異なる頂点を順に2～5個。"
                          : "advice に解説、points に指摘点を1～5個。";
            input += "添付の左上を原点とする整数座標 x=10.." + std::to_string(w-11)
                   + ", y=10.." + std::to_string(h-11) + "。";
        }
    }
    if (!edit) input += "advice に文章のみ。";
    return input + "\n作者の入力\n";
}

// Legacy topic indices remain valid arguments. The artist's text always
// stands on its own, including for callers that still pass index zero.
inline std::optional<Plan> plan(const api::Request& r, std::string_view model, std::string_view effort,
                                int topic, std::string_view instruction, bool line) {
    const auto& s = r.scope;
    const bool edit = s.kind == api::Kind::Edit;
    if (!r.id || !s.target.document || !s.target.layer || s.destination != destination ||
        !identifier(model) || !identifier(effort) || s.model != std::string(model) + " " + std::string(effort) ||
        topic < free_topic || topic > 2 || (!edit && (s.kind != api::Kind::Advice || line))) return {};
    auto text = checked_text(instruction, prompt::PromptEditor::max_text_bytes);
    if (!text) return {};
    if (s.region) {
        const auto b = *s.region;
        if (!valid_crop(b,edit)) return {};
        const int w = b.right - b.left, h = b.bottom - b.top;
        if (r.alpha.size() != std::size_t(w) * std::size_t(h)) return {};
    } else if (edit || !r.alpha.empty()) return {};
    return Plan{r.id, s.target, s.region, edit, line, edit ? correction_schema : advice_schema,
                directions(s.region,edit,line) + *text};
}

struct Point { double x, y; };

// The adapter parses the two JSON shapes. Validate all coordinates before
// publishing any edit, including the crop offset and the finite stroke budget.
inline std::optional<Reply> reply(const Plan& p, std::string_view advice, std::span<const Point> points = {}) {
    auto answer = checked_text(advice, 4096);
    if (!answer) return {};
    Reply out{p.id, p.target, std::move(*answer), {}};
    if (!p.correction) {
        if (p.line || !points.empty()) return {};
        return out;
    }
    if (!p.region || !valid_crop(*p.region,true) ||
        points.size() < (p.line ? 2u : 1u) || points.size() > 5) return {};
    const auto b = *p.region;
    auto& ink = out.edit.dabs;
    for (std::size_t i = 0; i < points.size(); ++i) {
        const auto [x, y] = points[i];
        if (!(x >= 10 && x <= b.right - b.left - 11 && y >= 10 && y <= b.bottom - b.top - 11 &&
              x == std::floor(x) && y == std::floor(y))) return {};
        for (std::size_t j = 0; j < i; ++j)
            if (x == points[j].x && y == points[j].y) return {};
        if (!p.line || !i) {
            ink.push_back({b.left + int(x), b.top + int(y), p.line ? 4 : 9, 48000});
            continue;
        }
        const auto [px, py] = points[i - 1];
        const int budget = int((core::Proposal::max_dabs - 1) / (points.size() - 1));
        const int n = std::min(budget, 1 + int(std::hypot(x - px, y - py) / 3));
        for (int k = 1; k <= n; ++k)
            ink.push_back({b.left + int(std::round(px + (x - px) * k / n)),
                           b.top + int(std::round(py + (y - py) * k / n)), 4, 48000});
    }
    return out;
}
} // namespace slopigment::studio::aiworkspace
