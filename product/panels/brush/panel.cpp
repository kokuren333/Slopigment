// SPDX-License-Identifier: Apache-2.0
#include "product/panels/brush/detail.hpp"
#include <stdexcept>

namespace slopigment::studio::dockui {
Ptr make_brush() { return std::make_unique<brush_panel::BrushPanel>(); }

namespace brush_panel {
namespace {
using E = surface::Event;
using gui::Text;

Result denied(Verdict verdict) {
    if (verdict == Verdict::Stale)
        return {true, false, verdict, u8"対象が変わりました。設定を確認してください"};
    if (verdict == Verdict::Busy)
        return {true, false, verdict, u8"操作中です。終了後に変更してください"};
    return {true, false, Verdict::Invalid, u8"ブラシの操作または値を確認してください"};
}

int at(Action action, surface::Rect hit, int dpi, int x, int initial) {
    const auto line = rail(hit, dpi);
    const int span = line.width - 1;
    const auto offset = std::clamp(x, line.x, line.x + span) - line.x;
    // A tap on the existing centre must not quantize a value supplied by
    // code. The three keyboard stops also have exact pointer positions.
    const int limit = maximum(action);
    if (initial >= 0 && initial <= limit && x == line.x + thumb(span, initial, limit)) return initial;
    for (int step : {25, 50, 75}) {
        const auto value = maximum(action) == 100 ? step : workbench::alpha(step);
        if (offset == thumb(span, value, limit)) return value;
    }
    return int((std::int64_t(offset) * limit + span / 2) / span);
}

int next_stop(Action action, int value) {
    for (int step : {25, 50, 75, 100}) {
        const int stop = maximum(action) == 100 ? step : workbench::alpha(step);
        if (value < stop) return stop;
    }
    return 0;
}
} // namespace

Verdict check(const Context& ctx, Target expected, Origin origin) {
    if (&ctx.workspace.session() != &ctx.session ||
        (origin != Origin::Human && origin != Origin::Assistant && origin != Origin::Automation))
        return Verdict::Invalid;
    const auto& doc = ctx.session.document();
    const auto live = doc.target();
    const auto status = check_proposal(live, ctx.target, false);
    if (status != Verdict::Ready) return status;
    return check_proposal(live, expected, ctx.busy || doc.drawing() ||
        ctx.session.workspace().drawing() || ctx.workspace.captured() ||
        ctx.workspace.pending().has_value() || ctx.workspace.menu() != 0);
}

const Operation& operation(Action action) {
    for (const auto& entry : operations()) if (entry.action == action) return entry;
    for (const auto& entry : studio_operations()) if (entry.action == action) return entry;
    throw std::logic_error("unregistered brush control");
}

gui::Text BrushPanel::title() const { return u8"ブラシ"; }

bool BrushPanel::current(const Context& ctx, const Tools& tools) const {
    return press_->target == ctx.target && press_->diameter == ctx.workspace.diameter() &&
           press_->stabilization == ctx.workspace.stabilization() &&
           (!ctx.workspace.has_paint_settings() ||
            (tools.pressure_width == ctx.workspace.pressure_width_enabled() &&
             tools.pressure_opacity == ctx.workspace.pressure_enabled())) &&
           tools.pens.browse == press_->initial.pens.browse &&
           tools.pens.registry.custom().size() == press_->initial.pens.registry.custom().size() &&
           same_brush(tools, press_->initial);
}

Result BrushPanel::execute(Context& ctx, Tools& tools, const Command& cmd) {
    const auto status = check(ctx, cmd.expected, cmd.origin);
    if (status != Verdict::Ready) return denied(status);
    if (press_) return denied(Verdict::Busy);
    const auto matches = [&](const Operation& op) {
        return op.id == cmd.operation && op.version == cmd.version;
    };
    const auto entries = operations();
    const auto entry = std::ranges::find_if(entries, matches);
    if (entry == entries.end()) {
        const auto studio = studio_operations();
        const auto pen = std::ranges::find_if(studio, matches);
        if (pen == studio.end() || !ctx.workspace.has_paint_settings()) return denied(Verdict::Invalid);
        const auto a = pen->action;
        if (a == Action::Crossing) {
            if (cmd.value) return denied(Verdict::Invalid);
            const bool changed = std::exchange(preview_.profile,a) != a;
            return {true, changed, Verdict::Ready, u8"一筆で交差する見本（濃度70%）"};
        }
        if (a == Action::LibraryPrevious || a == Action::LibraryNext) {
            if (cmd.value || !tools.pens.scroll(a == Action::LibraryNext)) return denied(Verdict::Invalid);
            return {true,true,Verdict::Ready,{}};
        }
        auto next = tools;
        Text message;
        const bool choose = a >= Action::Standard && a <= Action::Imported;
        if (choose || a == Action::ResetPen) {
            if (cmd.value) return denied(Verdict::Invalid);
            const auto* candidate = next.pens.candidate();
            const auto index = choose ? id(a) - id(Action::Standard) : tools.pens.active;
            if (a == Action::Imported && !candidate) return denied(Verdict::Invalid);
            const auto settings = a == Action::Imported ? next.pens.choose(candidate->id,tools.pen()) :
                                                          next.pens.choose(index,tools.pen(),!choose);
            if (!settings) return denied(Verdict::Invalid);
            next.apply(*settings);
            const auto label = next.pens.active < file_slot ? Text(pen_names[next.pens.active]) :
                                       gui::utf8(next.pens.registry.custom()[next.pens.active-file_slot].label);
            message = label + (choose ? u8" を選択" : u8" の設定を戻しました");
        } else if (a == Action::Grain) {
            if (!cmd.value || *cmd.value < 0 || *cmd.value > 100) return denied(Verdict::Invalid);
            next.grain = *cmd.value;
            message = u8"紙目 " + workbench::number(*cmd.value) + u8"%";
        } else if (a == Action::WidthPressure || a == Action::OpacityPressure) {
            if (!cmd.value || (*cmd.value != 0 && *cmd.value != 1)) return denied(Verdict::Invalid);
            const bool width = a == Action::WidthPressure;
            (width ? next.pressure_width : next.pressure_opacity) = *cmd.value != 0;
            message = Text(width ? u8"線幅の筆圧" : u8"濃度の筆圧") + (*cmd.value ? u8" オン" : u8" オフ");
        } else if (a == Action::Uniform || a == Action::Buildup) {
            if (cmd.value) return denied(Verdict::Invalid);
            if (a == Action::Buildup && tools.wet)
                return {true, false, Verdict::Invalid, u8"蓄積はウェット混色をオフにすると選べます"};
            next.deposition = a == Action::Buildup ? Deposition::Buildup : Deposition::Uniform;
            message = a == Action::Buildup ? u8"塗り重ね：蓄積。一筆の重なりで濃くなります" :
                                            u8"塗り重ね：均一";
        } else {
            if (cmd.value) return denied(Verdict::Invalid);
            next.shape = a == Action::SoftTip ? TipShape::Soft :
                         a == Action::FlatTip ? TipShape::Flat :
                         a == Action::InkTip ? TipShape::Ink : TipShape::Round;
            message = u8"筆先を変更しました";
        }
        const bool changed = !same_brush(tools, next) ||
                             (choose && ctx.session.workspace().tool() != desktop::Control::Brush);
        const auto result = ctx.workspace.select_brush_preset(cmd.expected, next, choose);
        if (result != Verdict::Ready) return denied(result);
        tools = std::move(next);
        return {true, changed, Verdict::Ready, std::move(message)};
    }
    const auto a = entry->action;
    if (a == Action::Stabilization) {
        if (!cmd.value) return denied(Verdict::Invalid);
        const bool changed = ctx.workspace.stabilization() != *cmd.value || tools.stabilization != *cmd.value;
        const auto result = ctx.workspace.set_stabilization(cmd.expected, *cmd.value);
        if (result != Verdict::Ready) return denied(result);
        tools.stabilization = *cmd.value;
        return {true, changed, Verdict::Ready, u8"手ぶれ補正 " + workbench::number(*cmd.value) + u8"%"};
    }
    if (track(a)) {
        if (!cmd.value || *cmd.value < 0 || *cmd.value > 65535) return denied(Verdict::Invalid);
        auto& value = level(a, tools, preview_);
        const bool changed = std::exchange(value, *cmd.value) != *cmd.value;
        const Text label = a == Action::Pickup ? u8"拾う量" :
                           a == Action::Deposit ? u8"塗布量" : u8"模擬筆圧";
        const bool sample_only = a == Action::Pressure || !ctx.workspace.has_paint_settings();
        return {true, changed, Verdict::Ready, label + u8" " + workbench::amount(value) +
                (sample_only ? u8"（見本）" : u8"（原稿と見本）")};
    }
    if (a == Action::Wet) {
        if (!cmd.value || (*cmd.value != 0 && *cmd.value != 1)) return denied(Verdict::Invalid);
        const bool on = *cmd.value != 0;
        if (on && tools.deposition == Deposition::Buildup)
            return {true, false, Verdict::Invalid, u8"ウェット混色は塗り重ねを「均一」にすると選べます"};
        const bool changed = std::exchange(tools.wet, on) != on;
        if (ctx.workspace.has_paint_settings()) {
            const auto message = !on ? u8"前景色だけで描画します" :
                                 tools.pickup ? u8"選択層の色を拾います" : u8"拾う量を上げると混色します";
            return {true, changed, Verdict::Ready, message};
        }
        return {true, changed, Verdict::Ready,
                on ? u8"見本の下地を使います" : u8"見本の混色を切りました"};
    }
    if (cmd.value) return denied(Verdict::Invalid);
    if (a == Action::Vary || a == Action::Opacity || a == Action::Constant) {
        const bool changed = std::exchange(preview_.profile, a) != a;
        const auto message = a == Action::Vary ? (ctx.workspace.has_paint_settings() ? u8"設定どおりの筆圧見本" :
                                                         u8"見本の太さと濃さが筆圧で変わります") :
                             a == Action::Opacity ? u8"見本の太さを固定しました" :
                             u8"見本の筆圧を一定にしました";
        return {true, changed, Verdict::Ready, message};
    }

    if (a < Action::Size2 || a > Action::Size36) return denied(Verdict::Invalid);
    const auto preset = static_cast<gui::Command>(gui::Size2 + id(a) - id(Action::Size2));
    const int diameter = gui::preset_diameter(preset);
    const bool changed = tools.radius_px != diameter / 2 || ctx.workspace.diameter() != diameter;
    if (changed) {
        const auto reply = ctx.workspace.command(preset);
        if (reply.verdict != Verdict::Ready) return denied(reply.verdict);
        if (ctx.workspace.diameter() != diameter) return denied(Verdict::Invalid);
        tools.radius_px = diameter / 2;
        tools.spacing_px = std::min(tools.spacing_px,tools.radius_px);
    }
    return {true, changed, Verdict::Ready, u8"ブラシの太さ " + gui::number(unsigned(diameter)) + u8" px"};
}

Result BrushPanel::route(Context& ctx, Tools& tools, const Input& input) {
    const auto e = input.event;
    const Result consumed{true, false, Verdict::Ready, {}};
    if (e.kind == E::Cancel || e.kind == E::Escape) {
        if (!press_) return {};
        if (input.origin != press_->origin ||
            (e.kind == E::Cancel && e.pointer && e.pointer != press_->pointer))
            return denied(Verdict::Busy);
        press_.reset();
        return consumed;
    }
    if (e.kind == E::Next || e.kind == E::Previous) return {};
    if (!press_ && (e.kind == E::Move || e.kind == E::Up))
        return bounds_.contains(e.x, e.y) ? consumed : Result{};
    if (press_ && (input.origin != press_->origin || e.pointer != press_->pointer ||
                   e.kind == E::Down || e.kind == E::Activate)) return denied(Verdict::Busy);

    const auto status = check(ctx, input.expected, input.origin);
    if (status != Verdict::Ready || presented_ != ctx.target || (press_ && !current(ctx, tools))) {
        press_.reset();
        return denied(status == Verdict::Ready ? Verdict::Stale : status);
    }
    const auto commit = [&](Action action, std::optional<int> value) {
        if (action == Action::WidthPressure) value = !tools.pressure_width;
        if (action == Action::OpacityPressure) value = !tools.pressure_opacity;
        const auto& op = operation(action);
        return execute(ctx, tools, {op.id, input.expected, input.origin, value, op.version});
    };
    if (press_) {
        auto& p = *press_;
        p.inside = p.bounds.contains(e.x, e.y);
        if (track(p.action)) p.value = at(p.action, p.bounds, dpi_, e.x, level(p.action, tools, preview_));
        if (e.kind == E::Move) return consumed;
        const auto held = p;
        press_.reset();
        if (e.kind != E::Up) return denied(Verdict::Invalid);
        if (track(held.action)) return commit(held.action, held.value);
        if (!held.inside || input.id != id(held.action)) return consumed;
        return commit(held.action, held.action == Action::Wet ? std::optional<int>(!tools.wet) : std::nullopt);
    }
    if (!input.id && e.kind == E::Down) return bounds_.contains(e.x, e.y) ? consumed : Result{};
    const auto hit = std::find_if(hits_.begin(), hits_.end(), [&](auto h) { return h.id == input.id; });
    if (hit == hits_.end() || !hit->enabled) return denied(Verdict::Invalid);
    const auto action = static_cast<Action>(input.id);
    if (e.kind == E::Activate) {
        std::optional<int> value;
        if (action == Action::Wet) value = !tools.wet;
        if (track(action)) value = next_stop(action, level(action, tools, preview_));
        return commit(action, value);
    }
    if (e.kind != E::Down || !hit->bounds.contains(e.x, e.y)) return denied(Verdict::Invalid);
    const int pending = track(action) ? at(action, hit->bounds, dpi_, e.x, level(action, tools, preview_)) : 0;
    press_ = Press{action, hit->bounds, e.pointer, input.origin, ctx.target, tools,
                   ctx.workspace.diameter(), ctx.workspace.stabilization(), pending, true};
    return consumed;
}
} // namespace brush_panel
} // namespace slopigment::studio::dockui
