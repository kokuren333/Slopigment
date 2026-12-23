// SPDX-License-Identifier: Apache-2.0
#include "modules/animation/module.hpp"
#include <iterator>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <utility>

namespace slopigment::studio::animation {
namespace {
Rate normalized(Rate rate) {
    if (!rate.numerator || !rate.denominator)
        throw std::invalid_argument("frame rate must be positive");
    const auto divisor = std::gcd(rate.numerator, rate.denominator);
    return {rate.numerator / divisor, rate.denominator / divisor};
}
bool valid_role(TrackRole role) {
    switch (role) {
        case TrackRole::Background: case TrackRole::Character: case TrackRole::Effects: return true;
    }
    return false;
}
bool valid_kind(ReferenceKind kind) {
    switch (kind) {
        case ReferenceKind::Storyboard: case ReferenceKind::Draft2D: case ReferenceKind::Draft3D: return true;
    }
    return false;
}
}

Timeline::Timeline(std::uint64_t id, int width, int height, Frame frames, Rate rate)
    : id_(id), width_(width), height_(height), frames_(frames), rate_(normalized(rate)) {
    if (!id || !frames) throw std::invalid_argument("invalid timeline");
    // Use the same dimension validation as the document, without allocating pixels.
    Canvas bounds(width, height);
}
std::optional<TrackRole> Timeline::role(TrackId track) const noexcept {
    const auto it = tracks_.find(track);
    if (it == tracks_.end()) return std::nullopt;
    return it->second.role;
}
const std::map<Frame, Exposure>* Timeline::exposures(TrackId track) const noexcept {
    const auto it = tracks_.find(track);
    return it == tracks_.end() ? nullptr : &it->second.exposures;
}
const core::Document* Timeline::document(CelId cel) const noexcept {
    const auto it = cels_.find(cel);
    return it == cels_.end() ? nullptr : it->second.document.get();
}
bool Timeline::protected_cel(CelId cel) const noexcept {
    const auto it = cels_.find(cel);
    return it != cels_.end() && it->second.locked;
}
std::optional<CelTarget> Timeline::target_at(TrackId track, Frame frame) const {
    const auto* items = exposures(track);
    if (!items || frame >= frames_) return std::nullopt;
    auto it = items->upper_bound(frame);
    if (it == items->begin()) return std::nullopt;
    --it;
    if (!it->second.frames.contains(frame)) return std::nullopt;
    return CelTarget{id_, revision_, track, frame, it->second.cel, document(it->second.cel)->target()};
}
std::vector<CelId> Timeline::exposed_cels(Frame frame) const {
    if (frame >= frames_) throw std::invalid_argument("frame outside timeline");
    std::vector<CelId> result;
    result.reserve(tracks_.size());
    for (auto role : {TrackRole::Background, TrackRole::Character, TrackRole::Effects})
        for (const auto& [id, track] : tracks_) {
            if (track.role != role) continue;
            if (const auto target = target_at(id, frame)) result.push_back(target->cel);
        }
    return result;
}
Verdict Timeline::layout_check(std::uint64_t expected) const noexcept {
    if (expected != revision_) return Verdict::Stale;
    if (drawing()) return Verdict::Busy;
    if (revision_ == std::numeric_limits<std::uint64_t>::max()) return Verdict::Invalid;
    return Verdict::Ready;
}
bool Timeline::valid_range(Range frames) const noexcept {
    return frames.begin < frames.end && frames.end <= frames_;
}
Verdict Timeline::add_track(std::uint64_t expected, TrackId track, TrackRole role) {
    if (auto status = layout_check(expected); status != Verdict::Ready) return status;
    if (!track || !valid_role(role) || tracks_.contains(track)) return Verdict::Invalid;
    tracks_.emplace(track, Track{role, {}});
    ++revision_;
    return Verdict::Ready;
}
Verdict Timeline::create_cel(std::uint64_t expected, CelId cel, core::HistoryLimits limits,
                             std::uint64_t document_id, core::ColorCapacity capacity) {
    if (auto status = layout_check(expected); status != Verdict::Ready) return status;
    if (!cel || cels_.contains(cel)) return Verdict::Invalid;
    if (!document_id) document_id = cel;
    for (const auto& [key, value] : cels_)
        if (value.document->target().document == document_id) return Verdict::Invalid;
    cels_.emplace(cel, Cel{std::make_unique<core::Document>(document_id, width_, height_, limits, capacity), false});
    ++revision_;
    return Verdict::Ready;
}
Verdict Timeline::protect(std::uint64_t expected, CelId cel, bool lock) {
    if (auto status = layout_check(expected); status != Verdict::Ready) return status;
    const auto it = cels_.find(cel);
    if (it == cels_.end()) return Verdict::Invalid;
    if (it->second.locked != lock) {
        it->second.locked = lock;
        ++revision_;
    }
    return Verdict::Ready;
}
Verdict Timeline::expose(std::uint64_t expected, TrackId track, Range frames, CelId cel) {
    if (auto status = layout_check(expected); status != Verdict::Ready) return status;
    const auto track_it = tracks_.find(track);
    if (track_it == tracks_.end() || !document(cel) || !valid_range(frames) || protected_cel(cel))
        return Verdict::Invalid;
    auto& items = track_it->second.exposures;
    const auto next = items.lower_bound(frames.begin);
    if ((next != items.end() && next->first < frames.end) ||
        (next != items.begin() && std::prev(next)->second.frames.end > frames.begin))
        return Verdict::Invalid;
    items.emplace(frames.begin, Exposure{frames, cel});
    ++revision_;
    return Verdict::Ready;
}
Verdict Timeline::clear_exposure(std::uint64_t expected, TrackId track, Frame start) {
    if (auto status = layout_check(expected); status != Verdict::Ready) return status;
    const auto track_it = tracks_.find(track);
    if (track_it == tracks_.end()) return Verdict::Invalid;
    auto& items = track_it->second.exposures;
    const auto it = items.find(start);
    if (it == items.end() || protected_cel(it->second.cel)) return Verdict::Invalid;
    items.erase(it);
    ++revision_;
    return Verdict::Ready;
}
Verdict Timeline::add_reference(std::uint64_t expected, Reference reference) {
    if (auto status = layout_check(expected); status != Verdict::Ready) return status;
    if (!valid_range(reference.frames) || !valid_kind(reference.kind) ||
        reference.asset.empty() || reference.asset.size() > 4096) return Verdict::Invalid;
    references_.push_back(std::move(reference));
    ++revision_;
    return Verdict::Ready;
}
Verdict Timeline::edit_check(const CelTarget& expected) const {
    if (!expected.timeline || !expected.document.document) return Verdict::Invalid;
    if (expected.timeline != id_ || expected.layout_revision != revision_) return Verdict::Stale;
    const auto current = target_at(expected.track, expected.frame);
    if (!current || *current != expected) return Verdict::Stale;
    if (drawing()) return Verdict::Busy;
    if (protected_cel(expected.cel)) return Verdict::Invalid;
    return Verdict::Ready;
}
core::Document& Timeline::mutable_document(CelId cel) {
    return *cels_.at(cel).document;
}
core::Result Timeline::ink(CelTarget expected, InkEvent event, Brush brush, core::BrushPaint paint) {
    if (event.event == Event::Begin) {
        if (auto status = edit_check(expected); status != Verdict::Ready) return {status};
    } else {
        if (!active_) return {Verdict::Invalid};
        // A hold can display many frames but the contact belongs to one explicit frame.
        if (*active_ != expected) return {Verdict::Stale};
    }
    auto& doc = mutable_document(expected.cel);
    try {
        const auto result = doc.ink(expected.document, event, brush, paint);
        if (doc.drawing()) active_ = expected;
        else active_.reset();
        return result;
    } catch (...) {
        // Document::ink performs its own rollback; track whether contact survived.
        if (doc.drawing()) active_ = expected;
        else active_.reset();
        throw;
    }
}
core::Result Timeline::undo(CelTarget expected) {
    if (auto status = edit_check(expected); status != Verdict::Ready) return {status};
    return mutable_document(expected.cel).undo(expected.document);
}
core::Result Timeline::redo(CelTarget expected) {
    if (auto status = edit_check(expected); status != Verdict::Ready) return {status};
    return mutable_document(expected.cel).redo(expected.document);
}
Verdict Timeline::create_layer(CelTarget expected) {
    if (auto status = edit_check(expected); status != Verdict::Ready) return status;
    return mutable_document(expected.cel).create_layer(expected.document);
}
Verdict Timeline::select_layer(CelTarget expected, LayerId layer) {
    if (auto status = edit_check(expected); status != Verdict::Ready) return status;
    return mutable_document(expected.cel).select_layer(expected.document, layer);
}
Verdict Timeline::lock_layer(CelTarget expected, bool locked) {
    if (auto status = edit_check(expected); status != Verdict::Ready) return status;
    return mutable_document(expected.cel).set_locked(expected.document, locked);
}
Verdict Timeline::set_visible(CelTarget expected, bool visible) {
    if (auto status = edit_check(expected); status != Verdict::Ready) return status;
    return mutable_document(expected.cel).set_visible(expected.document, visible);
}
Verdict Timeline::set_opacity(CelTarget expected, int opacity) {
    if (auto status = edit_check(expected); status != Verdict::Ready) return status;
    return mutable_document(expected.cel).set_opacity(expected.document, opacity);
}
Verdict Timeline::set_name(CelTarget expected, std::string_view name) {
    if (auto status = edit_check(expected); status != Verdict::Ready) return status;
    return mutable_document(expected.cel).set_name(expected.document, name);
}
} // namespace slopigment::studio::animation
