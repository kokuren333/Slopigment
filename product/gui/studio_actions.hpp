// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "product/workbench/module.hpp"

namespace slopigment::studio::gui {
// Workbench owns the numeric slots. Bind rows by Part and LayerId, not by
// arithmetic on those slots. The three tracks differ from desktop cycling.
inline constexpr Route studio_routes[]{
    local("workbench.Local.FoldBrush", workbench::FoldBrush),
    local("workbench.Local.FoldInspector", workbench::FoldInspector),
    local("workbench.Local.FoldNavigator", workbench::FoldNavigator),
    local("workbench.Local.Fit", workbench::Fit),
    partial({"workbench.Local.Actual","workspace.control","control",workbench::Actual,{},"navigator"}),
    partial({"workbench.Local.ZoomOut","view.wheel","ticks",workbench::ZoomOut,-1}),
    partial({"workbench.Local.ZoomIn","view.wheel","ticks",workbench::ZoomIn,1}),
    unsupported("workbench.Local.Pressure", workbench::Pressure),
    unsupported("workbench.Local.PressureWidth", workbench::PressureWidth),
    unsupported("workbench.Local.SwapTone", workbench::SwapTone),
    partial({"workbench.Local.DocumentInfo","document.state","",workbench::DocumentInfo}),
    {"workbench.Local.Opacity","layer.opacity","opacity",workbench::Opacity},
    local("workbench.Local.PageUp", workbench::PageUp),
    local("workbench.Local.PageDown", workbench::PageDown),
    {"workbench.Local.Tone","color.density","density",workbench::Tone},
    {"workbench.Local.Eye","layer.visible","layer",workbench::Eye},
    {"workbench.Local.Lock","layer.lock","layer",workbench::Lock},
    {"studio.size","brush.set","radius",control(C::Size)},
    {"studio.density","color.density","density",control(C::Color)},
    dockui::brush_panel::stabilization,
    partial({"studio.navigator","view.pan","dx",control(C::Navigator)})
};
static_assert(valid_routes(studio_routes));
inline constexpr Route part_routes[]{
    local("ux.Part.Desktop"),
    {"ux.Part.Create","layer.create","",0},
    {"ux.Part.Select","layer.select","layer",0},
    {"ux.Part.Eye","layer.visible","layer",0},
    {"ux.Part.Lock","layer.lock","layer",0},
    partial({"ux.Part.Less","layer.opacity","opacity",0}),
    {"ux.Part.Opacity","layer.opacity","opacity",0},
    partial({"ux.Part.More","layer.opacity","opacity",0}),
    local("ux.Part.PageUp"),
    local("ux.Part.PageDown"),
    local("ux.Part.Details"),
    local("ux.Part.Back")
};
static_assert(valid_routes(part_routes) && std::size(part_routes)==std::size_t(ux::Part::Back)+1);

// Navigation and pointer edges here belong to the displayed surface only.
// The offline pen API accepts document coordinates, never a screen click.
inline constexpr Route surface_routes[]{
    local("surface.Event.Down"), local("surface.Event.Up"), local("surface.Event.Move"),
    local("surface.Event.Cancel"), local("surface.Event.Next"), local("surface.Event.Previous"),
    local("surface.Event.Activate"), local("surface.Event.Escape")
};
static_assert(valid_routes(surface_routes) && std::size(surface_routes)==std::size_t(surface::Event::Escape)+1);
inline constexpr Route event_fields[]{
    local("surface.Input.kind"), local("surface.Input.x"), local("surface.Input.y"),
    local("surface.Input.pointer"), partial({"gui.Keys.key","workspace.key","key",0}),
    local("gui.Keys.ctrl"), local("gui.Keys.shift"), local("gui.Keys.repeat"),
    partial({"gui.Keys.down","workspace.key","down",0})
};
static_assert(valid_routes(event_fields));

// The catalog describes one parameterized operation. A visible swatch
// resolves to the specific value used by the workbench.
inline constexpr auto swatches = [] {
    std::array<Route,std::size(workbench::tones)> result{};
    for (const auto& r:studio_routes) if (r.button==workbench::Tone) {
        for (Id i=0; i<result.size(); ++i) {
            result[i]=r;
            result[i].button+=i;
            result[i].number=workbench::tones[i];
        }
    }
    return result;
}();
constexpr const Route* studio_route(Id id, ux::Id binding = {}) {
    if (!id) return nullptr;
    if (binding.part==ux::Part::Select) return binding.layer ? button_route(Row) : nullptr;
    if (binding.part==ux::Part::Eye && id!=Visibility) {
        if (!binding.layer) return nullptr;
        id=workbench::Eye;
    }
    if (binding.part==ux::Part::Lock && id!=Lock) {
        if (!binding.layer) return nullptr;
        id=workbench::Lock;
    }
    if (id>=workbench::Tone && id-workbench::Tone<swatches.size()) return &swatches[id-workbench::Tone];
    for (const auto& r:studio_routes) if (id==r.button) return &r;
    if (id && id<=desktop::control_count) return &desktop_controls[id-1].route;
    return button_route(id);
}

template<class Visitor>
void visit_routes(Visitor visit) {
    for (const auto& r:routes) visit(r);
    for (const auto& c:desktop_controls) visit(c.route);
    for (const auto& k:logical_keys) visit(k.route);
    for (const auto& r:key_routes) visit(r);
    for (const auto& r:panel_routes) visit(r);
    for (const auto& r:studio_routes) visit(r);
    for (const auto& r:part_routes) visit(r);
    for (const auto& r:surface_routes) visit(r);
    for (const auto& r:event_fields) visit(r);
}
} // namespace slopigment::studio::gui
