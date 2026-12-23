// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "modules/animation/module.hpp"
#include <span>

namespace slopigment::studio::animation {
// Premultiplied linear RGBA16. Render the requested in-bounds half-open region
// with pixel 0 at (region.left, region.top), top-down rows. The last row does
// not require trailing padding. Reject invalid frame, region, stride or
// insufficient storage before writing. No implicit paper, no references,
// no layer mutation, no cached frame. Reads include provisional ink.
// The caller serializes this read with timeline writes, as with Document.
void render_frame(const Timeline&, Frame, Bounds region,
                  std::span<color::Rgba16> output, std::size_t stride_pixels);
[[nodiscard]] color::Rgba16 frame_pixel(const Timeline&, Frame, int x, int y);
}
