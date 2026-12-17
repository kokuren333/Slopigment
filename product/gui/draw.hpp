// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "product/gui/gui.hpp"
#include "product/workbench/module.hpp"
#include <algorithm>

namespace slopigment::studio::gui {
using surface::List;
using Color = std::uint32_t;
// Standalone backing store and explicit Studio readback. Never used for SLPJ.
Bounds render_pixels(const api::Session&, Bounds, std::span<std::uint16_t> gray,
                     std::span<Color> rgb, api::RequestId preview = 0);
constexpr Color white = 0xffffff, ice = 0xfafafa, pale = 0xeff1f3, panel = 0xf4f5f6;
constexpr Color ink = 0x24272b, blue = 0x235b9c, cyan = 0xd8e8fc, sky = 0xc6c6c6;
constexpr Color muted = 0x60666e, warning = 0x913b2e;
inline int right(Rect r) { return r.x + r.width; }
inline int bottom(Rect r) { return r.y + r.height; }
inline Rect inset(Rect r, int n) { return {r.x+n, r.y+n, r.width-2*n, r.height-2*n}; }
inline Rect clip(Rect a, Rect b) {
    const int x = std::max(a.x, b.x), y = std::max(a.y, b.y);
    return {x, y, std::max(0, std::min(right(a), right(b))-x),
                  std::max(0, std::min(bottom(a), bottom(b))-y)};
}
inline void fill(List& list, Rect r, Color rgb) {
    if (r.visible()) list.push_back({surface::Op::Fill, r, rgb});
}
inline void outline(List& list, Rect r, Color rgb) {
    if (r.visible()) list.push_back({surface::Op::Outline, r, rgb});
}
inline void label(List& list, Rect r, View value, Color rgb = ink) {
    if (r.visible() && !value.empty()) list.push_back({surface::Op::Text, r, rgb, Text(value)});
}
inline Rect offset(Rect r, int top) { r.y += top; return r; }
inline bool menu(Page p) { return p == Page::File || p == Page::Edit || p == Page::ViewMenu || p == Page::AI; }
} // namespace slopigment::studio::gui
