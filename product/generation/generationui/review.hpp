// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "product/generation/api.hpp"
#include "product/aiworkspace/protocol.hpp"
#include "product/shared/surface.hpp"
#include <functional>
#include <limits>
#include <optional>

namespace slopigment::studio::generation::ui {
using Generate = std::function<Reply(const Request&,std::stop_token)>;

// The target and rectangle only identify the intended local placement.
// The simulator never receives a document, layer, attachment or pixels.
struct Review {
    integration::RequestId id{};
    std::uint64_t catalog{};
    Request request;
    std::string model_name, usage;

    bool current(const core::Document& doc,const aiprompt::Catalog& offers) const {
        if (!id || doc.check(request.target)!=Verdict::Ready ||
            catalog!=offers.revision || offers.destination!=aiworkspace::destination) return false;
        const auto [l,t,r,b]=request.region;
        if (l<0 || t<0 || l>=r || t>=b || r>doc.layers().width() || b>doc.layers().height()) return false;
        return std::ranges::any_of(offers.models,[&](const auto& model) {
            return aiworkspace::usable(model) && model.id==request.model && model.name==model_name &&
                   model.usage_detail==usage &&
                   std::ranges::find(model.efforts,request.effort)!=model.efforts.end();
        });
    }

    std::string details() const {
        const auto& q=request;
        const auto [l,t,r,b]=q.region;
        return "送信先　端末内の模擬処理（外部送信なし）\n"
            "料金なし。利用枠を消費しません。\n"
            "モデル　"+model_name+" ("+q.model+")　推論強度 "+q.effort
            + "\n依頼内容　文章のみ。原稿・レイヤー・選択範囲は送りません。"
            + "\n端末内の配置先　文書 "+std::to_string(q.target.document)+"　版 "
            + std::to_string(q.target.revision)+"　選択層 "+std::to_string(q.target.layer)
            + "\n左 "+std::to_string(l)+"　上 "+std::to_string(t)+"　"
            + std::to_string(r-l)+"×"+std::to_string(b-t)+" px の中央（縮小のみ）"
            + "\n"+(q.transparent ? "透過背景を依頼。透過がなければ採用できません。" : "透過背景の指定なし。")
            + "\n結果は合成した見本です。依頼文に応じた画像生成は行いません。"
            + "\n依頼文\n";
    }
};

// Generation is a separate mode, never an integration::Request with an
// attachment. A new review consumes a fresh serial even after Back or Undo.
struct ImageState {
    core::Result (*accept)(integration::Session&,const Placement&){};
    bool only{}, stopping{}, transparent{}, original{}, presented{}, has_alpha{};
    std::optional<Bounds> area;
    Target area_target{};
    std::optional<Review> review;
    std::optional<Placement> candidate;
    integration::RequestId sequence{std::uint64_t{1}<<63};

    bool prepare(const core::Document& doc,const aiprompt::PromptEditor& editor,
                 const aiprompt::Model& model,std::string_view effort) {
        if (!accept || stopping || review || !editor.has_content() || editor.composing() ||
            sequence==std::numeric_limits<integration::RequestId>::max() ||
            (area && area_target!=doc.target())) return false;
        const auto& layers=doc.layers();
        const auto& catalog=editor.catalog();
        const Bounds page{0,0,layers.width(),layers.height()};
        Review next{++sequence,catalog.revision,
            {doc.target(),area.value_or(page),std::string(editor.text()),model.id,
             std::string(effort),transparent},model.name,model.usage_detail};
        if (!next.current(doc,catalog)) return false;
        review=std::move(next);
        return true;
    }

    void discard() {
        review.reset();
        candidate.reset();
        original=presented=false;
    }
};

struct Result {
    integration::RequestId id{};
    Placement placement{};
    std::string error;
    bool transparent{};
};

struct Preview {
    integration::RequestId id{};
    surface::Rect paper{}, layer{};
    std::vector<std::uint32_t> before, after, checker;
};
} // namespace slopigment::studio::generation::ui
