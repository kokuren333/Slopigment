// SPDX-License-Identifier: Apache-2.0
#include "product/panels/selection/detail.hpp"
#include <algorithm>
#include <new>

namespace slopigment::studio::dockui::selection {
namespace {
using E = surface::Event;
using Packet = input::Action;
const Result consumed{true, false, Verdict::Ready, {}};

// Same client pixel centre as Layout::pixel_at. Signed floor extends that
// mapping across the top and left edges without bias or an extra DPI scale.
std::int64_t coordinate(int at, int start, int width, int low, int high) {
    const auto numerator = (2 * (std::int64_t(at) - start) + 1) * (high - low);
    const auto denominator = 2 * std::int64_t(width);
    return low + numerator / denominator - (numerator % denominator < 0);
}
} // namespace

std::optional<Point> Projection::point(int x, int y) const {
    if (!paper.visible() || source.empty()) return {};
    const auto i = coordinate(x, paper.x, paper.width, source.left, source.right);
    const auto j = coordinate(y, paper.y, paper.height, source.top, source.bottom);
    if (i < -lasso::max_coordinate || i > lasso::max_coordinate ||
        j < -lasso::max_coordinate || j > lasso::max_coordinate) return {};
    return Point{static_cast<int>(i), static_cast<int>(j)};
}

bool Projection::same_as(const Projection& other) const {
    const auto& a = source;
    const auto& b = other.source;
    return paper == other.paper && visible == other.visible && a.left == b.left &&
           a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

Projection canvas_projection(const Context& ctx) {
    const auto& layout = ctx.workspace.layout();
    return {layout.paper, layout.visible, {0, 0, layout.document_width, layout.document_height}};
}

void LassoPanel::release() {
    press_.reset();
    points_.clear();
    capture_.release();
    pressure_axis_ = false;
}

void LassoPanel::capture_lost(std::optional<std::uint32_t> pointer) {
    if (press_ && (!pointer || *pointer == press_->pointer)) release();
}

const surface::Action* LassoPanel::hit(surface::Id id) const {
    const auto i = std::ranges::find(hits_, id, &surface::Action::id);
    return i == hits_.end() ? nullptr : &*i;
}

Result LassoPanel::sample(Context& ctx, Tools& tools, int x, int y, bool end, bool include) {
    if (!tools.lasso || !matches(ctx) || press_->token.sequence != sequence_) {
        release();
        return reject(Verdict::Stale);
    }
    bool changed = false;
    if (include) {
        const auto p = press_->projection.point(x, y);
        if (!p) {
            release();
            return failure(Status::Limit);
        }
        if (points_.empty() || points_.back() != *p) {
            if (points_.size() == lasso::max_points) {
                release();
                return failure(Status::Limit);
            }
            try {
                points_.push_back(*p);
            } catch (const std::bad_alloc&) {
                release();
                return failure(Status::Limit);
            }
            changed = true;
        }
    }
    if (!end) return {true, changed, Verdict::Ready, {}};

    // Keep the vertices alive through the synchronous lasso call, but
    // release pointer ownership before entering the common command gate.
    const auto held = *press_;
    press_.reset();
    capture_.release();
    pressure_axis_ = false;
    if (points_.empty()) return consumed;
    const lasso::Contour contour{points_};
    auto r = invoke(ctx, tools, Action::Stage, held.origin, held.token, Stage{{&contour, 1}});
    points_.clear();
    if (r.verdict != Verdict::Ready) notice_ = r.message;
    return r;
}

Result LassoPanel::route(Context& ctx, Tools& tools, const Input& in) {
    const auto& e = in.event;
    if (!valid(in.origin)) return failure(Status::Unsupported);
    if (e.kind == E::Cancel || e.kind == E::Escape) {
        if (press_) {
            if (press_->origin != in.origin || (e.kind == E::Cancel && e.pointer != press_->pointer &&
                (e.pointer || in.id))) return reject(Verdict::Busy);
            release();
            return {true, true, Verdict::Ready, {}};
        }
        if (e.kind == E::Cancel || !pending()) return {};
        const Target expected = in.expected == Target{} && in.origin == Origin::Human
            ? target_ : in.expected;
        return invoke(ctx, tools, Action::Cancel, in.origin, {expected, sequence_});
    }
    if (e.kind != E::Down && e.kind != E::Up && e.kind != E::Move && e.kind != E::Activate)
        return {};
    if (press_) {
        if (press_->canvas || press_->pointer != e.pointer || press_->origin != in.origin ||
            e.kind == E::Down || e.kind == E::Activate) return reject(Verdict::Busy);
    } else if (e.kind == E::Up || e.kind == E::Move || !in.id) return {};

    const Token token = press_ ? press_->token : displayed_;
    const Target expected = in.expected == Target{} && in.origin == Origin::Human
        ? token.target : in.expected;
    const auto verdict = check(ctx, expected);
    if (verdict != Verdict::Ready || !matches(ctx) || token != Token{expected, sequence_}) {
        release();
        return reject(verdict == Verdict::Ready ? Verdict::Stale : verdict);
    }
    if (press_) {
        if (press_->action == Action::Stage)
            return sample(ctx, tools, e.x, e.y, e.kind == E::Up);
        if (e.kind == E::Move) return consumed;
        const auto held = *press_;
        release();
        if (static_cast<surface::Id>(held.action) != in.id || !held.bounds.contains(e.x, e.y))
            return consumed;
        return invoke(ctx, tools, held.action, in.origin, token);
    }

    const auto* item = hit(in.id);
    if (!item || (e.kind == E::Down && !item->bounds.contains(e.x, e.y))) return {};
    if (pending() && mask_->engine.state().owner != in.origin) return reject(Verdict::Busy);
    const auto action = static_cast<Action>(item->id);
    if (!item->enabled || !enabled(action, tools))
        return {true, false, Verdict::Invalid, u8"この操作は現在使えません"};
    if (e.kind == E::Activate) {
        if (action == Action::Stage)
            return {true, false, Verdict::Invalid, u8"原稿上をドラッグして囲みます"};
        return invoke(ctx, tools, action, in.origin, token);
    }
    press_ = Press{action, e.pointer, in.origin, token, item->bounds, false, miniature_};
    if (action != Action::Stage) return consumed;
    notice_.clear();
    return sample(ctx, tools, e.x, e.y, false);
}

Result LassoPanel::canvas(Context& ctx, Tools& tools, const CanvasInput& in) {
    const auto& p = in.event;
    if (!valid(in.origin)) return failure(Status::Unsupported);
    if (p.source != input::Source::Mouse && p.source != input::Source::Pen) return {};
    const bool held = press_ && press_->canvas;
    if (!held && !tools.lasso) return {};
    if (!held && p.action == Packet::Disconnect && ctx.workspace.captured()) return {};
    const auto view = canvas_projection(ctx);
    if (!held && p.action == Packet::Down && !view.visible.contains(p.x, p.y)) return {};
    if (!held && p.action != Packet::Down && p.action != Packet::Disconnect) return {};
    if (held && in.origin != press_->origin) return reject(Verdict::Busy);

    const auto verdict = check(ctx, in.expected);
    if (!press_ && p.action == Packet::Down && verdict == Verdict::Ready) bind(ctx);
    const bool allow = !press_ && enabled(Action::Stage, tools) && verdict == Verdict::Ready;
    const auto accepted = capture_.accept(p, allow);
    if (&ctx.workspace.session() == &ctx.session &&
        (p.action == Packet::Down || p.action == Packet::Disconnect)) ctx.workspace.retire(p);
    if (!accepted) {
        if (verdict != Verdict::Ready) return reject(verdict);
        if (press_ || pending()) return reject(Verdict::Busy);
        if (!allow) return failure(Status::Limit);
        return consumed;
    }
    if (*accepted == Packet::Cancel) {
        release();
        return {true, true, Verdict::Ready, {}};
    }
    if (verdict != Verdict::Ready || (held && (!matches(ctx) ||
        !press_->projection.same_as(view) || press_->token.target != in.expected))) {
        release();
        return reject(verdict == Verdict::Ready ? Verdict::Stale : verdict);
    }
    if (*accepted == Packet::Down) {
        press_ = Press{Action::Stage, p.pointer, in.origin, {in.expected, sequence_},
                       view.visible, true, view};
        notice_.clear();
    }
    const bool end = *accepted == Packet::Up;
    bool include = !end || p.action == Packet::Up;
    if (p.source == input::Source::Pen) {
        pressure_axis_ |= p.pressure_expected || p.pressure.has_value();
        include = !end && (!pressure_axis_ || p.pressure.value_or(0) > 0);
    }
    return sample(ctx, tools, p.x, p.y, end, include);
}

} // namespace slopigment::studio::dockui::selection
