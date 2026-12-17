// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "product/shared/surface.hpp"
#include <cstdint>
#include <functional>
#include <string_view>

namespace slopigment::studio::theme {

// Original 8x8 masks for actions outside the desktop tool rails, MSB first.
namespace glyph {
inline constexpr desktop::Glyph page   {0x7c,0x46,0x47,0x49,0x5d,0x49,0x41,0x7f};
inline constexpr desktop::Glyph open   {0x70,0x88,0xfe,0x82,0x9f,0xa1,0xc2,0x7e};
inline constexpr desktop::Glyph save   {0xfe,0xa5,0xa5,0xbd,0x81,0xbd,0xa5,0xff};
inline constexpr desktop::Glyph export_file{0x08,0x1c,0x2a,0x08,0x08,0x81,0x81,0xff};
inline constexpr desktop::Glyph grid   {0xff,0x91,0x91,0xff,0x9f,0x9f,0x9f,0xff};
inline constexpr desktop::Glyph frames {0xfc,0x84,0xbf,0xa5,0xa5,0xfd,0x21,0x3f};
inline constexpr desktop::Glyph close  {0xc3,0x66,0x3c,0x18,0x18,0x3c,0x66,0xc3};
}

enum class Contrast { Standard, High };
struct Colors {
    std::uint32_t panel, face, selected, disabled, edge, ink, muted;
};

// Append in paint order. All rectangles are half-open device pixels in the
// supplied workspace layout. Text is a whole UTF-8 line, centred in its box.
struct CyberSprite {
    Contrast contrast{};
    // Optional single-line advance in pixels at the given text height.
    std::function<int(std::u8string_view, int)> measure{};
    [[nodiscard]] Colors colors() const;
    void panel(surface::List&, surface::Rect) const;
    // False leaves the list untouched. Buttons may use just the glyph if narrow.
    [[nodiscard]] bool label(surface::List&, const desktop::Layout&, surface::Rect,
                             std::u8string_view, bool enabled = true) const;
    [[nodiscard]] bool button(surface::List&, const desktop::Layout&, surface::Action,
                              surface::Id focus, std::u8string_view, desktop::Glyph = {},
                              bool selected = false) const;
    // Leaves the canvas alone, including when the canvas has keyboard focus.
    void workspace(surface::List&, const desktop::Workspace&, bool show_focus = true) const;
};

} // namespace slopigment::studio::theme
