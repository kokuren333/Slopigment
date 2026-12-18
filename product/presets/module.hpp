// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "stroke.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace slopigment::studio::presets {
inline constexpr std::size_t max_bytes = 16 * 1024;
inline constexpr std::size_t max_name_bytes = 128;
inline constexpr std::size_t max_colors = 24;

struct Expression {
    TipShape shape;
    int grain;
    bool pressure_width, pressure_opacity;
    Deposition deposition{Deposition::Uniform}; // v2 keeps the legacy accumulation law.
};

struct Brush {
    int radius_px, stabilization, pickup, deposit;
    bool wet;
    std::optional<Expression> expression{}; // Absent only in raw v1; the registry supplies canonical defaults.
};

struct Preset {
    std::string name; // Display label only, never a file name.
    std::optional<Brush> brush;
    std::vector<std::array<std::uint8_t, 3>> colors; // Ordered sRGB8, no alpha.
};

// A complete, detached v1–v3 candidate or nothing. No I/O or changes to active tools.
[[nodiscard]] std::optional<Preset> parse(std::string_view input);
[[nodiscard]] bool valid_name(std::string_view name);
} // namespace slopigment::studio::presets
