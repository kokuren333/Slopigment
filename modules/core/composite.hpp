// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "modules/core/layer_pixels.hpp"

namespace slopigment::studio::core {
// The manuscript view and local review must use the same layer order and
// opacity rounding. Never use this opaque paper view as a storage source.
inline color::Rgba16 paper_pixel(const LayerModel& layers, int x, int y, color::Rgba16 background = {}) {
    if (x < 0 || y < 0 || x >= layers.width() || y >= layers.height()) return {};
    if (!background.a && !layers.has_color()) {
        const auto g = layers.sample_gray(x, y);
        return {g, g, g, 65535};
    }
    color::Rgba16 result{65535,65535,65535,65535};
    if (background.a) result = color::source_over(background, result);
    for (std::size_t i = 1; i < layers.layer_count(); ++i) {
        const auto info = layers.layer_at(i);
        if (!info.visible || !info.opacity) continue;
        auto p = LayerPixels::at(layers, i).pixel(x, y);
        if (!p.a) continue;
        if (info.opacity != 65535) p = color::mix_swatches({}, p, info.opacity);
        result = color::source_over(p, result);
    }
    return result;
}
} // namespace slopigment::studio::core
