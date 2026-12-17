// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "product/generation/api.hpp"

namespace slopigment::studio::livepaint {
inline std::uint32_t display_rgb(color::Rgba16 pixel, bool ink) {
    if (ink) return ((pixel.r + 128u) / 257u) * 0x010101u;
    const auto c = color::to_srgb8(pixel);
    return (unsigned(c.r) << 16) | (unsigned(c.g) << 8) | c.b;
}

// Leave existing black ink at its Gray16 display value during the first
// color stroke. A neutral foreground with actual RGB still needs sRGB encoding.
inline bool ink_only(const core::Document& doc, color::Rgba16 c, int x, int y) {
    if (c.r != c.g || c.r != c.b) return false;
    if (!c.r || c.r == 65535) return true;
    const auto& layers = doc.layers();
    for (std::size_t i = 1; i < layers.layer_count(); ++i) {
        const auto info = layers.layer_at(i);
        if (!info.visible || !info.opacity) continue;
        const auto p = core::LayerPixels::at(layers, i).pixel(x,y);
        if (p.r || p.g || p.b) return false;
    }
    return true;
}

} // namespace slopigment::studio::livepaint
