// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "stroke.hpp"
#include <array>
#include <cstddef>
#include <optional>

namespace slopigment::studio::dockui::brush_panel {
// Only brush properties travel with a pen. The document, ink color, palette,
// global density, eraser and pressure calibration are never part of a slot.
struct PenSettings {
    int radius_px, stabilization, pickup, deposit;
    bool wet, pressure_width, pressure_opacity;
    TipShape shape;
    int grain;
    Deposition deposition{Deposition::Uniform};
    bool operator==(const PenSettings&) const = default;
};

inline constexpr std::array<PenSettings, 6> stock{{
    { 6,  0, 0, 65535, false, false, true,  TipShape::Round,  0}, // original
    { 6, 18, 0, 65535, false, true,  true,  TipShape::Ink,    0}, // flexible ink
    { 2, 12, 0, 65535, false, true,  true,  TipShape::Ink,    0}, // fine ink
    { 4,  0, 0, 65535, false, false, true,  TipShape::Round, 85}, // pencil
    {18,  0, 0, 65535, false, false, true,  TipShape::Soft,   0}, // airbrush
    {12,  0, 0, 65535, false, false, true,  TipShape::Flat,   0}  // flat nib
}};
inline constexpr auto file_slot = stock.size();

// Session-local working copies. Save the active values only at a switch:
// edits made outside this panel (including pinned controls) follow the pen.
struct PenBank {
    std::size_t active{};
    std::array<PenSettings, stock.size()> edited = stock;
    std::optional<PenSettings> loaded, original;

    void remember(PenSettings value) {
        if (active < edited.size()) edited[active] = value;
        else loaded = value;
    }
    void load(PenSettings before, PenSettings next) {
        remember(before);
        active = file_slot;
        original = loaded = next;
    }
    [[nodiscard]] std::optional<PenSettings> choose(std::size_t index, PenSettings before, bool reset) {
        if (index > file_slot || (index == file_slot && !original)) return {};
        remember(before);
        active = index;
        if (index == file_slot) return reset ? original : loaded;
        return reset ? stock[index] : edited[index];
    }
};
} // namespace slopigment::studio::dockui::brush_panel
