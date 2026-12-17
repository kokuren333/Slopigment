// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "modules/color/module.hpp"
#include "modules/contract.hpp"
#include "modules/sprite/module.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <ranges>
#include <span>
#include <string_view>
#include <variant>
#include <vector>

namespace slopigment::studio::pixel {

// Keep untrusted slot numbers wide until after range and uniqueness checks.
// All spans in a request are borrowed only for prepare().
struct Reorder {
    static constexpr std::string_view id = "pixel.palette.reorder.plan";
    std::span<const int> new_to_old;
};
struct Remap {
    static constexpr std::string_view id = "pixel.palette.remap.plan";
    std::span<const int> old_to_new;
};
struct Request {
    Target target;
    std::variant<Reorder, Remap> command;
    std::span<const int> reserved{}; // additional fixed slots, zero-based
    std::uint32_t version{1};
};

enum class Direction { Forward, Inverse };
enum class Status {
    Ok, Unsupported, Denied, InvalidTarget, Stale, Busy, Locked,
    WrongSize, InvalidIndex, DuplicateIndex, TransparentMoved, ReservedMoved,
    InvalidCell, InvalidRegion, InvalidColor, Limit, NoMemory
};
// Keys of the embedded catalogue, independent of enum ordinals.
[[nodiscard]] std::string_view status_id(Status status) noexcept;

struct RegionEdit {
    sprite::Cell source; // always the independent cel, even for a held request
    sprite::IndexedRegion before, after;
};
struct RegionResult {
    Status status;
    std::optional<RegionEdit> edit{};
};
struct PlanResult;

// One permutation for the entire sprite. A caller can request bounded
// rectangles without flattening frames or materializing empty cels.
class PalettePlan {
public:
    [[nodiscard]] Target target() const noexcept { return target_; }
    [[nodiscard]] sprite::Index transparent_index() const noexcept { return transparent_; }
    [[nodiscard]] bool identity() const noexcept { return identity_; }
    [[nodiscard]] std::span<const sprite::Index> old_to_new() const noexcept {
        return {forward_.data(), count_};
    }
    [[nodiscard]] std::span<const sprite::Index> new_to_old() const noexcept {
        return {inverse_.data(), count_};
    }
    [[nodiscard]] std::span<const sprite::Rgba> before_palette() const noexcept {
        return {before_.data(), count_};
    }
    [[nodiscard]] std::span<const sprite::Rgba> after_palette() const noexcept {
        return {after_.data(), count_};
    }
    // Borrowed, lazy traversal in frame order, then bottom to top. Holds
    // are never independent writes. Keep the plan alive during traversal.
    [[nodiscard]] auto sources() const & {
        return std::views::iota(std::size_t{}, frames_.size() * layers_.size())
             | std::views::transform([this](std::size_t i) {
                   return sprite::Cell{frames_[i / layers_.size()], layers_[i % layers_.size()]};
               })
             | std::views::filter([this](sprite::Cell cell) { return !held(cell); });
    }
    auto sources() const && = delete;
    [[nodiscard]] std::span<const sprite::Hold> holds() const noexcept { return holds_; }

    // Single writer. Recheck the live binding at each read and before adoption.
    [[nodiscard]] Status check(const sprite::Document& doc, Target live) const noexcept;
    [[nodiscard]] RegionResult region(const sprite::Document& doc, Target live,
                                      sprite::Cell cell, Bounds area) const noexcept;

    // Transform caller-owned data only. Any failure leaves the entire input intact.
    [[nodiscard]] Status remap(sprite::IndexedRegion& region,
                               Direction direction = Direction::Forward) const noexcept;
    [[nodiscard]] Status reorder(std::span<color::Rgba16> swatches,
                                 Direction direction = Direction::Forward) const noexcept;

private:
    friend PlanResult prepare(const sprite::Document&, Target, Request, sprite::Access, Origin) noexcept;
    PalettePlan() = default;
    [[nodiscard]] bool held(sprite::Cell cell) const noexcept;
    [[nodiscard]] bool contains(Bounds area) const noexcept;

    Target target_{};
    int width_{}, height_{};
    std::size_t count_{};
    sprite::Index transparent_{};
    bool identity_{true};
    std::array<sprite::Index, sprite::Document::max_colors> forward_{}, inverse_{};
    std::array<sprite::Rgba, sprite::Document::max_colors> before_{}, after_{};
    std::vector<sprite::FrameId> frames_;
    std::vector<LayerId> layers_;
    std::vector<sprite::Hold> holds_;
};

struct PlanResult {
    Status status;
    std::optional<PalettePlan> plan{};
};

// The host supplies live, granted (Read) and origin independently of the request.
// The target layer anchors the selection. The palette is shared across all layers.
[[nodiscard]] PlanResult prepare(const sprite::Document& doc, Target live, Request request,
                                 sprite::Access granted, Origin origin) noexcept;
[[nodiscard]] std::string_view operations_json() noexcept;

} // namespace slopigment::studio::pixel
