// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "modules/color/module.hpp"
#include "modules/contract.hpp"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace slopigment::studio::blend {

inline constexpr std::size_t max_pixels = color::Surface::max_side;
inline constexpr std::size_t max_layers = 256;

enum class Mode { Normal, Multiply, Screen };
enum class Paper { Transparent, FixedWhite };

// All input spans describe the same run of document pixels, left to right.
// IDs are unique ink IDs. A missing mask reveals the entire layer.
struct LayerSpan {
    LayerInfo info{};
    std::span<const color::Rgba16> pixels{};
    Mode mode{Mode::Normal};
    std::optional<std::span<const std::uint16_t>> mask{}; // 0 hides, 65535 reveals
    std::optional<LayerId> clip_base{}; // nearest preceding unclipped ink layer
};

struct Command {
    Target target{}; // document, revision and selected ink at capture
    std::span<const LayerSpan> layers{}; // bottom to top, excluding paper
    Paper paper{Paper::Transparent};
    Origin origin{Origin::Human};
};

enum class Status {
    Ok, InvalidTarget, Stale, InvalidOrigin, InvalidPaper, Limit, InvalidLayer,
    InvalidClip, InvalidMode, SizeMismatch, Overlap, InvalidPixel
};

// The host supplies the current target and a dedicated output span. Keep
// inputs stable for the call. All pixels and supplied masks must have the
// output length, even on hidden layers. Errors leave the output untouched.
// Clipped layers change colour inside the base's effective alpha, never its
// coverage. The base mode composites that group onto the backdrop once.
[[nodiscard]] Status composite_span(Target live, const Command& command,
                                    std::span<color::Rgba16> output) noexcept;

struct Operation {
    std::string_view id;
    unsigned version;
    std::string_view purpose_ja;
    decltype(&composite_span) invoke;
    std::string_view spec; // UTF-8 JSON, including examples and recovery
};

[[nodiscard]] std::span<const Operation> operations() noexcept;

} // namespace slopigment::studio::blend
