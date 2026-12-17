// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "product/workbench/module.hpp"
#include "product/panels/brush/pens.hpp"
#include "modules/color/module.hpp"
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>
namespace slopigment::studio::dockui {
struct Context {
    integration::Session& session;
    workbench::Workspace& workspace;
    Target target;
    bool busy{};
};
inline constexpr std::size_t palette_limit = 24;
struct Tools {
    color::Rgba16 foreground{0,0,0,65535};
    int radius_px{4};
    int pickup{0}, deposit{65535}; // 0..65535
    bool wet{}, lasso{};
    int stabilization{}; // 0..100, shared by the brush and eraser. Zero is unfiltered.
    // Local Studio presets only. The immutable 0xRRGGBB list is not document data.
    std::shared_ptr<const std::vector<std::uint32_t>> palette{};
    TipShape shape{TipShape::Round};
    int grain{}; // 0..100
    bool pressure_width{}, pressure_opacity{true};
    brush_panel::PenBank pens{};
    Deposition deposition{Deposition::Uniform};
    int spacing_px{};

    [[nodiscard]] brush_panel::PenSettings pen() const {
        return {radius_px, stabilization, pickup, deposit, wet, pressure_width, pressure_opacity, shape, grain, deposition, spacing_px};
    }
    void apply(brush_panel::PenSettings settings) {
        radius_px = settings.radius_px;
        stabilization = settings.stabilization;
        pickup = settings.pickup;
        deposit = settings.deposit;
        wet = settings.wet;
        pressure_width = settings.pressure_width;
        pressure_opacity = settings.pressure_opacity;
        shape = settings.shape;
        grain = settings.grain;
        deposition = settings.deposition;
        spacing_px = settings.spacing_px;
    }
};
struct Control {
    surface::Action hit;
    gui::Text label;
    std::string operation; // stable dotted identifier
    bool selected{};
};
struct View {
    surface::List paint;
    std::vector<Control> controls;
};
struct Input {
    surface::Input event;
    surface::Id id{}; // local nonzero control id, zero on background
    Origin origin{Origin::Human};
    Target expected{};
};
struct Result {
    bool consumed{}, changed{};
    Verdict verdict{Verdict::Ready};
    gui::Text message;
};
struct Panel {
    virtual ~Panel()=default;
    virtual gui::Text title() const=0;
    // Check before building the view. An ink-only thumbnail can be offscreen
    // today and become visible after resizing or scrolling the same panel.
    virtual bool supports_pixels(const Context&) const { return true; }
    virtual View render(const Context&, const Tools&, surface::Rect, int dpi)=0;
    virtual Result route(Context&, Tools&, const Input&)=0;
};
using Ptr=std::unique_ptr<Panel>;
Ptr make_brush(); Ptr make_color(); Ptr make_layers(); Ptr make_selection();
Ptr make_sprite(); Ptr make_manga(); Ptr make_timeline();
}
