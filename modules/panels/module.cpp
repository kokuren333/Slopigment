// SPDX-License-Identifier: Apache-2.0
#include "detail.hpp"
#include "panels_guide.hpp"
#include <limits>
#include <new>
#include <stdexcept>
#include <utility>

namespace slopigment::studio::panels {

std::span<const Operation> operations() noexcept { return detail::catalog; }
std::string_view operation_guide() noexcept { return detail::guide; }
std::string_view status_id(Status status) noexcept { return detail::name(status); }

Editor::Editor(const LayerModel& layers, Target target, Page page)
    : layers_(layers), token_{target} {
    if (binding(target) != Status::Ok)
        throw std::invalid_argument("panel target must identify the selected editable layer");
    auto layout = std::make_shared<Layout>();
    layout->width_px = layers.width();
    layout->height_px = layers.height();
    layout->page = page;
    if (detail::rebuild(*layout) != Status::Ok)
        throw std::invalid_argument("invalid panel page or safe area");
    history_.reserve(max_history + 1);
    history_.push_back(std::move(layout));
}

State Editor::state() const noexcept {
    return {token_, owner_, cursor_, history_.size() - 1 - cursor_};
}

Status Editor::binding(Target target) const noexcept {
    if (!target.document || !target.layer) return Status::Invalid;
    if (token_.target.document != target.document || token_.target.layer != target.layer ||
        target.revision < token_.target.revision || target.layer != layers_.selected_id())
        return Status::Stale;
    if (!history_.empty() && (history_[cursor_]->width_px != layers_.width() ||
                              history_[cursor_]->height_px != layers_.height()))
        return Status::Stale;
    for (std::size_t i = 1; i < layers_.layer_count(); ++i) {
        const auto layer = layers_.layer_at(i);
        if (layer.id == target.layer)
            return layer.visible && layer.opacity ? Status::Ok : Status::Locked;
    }
    return Status::Stale;
}

Status Editor::synchronize(Target live, ExternalChange change) noexcept {
    if (change != ExternalChange::NewEdit && change != ExternalChange::HistoryTraversal)
        return Status::Invalid;
    if (preview_) return Status::Busy;
    const auto status = binding(live);
    if (status != Status::Ok) return status;
    if (live.revision > token_.target.revision) {
        token_.target = live;
        if (change == ExternalChange::NewEdit) history_.resize(cursor_ + 1);
    }
    return Status::Ok;
}

Reply Editor::failure(Status status) const noexcept {
    return {status, state(), {}};
}

Reply Editor::execute_named(Token expected, Origin origin, std::string_view id,
                            std::uint32_t version, const Command& command, Live live) {
    if (command.valueless_by_exception()) return failure(Status::Invalid);
    const auto& op = operations()[command.index()];
    if (op.id != id || op.version != version) return failure(Status::Unsupported);
    return execute(expected, origin, command, live);
}

Reply Editor::execute(Token expected, Origin origin, const Command& command, Live live) {
    if (command.valueless_by_exception() ||
        (origin != Origin::Human && origin != Origin::Assistant && origin != Origin::Automation))
        return failure(Status::Invalid);
    if (!expected.target.document || !expected.target.layer) return failure(Status::Invalid);
    if (expected != token_) return failure(Status::Stale);
    const bool read = std::holds_alternative<Inspect>(command) ||
                      std::holds_alternative<CheckArea>(command) || std::holds_alternative<Pick>(command);
    const bool cancel = std::holds_alternative<Cancel>(command);
    const bool commit = std::holds_alternative<Commit>(command);
    // A local discard must remain possible after losing the layer, a
    // revision change or pen-down. It never changes the document.
    if (!cancel) {
        switch (check_proposal(live.target, expected.target, live.drawing && !read)) {
        case Verdict::Invalid: return failure(Status::Invalid);
        case Verdict::Stale: return failure(Status::Stale);
        case Verdict::Busy: return failure(Status::Busy);
        case Verdict::Ready: break;
        }
        const auto status = binding(live.target);
        if (status != Status::Ok) return failure(status);
        if (!read && live.locked) return failure(Status::Locked);
    }
    if (!read) {
        if (owner_ && *owner_ != origin && !(origin == Origin::Human && (cancel || commit)))
            return failure(Status::Busy);
        if (preview_ && (std::holds_alternative<Undo>(command) || std::holds_alternative<Redo>(command)))
            return failure(Status::Busy);
        constexpr auto last = std::numeric_limits<std::uint64_t>::max();
        // Reserve a sequence number for discarding a pending proposal.
        if (!cancel && (token_.target.revision == last || token_.sequence >= last - 1))
            return failure(Status::Limit);
    }
    try {
        return run(origin, command);
    } catch (const std::bad_alloc&) {
        return failure(Status::Limit);
    }
}

Reply Editor::run(Origin origin, const Command& command) {
    const auto committed = history_[cursor_];
    const auto visible = preview_ ? preview_ : committed;
    if (const auto* inspect = std::get_if<Inspect>(&command)) {
        const auto& source = inspect->committed ? committed : visible;
        if (!inspect->clip) return {Status::Ok, state(), source};
        auto result = std::make_shared<Layout>(*source);
        detail::clip(*result, *inspect->clip);
        return {Status::Ok, state(), std::move(result)};
    }
    if (const auto* area = std::get_if<CheckArea>(&command)) {
        const auto& source = area->committed ? committed : visible;
        const auto status = detail::check_area(*source, *area);
        if (status != Status::Ok) return failure(status);
        return {Status::Ok, state(), source};
    }
    if (const auto* pick = std::get_if<Pick>(&command)) {
        const auto& source = pick->committed ? committed : visible;
        Reply reply{Status::Ok, state(), source};
        const auto status = detail::pick(*source, *pick, reply.hit);
        if (status != Status::Ok) return failure(status);
        return reply;
    }

    Bounds dirty;
    if (std::holds_alternative<Commit>(command) || std::holds_alternative<Cancel>(command)) {
        if (!preview_) return failure(Status::NoPreview);
        dirty = detail::damage(*committed, *preview_);
        if (std::holds_alternative<Commit>(command) && *committed != *preview_) {
            // Capacity was reserved at construction. Only a real commit
            // forks history, never a preview, a failed edit or a cancel.
            history_.resize(cursor_ + 1);
            if (history_.size() == max_history + 1) history_.erase(history_.begin());
            history_.push_back(preview_);
            cursor_ = history_.size() - 1;
            ++token_.target.revision;
        }
        preview_.reset();
        owner_.reset();
    } else if (std::holds_alternative<Undo>(command) || std::holds_alternative<Redo>(command)) {
        const bool undo = std::holds_alternative<Undo>(command);
        if (undo ? cursor_ == 0 : cursor_ + 1 == history_.size()) return failure(Status::NoHistory);
        cursor_ = undo ? cursor_ - 1 : cursor_ + 1;
        dirty = detail::damage(*committed, *history_[cursor_]);
        ++token_.target.revision;
    } else {
        auto candidate = std::make_shared<Layout>(*visible);
        const auto status = detail::change(*candidate, command, next_id_);
        if (status != Status::Ok) return failure(status);
        if (*candidate == *visible) return {Status::Ok, state(), visible};
        dirty = detail::damage(*visible, *candidate);
        if (std::holds_alternative<Split>(command)) next_id_ += 2;
        preview_ = std::move(candidate);
        owner_ = origin;
    }
    ++token_.sequence;
    return {Status::Ok, state(), preview_ ? preview_ : history_[cursor_], dirty};
}

} // namespace slopigment::studio::panels
