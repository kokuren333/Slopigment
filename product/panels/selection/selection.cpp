// SPDX-License-Identifier: Apache-2.0
#include "product/panels/selection/detail.hpp"
#include "selection_catalog.hpp"
#include <algorithm>
#include <limits>
#include <new>

namespace slopigment::studio::dockui::selection {
namespace {
static_assert(std::size(catalog::names) == static_cast<std::size_t>(Action::Review));

std::optional<Action> lookup(std::string_view name) {
    const auto it = std::ranges::find(catalog::names, name);
    if (it == std::end(catalog::names)) return {};
    return static_cast<Action>(1 + (it - std::begin(catalog::names)));
}
} // namespace

bool valid(Origin origin) {
    return origin == Origin::Human || origin == Origin::Assistant || origin == Origin::Automation;
}

std::string_view operation(Action action) noexcept {
    const auto index = static_cast<std::size_t>(action) - 1;
    return index < std::size(catalog::names) ? catalog::names[index] : std::string_view{};
}

std::string_view operations_json() noexcept { return catalog::json; }

Verdict check(const Context& ctx, Target expected) {
    const auto& doc = ctx.session.document();
    if (&ctx.workspace.session() != &ctx.session || ctx.target != doc.target() ||
        ctx.session.workspace().target() != ctx.target) return Verdict::Stale;
    const auto result = check_proposal(ctx.target, expected, ctx.busy || doc.drawing() ||
        ctx.session.workspace().drawing() || ctx.workspace.captured() ||
        ctx.workspace.menu() || ctx.workspace.pending().has_value());
    return result == Verdict::Ready ? doc.check(expected) : result;
}

Result reject(Verdict verdict) {
    switch (verdict) {
    case Verdict::Busy: return {true, false, verdict, u8"進行中の操作を終えてください"};
    case Verdict::Stale: return {true, false, verdict, u8"対象が変わりました。再確認してください"};
    default: return {true, false, Verdict::Invalid, u8"対象層の表示とロックを確認してください"};
    }
}

Result failure(Status status) {
    switch (status) {
    case Status::Busy: return reject(Verdict::Busy);
    case Status::Stale: return reject(Verdict::Stale);
    case Status::Locked: return reject(Verdict::Invalid);
    case Status::Limit: return {true, false, Verdict::Invalid, u8"点数または選択履歴の上限です"};
    case Status::Unsupported: return {true, false, Verdict::Invalid, u8"操作名と引数を確認してください"};
    default: return {true, false, Verdict::Invalid, u8"原稿の中を囲んでください"};
    }
}

bool LassoPanel::matches(const Context& ctx) const {
    return session_ == &ctx.session && target_ == ctx.session.document().target();
}

void LassoPanel::bind(const Context& ctx) {
    if (matches(ctx)) return;
    release();
    if (mask_ && (mask_->current().count || pending()))
        notice_ = u8"対象変更で選択を解除しました";
    else notice_.clear();
    mask_.reset();
    target_ = ctx.target;
    session_ = &ctx.session;
    hits_.clear();
    displayed_ = {};
    detail_ = false;
}

State LassoPanel::state(const Context& ctx) const {
    State out;
    out.token = {ctx.session.document().target(), sequence_};
    out.mode = mode_;
    if (!matches(ctx)) return out;
    out.captured = press_.has_value();
    if (!mask_) return out;
    const auto engine = mask_->engine.state();
    const auto& view = mask_->current();
    out.owner = engine.owner;
    out.bounds = view.bounds;
    out.selected = view.count;
    out.committed = mask_->history[engine.undo_count].count;
    out.undo = engine.undo_count;
    out.redo = engine.redo_count;
    out.detail = detail_ && view.count;
    return out;
}

bool LassoPanel::enabled(Action a, const Tools& tools) const {
    if (a == Action::Review || a == Action::Page) return true;
    if (a == Action::Detail) return mask_ && mask_->current().count;
    if (a == Action::Apply || a == Action::Cancel) return pending();
    if (pending()) return false;
    if ((a == Action::Stage || a == Action::Clear) && mask_ &&
        mask_->engine.state().undo_count >= transform::Selection::max_history) return false;
    if (a == Action::Stage) return tools.lasso;
    if (a == Action::Clear) return mask_ && mask_->current().count;
    if (a == Action::Undo) return mask_ && mask_->engine.state().undo_count;
    if (a == Action::Redo) return mask_ && mask_->engine.state().redo_count;
    return true;
}

Reply LassoPanel::execute(Context& ctx, Tools& tools, const Request& request) {
    const auto finish = [&](Result result) { return Reply{std::move(result), state(ctx)}; };
    const auto action = lookup(request.id);
    if (!action || request.version != catalog::version || !valid(request.origin) ||
        request.arguments.valueless_by_exception() ||
        ((*action == Action::Stage) != std::holds_alternative<Stage>(request.arguments)) ||
        ((*action == Action::Review) != std::holds_alternative<lasso::Review>(request.arguments)))
        return finish(failure(Status::Unsupported));

    const auto a = *action;
    const auto verdict = check(ctx, request.expected.target);
    if (verdict == Verdict::Stale || request.expected.sequence != sequence_)
        return finish(reject(Verdict::Stale));
    if (verdict != Verdict::Ready) return finish(reject(verdict));
    bind(ctx);
    if (press_) return finish(reject(Verdict::Busy));
    if (pending() && mask_->engine.state().owner != request.origin)
        return finish(reject(Verdict::Busy));
    if (!enabled(a, tools)) {
        if (pending()) return finish(reject(Verdict::Busy));
        return finish({true, false, Verdict::Invalid, u8"この操作は現在使えません"});
    }
    if (sequence_ == std::numeric_limits<std::uint64_t>::max() && a != Action::Review)
        return finish(failure(Status::Limit));

    if (!mask_ && (a == Action::Stage || a == Action::Review)) {
        const auto& layers = ctx.session.document().layers();
        try {
            mask_ = std::make_unique<Mask>(layers, target_, Bounds{0, 0, layers.width(), layers.height()});
        } catch (const std::bad_alloc&) {
            return finish(failure(Status::Limit));
        }
    }

    bool changed = true;
    Status status = Status::Ok;
    gui::Text message;
    switch (a) {
    case Action::Lasso:
    case Action::Draw:
        changed = tools.lasso != (a == Action::Lasso);
        tools.lasso = a == Action::Lasso;
        break;
    case Action::Replace:
    case Action::Add:
    case Action::Subtract:
    case Action::Intersect: {
        const Mode next = a == Action::Replace ? Mode::Replace : a == Action::Add ? Mode::Add :
                          a == Action::Subtract ? Mode::Subtract : Mode::Intersect;
        changed = !tools.lasso || mode_ != next;
        mode_ = next;
        tools.lasso = true;
        break;
    }
    case Action::Page:
    case Action::Detail:
        changed = detail_ != (a == Action::Detail);
        detail_ = a == Action::Detail;
        break;
    case Action::Stage:
        status = mask_->stage(request.origin, {std::get<Stage>(request.arguments).contours, mode_});
        break;
    case Action::Clear:
        status = mask_->clear(request.origin);
        break;
    case Action::Cancel:
        message = u8"仮選択を取り消しました";
        status = mask_->edit(request.origin, transform::Cancel{});
        break;
    case Action::Apply:
        message = u8"選択を確定しました。原画は保持";
        status = mask_->edit(request.origin, transform::Commit{});
        break;
    case Action::Undo:
        message = u8"選択を一つ戻しました";
        status = mask_->edit(request.origin, transform::Undo{});
        break;
    case Action::Redo:
        message = u8"選択をやり直しました";
        status = mask_->edit(request.origin, transform::Redo{});
        break;
    case Action::Review: {
        auto reply = lasso::execute(mask_->engine, mask_->engine.state().token, request.origin,
                                    std::get<lasso::Review>(request.arguments), mask_->live());
        if (reply.status == Status::Invalid || reply.status == Status::Limit)
            return finish({true, false, Verdict::Invalid, u8"読取範囲・面積と比較条件を確認してください"});
        if (reply.status != Status::Ok) return finish(failure(reply.status));
        return {{true, false, Verdict::Ready, {}}, state(ctx), reply.region, reply.selected,
                std::move(reply.pixels), reply.comparison};
    }
    }
    if (status != Status::Ok) return finish(failure(status));
    if (changed) ++sequence_;
    notice_ = message;
    return finish({true, changed, Verdict::Ready, std::move(message)});
}

Result LassoPanel::invoke(Context& ctx, Tools& tools, Action action, Origin origin,
                          Token expected, Arguments args) {
    return execute(ctx, tools, {expected, origin, operation(action), catalog::version, args}).result;
}
} // namespace slopigment::studio::dockui::selection

namespace slopigment::studio::dockui {
Ptr make_selection() { return std::make_unique<selection::LassoPanel>(); }
} // namespace slopigment::studio::dockui
