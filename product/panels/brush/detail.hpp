// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "product/panels/brush/module.hpp"
#include "product/workbench/detail.hpp"

namespace slopigment::studio::dockui::brush_panel {
inline surface::Id id(Action action) { return static_cast<surface::Id>(action); }
inline bool track(Action action) {
    return action == Action::Pickup || action == Action::Deposit || action == Action::Pressure ||
           action == Action::Stabilization || action == Action::Grain;
}
inline bool same_brush(const Tools& a, const Tools& b) {
    return a.pen() == b.pen() && a.foreground == b.foreground && a.pens.active == b.pens.active;
}
inline int px(int dip, int dpi) { return (dip * dpi + 48) / 96; }
inline surface::Rect rail(surface::Rect hit, int dpi) {
    const int pad = px(5, dpi);
    return workbench::side(hit, pad, hit.width - 2 * pad);
}
inline int maximum(Action action) {
    return action == Action::Stabilization || action == Action::Grain ? 100 : 65535;
}
inline int thumb(int span, int value, int limit) {
    return int((std::int64_t(span) * std::clamp(value, 0, limit) + limit / 2) / limit);
}
inline int& level(Action a, Tools& tools, Preview& preview) {
    if (a == Action::Stabilization) return tools.stabilization;
    if (a == Action::Grain) return tools.grain;
    if (a == Action::Pickup) return tools.pickup;
    if (a == Action::Deposit) return tools.deposit;
    return preview.pressure;
}
inline constexpr std::array<gui::View, 7> pen_names{
    u8"標準", u8"Gペン", u8"丸ペン", u8"鉛筆", u8"エアブラシ", u8"平筆", u8"読込"
};
static_assert(pen_names.size() == file_slot + 1);
static_assert(surface::Id(Action::Imported) - surface::Id(Action::Standard) == file_slot);
[[nodiscard]] Verdict check(const Context&, Target expected, Origin);
[[nodiscard]] const Operation& operation(Action);
} // namespace slopigment::studio::dockui::brush_panel
