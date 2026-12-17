// SPDX-License-Identifier: Apache-2.0
#include "product/generation/livepaint/paint.hpp"
#include "product/panels/api.hpp"
#include "product/workbench/detail.hpp"

namespace slopigment::studio::livepaint {

bool valid(const dockui::Tools& tools) {
    const auto c = tools.foreground;
    return tools.radius_px > 0 && tools.radius_px <= Canvas::max_radius &&
           dockui::brush_panel::valid_stabilization(tools.stabilization) &&
           tools.pickup >= 0 && tools.pickup <= 65535 &&
           tools.deposit >= 0 && tools.deposit <= 65535 &&
           c.r <= c.a && c.g <= c.a && c.b <= c.a;
}

Verdict BrushInput::select(const dockui::Tools& tools) {
    if (!valid(tools)) return Verdict::Invalid;
    selected_ = generation::Paint{tools.foreground, tools.pickup, tools.deposit, tools.wet};
    return Verdict::Ready;
}

Verdict BrushInput::begin(integration::Session& session) const {
    // A zero-pressure Down reserves the pointer before the document sees
    // Begin. Never move that pending mark onto a newly selected layer.
    const auto& doc = session.document();
    const auto status = check_proposal(doc.target(), target_, doc.drawing() || session.workspace().drawing());
    if (status != Verdict::Ready) return status;
    if (selected_) generation::set_paint(session, *selected_);
    return Verdict::Ready;
}
} // namespace slopigment::studio::livepaint

namespace slopigment::studio::workbench {
Verdict Workspace::select_paint(Target expected, const dockui::Tools& tools) {
    const auto& ui = *impl_;
    const auto status = check_proposal(ui.doc.target(), expected,
        ui.press || ui.menu || ui.request || ui.doc.drawing() || ui.ws.drawing());
    if (status != Verdict::Ready) return status;
    if (ui.stabilization != tools.stabilization) {
        // Reject invalid paint before publishing either part of the selection.
        if (!livepaint::valid(tools)) return Verdict::Invalid;
        const auto result = set_stabilization(expected, tools.stabilization);
        if (result != Verdict::Ready) return result;
    }
    return impl_->services.brush.select(tools);
}

Verdict Workspace::select_brush_preset(Target expected, const dockui::Tools& tools) {
    if (tools.radius_px < 1 || tools.radius_px > 32) return Verdict::Invalid;
    const auto status = select_paint(expected, tools);
    if (status != Verdict::Ready) return status;
    auto& ui = *impl_;
    const int diameter = tools.radius_px * 2;
    if (ui.size != diameter) {
        ui.size = diameter;
        ui.rebuild();
    }
    return Verdict::Ready;
}

bool Workspace::has_paint_settings() const {
    return impl_->services.brush.selected();
}
} // namespace slopigment::studio::workbench
