// SPDX-License-Identifier: Apache-2.0
#include "product/gui/probe.hpp"
#include "product/panels/brush/module.hpp"
#include "product/panels/host/host.hpp"
#include "product/workbench/tests/check.hpp"
#include "tools/assistant/json.hpp"

namespace {
using namespace slopigment;
using namespace studio;
using namespace gui::probe;
using gui::App;
using gui::Key;
using color::Rgba16;
using generation::layer_pixel;
using assistant::Json;
namespace wb = workbench;
namespace dock = dockui;
constexpr Rgba16 red{65535,0,0,65535};
constexpr std::string_view operation = "brush.stabilization";

Json inspect(App& app) {
    return assistant::parse(app.dock_json(R"({"version":1,"op":"dock.inspect"})"));
}

Json invocation(App& app) {
    const auto state = inspect(app);
    for (const auto& c : state.at("controls").list()) {
        if (c.at("operation").str() == operation) {
            CHECK(c.at("id").as_int() == 23 && c.at("enabled").flag());
            CHECK(c.at("label").str().starts_with(gui::bytes(u8"手ぶれ補正 ")));
            return c.at("invoke");
        }
    }
    throw std::runtime_error("missing stabilization binding");
}

surface::Rect control(const App& app, std::string_view op) {
    for (const auto& item : app.dock()->items()) if (item.local && item.operation == op) {
        CHECK(item.action.enabled && item.action.bounds.visible());
        CHECK(app.bounds(item.action.id) == item.action.bounds);
        return item.action.bounds;
    }
    throw std::runtime_error("missing panel control " + std::string(op));
}

void set_pin(App& app, int amount) {
    const auto& ui = *app.workbench();
    const auto* item = ui.find(wb::Stabilization);
    CHECK(item && item->label == u8"手ぶれ補正" && item->action.enabled);
    const int before = ui.stabilization();
    const auto t = item->track;
    const int u = t.x + ((t.width-1)*amount+50)/100;
    mouse(app,A::Down,t.x,y(t));
    mouse(app,A::Update,u,y(t));
    CHECK(app.mouse_captured() && ui.stabilization() == before);
    CHECK(ui.find(wb::Stabilization)->value == amount);
    mouse(app,A::Up,u,y(t),false);
    CHECK(!app.mouse_captured() && ui.stabilization() == amount);
    // The next contact may arrive before idle, paint or an inspection.
    CHECK(app.dock()->tools().stabilization == amount);
    CHECK(inspect(app).at("tools").at("stabilization").as_int() == amount);
}

// Test the actual Studio path, not only the standalone panel or renderer.
// Switching pens must not touch the canvas or throw away redo entries.
void pens() {
    namespace bp = dock::brush_panel;
    constexpr std::array<std::string_view, 6> ids{
        "brush.pen.default", "brush.pen.g", "brush.pen.fine",
        "brush.pen.pencil", "brush.pen.airbrush", "brush.pen.flat"
    };
    App app;
    app.resize({1200,780,96});
    const auto& ui = *app.workbench();
    const auto& doc = app.session().document();
    const auto& tools = app.dock()->tools();
    const auto tap = [&](std::string_view op) {
        (void)app.paint(); // Present the current revision after each Undo/Redo.
        click(app,control(app,op));
    };
    app.key({Key::E});
    CHECK(app.session().workspace().tool() == desktop::Control::Eraser);
    app.key({Key::D,true});
    CHECK(app.dock()->state().active == dock::Kind::Brush);
    const auto blank = doc.target();
    for (const int dpi : {96, 120, 192}) {
        app.resize({960*dpi/96,560*dpi/96,dpi});
        const auto body = app.dock()->layout().body;
        std::vector<surface::Rect> bounds;
        std::set<std::string> names;
        for (const auto& item : app.dock()->items()) if (item.local) {
            CHECK(item.action.enabled == (item.operation != "brush.pen.imported" &&
                  item.operation != "brush.library.previous" && item.operation != "brush.library.next"));
            CHECK(wb::tests::inside(body,item.action.bounds));
            for (auto other : bounds) CHECK(wb::tests::separate(item.action.bounds,other));
            CHECK(names.insert(item.operation).second);
            bounds.push_back(item.action.bounds);
        }
        CHECK(bounds.size() == bp::operations().size()+bp::studio_operations().size());
        for (auto id : ids) CHECK(control(app,id).visible());
    }
    app.resize({1200,780,96});
    tap(ids[1]);
    CHECK(app.session().workspace().tool() == desktop::Control::Brush);
    CHECK(tools.shape == TipShape::Ink && tools.pressure_width && tools.pressure_opacity);
    CHECK(inspect(app).at("tools").at("shape").str() == "ink");
    tap("brush.grain");
    tap("brush.shape.soft");
    tap("brush.pressure.width");
    tap("brush.pressure.opacity");
    tap("brush.size.px20");
    CHECK(tools.grain == 50 && tools.shape == TipShape::Soft && ui.diameter() == 20);
    CHECK(!ui.pressure_width_enabled() && !ui.pressure_enabled());
    const auto edits = tools.pen();
    tap(ids[3]);
    CHECK(tools.pen() == bp::stock[3]);
    tap(ids[1]);
    CHECK(tools.pen() == edits);
    tap("brush.pen.reset");
    CHECK(tools.pen() == bp::stock[1] && ui.pressure_width_enabled() && ui.pressure_enabled());
    CHECK(doc.target() == blank && !doc.undo_depth() && !app.unsaved());

    click(app,wb::Actual);
    CHECK(ui.zoom() == 1);
    const int u = x(ui.layout().visible), v = y(ui.layout().visible);
    const auto at = ui.layout().pixel_at(u,v).value();
    const auto sample = [&] {
        std::vector<int> patch;
        for (int j=-19; j<=19; ++j) for (int i=-19; i<=19; ++i)
            patch.push_back(layer_pixel(doc,1,at.x+i,at.y+j).a);
        return patch;
    };
    std::vector<std::vector<int>> strokes;
    for (std::size_t i=0; i<ids.size(); ++i) {
        const auto rev = doc.target();
        const auto redo = doc.redo_depth();
        const auto packets = ui.counters().ink_packets;
        tap(ids[i]);
        CHECK(tools.pens.active == i && tools.pen() == bp::stock[i]);
        CHECK(doc.target() == rev && !doc.undo_depth() && doc.redo_depth() == redo);
        CHECK(packets == ui.counters().ink_packets);
        CHECK(ui.pressure_enabled() == tools.pressure_opacity);
        CHECK(ui.pressure_width_enabled() == tools.pressure_width);
        CHECK(ui.diameter() == 2*tools.radius_px && ui.stabilization() == tools.stabilization);
        pen(app,A::Down,u-6,v,128);
        pen(app,A::Update,u,v,1024);
        pen(app,A::Update,u+6,v,128);
        pen(app,A::Up,u+6,v,0,11,false);
        CHECK(doc.undo_depth() == 1 && !generation::has_color(doc));
        const auto patch = sample();
        CHECK(std::ranges::any_of(patch,[](int alpha) { return alpha; }));
        CHECK(std::ranges::find(strokes,patch) == strokes.end());
        strokes.push_back(patch);
        app.key({Key::Z,true});
        CHECK(!doc.undo_depth() && doc.redo_depth() == 1);
        CHECK(std::ranges::none_of(sample(),[](int alpha) { return alpha; }));
        tap(ids[(i+1)%ids.size()]);
        CHECK(doc.redo_depth() == 1);
        app.key({Key::Y,true});
        CHECK(sample() == patch);
        app.key({Key::Z,true});
    }
    // A pending pen (even zero pressure) owns the input. No command may
    // change its settings, and cancellation restores the document.
    tap(ids[2]);
    const auto before = doc.target();
    const auto state = inspect(app);
    for (const auto& c : state.at("controls").list()) {
        if (c.at("operation").str() != ids[3]) continue;
        const auto command = assistant::dump(c.at("invoke"));
        pen(app,A::Down,u,v,0);
        for (int k=0; k<2; ++k) {
            const auto response = assistant::parse(app.dock_json(command,Origin::Automation));
            CHECK(response.at("verdict").str() == "busy" && tools.pen() == bp::stock[2]);
            pen(app,A::Update,u+k,v,512);
            CHECK(doc.drawing());
        }
        app.capture_lost(11);
        CHECK(!ui.inking() && !doc.drawing() && doc.target() == before && !doc.undo_depth());
        return;
    }
    throw std::runtime_error("missing pencil");
}

void buildup() {
    constexpr std::string_view uniform = "brush.deposition.uniform", accumulate = "brush.deposition.buildup";
    for (bool colored : {false,true}) {
        App app;
        app.resize({1200,780,96});
        const auto& ui = *app.workbench();
        const auto& doc = app.session().document();
        const auto& tools = app.dock()->tools();
        const auto tap = [&](std::string_view op) { (void)app.paint(); click(app,control(app,op)); };
        const auto available = [&](std::string_view op) {
            for (const auto& item : app.dock()->items())
                if (item.local && item.operation == op) return item.action.enabled;
            throw std::runtime_error("missing deposition control");
        };
        app.key({Key::D,true});
        if (colored) {
            click(app,dock::tab(dock::Kind::Color));
            const auto sv = control(app,"dock.color.sv");
            mouse(app,A::Down,sv.x+sv.width-1,sv.y);
            mouse(app,A::Up,sv.x+sv.width-1,sv.y,false);
            CHECK(tools.foreground == red);
            click(app,dock::tab(dock::Kind::Brush));
        }
        click(app,wb::Actual);
        CHECK(ui.zoom() == 1);
        const auto rect = ui.layout().visible;
        const int u=x(rect), v=y(rect);
        const auto center = ui.layout().pixel_at(u,v).value();
        const auto at = [&](int dx, int dy) { return layer_pixel(doc,1,center.x+dx,center.y+dy); };
        const auto patch = [&] {
            std::vector<Rgba16> out;
            for (int j=-8; j<=8; ++j) for (int i=-32; i<=32; ++i) out.push_back(at(i,j));
            return out;
        };
        const auto crossing = [&] {
            pen(app,A::Down,u-38,v,768);
            pen(app,A::Update,u+42,v,768);
            // Deliver the same point repeatedly. No accumulation by holding still.
            const auto single = at(0,0), tip = at(42,0);
            if (tools.deposition == Deposition::Buildup) {
                for (int i=0; i<20; ++i) pen(app,A::Update,u+42,v,i%2 ? 400 : 768);
                CHECK(at(0,0) == single && at(42,0) == tip);
            }
            pen(app,A::Update,u+42,v-40,768);
            pen(app,A::Update,u,v-40,768);
            pen(app,A::Update,u,v+32,768);
            return single;
        };
        CHECK(tools.deposition == Deposition::Uniform && !tools.wet);
        const auto before = doc.target();
        tap("brush.preview.crossing");
        CHECK(contains(app.paint(true),u8"見本の濃度 70%"));
        CHECK(doc.target() == before && !app.unsaved() && !doc.undo_depth());
        const auto first = crossing();
        CHECK(first.a && first == at(0,0));
        pen(app,A::Up,u,v+32,0,11,false);
        CHECK(doc.undo_depth() == 1);
        app.key({Key::Z,true});
        const auto empty = patch();
        CHECK(std::ranges::all_of(empty,[](auto p) { return p == Rgba16{}; }));
        tap(accumulate);
        CHECK(inspect(app).at("tools").at("deposition").str() == "buildup");
        CHECK(!available("brush.wet") && !tools.wet && doc.redo_depth() == 1);
        const auto canceled = doc.target();
        const auto pass = crossing();
        const auto cross = at(0,0);
        CHECK(pass.a && pass.a < cross.a && cross.a < 65535);
        CHECK(cross.r == (colored ? cross.a : 0) && !cross.g && !cross.b);
        app.capture_lost(11);
        CHECK(patch() == empty && doc.target() == canceled && doc.redo_depth() == 1);
        CHECK(crossing() == pass && at(0,0) == cross);
        pen(app,A::Up,u,v+32,0,11,false);
        const auto applied = patch();
        CHECK(doc.undo_depth() == 1 && generation::has_color(doc) == colored);
        app.key({Key::Z,true});
        CHECK(patch() == empty);
        tap("brush.pen.pencil");
        CHECK(tools.deposition == Deposition::Uniform);
        tap("brush.pen.default");
        CHECK(tools.deposition == Deposition::Buildup && doc.redo_depth() == 1);
        app.key({Key::Y,true});
        CHECK(patch() == applied);
        tap(uniform);
        tap("brush.wet");
        CHECK(tools.wet && !available(accumulate));
        tap("brush.wet");
        tap(accumulate);
        tap("brush.pen.reset");
        CHECK(tools.deposition == Deposition::Uniform && !tools.wet && patch() == applied);
    }
}

void controls() {
    App app;
    const auto& doc = app.session().document();
    const auto target = doc.target();
    CHECK(app.dock() && !app.dock()->state().open && app.workbench());
    const auto& ui = *app.workbench();
    CHECK(ui.stabilization() == 0 && app.dock()->tools().stabilization == 0);
    CHECK(contains(app.paint(),u8"手ぶれ補正"));
    const auto actions = app.actions();
    const auto pin = std::ranges::find_if(actions, [](const auto& item) {
        return item.route && item.route->source == "studio.stabilization";
    });
    CHECK(pin != actions.end() && pin->action.id == wb::Stabilization && pin->action.enabled);
    CHECK(pin->action.bounds == app.bounds(wb::Stabilization));
    CHECK(pin->route->access == gui::Access::Bound && pin->route->operation == operation);
    CHECK(pin->route->path == "value");
    set_pin(app,37);
    app.key({Key::Right});
    CHECK(ui.stabilization() == 37 && ui.find(wb::Stabilization)->value == 38);
    app.key({Key::Enter});
    CHECK(app.dock()->tools().stabilization == 38);
    app.key({Key::D,true});
    CHECK(app.dock()->state().open && app.dock()->tools().stabilization == 38);
    const auto execute = [&](Json token, std::string_view verdict) {
        const auto reply = assistant::parse(app.dock_json(assistant::dump(token),Origin::Automation));
        CHECK(reply.at("verdict").str() == verdict);
        CHECK(reply.at("changed").flag() == (verdict == "ready"));
    };
    const auto before_pin = invocation(app);
    set_pin(app,41);
    execute(before_pin,"stale");
    const auto token = invocation(app);
    execute(token,"ready");
    CHECK(ui.stabilization() == 50);
    execute(token,"stale");
    const auto r = control(app,operation);
    CHECK(r != app.bounds(wb::Stabilization));
    mouse(app,A::Down,r.x,y(r));
    mouse(app,A::Update,r.x+r.width-1,y(r));
    CHECK(ui.stabilization() == 50 && app.dock()->tools().stabilization == 50);
    app.key({Key::Escape});
    CHECK(!app.mouse_captured() && ui.stabilization() == 50);
    pen(app,A::Down,r.x,y(r));
    pen(app,A::Update,r.x+r.width-1,y(r));
    pen(app,A::Up,r.x+r.width-1,y(r),0,11,false);
    CHECK(ui.stabilization() == 100 && app.dock()->tools().stabilization == 100);
    app.key({Key::Enter});
    CHECK(ui.stabilization() == 0 && app.dock()->tools().stabilization == 0);
    execute(invocation(app),"ready");
    CHECK(ui.stabilization() == 25);
    const auto blocked = invocation(app);
    const auto paper = ui.layout().visible;
    pen(app,A::Down,x(paper),y(paper),0);
    CHECK(ui.inking() && !doc.drawing());
    execute(blocked,"busy");
    pen(app,A::Update,x(paper),y(paper),1);
    CHECK(doc.drawing());
    execute(blocked,"busy");
    app.capture_lost(11);
    CHECK(!ui.inking() && !doc.drawing() && !doc.undo_depth());
    click(app,dock::Close);
    app.resize({2560,1600,192});
    click(app,gui::control(desktop::Control::LeftHand));
    CHECK(ui.layout().brushes.x > ui.layout().view.x);
    set_pin(app,73);
    click(app,wb::FoldBrush);
    CHECK(!ui.find(wb::Stabilization));
    click(app,wb::FoldBrush);
    CHECK(ui.stabilization() == 73 && ui.find(wb::Stabilization)->value == 73);
    CHECK(doc.target() == target && !doc.undo_depth() && !app.unsaved());
}

// Replay through the default window entry points. The interior of the
// broad ground stroke is opaque, so eraser coverage can be read back
// independently as the alpha removed from each document pixel.
std::vector<int> draw(int level, bool color, bool erase, bool wet) {
    App app;
    const auto& ui = *app.workbench();
    const auto& doc = app.session().document();
    if (color) {
        click(app,dock::Open);
        click(app,dock::tab(dock::Kind::Color));
        const auto palette = control(app,"dock.color.sv");
        mouse(app,A::Down,palette.x+palette.width-1,palette.y);
        mouse(app,A::Up,palette.x+palette.width-1,palette.y,false);
        CHECK(app.dock()->tools().foreground == red);
        click(app,dock::tab(dock::Kind::Brush));
        if (wet) {
            click(app,control(app,"brush.wet"));
            click(app,control(app,"brush.pickup"));
            CHECK(app.dock()->tools().wet && app.dock()->tools().pickup > 0);
        }
        const auto t = control(app,operation);
        const int u = level ? t.x+t.width-1 : t.x;
        mouse(app,A::Down,u,y(t));
        mouse(app,A::Up,u,y(t),false);
        click(app,dock::Close);
    } else set_pin(app,level);
    CHECK(ui.stabilization() == level);
    click(app,wb::Actual);
    CHECK(ui.zoom() == 1);
    const int u = x(ui.layout().visible)-96, v = y(ui.layout().visible);
    const auto origin = ui.layout().pixel_at(u,v).value();
    if (erase) {
        click(app,gui::Size20);
        mouse(app,A::Down,u-10,v);
        mouse(app,A::Update,u+202,v);
        mouse(app,A::Up,u+202,v,false);
        CHECK(doc.undo_depth() == 1);
        app.key({Key::E});
        CHECK(app.session().workspace().tool() == desktop::Control::Eraser);
    }
    click(app,gui::Size2);
    CHECK(ui.diameter() == 2 && ui.stabilization() == level);
    const auto target = doc.target();
    const auto depth = doc.undo_depth();
    const auto alpha = [&](int dx, int dy) {
        const auto c = layer_pixel(doc,1,origin.x+dx,origin.y+dy);
        CHECK(!c.g && !c.b && c.r == (color ? c.a : 0));
        return erase ? 65535-c.a : int(c.a);
    };
    const auto patch = [&]() {
        std::vector<int> result;
        for (int j = -5; j <= 5; ++j) for (int i = -1; i <= 193; ++i)
            result.push_back(alpha(i,j));
        return result;
    };
    const auto before = patch();
    CHECK(std::ranges::all_of(before, [](int a) { return !a; }));
    wb::tests::Retained display(app.layout().client);
    display.apply(app.paint(true));
    const auto metrics = ui.counters();
    for (int i = 0; i <= 96; ++i) {
        pen(app,i ? A::Update : A::Down,u+2*i,v+(i%2 ? 2 : -2),i ? 1024 : 1);
        if (!i) CHECK(alpha(0,-2) == 64);
        if (i == 48) {
            CHECK(doc.drawing() && doc.target() == target && doc.undo_depth() == depth);
            CHECK(alpha(94,level ? 0 : 2) == 65535);
            // Same numeric pointer, unrelated pen device. In particular
            // its Up must not flush the owner's pending last point.
            for (const auto a : {A::Update,A::Up,A::Cancel})
                app.pointer({input::Source::Pen,11,a,u+150,v,true,a == A::Update,1024,true},{89,1});
            CHECK(doc.drawing() && !alpha(150,0));
        }
        const auto damage = app.damage();
        const auto frame = app.paint();
        CHECK(frame.background.empty() && frame.foreground.empty() && frame.images.size() <= 1);
        if (!frame.images.empty()) {
            // At 1:1 the swept tip covers +/-1, then Paper::project
            // expands by one leading and two trailing pixels. Include
            // the prior 2px step and up to 2px of lag on this line.
            const auto changed = frame.images.front().bounds;
            const surface::Rect envelope{u+2*i-(level ? 6 : 4),v-4,level ? 10 : 8,10};
            CHECK(changed == damage[0] && wb::tests::inside(envelope,changed));
            if (level) CHECK(wb::tests::area(changed) < 64);
        }
        for (std::size_t slot = 1; slot < damage.size(); ++slot) CHECK(!damage[slot].visible());
        display.apply(frame);
    }
    CHECK((alpha(192,-2) < 65535) == bool(level));
    pen(app,wet ? A::Update : A::Up,u+188,v+4,0,11,false);
    CHECK(alpha(192,-2) == 65535 && !alpha(188,4));
    CHECK(doc.undo_depth() == depth+1 && doc.target().revision == target.revision+1);
    CHECK(ui.counters().ink_packets == metrics.ink_packets+98);
    CHECK(ui.counters().builds == metrics.builds && ui.counters().full_frames == metrics.full_frames);
    CHECK(ui.counters().thumbnails == metrics.thumbnails && ui.counters().ui_pixels == metrics.ui_pixels);
    display.apply(app.paint());
    display.compare(app);
    const auto after = patch();
    CHECK(generation::has_color(doc) == color);
    app.key({Key::Z,true});
    CHECK(patch() == before && doc.undo_depth() == depth && doc.redo_depth() == 1);
    set_pin(app,100-level);
    CHECK(doc.redo_depth() == 1);
    app.key({Key::Y,true});
    CHECK(patch() == after && doc.undo_depth() == depth+1);
    return after;
}

void live_paths() {
    const auto raw = draw(0,false,false,false);
    const auto filtered = draw(100,false,false,false);
    CHECK(raw != filtered);
    for (const int level : {0,100}) {
        const auto& expected = level ? filtered : raw;
        CHECK(draw(level,true,false,false) == expected);
        CHECK(draw(level,true,false,true) == expected);
        CHECK(draw(level,true,true,false) == expected);
        CHECK(draw(level,false,true,false) == expected);
    }
}

void fitted_mouse() {
    App app;
    app.resize({1080,710,96});
    click(app,gui::Size2);
    const auto& ui = *app.workbench();
    const auto& doc = app.session().document();
    CHECK(ui.zoom() > .30 && ui.zoom() < .35 && ui.diameter() == 2);
    const auto& ink = doc.layers().canvas(1);
    const int left = x(ui.layout().visible)-70;
    for (int level : {0,100}) {
        set_pin(app,level);
        const int center = y(ui.layout().visible)+(level ? 12 : -12);
        const auto at = [&](int i) {
            return ui.layout().pixel_at(left+i,center+(i%2 ? 2 : -2)).value();
        };
        for (int i = 0; i <= 140; ++i)
            mouse(app,i ? A::Update : A::Down,left+i,center+(i%2 ? 2 : -2));
        CHECK(doc.drawing());
        const auto start = at(0), finish = at(140);
        CHECK(ink.alpha(start.x,start.y) == 65535);
        mouse(app,A::Up,left+160,center,false);
        CHECK(ink.alpha(finish.x,finish.y) == 65535);
        int peaks = 0;
        for (int i = 10; i < 130; ++i) {
            const auto p = at(i);
            peaks += ink.alpha(p.x,p.y) > 0;
        }
        CHECK(peaks == (level ? 0 : 120));
        CHECK(doc.undo_depth() == (level ? 2 : 1));
    }
}

void wet_segments() {
    constexpr Rgba16 blue{0,0,65535,65535};
    integration::Session session(81,160,32);
    wb::Workspace ui(session);
    const auto& doc = session.document();
    CHECK(ui.activate(wb::Actual).verdict == Verdict::Ready && ui.zoom() == 1);
    CHECK(ui.command(gui::Size2).verdict == Verdict::Ready);
    const auto send = [&](A a, int u, std::optional<unsigned> p = 1024, unsigned owner = 5) {
        const auto r = ui.layout().paper;
        return ui.pointer({input::Source::Pen,owner,a,r.x+u,r.y+16,true,
                           a == A::Down || a == A::Update,p,true});
    };
    const auto pixel = [&](int u) { return layer_pixel(doc,1,u,16); };
    CHECK(ui.select_paint(doc.target(),{blue,1}) == Verdict::Ready);
    send(A::Down,62);
    CHECK(send(A::Up,62).committed && pixel(62) == blue);
    const auto target = doc.target();
    dock::Tools paint{red,1,65535,65535,true};
    paint.stabilization = 88;
    CHECK(ui.select_paint(target,paint) == Verdict::Ready && ui.stabilization() == 88);
    CHECK(ui.find(wb::Stabilization)->value == 88);
    auto other = paint;
    other.foreground = blue;
    for (int value : {-1,101}) {
        other.stabilization = value;
        CHECK(ui.select_paint(target,other) == Verdict::Invalid);
    }
    other.stabilization = 0;
    other.pickup = -1;
    CHECK(ui.select_paint(target,other) == Verdict::Invalid && ui.stabilization() == 88);
    for (const bool cancel : {true,false}) {
        send(A::Down,62,0);
        CHECK(ui.select_paint(target,{blue,1}) == Verdict::Busy);
        send(A::Update,62);
        send(A::Update,64);
        send(A::Update,66);
        CHECK(pixel(66) != blue);
        // Missing pressure restores the last real tip across the tile
        // boundary, then breaks both the path and its carried pigment.
        send(A::Update,80,{});
        CHECK(pixel(66) == blue);
        send(A::Update,99);
        send(A::Update,101);
        send(A::Update,135,1024,19);
        send(A::Up,135,0,19);
        CHECK(doc.drawing() && pixel(99) == red && pixel(101) != red);
        for (int i = 68; i < 98; ++i) CHECK(pixel(i) == Rgba16{});
        if (cancel) {
            ui.capture_lost(5);
            CHECK(!doc.drawing() && doc.target() == target && doc.undo_depth() == 1);
            CHECK(pixel(62) == blue && pixel(66) == Rgba16{} && pixel(99) == Rgba16{});
        } else {
            CHECK(send(A::Up,135,0).committed && doc.undo_depth() == 2);
            CHECK(pixel(101) == red && pixel(135) == Rgba16{});
        }
    }
    CHECK(ui.command(gui::Undo).committed && pixel(62) == blue);
    CHECK(pixel(66) == Rgba16{} && pixel(101) == Rgba16{});
    CHECK(ui.command(gui::Redo).committed && pixel(66) == blue && pixel(101) == red);
}
} // namespace

int main() {
    try {
        pens();
        buildup();
        controls();
        live_paths();
        fitted_mouse();
        wet_segments();
        std::cout << "Studio stabilization: brush / wet / eraser, Gray16 and RGBA16 OK\n";
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
