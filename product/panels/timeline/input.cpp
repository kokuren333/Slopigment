// SPDX-License-Identifier: Apache-2.0
#include "product/panels/timeline/detail.hpp"
#include <algorithm>

namespace slopigment::studio::dockui::timeline {

const Binding* Timeline::Impl::find_control(Id id) const {
    const auto it = std::find_if(bindings.begin(), bindings.end(), [id](const auto& b) {
        return b.hit.id == id;
    });
    return it == bindings.end() ? nullptr : &*it;
}

Id Timeline::Impl::row_at(int x, int y) const {
    for (const auto& b : bindings)
        if (b.hit.enabled && b.hit.id > Row && b.hit.bounds.contains(x, y)) return b.hit.id;
    return 0;
}

std::optional<Request> Timeline::request_for(Id id) const {
    const auto* binding = impl_->find_control(id);
    if (!binding || !binding->hit.enabled) return {};
    return Request{impl_->rendered, impl_->revision, binding->command};
}

Result Timeline::route(Context& c, Tools&, const Input& input) {
    using E = surface::Event;
    const auto& e = input.event;
    auto& ui = *impl_;
    auto& press = ui.capture;
    const auto handled = [](bool repaint = false) { return Result{true, repaint, Verdict::Ready, {}}; };
    // Capture loss has no target or hit requirement. A window-wide cancel
    // can arrive as pointer 0, even after the layer or selection has changed.
    if (e.kind == E::Cancel || e.kind == E::Escape) {
        if (press && e.kind == E::Cancel && e.pointer && press->pointer != e.pointer) return {};
        const bool active = press.has_value() || (e.kind == E::Escape && ui.focus);
        press.reset();
        if (e.kind == E::Escape) ui.focus = 0;
        return active ? handled() : Result{};
    }
    if (!press && (e.kind == E::Move || e.kind == E::Up)) return {};
    if (!press && !input.id && (e.kind == E::Down || e.kind == E::Activate)) return {};
    if (press && (e.kind == E::Down || e.kind == E::Activate || e.kind == E::Next ||
                  e.kind == E::Previous || press->pointer != e.pointer))
        return refused(Verdict::Busy);

    auto verdict = guard(c, input.expected);
    if (verdict == Verdict::Ready && ui.rendered != c.target) verdict = Verdict::Stale;
    if (!valid_origin(input.origin) || (press && press->origin != input.origin)) verdict = Verdict::Invalid;
    if (verdict != Verdict::Ready) {
        press.reset();
        return refused(verdict);
    }
    if (ui.bindings.empty()) {
        press.reset();
        return refused(Verdict::Stale);
    }

    const auto invoke = [&](Id id) {
        const auto request = request_for(id);
        if (!request) return refused(Verdict::Invalid);
        return execute(c, input.origin, *request);
    };
    if (e.kind == E::Activate) return invoke(input.id);
    if (e.kind == E::Next || e.kind == E::Previous) {
        const auto n = ui.bindings.size();
        std::size_t at = 0;
        while (at < n && ui.bindings[at].hit.id != ui.focus) ++at;
        const bool back = e.kind == E::Previous;
        if (at == n) at = back ? 0 : n - 1;
        for (std::size_t i = 0; i < n; ++i) {
            at = (at + (back ? n - 1 : 1)) % n;
            if (ui.bindings[at].hit.enabled) {
                const auto id = ui.bindings[at].hit.id;
                const bool changed = ui.focus != id;
                ui.focus = id;
                return handled(changed);
            }
        }
        return handled();
    }
    if (e.kind == E::Down) {
        const auto* binding = ui.find_control(input.id);
        if (!binding || !binding->hit.enabled || !binding->hit.bounds.contains(e.x, e.y))
            return refused(Verdict::Invalid);
        ui.focus = 0;
        press = Capture{input.id, e.pointer, input.origin, input.id};
        return handled();
    }

    if (!press) return {};
    if (e.kind != E::Up && e.kind != E::Move) {
        press.reset();
        return refused(Verdict::Invalid);
    }
    const Id id = press->id;
    const auto* control = ui.find_control(id);
    Id over = 0;
    if (id > Row) over = ui.row_at(e.x, e.y);
    else if (control && control->hit.bounds.contains(e.x, e.y)) over = id;
    // The host may retain the pressed ID during scrubbing or report the
    // current row. A toolbar drag can never turn into another command.
    if (input.id != id && input.id != over) over = 0;
    if (e.kind == E::Move) {
        const bool moved = press->preview != over;
        press->preview = over;
        return handled(moved);
    }
    press.reset();
    if (!over) return handled();
    return invoke(over);
}

} // namespace slopigment::studio::dockui::timeline
