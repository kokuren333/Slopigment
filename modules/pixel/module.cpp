// SPDX-License-Identifier: Apache-2.0
#include "modules/pixel/module.hpp"

#include <algorithm>
#include <new>
#include <stdexcept>
#include <utility>

namespace slopigment::studio::pixel {
namespace {
using sprite::Document;
using sprite::Index;

Status binding(const Document& doc, Target live, Target proposed) noexcept {
    switch (check_proposal(live, proposed, doc.drawing() || doc.dragging())) {
    case Verdict::Invalid: return Status::InvalidTarget;
    case Verdict::Stale: return Status::Stale;
    case Verdict::Busy: return Status::Busy;
    case Verdict::Ready: break;
    }
    if (live.revision != doc.revision()) return Status::Stale;
    if (std::ranges::find(doc.layers(), live.layer, &sprite::Layer::id) == doc.layers().end())
        return Status::InvalidTarget;
    return Status::Ok;
}

Status unique_slots(std::span<const int> slots, std::size_t count) noexcept {
    if (slots.size() > count) return Status::WrongSize;
    std::array<bool, Document::max_colors> seen{};
    for (const int slot : slots) {
        if (slot < 0 || static_cast<std::size_t>(slot) >= count) return Status::InvalidIndex;
        if (std::exchange(seen[static_cast<Index>(slot)], true)) return Status::DuplicateIndex;
    }
    return Status::Ok;
}

bool valid(Direction direction) noexcept {
    return direction == Direction::Forward || direction == Direction::Inverse;
}
} // namespace

PlanResult prepare(const Document& doc, Target live, Request request,
                   sprite::Access granted, Origin origin) noexcept {
    if (granted != sprite::Access::Read ||
        (origin != Origin::Human && origin != Origin::Assistant && origin != Origin::Automation))
        return {Status::Denied};
    if (request.version != 1 || request.command.valueless_by_exception()) return {Status::Unsupported};
    if (const auto status = binding(doc, live, request.target); status != Status::Ok)
        return {status};

    const auto* order = std::get_if<Reorder>(&request.command);
    const auto slots = order ? order->new_to_old : std::get<Remap>(request.command).old_to_new;
    const auto count = doc.palette().size();
    if (slots.size() != count) return {Status::WrongSize};
    if (const auto status = unique_slots(slots, count); status != Status::Ok) return {status};
    if (const auto status = unique_slots(request.reserved, count); status != Status::Ok)
        return {status};

    PalettePlan plan;
    plan.target_ = live;
    plan.width_ = doc.width();
    plan.height_ = doc.height();
    plan.count_ = count;
    plan.transparent_ = doc.transparent_index();
    for (std::size_t i = 0; i < count; ++i) {
        const auto position = static_cast<Index>(i);
        const auto mapped = static_cast<Index>(slots[i]);
        const auto old_slot = order ? mapped : position;
        const auto new_slot = order ? position : mapped;
        plan.forward_[old_slot] = new_slot;
        plan.inverse_[new_slot] = old_slot;
        plan.before_[old_slot] = doc.palette()[old_slot];
        plan.after_[new_slot] = plan.before_[old_slot];
        if (old_slot != new_slot) plan.identity_ = false;
    }
    if (plan.forward_[plan.transparent_] != plan.transparent_) return {Status::TransparentMoved};
    for (const int slot : request.reserved)
        if (plan.forward_[static_cast<Index>(slot)] != slot) return {Status::ReservedMoved};

    // Like resize, this is a global index edit. Never skip protected content
    // and let the shared palette silently recolor it.
    if (!plan.identity_ && (std::ranges::any_of(doc.layers(), &sprite::Layer::locked) ||
        std::ranges::any_of(doc.frames(), [&](auto f) { return doc.frame_locked(f.id); })))
        return {Status::Locked};

    try {
        plan.holds_ = doc.holds();
        std::ranges::sort(plan.holds_, {}, &sprite::Hold::destination);
        plan.frames_.reserve(doc.frames().size());
        for (const auto frame : doc.frames()) plan.frames_.push_back(frame.id);
        plan.layers_.reserve(doc.layers().size());
        for (const auto layer : doc.layers()) plan.layers_.push_back(layer.id);
        return {Status::Ok, std::move(plan)};
    } catch (const std::bad_alloc&) {
        return {Status::NoMemory};
    }
}

bool PalettePlan::held(sprite::Cell cell) const noexcept {
    return std::ranges::binary_search(holds_, cell, {}, &sprite::Hold::destination);
}

bool PalettePlan::contains(Bounds area) const noexcept {
    return !area.empty() && area.left >= 0 && area.top >= 0 &&
           area.right <= width_ && area.bottom <= height_;
}

Status PalettePlan::check(const Document& doc, Target live) const noexcept {
    if (const auto status = binding(doc, live, target_); status != Status::Ok) return status;
    if (doc.width() != width_ || doc.height() != height_ ||
        doc.transparent_index() != transparent_ || !std::ranges::equal(doc.palette(), before_palette()))
        return Status::Stale;
    return Status::Ok;
}

RegionResult PalettePlan::region(const Document& doc, Target live, sprite::Cell cell,
                                 Bounds area) const noexcept {
    if (const auto status = check(doc, live); status != Status::Ok) return {status};
    if (!contains(area)) return {Status::InvalidRegion};
    try {
        const sprite::Cell source{doc.cell_source(cell), cell.layer};
        RegionEdit edit{source, doc.indices(source, area), {}};
        edit.after = edit.before;
        if (const auto status = remap(edit.after); status != Status::Ok) return {status};
        return {Status::Ok, std::move(edit)};
    } catch (const std::invalid_argument&) {
        return {Status::InvalidCell};
    } catch (const std::length_error&) {
        return {Status::Limit};
    } catch (const std::bad_alloc&) {
        return {Status::NoMemory};
    }
}

Status PalettePlan::remap(sprite::IndexedRegion& region, Direction direction) const noexcept {
    if (!valid(direction)) return Status::Unsupported;
    const auto area = region.area;
    if (!contains(area)) return Status::InvalidRegion;
    const auto pixels = static_cast<std::size_t>(area.right - area.left) *
                        static_cast<std::size_t>(area.bottom - area.top);
    if (pixels > Document::max_preview_pixels) return Status::Limit;
    if (region.indices.size() != pixels) return Status::InvalidRegion;
    for (const auto index : region.indices)
        if (index >= count_) return Status::InvalidIndex;
    const auto& table = direction == Direction::Forward ? forward_ : inverse_;
    for (auto& index : region.indices) index = table[index];
    return Status::Ok;
}

Status PalettePlan::reorder(std::span<color::Rgba16> swatches, Direction direction) const noexcept {
    if (!valid(direction)) return Status::Unsupported;
    if (swatches.size() != count_) return Status::WrongSize;
    const auto& table = direction == Direction::Forward ? forward_ : inverse_;
    std::array<color::Rgba16, Document::max_colors> staged;
    for (std::size_t i = 0; i < count_; ++i) {
        const auto c = swatches[i];
        if (c.r > c.a || c.g > c.a || c.b > c.a) return Status::InvalidColor;
        staged[table[i]] = c;
    }
    std::copy_n(staged.begin(), count_, swatches.begin());
    return Status::Ok;
}

} // namespace slopigment::studio::pixel
