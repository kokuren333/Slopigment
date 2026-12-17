// SPDX-License-Identifier: Apache-2.0
#include "assistant.hpp"
#include "product/gui/action_contract.hpp"
#include <algorithm>

namespace assistant {
namespace {
using ui::Control;
using ui::Action;
namespace gui = slopigment::studio::gui;
void require_action(Action action) {
    if (action == Action::Ignored)
        fail("unavailable","現在の配置または状態ではこの操作を使えません。",{},
             "workspace.state で表示中の部品、道具、フォーカスを確認してください。");
}
Json rect(ui::Rect r) {
    return Object{{"x",r.x},{"y",r.y},{"width",r.width},{"height",r.height}};
}
string_view phase_name(api::Phase p) {
    using P = api::Phase;
    switch (p) {
    case P::Idle: return "idle";
    case P::Prepared: return "prepared";
    case P::Pending: return "pending";
    case P::Received: return "received";
    case P::Preview: return "preview";
    case P::Rejected: return "rejected";
    case P::Cancelled: return "cancelled";
    case P::Applied: return "applied";
    case P::HandedOff: return "handed_off";
    }
    throw std::logic_error("unknown proposal phase");
}
} // namespace

string_view control_name(ui::Control control) {
    return gui::desktop_controls[static_cast<std::size_t>(control)].name;
}

Json Engine::workspace_state(const Json&) {
    const auto& layout = workspace().layout();
    const auto view = gui::desktop_snapshot(workspace(),doc());
    Array items;
    for (std::size_t i = 0; i < ui::control_count; ++i) {
        const auto c = static_cast<Control>(i);
        if (auto item = view.item(c))
            items.emplace_back(Object{{"control",control_name(c)},{"bounds",rect(layout.bounds(c))},
                {"enabled",item->enabled()},{"checked",item->checked},{"expanded",item->expanded}});
    }
    const auto v = layout.viewport;
    return Object{{"target",serialize(doc().target())},{"width",v.width},{"height",v.height},{"dpi",v.dpi},
        {"leftHanded",workspace().left_handed()},{"focus",control_name(workspace().focus())},
        {"canvas",rect(layout.canvas())},{"items",std::move(items)},{"brush",settings()},
        {"panX",pan_x},{"panY",pan_y},{"zoom",zoom}};
}

Json Engine::control(const Json& a) {
    const auto c = gui::direct_control(a.at("control").str());
    if (!c) fail("unsupported_value","未対応の画面部品です。","args.control");
    if (*c==Control::Undo && !gui::undo_available(doc())) require_action(Action::Ignored);
    return apply_action(session->activate(*c));
}
Json Engine::apply_action(Action action) {
    require_action(action);
    switch (action) {
    case Action::Handled: break;
    case Action::AdjustSize:
        brush.radius = gui::next_radius(brush.radius);
        brush.spacing = 0;
        break;
    case Action::ChooseColor:
        density = gui::next_density(density);
        break;
    case Action::Navigate:
        pan_x = pan_y = 0;
        zoom = 100;
        break;
    case Action::Undo: (void)undo({}); break;
    case Action::Redo: (void)redo({}); break;
    default: throw std::logic_error("control schema must exclude unbound host actions");
    }
    return workspace_state({});
}
Json Engine::key(const Json& a) {
    const auto& name = a.at("key").str();
    const bool down = a.at("down").flag();
    const auto* key = gui::logical_key(name);
    if (!key) fail("unsupported_value","未対応の論理キーです。","args.key");
    if (!down && !key->release)
        fail("unsupported_value","キーを離す操作は一時道具に限ります。","args.down");
    if (key->key == ui::Key::Activate) {
        // Keyboard activation has exactly the same allow-list as explicit controls.
        if (!gui::direct_control(control_name(workspace().focus())))
            fail("unavailable","フォーカス先は許可した部品の範囲外です。","args.key",
                 "workspace.state でフォーカスを確認し、対応する操作 ID を指定してください。");
    }
    const auto k = key->key;
    if ((k==ui::Key::Undo || (k==ui::Key::Activate && workspace().focus()==Control::Undo)) &&
        !gui::undo_available(doc())) require_action(Action::Ignored);
    auto action = session->key(k,down);
    if ((k==ui::Key::Next || k==ui::Key::Previous) && workspace().focus()==Control::Undo &&
        !gui::undo_available(doc())) action = session->key(k,down);
    return apply_action(action);
}
Json Engine::resize(const Json& a) {
    session->resize({a.at("width").as_int(),a.at("height").as_int(),a.at("dpi").as_int()});
    return workspace_state({});
}
Json Engine::pan(const Json& a) {
    const int x = pan_x + a.at("dx").as_int(), y = pan_y + a.at("dy").as_int();
    if (x < -32768 || x > 32768 || y < -32768 || y > 32768)
        fail("out_of_range","表示原点が許容範囲を超えます。","args");
    pan_x = x;
    pan_y = y;
    return workspace_state({});
}
Json Engine::wheel(const Json& a) {
    const int ticks = a.at("ticks").as_int();
    if (!ticks) fail("out_of_range","0 以外のホイール刻みを指定してください。","args.ticks");
    zoom = std::clamp(zoom + ticks*25,25,400);
    return workspace_state({});
}

// The local proposal path uses Session's headless API. No provider is linked.
// The caller submits an explicit bounded list of synthetic dabs after consent.
Json Engine::proposal_state() const {
    const auto& proposals = session->proposals();
    const auto* scope = proposals.scope(request);
    return Object{{"request",request},{"phase",phase_name(proposals.phase())},
        {"source",scope ? serialize(scope->target) : Json{}},
        {"region",scope ? serialize(*scope->region) : Json{}}};
}
void Engine::check_request(const Json& a) const {
    if (request != a.at("request").u64() || !session->proposals().scope(request))
        fail("unknown_request","有効な合成依頼の ID と一致しません。","args.request",
             "document.state の proposal を照会してください。");
}
Json Engine::prepare(const Json& a) {
    const auto region = read_region(a,layers().width(),layers().height(),max_render);
    const auto target = doc().target();
    require_ready(doc().check(target));
    const auto id = session->prepare({target,api::Kind::Edit,"offline","synthetic",region});
    if (!id) fail("invalid_state","依頼を準備できません。既存の依頼を確認してください。");
    request = id;
    return proposal_state();
}
Json Engine::dispatch(const Json& a) {
    check_request(a);
    if (!a.at("consent").flag())
        fail("consent_required","メモリ内で対象を複製するには明示的な同意が必要です。","args.consent");
    require_ready(session->status());
    auto snapshot = session->dispatch(request,api::Consent::Granted);
    if (!snapshot) fail("invalid_state","準備済みの合成依頼だけを一度取得できます。");
    Array alpha;
    alpha.reserve(snapshot->alpha.size());
    for (auto pixel : snapshot->alpha) alpha.emplace_back(pixel);
    return Object{{"proposal",proposal_state()},{"alpha16",std::move(alpha)}};
}
Json Engine::receive(const Json& a) {
    check_request(a);
    api::Edit edit;
    for (auto& dab : a.at("dabs").list()) {
        edit.dabs.push_back({dab.at("x").as_int(),dab.at("y").as_int(),dab.at("radius").as_int(),
                            static_cast<std::uint16_t>(dab.at("alpha").as_int())});
    }
    if (!session->receive(request,read_target(a.at("source")),edit))
        fail("invalid_proposal","状態、元の対象、描点の範囲または描画量が不正です。","args",
             "dispatch の結果と範囲を確認し、半径を含めて範囲内に収めてください。");
    return proposal_state();
}
Json Engine::compare(const Json& a) {
    check_request(a);
    if (!session->preview(request)) fail("invalid_state","受領後、同じ層で比較してください。");
    const auto area = *session->proposals().scope(request)->region;
    return Object{{"proposal",proposal_state()},{"current",session->status() == Verdict::Ready},
                  {"original",preview_pixels(area)},{"proposed",preview_pixels(area,request)}};
}
Json Engine::accept(const Json& a) {
    check_request(a);
    require_ready(session->status());
    check_layer_budget();
    const auto before = doc().target();
    auto result = session->accept(request);
    if (result.verdict == Verdict::Invalid && !result.history_limit_exceeded)
        fail("review_required","採用前にこの版での比較が必要です。","args.request",
             "proposal.compare で原画と提案を確認してください。");
    require_ready(result);
    return changed(before,result.damage);
}
Json Engine::reject(const Json& a) {
    check_request(a);
    if (!session->reject(request)) fail("invalid_state","受領済みの提案だけを却下できます。");
    return proposal_state();
}
Json Engine::stop(const Json& a) {
    check_request(a);
    if (!session->cancel(request)) fail("invalid_state","この依頼は中止できません。");
    return proposal_state();
}
} // namespace assistant
