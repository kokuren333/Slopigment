// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "product/panels/brush/pens.hpp"
#include <array>
#include <string_view>
#include <utility>

namespace assistant::profiles {
using namespace std::literals::string_view_literals;
using slopigment::TipShape;
namespace studio = slopigment::studio::dockui::brush_panel;

inline constexpr std::array names{"standard"sv, "g"sv, "fine"sv, "pencil"sv, "airbrush"sv, "flat"sv};
static_assert(names.size() == studio::stock.size());
inline constexpr std::array shapes{
    std::pair{"round"sv, TipShape::Round}, std::pair{"ink"sv, TipShape::Ink},
    std::pair{"soft"sv, TipShape::Soft}, std::pair{"flat"sv, TipShape::Flat}
};
} // namespace assistant::profiles
