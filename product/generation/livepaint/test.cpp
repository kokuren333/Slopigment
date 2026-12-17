// SPDX-License-Identifier: Apache-2.0
#ifdef NDEBUG
#error "image_livepaint requires active checks"
#endif
#include "product/generation/api.hpp"
#include "product/gui/probe.hpp"
#include "product/panels/brush/module.hpp"
#include "product/panels/color/module.hpp"
#include "product/panels/host/host.hpp"
#include "test_support.hpp"
#include "tools/assistant/json.hpp"
#include <chrono>
#include <iostream>
#include <thread>
#include <vector>

namespace slopigment::studio::livepaint_test {
void input_tests();
namespace {
using namespace gui::probe;
using color::Rgba16;
using generation::composite;
using generation::has_color;
using generation::layer_pixel;
using gui::App;
using gui::Key;
using surface::Rect;
using assistant::Json;
namespace dock = dockui;
namespace wb = workbench;
constexpr Rgba16 red{65535,0,0,65535}, black{0,0,0,65535}, white{65535,65535,65535,65535};

Json inspect(App& app) {
    return assistant::parse(app.dock_json(R"({"version":1,"op":"dock.inspect"})"));
}

Json invocation(App& app, std::string_view op) {
    const auto state = inspect(app);
    for (const auto& c : state.at("controls").list()) {
        if (c.at("operation").str() == op) return c.at("invoke");
    }
    throw std::runtime_error("missing dock invocation " + std::string(op));
}

void send(App& app, const Json& request, std::string_view expected = "ready") {
    const auto out = assistant::parse(app.dock_json(assistant::dump(request),Origin::Automation));
    CHECK(out.at("verdict").str() == expected);
    CHECK(out.at("changed").flag() == (expected == "ready"));
}

Rect control(const App& app, std::string_view op) {
    for (const auto& item : app.dock()->items()) {
        if (item.local && item.operation == op) {
            CHECK(item.action.enabled && item.action.bounds.visible());
            CHECK(app.bounds(item.action.id) == item.action.bounds);
            return item.action.bounds;
        }
    }
    throw std::runtime_error("missing dock control " + std::string(op));
}

void choose_red(App& app) {
    click(app,dock::tab(dock::Kind::Color));
    const auto r = control(app,"dock.color.sv");
    mouse(app,A::Down,r.x,r.y);
    mouse(app,A::Update,r.x+r.width-1,r.y);
    CHECK(app.dock()->captured() && app.dock()->tools().foreground == black);
    mouse(app,A::Up,r.x+r.width-1,r.y,false);
    CHECK(!app.dock()->captured() && app.dock()->tools().foreground == red);
}

unsigned screen_pixel(const gui::Frame& frame, int x, int y) {
    for (const auto& image : frame.images) {
        const auto b = image.bounds;
        if (!b.contains(x,y)) continue;
        const int stride = image.stride ? image.stride : b.width;
        const auto i = std::size_t((y-b.y)*stride + x-b.x + image.source_x);
        CHECK(i < image.pixels.size());
        return image.pixels[i];
    }
    throw std::runtime_error("no paint damage at contact");
}

void preset_import() {
    const auto good = gui::Path(u8"冬の 色.slpreset");
    const auto bad = gui::Path(u8"旧版.slpreset");
    const auto oversized = gui::Path(u8"大き過ぎる.slpreset");
    const std::string valid = R"({"version":1,"name":"Winter","brush":{"radius_px":17,"stabilization":37,"pickup":18000,"deposit":32000,"wet":true},"colors":["#AA1133","#0044CC"]})";
    const std::string invalid = R"({"version":4,"name":"Future","colors":["#FFFFFF"]})";
    const auto tip = gui::Path(u8"紙目 平筆.SLPRESET");
    const auto colors = gui::Path(u8"色のみ.slpreset");
    const auto malformed = gui::Path(u8"未対応の筆先.slpreset");
    const std::string expressive = R"({"version":2,"name":"Flat","brush":{
        "radius_px":8,"stabilization":0,"pickup":0,"deposit":65535,"wet":false,
        "shape":"flat","grain":35,"pressure_width":true,"pressure_opacity":false}})";
    const std::string palette_only = R"({"version":2,"name":"Palette","colors":["#FE5678"]})";
    const std::string invalid_tip = R"({"version":2,"name":"Bad","colors":["#ABCDEF"],"brush":{
        "radius_px":20,"stabilization":10,"pickup":0,"deposit":65535,"wet":false,
        "shape":"image","grain":20,"pressure_width":false,"pressure_opacity":true}})";
    const auto layer = gui::Path(u8"重なり テスト.slpreset");
    const auto conflict = gui::Path(u8"混色と蓄積.slpreset");
    const std::string buildup = R"({"version":3,"name":"Layering","brush":{
        "radius_px":6,"stabilization":0,"pickup":0,"deposit":65535,"wet":false,
        "shape":"round","grain":0,"pressure_width":false,"pressure_opacity":true,"deposition":"buildup"}})";
    const std::string bad_layering = R"({"version":3,"name":"Conflict","colors":["#000000"],"brush":{
        "radius_px":3,"stabilization":0,"pickup":0,"deposit":65535,"wet":true,
        "shape":"round","grain":0,"pressure_width":false,"pressure_opacity":true,"deposition":"buildup"}})";
    gui::Services services;
    int reads = 0;
    services.files.read = [&](const gui::Path& path, std::size_t limit) {
        ++reads;
        CHECK(limit == 16384 && (path == good || path == bad || path == oversized ||
                                  path == tip || path == colors || path == malformed || path == layer || path == conflict));
        if (path == oversized) return projectui::Buffer(limit+1, ' ');
        const auto& raw = path == good ? valid : path == tip ? expressive :
                          path == colors ? palette_only : path == malformed ? invalid_tip :
                          path == layer ? buildup : path == conflict ? bad_layering : invalid;
        return projectui::Buffer(raw.begin(),raw.end());
    };
    App app(services);
    CHECK(app.dock() && app.workbench());
    const auto& doc = app.session().document();
    const auto original = doc.target();
    const auto open = [&] {
        click(app,gui::FileMenu);
        click(app,gui::OpenFile);
        CHECK(app.picker() == gui::Format::Open);
    };
    open(); app.picked({});
    CHECK(reads == 0 && !app.dock()->tools().palette);
    const auto settle = [&] {
        const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (app.reading() && std::chrono::steady_clock::now() < end) {
            app.poll();
            std::this_thread::yield();
        }
        CHECK(!app.reading());
    };
    open(); app.picked(good);
    CHECK(app.reading());
    app.key({Key::Escape}); // Cancel before polling, even if the worker already finished.
    settle();
    CHECK(!app.dock()->tools().palette && doc.target() == original);
    const int initial_reads = reads;
    open(); app.picked(good);
    CHECK(app.reading());
    settle();
    CHECK(reads == initial_reads+1 && !app.picker() && app.dock()->state().active == dock::Kind::Color);
    const auto& settings = app.dock()->tools();
    CHECK(app.diameter() == 34 && app.workbench()->stabilization() == 37);
    CHECK(settings.radius_px == 17 && settings.wet && settings.pickup == 18000 && settings.deposit == 32000);
    CHECK(settings.foreground == black);
    CHECK(settings.palette && *settings.palette == std::vector<std::uint32_t>{0xAA1133,0x0044CC});
    const auto palette = settings.palette;
    const auto color_box = control(app,"dock.color.palette.select");
    mouse(app,A::Down,x(color_box),y(color_box));
    mouse(app,A::Up,x(color_box),y(color_box),false);
    CHECK(app.dock()->tools().foreground == color::from_srgb8({0xAA,0x11,0x33,255}));
    open(); app.picked(bad);
    settle();
    CHECK(reads == initial_reads+2 && app.diameter() == 34 && app.dock()->tools().palette == palette);
    open(); app.picked(oversized);
    settle();
    CHECK(reads == initial_reads+3 && app.diameter() == 34 && app.dock()->tools().palette == palette);
    CHECK(doc.target() == original && !doc.undo_depth() && !app.unsaved());

    const auto load = [&](const gui::Path& path) {
        open(); app.picked(path); settle();
        CHECK(doc.target() == original && !doc.undo_depth() && !app.unsaved());
    };
    const auto current = settings.foreground;
    // Settings changed in the workbench may not have been painted into
    // the dock yet. A fast Open must not lose edits to the previous slot.
    click(app,dock::tab(dock::Kind::Brush));
    click(app,control(app,"brush.pen.flat"));
    click(app,control(app,"brush.shape.soft"));
    click(app,gui::Size4);
    click(app,gui::EditMenu);
    click(app,wb::PressureWidth);
    click(app,wb::Pressure);
    CHECK(app.diameter() == 4 && app.workbench()->pressure_width_enabled());
    CHECK(!app.workbench()->pressure_enabled());
    load(tip);
    CHECK(app.dock()->state().active == dock::Kind::Brush && settings.palette == palette);
    click(app,control(app,"brush.pen.flat"));
    CHECK(settings.shape == TipShape::Soft && settings.radius_px == 2 && app.diameter() == 4);
    CHECK(settings.pressure_width && !settings.pressure_opacity);
    click(app,control(app,"brush.pen.imported"));
    CHECK(settings.pens.active >= dock::brush_panel::file_slot && settings.pens.original() == settings.pen());
    const auto first_tip = settings.pen();
    CHECK(app.diameter() == 16 && !settings.wet && settings.shape == TipShape::Flat && settings.grain == 35);
    CHECK(app.workbench()->pressure_width_enabled() && !app.workbench()->pressure_enabled());
    load(malformed);
    CHECK(settings.pens.original() == first_tip && settings.pen() == first_tip);
    CHECK(settings.palette == palette && settings.shape == TipShape::Flat && settings.grain == 35);
    CHECK(app.diameter() == 16 && settings.pressure_width && !settings.pressure_opacity);
    // Legacy bytes have canonical pressure settings on every entry point.
    load(good);
    CHECK(settings.shape == TipShape::Round && settings.grain == 0);
    CHECK(!app.workbench()->pressure_width_enabled() && app.workbench()->pressure_enabled());
    load(tip);
    load(colors);
    CHECK(settings.pens.active >= dock::brush_panel::file_slot && settings.pens.original() == first_tip);
    CHECK(settings.pen() == first_tip);
    CHECK(settings.palette && *settings.palette == std::vector<std::uint32_t>{0xFE5678});
    CHECK(settings.foreground == current && settings.shape == TipShape::Flat && settings.grain == 35);
    CHECK(settings.pressure_width && !settings.pressure_opacity && app.diameter() == 16);

    load(layer);
    CHECK(settings.deposition == Deposition::Buildup && !settings.wet && settings.radius_px == 6);
    CHECK(settings.pens.original() == settings.pen());
    const auto colors_before = settings.palette;
    load(conflict);
    CHECK(settings.deposition == Deposition::Buildup && !settings.wet && settings.radius_px == 6);
    CHECK(settings.palette == colors_before && settings.pens.original() == settings.pen());
    load(colors);
    CHECK(settings.deposition == Deposition::Buildup && settings.foreground == current);
    load(tip);
    CHECK(settings.deposition == Deposition::Uniform && settings.pen() == first_tip);

    // Use the loaded flat tip through the actual canvas, not just the preview.
    click(app,wb::Actual);
    const auto paper = app.workbench()->layout().visible;
    const int u = x(paper), v = y(paper);
    const auto at = app.workbench()->layout().pixel_at(u,v).value();
    pen(app,A::Down,u,v);
    pen(app,A::Up,u,v,0,11,false);
    CHECK(doc.undo_depth() == 1 && layer_pixel(doc,original.layer,at.x+5,at.y).a > 0);
    CHECK(layer_pixel(doc,original.layer,at.x,at.y+5) == Rgba16{});
    app.key({Key::Z,true});
    CHECK(!doc.undo_depth() && layer_pixel(doc,original.layer,at.x+5,at.y) == Rgba16{});
}

void preset_catalog() {
    using presets::custom_limit;
    gui::Services services;
    const auto path = [&](std::size_t i) { return gui::Path{gui::utf8("pen" + std::to_string(i) + ".slpreset")}; };
    services.files.read = [&](const gui::Path& file, std::size_t limit) {
        CHECK(limit == presets::max_bytes);
        for (std::size_t i=0; i<=custom_limit+1; ++i) {
            if (file != path(i)) continue;
            const auto radius = i == custom_limit+1 ? 2 : i+2; // Last file duplicates pen0.
            auto raw = std::string(R"({"version":3,"name":"Synthetic pen )") + std::to_string(i) +
                       R"(","brush":{"radius_px":)" + std::to_string(radius) + R"(,"stabilization":0,
                         "pickup":0,"deposit":65535,"wet":false,"shape":"round","grain":0,
                         "pressure_width":false,"pressure_opacity":true,"deposition":"uniform"})";
            if (i >= custom_limit) raw += R"(,"colors":["#234567"])";
            raw += "}";
            return projectui::Buffer(raw.begin(),raw.end());
        }
        throw std::runtime_error("unknown fixture");
    };
    App app(services);
    app.resize({970,620,96});
    const auto& doc = app.session().document();
    const auto base = doc.target();
    const auto& tools = app.dock()->tools();
    const auto open = [&](std::size_t i) {
        click(app,gui::FileMenu);
        click(app,gui::OpenFile);
        CHECK(app.picker() == gui::Format::Open);
        app.picked(path(i));
        const auto end = std::chrono::steady_clock::now()+std::chrono::seconds(5);
        while (app.reading() && std::chrono::steady_clock::now() < end) {
            app.poll();
            std::this_thread::yield();
        }
        CHECK(!app.reading() && !app.unsaved() && doc.target() == base && !doc.undo_depth());
    };
    const auto tap = [&](std::string_view op) {
        (void)app.paint();
        click(app,control(app,op));
    };
    open(0);
    const std::string first(tools.pens.active_id());
    CHECK(first.starts_with("user-v1-") && tools.radius_px == 2);
    tap("brush.shape.soft"); // An edit does not change the registration ID.
    CHECK(tools.shape == TipShape::Soft && tools.pens.active_id() == first);
    for (std::size_t i=1; i<custom_limit; ++i) open(i);
    auto state = inspect(app);
    const auto catalog = state.at("brush_catalog").list();
    CHECK(state.at("brush_capacity").as_int() == int(custom_limit));
    CHECK(catalog.size() == presets::stock.size()+custom_limit);
    CHECK(catalog.front().at("id").str() == "standard" && catalog.front().at("stock").flag());
    CHECK(catalog.at(presets::stock.size()).at("id").str() == first);
    CHECK(catalog.back().at("selected").flag() && !catalog.back().at("stock").flag());
    const auto last = state.at("tools").at("pen_id").str();
    CHECK(last != first && tools.pens.active_id() == last);
    tap("brush.library.next"); // Browse wraps; no application until middle click.
    CHECK(tools.pens.active_id() == last && inspect(app).at("brush_candidate").str() == first);
    tap("brush.library.previous");
    CHECK(inspect(app).at("brush_candidate").str() == last);
    tap("brush.library.next");
    tap("brush.pen.imported");
    CHECK(tools.pens.active_id() == first && tools.shape == TipShape::Soft && tools.radius_px == 2);
    tap("brush.pen.flat");
    CHECK(tools.pens.active_id() == "flat");
    open(custom_limit); // New entry + palette is a single rejected transaction at capacity.
    CHECK(tools.pens.active_id() == "flat" && !tools.palette);
    CHECK(contains(app.paint(true),u8"登録できるブラシは12本"));
    open(custom_limit+1); // Canonical duplicate is selectable at capacity without replacing its label.
    CHECK(tools.pens.active_id() == first && tools.shape == TipShape::Soft);
    CHECK(tools.palette && *tools.palette == std::vector<std::uint32_t>{0x234567});
    state = inspect(app);
    CHECK(state.at("brush_catalog").list().size() == catalog.size());
    CHECK(state.at("brush_catalog").list().at(presets::stock.size()).at("label").str() == "Synthetic pen 0");
    click(app,dock::tab(dock::Kind::Brush));
    tap("brush.pen.reset");
    CHECK(tools.pens.active_id() == first && tools.shape == TipShape::Round && tools.radius_px == 2);
    CHECK(doc.target() == base && !app.unsaved() && !doc.undo_depth());
}

void studio_color() {
    App app;
    CHECK(app.dock() && app.workbench());
    const auto& ui = *app.workbench();
    CHECK(&app.session() == &ui.session());
    const auto& doc = app.session().document();
    const auto initial = doc.target();
    click(app,dock::Open);
    CHECK(app.dock()->state().open);
    choose_red(app);
    CHECK(doc.target() == initial && !doc.undo_depth() && !has_color(doc));
    CHECK(inspect(app).at("ink_format").str() == "gray16");
    CHECK(app.bounds(wb::Actual).visible());
    click(app,wb::Actual);
    CHECK(ui.zoom() == 1);
    const auto paper = ui.layout().visible;
    const int u = x(paper), v = y(paper);
    const auto at = ui.layout().pixel_at(u,v).value();
    const auto pixel = [&] { return layer_pixel(doc,initial.layer,at.x,at.y); };
    const auto flat = [&] { return composite(doc,at.x,at.y); };
    CHECK(screen_pixel(app.paint(),u,v) == 0xffffff);
    pen(app,A::Down,u,v);
    CHECK(doc.drawing() && ui.inking() && pixel() == red && flat() == red);
    CHECK(doc.target() == initial && !doc.undo_depth() && !app.unsaved());
    CHECK(screen_pixel(app.paint(),u,v) == 0xff0000);
    app.capture_lost(11);
    CHECK(!doc.drawing() && !ui.captured() && pixel() == Rgba16{} && flat() == white);
    CHECK(!has_color(doc) && doc.target() == initial && !doc.undo_depth());
    CHECK(screen_pixel(app.paint(),u,v) == 0xffffff);
    pen(app,A::Down,u,v);
    pen(app,A::Update,u+10,v);
    pen(app,A::Up,u+10,v,0,11,false);
    CHECK(!doc.drawing() && doc.undo_depth() == 1 && app.unsaved());
    CHECK(pixel() == red && composite(doc,at.x+10,at.y) == red);
    CHECK(screen_pixel(app.paint(),u,v) == 0xff0000);
    app.key({Key::Z,true});
    CHECK(!has_color(doc) && !doc.undo_depth() && doc.redo_depth() == 1);
    CHECK(pixel() == Rgba16{} && flat() == white);
    CHECK(screen_pixel(app.paint(),u,v) == 0xffffff);
    app.key({Key::Y,true});
    CHECK(doc.undo_depth() == 1 && !doc.redo_depth() && pixel() == red && flat() == red);
    CHECK(screen_pixel(app.paint(),u,v) == 0xff0000);
    CHECK(inspect(app).at("ink_format").str() == "rgba16");
    click(app,gui::FileMenu);
    CHECK(app.bounds(wb::DocumentInfo).visible());
    click(app,wb::DocumentInfo);
    CHECK(contains(app.paint(),u8"カラー・RGBA 16 bit"));
    app.key({Key::Escape});
    // A finished color stroke must be safe to leave on screen while
    // switching tabs, including panels whose previews are ink-only.
    const auto saved = doc.target();
    for (const auto k : {dock::Kind::Brush, dock::Kind::Layers, dock::Kind::Selection,
                        dock::Kind::Timeline, dock::Kind::Sprite, dock::Kind::Manga, dock::Kind::Color}) {
        click(app,dock::tab(k));
        CHECK(app.dock()->state().active == k);
        const auto frame = app.paint();
        if (k == dock::Kind::Layers || k == dock::Kind::Selection)
            CHECK(contains(frame,u8"カラー層のプレビューは未対応です"));
        if (k == dock::Kind::Timeline) {
            send(app,invocation(app,"timeline.create"),"invalid");
            CHECK(contains(app.paint(),u8"カラー層のコマ記録は未対応です"));
        }
        CHECK(doc.target() == saved && pixel() == red && flat() == red);
    }
}

void studio_pressure_width() {
    App app;
    const auto& ui = *app.workbench();
    const auto& doc = app.session().document();
    click(app,wb::Actual);
    click(app,gui::Size20);
    click(app,gui::EditMenu);
    CHECK(app.bounds(wb::PressureWidth).visible() && !ui.pressure_width_enabled());
    click(app,wb::PressureWidth);
    CHECK(ui.pressure_width_enabled() && ui.pressure_enabled() && !app.unsaved());
    click(app,wb::Pressure);
    CHECK(!ui.pressure_enabled() && ui.pressure_width_enabled());
    const auto paper = ui.layout().visible;
    const int u = x(paper), v = y(paper);
    const auto at = ui.layout().pixel_at(u,v).value();
    pen(app,A::Down,u,v,1);
    pen(app,A::Up,u,v,0,11,false);
    const auto& ink = doc.layers().canvas(1);
    CHECK(ink.alpha(at.x,at.y) == 65535 && !ink.alpha(at.x,at.y+2));
    mouse(app,A::Down,u+30,v);
    mouse(app,A::Up,u+30,v,false);
    CHECK(ink.alpha(at.x+30,at.y+8) == 65535 && !ink.alpha(at.x+15,at.y));
    CHECK(doc.undo_depth() == 2);
}

void closed_dock() {
    App app;
    const auto& doc = app.session().document();
    const auto& ui = *app.workbench();
    const auto target = doc.target();
    click(app,dock::Open);
    choose_red(app);
    send(app,invocation(app,"dock.color.opacity"));
    const Rgba16 tint = color::from_srgb8({255,0,0,230});
    CHECK(app.dock()->tools().foreground == tint);
    const auto alpha = control(app,"dock.color.opacity");
    mouse(app,A::Down,alpha.x,y(alpha));
    app.key({Key::Escape});
    CHECK(!app.dock()->captured() && app.dock()->tools().foreground == tint);
    click(app,dock::Close);
    CHECK(!app.dock()->state().open && doc.target() == target);
    click(app,wb::Actual);
    click(app,wb::Pressure);
    CHECK(!ui.pressure_enabled() && !inspect(app).at("pressure_enabled").flag());
    const auto paper = ui.layout().visible;
    const int u = x(paper), v = y(paper);
    const auto at = ui.layout().pixel_at(u,v).value();
    pen(app,A::Down,u,v,0);
    CHECK(!doc.drawing() && ui.inking());
    pen(app,A::Update,u,v,1);
    CHECK(layer_pixel(doc,1,at.x,at.y) == tint);
    app.key({Key::Escape});
    CHECK(!doc.drawing() && !ui.inking() && !has_color(doc) && doc.target() == target);
    pen(app,A::Down,u,v,1);
    pen(app,A::Up,u,v,0,11,false);
    CHECK(layer_pixel(doc,1,at.x,at.y) == tint && doc.undo_depth() == 1);
    const auto flat = color::source_over(tint,white);
    CHECK(composite(doc,at.x,at.y) == flat);
    const auto display = color::to_srgb8(flat);
    CHECK(screen_pixel(app.paint(),u,v) == (0xff0000u | unsigned(display.g)<<8 | display.b));
    click(app,dock::Open);
    CHECK(app.dock()->tools().foreground == tint);
}

// A single small pixel window covers the two contacts, their edges and gaps.
std::vector<Rgba16> patch(const core::Document& doc, int x, int y) {
    std::vector<Rgba16> result;
    for (int dy=-2; dy<=2; ++dy) for (int dx=-2; dx<=11; ++dx) {
        const auto raw = layer_pixel(doc,doc.target().layer,x+dx,y+dy);
        const auto flat = composite(doc,x+dx,y+dy);
        CHECK(flat == color::source_over(raw,white));
        result.insert(result.end(),{raw,flat});
    }
    return result;
}

std::vector<Rgba16> dock_stroke(bool activate) {
    App app;
    const auto& doc = app.session().document();
    const auto& ui = *app.workbench();
    const auto& tools = app.dock()->tools();
    CHECK(tools.foreground == black && !tools.wet && !tools.pickup && tools.deposit == 65535);
    app.key({Key::D,true});
    click(app,wb::Actual);
    CHECK(ui.zoom() == 1);
    const auto tap = [&](std::string_view op) {
        if (activate) send(app,invocation(app,op));
        else click(app,control(app,op));
    };
    tap("brush.size.px2");
    CHECK(ui.diameter() == 2 && tools.radius_px == 1);
    if (activate) {
        click(app,dock::tab(dock::Kind::Color));
        const auto token = invocation(app,"dock.color.sv");
        send(app,token);
        send(app,token,"stale");
    } else choose_red(app);
    const auto paper = ui.layout().visible;
    const int u=x(paper), v=y(paper);
    const auto at = ui.layout().pixel_at(u,v).value();
    const auto prior = invocation(app,"dock.color.swap");
    click(app,paper);
    CHECK(doc.undo_depth() == 1 && layer_pixel(doc,1,at.x,at.y) == red);
    send(app,prior,"stale");
    CHECK(tools.foreground == red);
    tap("dock.color.swap");
    CHECK(tools.foreground == black);
    click(app,dock::tab(dock::Kind::Brush));
    tap("brush.wet");
    CHECK(contains(app.paint(),u8"拾う量を上げると混色します"));
    for (auto op : {"brush.pickup","brush.deposit"}) {
        if (activate) {
            if (tools.deposit == 65535 && std::string_view(op) == "brush.deposit") tap(op);
            tap(op);
        }
        tap(op);
    }
    CHECK(tools.wet && tools.pickup == 32768 && tools.deposit == 32768);
    // Cancel a drag to full flow. The pressure strip only changes the sample.
    const auto deposit = control(app,"brush.deposit");
    mouse(app,A::Down,deposit.x+deposit.width-1,y(deposit));
    CHECK(app.mouse_captured() && tools.deposit == 32768);
    app.capture_lost();
    CHECK(tools.deposit == 32768 && !app.mouse_captured());
    const auto pressure = control(app,"brush.preview.pressure");
    mouse(app,A::Down,pressure.x,y(pressure));
    mouse(app,A::Up,pressure.x,y(pressure),false);
    const auto state = inspect(app);
    CHECK(state.at("pressure_enabled").flag() && state.at("density_percent").as_int() == 100);
    CHECK(contains(app.paint(),u8"模擬筆圧は見本用"));
    const auto change = invocation(app,"brush.deposit");
    const auto metrics = ui.counters();
    const auto expected = doc.target();
    pen(app,A::Down,u,v,0);
    CHECK(ui.inking() && !doc.drawing());
    send(app,change,"busy");
    pen(app,A::Update,u,v,512);
    CHECK(doc.drawing() && app.session().workspace().owner() == 11);
    CHECK(layer_pixel(doc,1,at.x,at.y) == Rgba16{53247,0,0,65535});
    const auto dab = app.paint();
    CHECK(dab.foreground.empty() && dab.background.empty() && dab.images.size() == 1);
    CHECK(dab.images.front().bounds.width < 10 && dab.images.front().bounds.height < 10);
    send(app,change,"busy");
    pen(app,A::Update,u+9,v,1024,16);
    app.capture_lost(16);
    CHECK(ui.inking() && layer_pixel(doc,1,at.x+9,at.y) == Rgba16{});
    pen(app,A::Update,u+9,v);
    CHECK(layer_pixel(doc,1,at.x+9,at.y) == Rgba16{8192,0,0,32768});
    const auto during = patch(doc,at.x,at.y);
    CHECK(doc.target() == expected && doc.undo_depth() == 1 && tools.deposit == 32768);
    pen(app,A::Up,u+9,v,0,11,false);
    const auto after = ui.counters();
    CHECK(after.ink_packets == metrics.ink_packets + 4);
    CHECK(after.builds == metrics.builds && after.full_frames == metrics.full_frames);
    CHECK(after.measurements == metrics.measurements && after.ui_pixels == metrics.ui_pixels);
    CHECK(after.thumbnails == metrics.thumbnails && after.brush_strips == metrics.brush_strips);
    CHECK(after.source_pixels - metrics.source_pixels < 100);
    CHECK(!ui.inking() && !doc.drawing() && doc.undo_depth() == 2);
    CHECK(patch(doc,at.x,at.y) == during);
    send(app,change,"stale");
    app.key({Key::Z,true});
    CHECK(doc.undo_depth() == 1 && layer_pixel(doc,1,at.x,at.y) == red);
    CHECK(layer_pixel(doc,1,at.x+9,at.y) == Rgba16{});
    app.key({Key::Y,true});
    CHECK(patch(doc,at.x,at.y) == during);
    return during;
}

void typed_parity() {
    const auto expected = dock_stroke(false);
    CHECK(dock_stroke(true) == expected);

    integration::Session session(15,14,5);
    wb::Workspace ui(session);
    CHECK(ui.activate(wb::Actual).verdict == Verdict::Ready && ui.zoom() == 1);
    const auto& doc = session.document();
    dock::Tools tools;
    dock::Context ctx{session,ui,doc.target()};
    dock::picker::ColorPanel picker;
    dock::brush_panel::BrushPanel brush;
    const auto set = [&](auto command) {
        CHECK(picker.execute(ctx,tools,Origin::Assistant,ctx.target,command).result.verdict == Verdict::Ready);
    };
    const auto adjust = [&](std::string_view op, std::optional<int> value = {}) {
        CHECK(brush.execute(ctx,tools,{op,ctx.target,Origin::Assistant,value}).verdict == Verdict::Ready);
    };
    adjust("brush.size.px2");
    set(dock::picker::Set{255,0,0,255});
    CHECK(ui.select_paint(ctx.target,tools) == Verdict::Ready);
    const auto page = ui.layout().paper;
    ui.route({surface::Event::Down,page.x+2,page.y+2,8});
    CHECK(ui.route({surface::Event::Up,page.x+2,page.y+2,8}).committed && ui.idle());
    CHECK(layer_pixel(doc,1,2,2) == red);
    CHECK(brush.execute(ctx,tools,{"brush.wet",ctx.target,Origin::Assistant,1}).verdict == Verdict::Stale);
    CHECK(picker.execute(ctx,tools,Origin::Assistant,ctx.target,dock::picker::Swap{}).result.verdict == Verdict::Stale);
    ctx.target = doc.target();
    set(dock::picker::Swap{});
    adjust("brush.wet",1);
    adjust("brush.pickup",32768);
    adjust("brush.deposit",32768);
    adjust("brush.preview.pressure",0);
    CHECK(ui.select_paint(ctx.target,tools) == Verdict::Ready);
    const auto packet = [&](A a, int x, unsigned p) {
        return ui.pointer({input::Source::Pen,8,a,page.x+x,page.y+2,true,a!=A::Up,p,true});
    };
    CHECK(packet(A::Down,2,0).damage.empty());
    CHECK(packet(A::Update,2,512).verdict == Verdict::Ready);
    CHECK(packet(A::Update,11,1024).verdict == Verdict::Ready);
    CHECK(packet(A::Up,11,0).committed);
    CHECK(patch(doc,2,2) == expected);
    CHECK(ui.command(gui::Undo).committed);
    // Replaying the calibrated InkEvents on the very same Session must
    // reproduce the complete window, including the interpolated edges.
    CHECK(session.mapped_ink({Event::Begin,8,{2,2,32768,true}},{1}).verdict == Verdict::Ready);
    CHECK(session.mapped_ink({Event::Move,8,{11,2,65535,true}},{1}).verdict == Verdict::Ready);
    CHECK(session.mapped_ink({Event::End,8,{}},{1}).committed);
    CHECK(patch(doc,2,2) == expected);
}
} // namespace
} // namespace slopigment::studio::livepaint_test

int main() {
    try {
        slopigment::studio::livepaint_test::preset_import();
        slopigment::studio::livepaint_test::preset_catalog();
        slopigment::studio::livepaint_test::studio_color();
        slopigment::studio::livepaint_test::studio_pressure_width();
        slopigment::studio::livepaint_test::closed_dock();
        slopigment::studio::livepaint_test::typed_parity();
        slopigment::studio::livepaint_test::input_tests();
        std::cout << "livepaint OK\n";
    } catch (const assistant::Failure& ex) {
        std::cerr << ex.code << ' ' << ex.path << '\n';
        return 1;
    } catch (const std::exception& ex) {
        std::cerr << ex.what() << '\n';
        return 1;
    }
}
