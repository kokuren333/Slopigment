// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "product/gui/action_contract.hpp"

namespace slopigment::studio::dockui::brush_panel {
// Stable panel-local IDs. Even diameters are the Workspace convention.
enum class Action : surface::Id {
    Size2 = 1, Size4, Size8, Size12, Size20, Size36,
    Vary = 10, Opacity, Constant, Pressure,
    Wet = 20, Pickup, Deposit, Stabilization,
    Standard = 30, Ink, Fine, Pencil, Airbrush, Flat, Imported, ResetPen,
    Grain = 40, WidthPressure, OpacityPressure, RoundTip, SoftTip, FlatTip, InkTip,
    Uniform = 48, Buildup, Crossing, LibraryPrevious, LibraryNext
};

// The pinned slider is a second presentation of the brush panel operation.
// A presentation key in the GUI panel range keeps it distinct from the
// dock's dynamically assigned App key when both are on screen. As for
// studio.size, the GUI source and the callable operation have distinct IDs.
inline constexpr gui::Route stabilization{
    "studio.stabilization", "brush.stabilization", "value",
    gui::PanelBase + surface::Id(Action::Stabilization)};
inline constexpr auto stabilization_label = u8"手ぶれ補正";
inline constexpr int max_stabilization = 100;
inline constexpr bool valid_stabilization(int value) {
    return value >= 0 && value <= max_stabilization;
}

// The dock, the pinned slider and the offline session use the same
// absolute setting. No document edit, proposal or history entry is created.
struct SetStabilization {
    Target expected;
    int value;

    [[nodiscard]] constexpr Verdict check(Target current, bool busy) const {
        const auto status = check_proposal(current, expected, busy);
        if (status != Verdict::Ready) return status;
        return valid_stabilization(value) ? Verdict::Ready : Verdict::Invalid;
    }
};
} // namespace slopigment::studio::dockui::brush_panel
