// SPDX-License-Identifier: Apache-2.0
#include "product/panels/sprite/detail.hpp"
#include <algorithm>
#include <limits>
#include <new>
#include <stdexcept>

namespace slopigment::studio::dockui {
using namespace sprite_detail;

namespace {
using E = surface::Event;

Verdict guard(const Context& c, Target expected, std::uint64_t owner) {
    if (&c.workspace.session() != &c.session) return Verdict::Invalid;
    const auto& ink = c.session.document();
    if (c.target != ink.target() || (owner && owner != c.target.document)) return Verdict::Stale;
    return check_proposal(c.target, expected, c.busy || ink.drawing() || c.session.workspace().drawing() ||
                          c.workspace.captured() || c.workspace.pending().has_value());
}

bool valid(Origin origin) {
    return origin == Origin::Human || origin == Origin::Automation || origin == Origin::Assistant;
}

bool valid_axis(int start, int extent) {
    // Even a clipped 1:1 repeat has an unclipped origin. Leave room for
    // those edges and for intermediate zoom calculations in client ints.
    constexpr int pad = 3 * SpritePanel::max_side + 1;
    constexpr int limit = std::numeric_limits<int>::max();
    return extent > 0 && extent <= limit / 4 &&
           start >= std::numeric_limits<int>::min() + pad && start <= limit - pad - extent;
}

Result refused(Verdict v) {
    if (v == Verdict::Busy) return busy();
    if (v == Verdict::Stale) return stale();
    return invalid(u8"対象を確認してください");
}

Slots insertion(int from, int to) {
    Slots order{0, 1, 2, 3, 4, 5};
    if (from < to) std::rotate(order.begin() + from, order.begin() + from + 1, order.begin() + to + 1);
    else std::rotate(order.begin() + to, order.begin() + from, order.begin() + from + 1);
    return order;
}
} // namespace

const Binding* Presentation::find(Id id) const {
    const auto it = std::ranges::find_if(bindings, [=](const Binding& b) { return b.hit.id == id; });
    return it == bindings.end() ? nullptr : &*it;
}

int Presentation::swatch(int x, int y) const {
    for (const auto& b : bindings)
        if (b.op == Op::Select && b.hit.bounds.contains(x, y)) return b.values[0];
    return -1;
}

struct SpritePanel::Impl {
    Editor editor;
    std::uint64_t owner{};
    Presentation shown;
    std::optional<Capture> capture;
    color::Rgba16 foreground{};

    void release() {
        editor.cancel();
        capture.reset();
    }

    template<class Action>
    Result checked(Action action) {
        try {
            return action();
        } catch (const std::bad_alloc&) {
            release();
            return invalid(u8"編集用のメモリが不足しています");
        } catch (const std::logic_error&) {
            release();
            return invalid(u8"文書の状態と操作の上限を確認してください");
        }
    }

    Result commit(const Context& c, Result result) {
        if (result.changed) {
            owner = c.target.document;
            ++editor.state.sequence;
        }
        return result;
    }

    Result execute(const Context& c, Origin origin, Op op, Args args) {
        return commit(c, editor.execute(op, args, origin));
    }

    Result route(const Context& c, const Tools& tools, const Input& in) {
        const auto e = in.event;
        const bool cancel = e.kind == E::Cancel || e.kind == E::Escape;
        if (!valid(in.origin)) return invalid();
        if (capture) {
            // The host may send an unnumbered Cancel on total capture loss.
            const bool lost = e.kind == E::Cancel && !e.pointer && !in.id;
            if (capture->owner != in.origin ||
                (capture->pointer != e.pointer && e.kind != E::Escape && !lost)) return busy();
            if (cancel) {
                release();
                return ready(true);
            }
            if (e.kind != E::Move && e.kind != E::Up) return busy();
        } else {
            if (cancel || e.kind == E::Next || e.kind == E::Previous) return {};
            if (e.kind == E::Move || e.kind == E::Up) return {in.id != 0, false, Verdict::Ready, {}};
            if (e.kind != E::Activate && e.kind != E::Down) return invalid();
            if (!in.id) return {};
        }

        // Unstamped local keyboard events bind to the last presented target.
        const auto expected = in.origin == Origin::Human && in.expected == Target{} ? shown.target : in.expected;
        const auto verdict = guard(c, expected, owner);
        if (verdict != Verdict::Ready || shown.target != c.target || shown.sequence != editor.state.sequence ||
            (capture && capture->expected != c.target)) {
            release();
            return verdict == Verdict::Ready ? stale() : refused(verdict);
        }
        const auto* b = shown.find(capture ? capture->id : in.id);
        if (!b || !b->hit.enabled) {
            release();
            return invalid(u8"この操作は現在使えません");
        }
        const Rect r = b->hit.bounds;
        const bool inside = r.contains(e.x, e.y);
        if (b->op == Op::Color && tools.foreground != foreground) {
            release();
            return stale();
        }
        if (e.kind == E::Activate) return execute(c, in.origin, b->op, b->args());
        if (e.kind == E::Down) {
            if (!inside) return invalid(u8"表示中の項目内で押してください");
            capture = Capture{in.id, e.pointer, in.origin, c.target};
            if (b->op != Op::Stroke) return ready();
            auto result = editor.begin(shown.pixel(r, e), e.pointer);
            if (result.verdict != Verdict::Ready) release();
            return result;
        }
        // Captured Move/Up may carry the original ID, another ID or zero.
        if (b->op == Op::Stroke) {
            const auto p = inside ? std::optional{shown.pixel(r, e)} : std::nullopt;
            const bool changed = editor.move(p);
            if (e.kind == E::Move) return ready(changed);
            capture.reset();
            return commit(c, editor.finish());
        }
        if (e.kind == E::Move) {
            if (b->op != Op::Select) return ready();
            const int drop = shown.swatch(e.x, e.y);
            return ready(std::exchange(capture->drop, drop) != drop);
        }
        capture.reset();
        if (b->op == Op::Select && !inside) {
            const int drop = shown.swatch(e.x, e.y);
            if (drop < 0) return ready();
            return execute(c, in.origin, Op::Reorder, insertion(b->values[0], drop));
        }
        if (!inside) return ready();
        if (b->op == Op::Pick) {
            const auto p = shown.pixel(r, e);
            return execute(c, in.origin, Op::Pick, std::array{p.x, p.y});
        }
        return execute(c, in.origin, b->op, b->args());
    }
};

SpritePanel::SpritePanel() : impl_(std::make_unique<Impl>()) {}
SpritePanel::~SpritePanel() = default;
gui::Text SpritePanel::title() const { return u8"スプライト"; }
const sprite::Document* SpritePanel::document() const noexcept { return impl_->editor.doc.get(); }
SpriteState SpritePanel::state() const noexcept {
    auto result = impl_->editor.state;
    result.captured = impl_->capture.has_value();
    return result;
}

View SpritePanel::render(const Context& c, const Tools& tools, Rect bounds, int dpi) {
    auto& p = *impl_;
    const auto status = guard(c, c.target, p.owner);
    const bool valid_rect = dpi >= 48 && dpi <= 768 &&
                            valid_axis(bounds.x,bounds.width) && valid_axis(bounds.y,bounds.height);
    if (!valid_rect || status != Verdict::Ready || p.shown.target != c.target ||
        p.shown.bounds != bounds || p.shown.dpi != dpi ||
        (p.capture && p.capture->id == Replace && tools.foreground != p.foreground)) p.release();
    p.shown = {bounds, dpi, c.target, p.editor.state.sequence, {}};
    p.foreground = tools.foreground;
    if (!valid_rect || status == Verdict::Stale || status == Verdict::Invalid) return {};
    return paint(p.editor, tools, status == Verdict::Ready, p.capture, p.shown);
}

Result SpritePanel::route(Context& c, Tools& tools, const Input& in) {
    return impl_->checked([&] { return impl_->route(c, tools, in); });
}

std::optional<SpriteCommand> SpritePanel::activation(surface::Id id) const {
    const auto& p = *impl_;
    if (p.capture || p.shown.sequence != p.editor.state.sequence) return std::nullopt;
    const auto* b = p.shown.find(id);
    if (!b || !b->hit.enabled) return std::nullopt;
    return SpriteCommand{p.shown.target, p.shown.sequence, std::string(name(b->op)),
                         {b->args().begin(), b->args().end()}, version};
}

Result SpritePanel::apply(const Context& c, Origin origin, const SpriteCommand& command) {
    auto& p = *impl_;
    if (!valid(origin) || command.version != version) return invalid();
    const auto verdict = guard(c, command.expected, p.owner);
    if (verdict != Verdict::Ready) return refused(verdict);
    if (p.capture) return busy();
    if (command.sequence != p.editor.state.sequence) return stale();
    const auto it = std::ranges::find(names, command.operation);
    if (it == names.end()) return invalid();
    const auto op = static_cast<Op>(it - names.begin());
    return p.checked([&] { return p.execute(c, origin, op, command.args); });
}

std::string_view sprite_operations_json() noexcept { return catalog; }

Ptr make_sprite() { return std::make_unique<SpritePanel>(); }
} // namespace slopigment::studio::dockui
