// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "product/panels/color/module.hpp"

namespace slopigment::studio::dockui::picker {
namespace detail {
using color::Rgba16;
using color::Srgba8;
using surface::Rect;
using surface::Id;

[[nodiscard]] Verdict check(const Context&, const Tools&, Target);
[[nodiscard]] Srgba8 rgb(Hsv hsv, int alpha = 255);
[[nodiscard]] Hsv hsv(Srgba8, int fallback_hue = 0);
[[nodiscard]] Rgba16 with_opacity(const Swatch&, std::uint8_t alpha);
[[nodiscard]] int position(int coordinate, int start, int count, int maximum);
[[nodiscard]] std::string_view operation(Id);

// Equal white paper for both orders. The two colored grounds have equal HSV S and V.
struct Patch { Rgba16 base, top; };
[[nodiscard]] std::array<Patch, 5> papers(const State&);
} // namespace detail
} // namespace slopigment::studio::dockui::picker
