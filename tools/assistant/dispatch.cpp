// SPDX-License-Identifier: Apache-2.0
#include "assistant.hpp"
#include "brush_profile.hpp"
#include "product/panels/brush/controls.hpp"
#ifdef SLOPIGMENT_COLORPROJECT
#include "product/generation/api.hpp"
#endif
#include <algorithm>
#include <limits>

namespace assistant {
Json serialize(Target t) {
    return Object{{"document",t.document},{"revision",t.revision},{"layer",t.layer}};
}
Json serialize(Bounds b) {
    if (b.empty()) return nullptr;
    return Object{{"left",b.left},{"top",b.top},{"right",b.right},{"bottom",b.bottom}};
}
Target read_target(const Json& j) {
    return {j.at("document").u64(),j.at("revision").u64(),j.at("layer").u64()};
}
void require_ready(Verdict verdict) {
    switch (verdict) {
    case Verdict::Ready: return;
    case Verdict::Busy:
        fail("busy","一筆が進行中です。",{},"同じ入力経路で離筆するか pen.cancel を使ってください。");
    case Verdict::Stale:
        fail("stale_target","文書 ID、版、選択層が一致しません。","ifTarget",
             "document.state で対象を再確認し、古い提案は作り直してください。");
    case Verdict::Invalid:
        fail("invalid_state","現在の層または状態では実行できません。",{},
             "document.state で層 ID、ロック、表示、不透明度、履歴を確認してください。");
    }
    throw std::logic_error("unknown verdict");
}
void require_ready(const core::Result& r) {
    if (r.history_limit_exceeded)
        fail("history_limit","履歴の予算を超え、一筆を取り消しました。",{},
             "状態を照会し、短い筆跡か小さい半径でやり直してください。");
    require_ready(r.verdict);
}

Bounds read_region(const Json& j, int width, int height, int budget) {
    Bounds b{0,0,width,height};
    if (auto r = j.find("region")) {
        b = {r->at("left").as_int(),r->at("top").as_int(),
             r->at("right").as_int(),r->at("bottom").as_int()};
    }
    if (b.empty() || b.left < 0 || b.top < 0 || b.right > width || b.bottom > height)
        fail("out_of_range","矩形を文書内で指定してください。","args.region");
    if ((b.right-b.left)*(b.bottom-b.top) > budget)
        fail("work_limit","矩形が画素数の上限を超えました。","args.region",
             "region を指定して小さな矩形に分けてください。");
    return b;
}

Json Engine::line(const Json& request_json) {
    static const auto envelope = schema::object({
        {"op",schema::text(1,80)},{"version",schema::integer(1,1)}},{"op"});
    if (!request_json.object()) fail("invalid_request","操作の JSON オブジェクトが必要です。");
    Json header = Object{};
    for (const auto& [key,v] : request_json.obj())
        if (key != "args") header[key] = v;
    schema::checked(std::move(header),envelope,"request");
    const auto& name = request_json.at("op").str();
    const auto* args = request_json.find("args");
    Json output = call(name,args ? *args : Json(Object{}));
    return Object{{"ok",true},{"op",name},{"result",std::move(output)}};
}

Json Engine::call(string_view id, const Json& args) {
    const auto* op = lookup(id);
    if (!op) fail("unknown_operation","この操作は実装されていません。","op",
                  "catalog.search または catalog.coverage で対応範囲を確認してください。");
    auto a = schema::checked(args,op->input);
    if (op->group() != "catalog" && op->run != &Engine::create) {
        if (!session && op->run!=&Engine::project_open) fail("no_document","文書がありません。",{},
                           "最初に document.create または project.open を呼んでください。");
        if (auto t = a.find("ifTarget"); t && (!session || read_target(*t) != doc().target()))
            require_ready(Verdict::Stale);
        if (op->group()=="project" && route!=Route::Idle) require_ready(Verdict::Busy);
        if (session && !op->read_only() && doc().drawing() &&
            op->run != &Engine::samples && op->run != &Engine::ink && op->run != &Engine::cancel &&
            op->run != &Engine::receive && op->run != &Engine::stop && op->run != &Engine::reject)
            require_ready(Verdict::Busy);
        if (calibrating && !op->read_only() && op->group() != "pressure")
            fail("calibrating","試し書き中です。",{},
                 "pressure.control の accept または cancel で試し書きを終了してください。");
    }
    if (op->run == &Engine::samples || op->run == &Engine::ink) {
        // Preserve the accepted wire values, including absent vs null. Prepare the
        // replacement before touching ink and publish only after the batch succeeds.
        Json record = Object{{"op",id},{"version",1},{"args",args}};
        auto result = (this->*op->run)(a);
        last_batch = std::move(record);
        return result;
    }
    return (this->*op->run)(a);
}

void Engine::check_layer_budget() const {
    const auto padded = [](int n) { return (n + 63) / 64 * 64; };
    const auto after = layers().layer_count(); // includes paper, adding one ink layer
    if (after > max_layers || after * padded(layers().width()) * padded(layers().height()) > padded_pixels)
        fail("layer_limit","層数または全層のタイル面積が上限に達しました。",{},
             "別のプロセスで小さい文書を使ってください。");
}
Json Engine::create(const Json& a) {
    if (session) fail("document_exists","このプロセスには既に文書があります。",{},
                      "既存の文書は置き換えません。別のプロセスを開始してください。");
    const int width = a.at("width").as_int(), height = a.at("height").as_int();
    if (width*height > max_pixels) fail("work_limit","文書の面積が上限を超えました。","args");
    session = std::make_unique<api::Session>(1,width,height);
    return state({});
}

Json Engine::settings() const {
    return Object{{"radius",brush.radius},{"spacing",brush.spacing},{"density",density},
                  {"stabilization",stabilization},
                  {"tool",control_name(workspace().tool())}};
}
Json Engine::profile_settings() const {
    auto result = settings();
    result["profile"] = profiles::names.at(brush_profile_id);
    const auto it = std::ranges::find_if(profiles::shapes, [&](const auto& tip) { return tip.second == brush.shape; });
    if (it == profiles::shapes.end()) throw std::logic_error("unknown brush shape");
    result["shape"] = it->first;
    result["grain"] = brush.grain;
    result["pressureWidth"] = pressure_width;
    result["pressureOpacity"] = pressure_opacity;
    result["effectiveSpacing"] = slopigment::WidthDynamics{pressure_width}.spacing(brush);
    return result;
}

Json Engine::state(const Json&) {
    Array info;
    for (std::size_t i = 0; i < layers().layer_count(); ++i) {
        const auto l = layers().layer_at(i);
        std::size_t tiles{};
        bool color = false;
        if (i) {
            const auto view = doc().layer_pixels(l.id);
            color = view.is_color();
            view.visit_storage([&](int,int,const auto&) { ++tiles; });
        }
        info.emplace_back(Object{{"id",l.id},{"visible",l.visible},{"opacity",l.opacity},
            {"locked",!i || doc().locked(l.id)},{"paper",!i},{"name",i ? layers().name(l.id) : string_view{}},
            {"color",color},{"tiles",tiles}});
    }
    const auto owner = workspace().owner();
    const auto undo_layer = doc().undo_layer();
    return Object{{"target",serialize(doc().target())},{"width",layers().width()},{"height",layers().height()},
        {"projectId",project_id ? Json(project_id) : Json{}},{"dpi",doc().dpi()},
        {"lastLayerId",layers().last_layer_id()},{"layers",std::move(info)},{"drawing",doc().drawing()},{"pointer",owner ? Json(*owner) : Json{}},
        {"route",route == Route::Raw ? "pen.samples" : route == Route::Ink ? "pen.ink" : "idle"},
        {"undoDepth",doc().undo_depth()},{"redoDepth",doc().redo_depth()},
        {"undoLayer",undo_layer ? Json(*undo_layer) : Json{}},
        {"brush",settings()},{"pressure",calibration_state()},{"proposal",proposal_state()}};
}

Json Engine::changed(Target before, Bounds damage) const {
    const auto now = doc().target();
    return Object{{"target",serialize(now)},{"committed",now.revision != before.revision},
        {"damage",serialize(damage)},{"drawing",doc().drawing()},
        {"undoDepth",doc().undo_depth()},{"redoDepth",doc().redo_depth()}};
}
Json Engine::edit_layer(ux::Edit edit, const Json& a, int value) {
    const auto before = doc().target();
    // The selected layer in ifTarget and the row being edited are distinct.
    // ux::apply validates both and restores selection on the same writer turn.
    const auto row = a.find("layer");
    const auto id = edit == ux::Edit::Create ? 0 : row ? row->u64() : before.layer;
    require_ready(ux::apply(*session,{edit,before,id,value}));
    Bounds damage{};
    if (before != doc().target() && (edit == ux::Edit::Visible || edit == ux::Edit::Opacity))
        damage = {0,0,layers().width(),layers().height()};
    return changed(before,damage);
}
Json Engine::layer_create(const Json& a) {
    check_layer_budget();
    return edit_layer(ux::Edit::Create,a);
}
Json Engine::layer_select(const Json& a) {
    return edit_layer(ux::Edit::Select,a);
}
Json Engine::layer_visible(const Json& a) {
    return edit_layer(ux::Edit::Visible,a,a.at("visible").flag());
}
Json Engine::layer_lock(const Json& a) {
    return edit_layer(ux::Edit::Locked,a,a.at("locked").flag());
}
Json Engine::layer_opacity(const Json& a) {
    return edit_layer(ux::Edit::Opacity,a,a.at("opacity").as_int());
}
Json Engine::undo(const Json&) {
    const auto before = doc().target();
    if (!doc().undo_depth()) fail("empty_history","元に戻せる操作はありません。","undoDepth");
    const auto result = session->undo();
    require_ready(result);
    return changed(before,result.damage);
}
Json Engine::redo(const Json&) {
    const auto before = doc().target();
    if (!doc().redo_depth()) fail("empty_history","やり直せる操作はありません。","redoDepth");
    const auto result = session->redo();
    require_ready(result);
    return changed(before,result.damage);
}
Json Engine::brush_set(const Json& a) {
    const int r = a.at("radius").as_int(), s = a.at("spacing").as_int();
    if (s > r) fail("out_of_range","間隔は半径以下にしてください。","args.spacing");
    brush.radius = r;
    brush.spacing = s;
    return settings();
}
Json Engine::brush_profile(const Json& a) {
    if (route != Route::Idle || doc().drawing() || workspace().drawing()) require_ready(Verdict::Busy);
    auto next = brush;
    auto profile = brush_profile_id;
    auto smooth = stabilization;
    auto width = pressure_width;
    auto opacity = pressure_opacity;
    if (const auto* selected = a.find("profile")) {
        const auto it = std::ranges::find(profiles::names, string_view(selected->str()));
        if (it == profiles::names.end()) throw std::logic_error("validated profile");
        profile = static_cast<std::size_t>(it - profiles::names.begin());
        const auto& defaults = profiles::studio::stock.at(profile);
        next = {defaults.radius_px, 0, false, defaults.shape, static_cast<std::uint8_t>(defaults.grain)};
        smooth = defaults.stabilization;
        width = defaults.pressure_width;
        opacity = defaults.pressure_opacity;
    }
    next.radius = a.get_int("radius", next.radius);
    next.spacing = a.get_int("spacing", next.spacing);
    smooth = a.get_int("stabilization", smooth);
    next.grain = static_cast<std::uint8_t>(a.get_int("grain", next.grain));
    width = a.get_bool("pressureWidth", width);
    opacity = a.get_bool("pressureOpacity", opacity);
    if (const auto* selected_shape = a.find("shape")) {
        const auto it = std::ranges::find_if(profiles::shapes, [&](const auto& tip) {
            return tip.first == string_view(selected_shape->str());
        });
        if (it == profiles::shapes.end()) throw std::logic_error("validated tip shape");
        next.shape = it->second;
    }
    if (next.spacing > next.radius)
        fail("out_of_range", "間隔は半径以下にしてください。", "args.spacing",
             "半径を大きくするか、spacing を明示的に小さくしてください。");
    brush = next;
    brush_profile_id = profile;
    stabilization = smooth;
    pressure_width = width;
    pressure_opacity = opacity;
    return profile_settings();
}

Json Engine::brush_stabilization(const Json& a) {
    const auto target = a.find("ifTarget");
    const slopigment::studio::dockui::brush_panel::SetStabilization command{
        target ? read_target(*target) : doc().target(), a.at("value").as_int()};
    require_ready(command.check(doc().target(),route!=Route::Idle || doc().drawing() || workspace().drawing()));
    stabilization = command.value;
    return settings();
}
Json Engine::color_density(const Json& a) {
    density = a.at("density").as_int();
    return settings();
}
Json Engine::color_pick(const Json& a) {
    const int x = a.at("x").as_int(), y = a.at("y").as_int();
    if (x >= layers().width() || y >= layers().height())
        fail("out_of_range","採取点が用紙の外にあります。","args");
    // This existing control picks density only. It never changes layer pixels.
    int gray;
#ifdef SLOPIGMENT_COLORPROJECT
    if (layers().has_color()) {
        const auto p = slopigment::studio::generation::composite(doc(),x,y);
        gray = (2126*p.r + 7152*p.g + 722*p.b + 5000)/10000;
    } else
#endif
    gray = layers().sample_gray(x,y);
    density = std::max(1,int(((65535u - gray) * 100u + 32767u) / 65535u));
    return Object{{"gray",gray},{"density",density}};
}
} // namespace assistant
