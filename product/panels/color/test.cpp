// SPDX-License-Identifier: Apache-2.0
#ifdef NDEBUG
#error dock_color_test requires active assertions
#endif

#include "product/panels/color/detail.hpp"
#include "product/workbench/detail.hpp"
#include "modules/rgba/module.hpp"
#include "tools/assistant/json.hpp"
#include <cassert>
#include <climits>
#include <iostream>
#include <set>

namespace slopigment::studio::dockui::picker::tests {
using color::Rgba16;
using color::Srgba8;
using surface::Rect;
using E = surface::Event;
using workbench::mid_x;
using workbench::mid_y;
using workbench::right;
using workbench::bottom;
using ::assistant::Json;
using ::assistant::parse;
using ::assistant::dump;
constexpr Rgba16 black{0,0,0,65535}, white{65535,65535,65535,65535};
constexpr Rect narrow{47, 53, 240, 360}, tall{92, 17, 320, 600};

struct Rig {
    integration::Session session{7, 32, 32};
    workbench::Workspace workspace{session};
    Context context{session, workspace, session.document().target()};
    Tools tools;
    Ptr dock = make_color();
    ColorPanel& panel = dynamic_cast<ColorPanel&>(*dock);

    View render(Rect box = narrow, int dpi = 96) { return dock->render(context, tools, box, dpi); }
    Result event(E kind, surface::Id id, int x = 0, int y = 0, unsigned pointer = 13,
                 Origin origin = Origin::Human) {
        return dock->route(context, tools, {{kind, x, y, pointer}, id, origin, context.target});
    }
    void click(Id id, int x, int y) {
        const auto start = event(E::Down, id, x, y);
        assert(start.consumed && start.verdict == Verdict::Ready);
        const auto finish = event(E::Up, id, x, y);
        assert(finish.consumed && finish.verdict == Verdict::Ready);
    }
    State apply(Command cmd, Origin origin = Origin::Assistant) {
        const auto reply = panel.execute(context, tools, origin, context.target, cmd);
        assert(reply.result.consumed && reply.result.verdict == Verdict::Ready);
        assert(reply.state.current.ink == tools.foreground);
        return reply.state;
    }
    Json json(std::string_view s) {
        return parse(panel.execute_json(context, tools, Origin::Automation, s));
    }
    void untouched() const {
        const auto& doc = session.document();
        assert((doc.target() == Target{7, 0, 1}));
        assert(!doc.drawing() && !doc.undo_depth() && !doc.redo_depth());
        assert(doc.layers().layer_count() == 2 && !doc.layers().canvas(1).tile_count());
        assert(!workspace.unsaved() && !workspace.inking() && !workspace.counters().ink_packets);
    }
};

Rect box(const View& v, Id id) {
    for (const auto& c : v.controls) if (c.hit.id == id) return c.hit.bounds;
    assert(false);
    return {};
}

Rect text(const View& v, gui::View label) {
    for (const auto& d : v.paint)
        if (d.op == surface::Op::Text && d.text == label) return d.bounds;
    std::cerr << "missing text " << gui::bytes(label) << '\n';
    assert(false);
    return {};
}

// Resolve opaque display-list commands at an actual client pixel, including outlines.
std::uint32_t sample(std::span<const surface::Draw> commands, int x, int y) {
    for (auto it = commands.rbegin(); it != commands.rend(); ++it) {
        const auto b = it->bounds;
        if (!b.contains(x, y)) continue;
        if (it->op == surface::Op::Outline && workbench::inset(b, 1).contains(x, y)) continue;
        assert(it->op != surface::Op::Text);
        return it->rgb;
    }
    assert(false);
    return 0;
}

std::uint32_t sample(const View& v, int x, int y) {
    return sample(v.paint, x, y);
}

double luminance(std::uint32_t rgb) {
    const auto p = color::from_srgb8({static_cast<std::uint8_t>(rgb >> 16),
                                      static_cast<std::uint8_t>(rgb >> 8),
                                      static_cast<std::uint8_t>(rgb), 255});
    return (0.2126*p.r + 0.7152*p.g + 0.0722*p.b) / 65535;
}

void readable(const View& v) {
    const std::span<const surface::Draw> commands{v.paint};
    for (std::size_t i = 0; i < commands.size(); ++i) {
        const auto& d = commands[i];
        if (d.op != surface::Op::Text) continue;
        const auto b = d.bounds;
        const auto fg = luminance(d.rgb) + 0.05;
        const auto bg = luminance(sample(commands.first(i), mid_x(b), mid_y(b))) + 0.05;
        assert(std::max(fg,bg) >= 4.5*std::min(fg,bg));
        // Conservative layout check in the absence of a host font service.
        int units = 0;
        for (auto ch : d.text) {
            if ((ch & 0xc0) == 0x80) continue;
            if (ch >= 128 || ch == u8'%') units += 100;
            else if (ch == u8' ') units += 33;
            else if (ch >= u8'0' && ch <= u8'9') units += 60;
            else units += 70;
        }
        if (units * b.height > b.width * 100)
            std::cerr << gui::bytes(d.text) << " needs " << units * b.height / 100.0
                      << " px in " << b.width << " px\n";
        assert(units * b.height <= b.width * 100);
    }
}

std::uint32_t packed(Rgba16 ink) {
    const auto p = color::to_srgb8(ink);
    return (unsigned(p.r) << 16) | (unsigned(p.g) << 8) | p.b;
}

void factory() {
    Rig rig;
    assert(rig.dock->title() == u8"カラー");
    const auto v = rig.render();
    assert(v.controls.size() == 6 && !v.paint.empty());
    const auto sv = box(v, Plane), h = box(v, HueStrip);
    assert(sample(v, sv.x, sv.y) == 0xffffff);
    assert(sample(v, right(sv)-1, sv.y) == 0xff0000);
    assert(sample(v, right(sv)-1, bottom(sv)-1) == 0);
    rig.click(Plane, right(sv)-1, sv.y);
    assert((rig.tools.foreground == Rgba16{65535,0,0,65535}));
    rig.click(HueStrip, h.x, h.y);
    text(rig.render(), u8"#FF0000");
    assert(rig.apply(Inspect{}).previous.ink == black);
    rig.untouched();
}

void same_view(const View& a, const View& b) {
    assert(a.controls.size() == b.controls.size() && a.paint.size() == b.paint.size());
    for (std::size_t i = 0; i < a.controls.size(); ++i) {
        const auto &p = a.controls[i], &q = b.controls[i];
        assert(p.hit.id == q.hit.id && p.hit.bounds == q.hit.bounds && p.hit.enabled == q.hit.enabled);
        assert(p.label == q.label && p.operation == q.operation && p.selected == q.selected);
    }
    for (std::size_t i = 0; i < a.paint.size(); ++i) {
        const auto &p = a.paint[i], &q = b.paint[i];
        assert(p.op == q.op && p.bounds == q.bounds && p.rgb == q.rgb && p.text == q.text);
    }
}

void geometry() {
    Rig rig;
    const auto base = rig.render();
    rig.apply(Set{238, 171, 85, 128});
    for (const int dpi : {48, 72, 96, 110, 120, 144, 168, 192, 240, 288, 384, 768}) {
        const auto px = [=](int dip) { return (dip*dpi + 48) / 96; };
        for (auto r : {narrow, tall}) {
            r = {-17, 103, px(r.width), px(r.height)};
            const auto v = rig.render(r, dpi);
            readable(v);
            assert(v.controls.size() == 6 && v.paint.size() < 13000);
            std::set<surface::Id> ids;
            std::set<std::string> names;
            std::set<gui::Text> labels;
            std::vector<Rect> targets, runs;
            for (const auto& control : v.controls) {
                const auto [id, b, enabled] = control.hit;
                assert(enabled && id && ids.insert(id).second);
                assert(!control.label.empty() && labels.insert(control.label).second);
                assert(::assistant::valid_utf8(gui::bytes(control.label)));
                assert(control.operation.starts_with("dock.color.") && names.insert(control.operation).second);
                assert(control.operation == base.controls[targets.size()].operation);
                assert(id == base.controls[targets.size()].hit.id);
                assert(b.width >= px(20) && b.height >= px(20) && workbench::intersect(b, r) == b);
                for (auto other : targets) assert(!workbench::intersect(b, other).visible());
                targets.push_back(b);
            }
            for (const auto& draw : v.paint) {
                const auto b = draw.bounds;
                assert(b.visible() && workbench::intersect(b, r) == b && draw.rgb <= 0xffffff);
                if (draw.op != surface::Op::Text) continue;
                assert(!draw.text.empty() && ::assistant::valid_utf8(gui::bytes(draw.text)));
                assert(b.height >= px(11));
                for (auto other : runs) assert(!workbench::intersect(b, other).visible());
                runs.push_back(b);
            }
            assert(runs.size() >= 19);
            const auto sv = box(v, Plane), h = box(v, HueStrip), a = box(v, AlphaStrip);
            assert(sv.width >= px(180) && sv.height >= px(124));
            assert(h.width == px(24) && h.height == sv.height && h.y == sv.y);
            assert(sample(v, sv.x, sv.y) == 0xffffff);
            assert(sample(v, sv.x, bottom(sv)-1) == 0);
            assert(sample(v, mid_x(h), h.y) == 0xff0000);
            assert(sample(v, mid_x(h), bottom(h)-1) == 0xff0000);
            assert(sample(v, a.x, a.y) == 0xc8c8c8);
            assert(sample(v, right(a)-1, a.y) == 0xeeab55);
            const auto tone = rig.apply(Inspect{}).current.hsv;
            const auto sx = sv.x + (tone.s * (sv.width-1) + 500) / 1000;
            const auto sy = sv.y + ((1000-tone.v) * (sv.height-1) + 500) / 1000;
            assert(sample(v, sx, sy) == 0xeeab55);
            text(v, u8"不透明度");
            text(v, u8"#EEAB55");
            text(v, u8"R 238");
            text(v, u8"G 171");
            text(v, u8"B 85");
            text(v, u8"A 128");
            assert(!rig.event(E::Move, Plane, right(sv)-1, sv.y).changed);
            assert(!rig.event(E::Up, Plane, right(sv)-1, sv.y).changed);
            same_view(v, rig.render(r, dpi));
            rig.click(Plane, sv.x, sv.y);
            assert(rig.tools.foreground == color::from_srgb8({255,255,255,128}));
            rig.click(AlphaStrip, right(a)-1, mid_y(a));
            assert(rig.tools.foreground == white);
            rig.apply(Set{238, 171, 85, 128});
        }
    }
    for (Rect r : {Rect{}, Rect{0,0,-1,90}, Rect{2,3,1,1}, Rect{3,4,239,180},
                   Rect{INT_MAX-10, 0, 240, 360}, Rect{INT_MIN, INT_MIN, 10, 10}}) {
        const auto v = rig.render(r);
        for (const auto& d : v.paint) assert(workbench::intersect(d.bounds, r) == d.bounds);
        assert(v.controls.empty() && !rig.event(E::Activate, Plane).changed);
    }
    rig.untouched();
    std::cout << "24 client layouts, hits, clipped draws and DPI-scaled endpoints\n";
}
void parity() {
    const auto guide = parse(operation_guide());
    Rig a, b;
    const auto baseline = a.render();
    for (const auto& operation : guide.at("operations").list()) {
        const auto id = operation.at("control").u64();
        if (!id) continue;
        const auto found = std::ranges::find_if(baseline.controls, [=](const Control& c) {
            return c.hit.id == id && c.operation == operation.at("op").str();
        });
        assert(found != baseline.controls.end());
    }
    std::set<std::string> used;
    for (const auto& request : guide.at("examples").list()) {
        const auto reply = b.json(dump(request));
        assert(reply.at("verdict").str() == "ready" && reply.at("proof").list().size() == 5);
        assert(reply.at("target") == request.at("ifTarget"));
        assert(used.insert(request.at("op").str()).second);
    }
    assert(used.size() == std::variant_size_v<Command>);
    assert((b.apply(Inspect{}).current.srgb == Srgba8{255,204,153,255}));
    assert(b.apply(Inspect{}).previous.ink == Rgba16{});
    b.untouched();

    // Feed the public controls and the headless JSON interface the same choices.
    Rig bot;
    const Rect high{333, 147, 640, 1200};
    const auto frame = a.render(high, 192);
    const auto send = [&](Id id, int x, int y, ::assistant::Object args) {
        const auto before = a.tools.foreground;
        const auto r = box(frame, id);
        assert(a.event(E::Down, id, mid_x(r), mid_y(r)).consumed);
        assert(a.event(E::Move, id, x, y).consumed);
        assert(a.tools.foreground == before);
        const auto preview = a.render(high, 192);
        for (const auto& control : preview.controls) assert(control.selected == (control.hit.id == id));
        const auto result = a.event(E::Up, id, x, y);
        assert(result.verdict == Verdict::Ready && result.consumed);
        const auto request = ::assistant::Object{
            {"op", detail::operation(id)}, {"version", 1}, {"args", std::move(args)},
            {"ifTarget", ::assistant::Object{{"document",7},{"revision",0},{"layer",1}}}};
        const auto reply = bot.json(dump(request));
        assert(reply.at("verdict").str() == "ready");
        const auto state = a.apply(Inspect{});
        assert(state == bot.apply(Inspect{}) && a.tools.foreground == bot.tools.foreground);
        same_view(a.render(high, 192), bot.render(high, 192));
    };
    const auto at = [](int i, int n, int max) { return std::lround(double(i)*max/(n-1)); };
    const auto plane = box(frame, Plane), hue = box(frame, HueStrip), alpha = box(frame, AlphaStrip);
    send(HueStrip, hue.x, hue.y+45, {{"h",at(45,hue.height,3600)}});
    send(Plane, plane.x+90, plane.y+130,
         {{"s",at(90,plane.width,1000)}, {"v",1000-at(130,plane.height,1000)}});
    send(AlphaStrip, alpha.x+66, alpha.y, {{"a",at(66,alpha.width,255)}});
    const auto s = box(frame, SaturationTrack), v = box(frame, ValueTrack);
    send(SaturationTrack, right(s)-1, s.y, {{"s",1000}});
    send(ValueTrack, right(v)-1, v.y, {{"v",1000}});
    const auto previous = box(frame, Previous);
    send(Previous, previous.x, previous.y, {});
    send(HueStrip, INT_MIN, INT_MAX, {{"h",3600}});
    send(Plane, INT_MAX, INT_MIN, {{"s",1000},{"v",1000}});
    send(AlphaStrip, INT_MIN, INT_MIN, {{"a",0}});
    send(AlphaStrip, INT_MAX, INT_MAX, {{"a",255}});
    assert((a.tools.foreground == Rgba16{65535,0,0,65535}));
    a.untouched();
    bot.untouched();
    std::cout << "8 JSON examples, 6 controls, equivalent human and programmatic views\n";
}

void keyboard() {
    Rig a, b;
    a.render();
    const auto press = [&](Id id, Command cmd) {
        const auto result = a.event(E::Activate, id, INT_MIN, INT_MAX);
        assert(result.verdict == Verdict::Ready && result.consumed);
        assert(a.apply(Inspect{}) == b.apply(cmd, Origin::Automation));
    };
    press(HueStrip, Hue{150});
    press(Plane, SV{1000,1000});
    press(SaturationTrack, Saturation{0});
    press(SaturationTrack, Saturation{100});
    press(ValueTrack, Value{0});
    press(ValueTrack, Value{100});
    for (int i = 9; i >= 0; --i) press(AlphaStrip, Opacity{(i*255+5)/10});
    press(AlphaStrip, Opacity{255});
    press(Previous, Swap{});
    press(Previous, Swap{});
    same_view(a.render(), b.render());
    a.untouched();
}

std::uint32_t patch(const View& view, gui::View caption, bool ground = false) {
    const auto row = text(view, u8"試し塗り"), label = text(view, caption);
    return sample(view, ground ? label.x : mid_x(label), (mid_y(row)+mid_y(label))/2);
}

// Independent reference for linear source-over with an opaque destination.
Rgba16 over(Rgba16 top, Rgba16 base) {
    assert(base.a == 65535);
    const auto blend = [=](int x, int y) {
        return static_cast<std::uint16_t>(x + std::lround(y * (1.0 - top.a/65535.0)));
    };
    return {blend(top.r, base.r), blend(top.g, base.g), blend(top.b, base.b), 65535};
}

void white_reference() {
    Rig rig;
    rig.apply(Set{255, 0, 0, 255});
    int last = 1001;
    for (const int alpha : {255, 192, 128, 64, 0}) {
        const auto state = rig.apply(Opacity{alpha});
        const auto expected = over(state.current.ink, white);
        const auto on_white = detail::hsv(color::to_srgb8(expected));
        const auto v = rig.render(tall);
        assert(patch(v, u8"白地") == packed(expected));
        assert(expected.g == 65535 - alpha*257 && expected.g == expected.b);
        assert(on_white.v == 1000 && on_white.s < last && state.current.hsv.s == 1000);
        if (alpha == 128) assert(patch(v, u8"白地") == 0xffbbbb);
        last = on_white.s;
    }
    assert(last == 0);
    rig.untouched();
}

void layer_order() {
    Rig rig;
    const auto yellow = rig.apply(Set{255, 255, 0, 128}).current.ink;
    const auto blue = rig.apply(Set{0, 0, 255, 128}).current.ink;
    const auto forward = over(blue, over(yellow, white)), reverse = over(yellow, over(blue, white));
    assert(forward != reverse);
    const auto frame = rig.render();
    assert(patch(frame, u8"前→今") == packed(forward));
    assert(patch(frame, u8"今→前") == packed(reverse));
    const auto guide = parse(operation_guide());
    const auto response = rig.json(dump(guide.at("examples").list().back()));
    const auto& proof = response.at("proof").list();
    assert(proof[3] == Json(::assistant::Array{forward.r,forward.g,forward.b,forward.a}));
    assert(proof[4] == Json(::assistant::Array{reverse.r,reverse.g,reverse.b,reverse.a}));
    rig.apply(Swap{});
    const auto reversed = rig.render();
    assert(patch(reversed, u8"前→今") == packed(reverse));
    assert(patch(reversed, u8"今→前") == packed(forward));
    rig.apply(Swap{});
    same_view(frame, rig.render());
    rig.untouched();
}

void orange_sweep() {
    Rig rig;
    rig.apply(SV{1000,1000});
    int last = 0;
    for (int h = 0; h <= 600; ++h) {
        const auto selected = rig.apply(Hue{h}).current;
        const auto p = color::to_srgb8(selected.ink);
        assert(p.r == 255 && !p.b && p.a == 255 && p.g >= last && p.g <= last+1);
        assert(p.g == (h * 255 + 300) / 600 && selected.hsv.h == h);
        last = p.g;
    }
    assert(last == 255);
    rig.apply(Hue{300});
    const auto muted = rig.apply(Saturation{500});
    assert((muted.current.srgb == Srgba8{255,191,128,255}));
    const auto observed = detail::hsv(color::to_srgb8(muted.current.ink));
    assert(std::abs(observed.h - 300) <= 3 && observed.v == 1000);
    for (Command invalid : {Command(Set{256,96,0,255}), Command(Set{255,-1,0,255}),
                            Command(Hue{3601}), Command(SV{-1,1000}), Command(Saturation{1001}),
                            Command(Value{INT_MIN}), Command(Opacity{INT_MAX})}) {
        const auto reply = rig.panel.execute(rig.context, rig.tools, Origin::Assistant,
                                             rig.context.target, invalid);
        assert(reply.result.verdict == Verdict::Invalid && !reply.result.changed);
        assert(rig.apply(Inspect{}) == muted);
    }
    rig.untouched();
}

void independent_axes() {
    Rig rig;
    rig.apply(Opacity{149});
    for (int hue : {300, 2100}) {
        rig.apply(Hue{hue});
        const auto original = rig.apply(SV{800,800}).current;
        const auto softer = rig.apply(Saturation{400}).current;
        rig.apply(Swap{});
        const auto closer = rig.apply(Value{600}).current;
        assert(softer.hsv.v == original.hsv.v && 2*softer.hsv.s == original.hsv.s);
        assert(closer.hsv.s == original.hsv.s && 2*(closer.hsv.v-400) == original.hsv.v-400);
        for (const auto swatch : {original, softer, closer}) {
            assert(swatch.hsv.h == hue && swatch.ink.a == 149*257);
            const auto seen = detail::hsv(color::to_srgb8(swatch.ink));
            assert(std::abs(seen.s-swatch.hsv.s) <= 4 && std::abs(seen.v-swatch.hsv.v) <= 2);
        }
    }
    rig.untouched();
}

void ground_comparison() {
    Rig rig;
    const auto warm = color::from_srgb8({216,144,108,255});
    const auto cool = color::from_srgb8({108,180,216,255});
    const auto t1 = detail::hsv(color::to_srgb8(warm)), t2 = detail::hsv(color::to_srgb8(cool));
    assert(t1.v == t2.v && t1.s == t2.s && std::abs(t1.h-t2.h) == 1800);
    rig.apply(Set{216,144,108,255});
    for (int a : {0, 1, 128, 254, 255}) {
        const auto current = rig.apply(Opacity{a}).current;
        const auto v = rig.render(tall);
        assert(patch(v, u8"暖色", true) == packed(warm) && patch(v, u8"寒色", true) == packed(cool));
        assert(patch(v, u8"暖色") == packed(over(current.ink,warm)));
        assert(patch(v, u8"寒色") == packed(over(current.ink,cool)));
        if (a == 128) {
            const auto s = detail::hsv(color::to_srgb8(over(current.ink,cool))).s;
            assert(s < t2.s);
        }
        if (a == 255) assert(patch(v, u8"暖色") == patch(v, u8"寒色"));
    }
    rig.untouched();
}

void capture() {
    Rig rig;
    const auto first = rig.render();
    const auto plane = box(first, Plane), prev = box(first, Previous);
    const auto x = right(plane)-1, y = plane.y;
    const auto down = [&] { assert(rig.event(E::Down, Plane, x, y).consumed); };
    assert(!rig.event(E::Down, 0, x, y).consumed);
    assert(rig.event(E::Down, UINT_MAX, x, y).verdict == Verdict::Invalid);
    assert(rig.event(E::Down, Plane, right(plane), y).verdict == Verdict::Invalid);
    assert(rig.event(E::Down, AlphaStrip, x, y).verdict == Verdict::Invalid);
    assert(!rig.event(E::Up, Plane, x, y).changed);
    down();
    const auto preview = rig.render();
    text(preview, u8"#FF0000");
    assert(sample(preview, mid_x(prev), mid_y(prev)) == 0);
    assert(rig.tools.foreground == black);
    assert(rig.event(E::Down, Previous, prev.x, prev.y, 19).verdict == Verdict::Busy);
    assert(rig.event(E::Move, Plane, x, y, 19).verdict == Verdict::Busy);
    assert(rig.event(E::Up, Plane, x, y, 19).verdict == Verdict::Busy);
    assert(rig.event(E::Cancel, Plane, x, y, 19).verdict == Verdict::Busy);
    assert(rig.event(E::Up, Plane, x, y, 13, Origin::Assistant).verdict == Verdict::Busy);
    assert(rig.event(E::Activate, Previous).verdict == Verdict::Busy);
    assert(rig.panel.execute(rig.context, rig.tools, Origin::Automation, rig.context.target,
                             Swap{}).result.verdict == Verdict::Busy);
    same_view(preview, rig.render());
    assert(rig.event(E::Cancel, 0).consumed);
    assert(!rig.event(E::Up, Plane, x, y).changed);
    same_view(first, rig.render());

    down();
    assert(rig.event(E::Escape, 0, 0, 0, 0).consumed);
    down();
    assert(rig.event(E::Cancel, 0, 0, 0, 0).consumed);
    down();
    rig.render(tall);
    assert(!rig.event(E::Up, Plane, x, y).changed);
    same_view(first, rig.render());
    assert(rig.event(E::Down, Previous, prev.x, prev.y).consumed);
    assert(rig.event(E::Up, Previous, right(prev), prev.y).consumed);
    same_view(first, rig.render());

    down();
    for (int i = 0; i < 25; ++i)
        assert(rig.event(E::Move, 0, x-i, y+i).consumed && rig.tools.foreground == black);
    assert(rig.event(E::Up, 0, INT_MIN, INT_MIN).consumed);
    const auto after = rig.apply(Inspect{});
    assert(after.previous.ink == black && after.current.ink == white);
    assert(!rig.event(E::Up, Previous, prev.x, prev.y).changed);
    rig.click(Previous, prev.x, prev.y);
    assert(rig.tools.foreground == black);
    rig.untouched();
}

void conflicts() {
    Rig rig;
    const auto v = rig.render();
    const auto rect = box(v, AlphaStrip);
    const auto begin = [&] { return rig.event(E::Down, AlphaStrip, rect.x, rect.y); };
    const auto end = [&] { return rig.event(E::Up, AlphaStrip, rect.x, rect.y); };
    const auto target = rig.context.target;
    for (auto t : {Target{8,0,1}, Target{7,1,1}, Target{7,0,2}, Target{}}) {
        const auto why = t.document ? Verdict::Stale : Verdict::Invalid;
        const Input key{{E::Activate}, Previous, Origin::Human, t};
        assert(rig.dock->route(rig.context, rig.tools, key).verdict == why);
        assert(rig.panel.execute(rig.context, rig.tools, Origin::Assistant, t,
                                 Opacity{0}).result.verdict == why);
    }
    assert(begin().verdict == Verdict::Ready);
    rig.context.busy = true;
    assert(end().verdict == Verdict::Busy && begin().verdict == Verdict::Busy);
    assert(rig.event(E::Activate, Plane).verdict == Verdict::Busy);
    const auto disabled = rig.render();
    for (const auto& c : disabled.controls) assert(!c.hit.enabled);
    assert(rig.panel.execute(rig.context, rig.tools, Origin::Human, target,
                             Swap{}).result.verdict == Verdict::Busy);
    rig.context.busy = false;
    assert(!end().changed);
    same_view(v, rig.render());
    assert(begin().verdict == Verdict::Ready);
    const Rgba16 external{1531, 11, 481, 5001};
    rig.tools.foreground = external;
    assert(end().verdict == Verdict::Stale && rig.tools.foreground == external);
    assert(begin().verdict == Verdict::Stale);
    rig.render();
    assert(rig.apply(Inspect{}).previous.ink == black);
    assert(rig.apply(Swap{}).current.ink == black);
    assert(rig.apply(Swap{}).current.ink == external);
    assert(rig.apply(Hue{900}).current.ink.a == external.a);
    assert(rig.apply(Swap{}).current.ink == external);
    rig.untouched();

    assert(begin().verdict == Verdict::Ready);
    assert(rig.session.create_layer(target) == Verdict::Ready);
    assert(end().verdict == Verdict::Stale);
    assert(rig.tools.foreground == external);
    rig.context.target = rig.session.document().target();
    assert(begin().verdict == Verdict::Stale);
    rig.render();
    assert(begin().verdict == Verdict::Ready);
    assert(rig.session.create_layer(rig.context.target) == Verdict::Ready);
    rig.context.target = rig.session.document().target();
    assert(end().verdict == Verdict::Stale && rig.tools.foreground == external);
    rig.render();
    rig.tools.foreground = {2, 1, 1, 1};
    assert(begin().verdict == Verdict::Invalid);
    assert(rig.render().controls.empty());
    assert((rig.tools.foreground == Rgba16{2,1,1,1}));

    Rig pen;
    pen.render();
    const auto center = pen.workspace.layout().visible;
    const auto packet = [&](input::Action a, unsigned pressure) {
        pen.workspace.pointer({input::Source::Pen, 9, a, mid_x(center), mid_y(center),
                               true, true, pressure, true});
    };
    packet(input::Action::Down, 0);
    assert(pen.workspace.inking() && !pen.session.document().drawing());
    assert(pen.event(E::Activate, Plane).verdict == Verdict::Busy);
    packet(input::Action::Update, 700);
    assert(pen.session.document().drawing());
    assert(pen.event(E::Activate, Plane).verdict == Verdict::Busy);
    pen.workspace.capture_lost();
    assert(!pen.session.document().drawing() && pen.tools.foreground == black);
    Context wrong{pen.session, rig.workspace, pen.context.target};
    assert(pen.panel.execute(wrong, pen.tools, Origin::Assistant, pen.context.target,
                             Swap{}).result.verdict == Verdict::Invalid);
}

void transparent_ink() {
    Rig rig;
    rig.tools = {black, 3, 3210, 47621, true, true};
    const auto start = rig.apply(Set{7,30,249,255});
    const auto a = box(rig.render(), AlphaStrip);
    rig.click(AlphaStrip, a.x, mid_y(a));
    const auto clear = rig.apply(Inspect{});
    assert(clear.current.ink == Rgba16{} && clear.previous == start.current);
    assert((clear.current.srgb == Srgba8{7,30,249,0}));
    const auto v = rig.render();
    text(v, u8"0%");
    readable(v);
    text(v, u8"A 0");
    text(v, u8"透明");
    const auto prev = box(v, Previous);
    const auto x = box(v, Plane).x;
    assert(sample(v, mid_x(prev), mid_y(prev)) == 0x071ef9);
    assert(sample(v, x+2, mid_y(prev)) == 0x071ef9);
    assert(sample(v, x+prev.width/2, prev.y+1) != sample(v, x+prev.width/2, prev.y+7));
    assert(patch(v, u8"白地") == 0xffffff);
    rig.click(AlphaStrip, right(a)-1, mid_y(a));
    assert(rig.apply(Inspect{}).current == start.current);
    rig.apply(Opacity{0});
    rig.apply(Hue{1200});
    const auto hidden = rig.apply(SV{1000,1000});
    assert(hidden.current.ink == Rgba16{} && hidden.previous == start.current);
    text(rig.render(), u8"#00FF00");

    // Pass the shared value directly to a real editor on a separate test sheet.
    color::Surface sheet(13,13,1);
    Target paper{56,0,1};
    rgba::StrokeEditor editor(sheet, paper);
    const color::Dab dab[]{{{6,6,65535,true}, color::Pressure::Fixed}};
    const auto paint = [&](unsigned id) {
        return editor.paint({{paper,Origin::Human,7,id}, {rig.tools.foreground,rig.tools.radius_px}, dab});
    };
    const auto empty = paint(1);
    assert(empty.status == color::PaintStatus::Ok && !empty.committed && empty.damage.empty());
    assert(!sheet.tile_count() && !paper.revision && !editor.state().undo_depth);
    const auto restored = rig.apply(Opacity{128});
    assert((restored.current.ink == Rgba16{0,32896,0,32896}));
    assert(paint(2).committed && sheet.pixel(6,6) == rig.tools.foreground);
    assert(sheet.pixel(9,6).a > 0 && sheet.pixel(9,6).a < sheet.pixel(6,6).a);
    assert(patch(rig.render(), u8"白地") == packed(over(sheet.pixel(6,6),white)));
    assert(editor.undo(paper).committed && sheet.pixel(6,6) == Rgba16{});
    assert(editor.redo(paper).committed && sheet.pixel(6,6) == rig.tools.foreground);
    assert(rig.apply(Swap{}).current == hidden.current);
    assert(rig.apply(Swap{}).current == restored.current);
    assert(rig.tools.radius_px == 3 && rig.tools.pickup == 3210 && rig.tools.deposit == 47621);
    assert(rig.tools.wet && rig.tools.lasso);

    const auto invisible = rig.apply(Set{9,22,37,0});
    assert(invisible.current.ink == Rgba16{});
    for (int opacity = 1; opacity <= 255; ++opacity) {
        const Srgba8 expected{9,22,37,static_cast<std::uint8_t>(opacity)};
        assert(rig.apply(Opacity{opacity}).current.ink == color::from_srgb8(expected));
    }
    rig.tools.foreground = {0,0,1,1};
    const auto fine = rig.render();
    text(fine, u8"<1%");
    text(fine, u8"A <1");
    assert((rig.apply(Opacity{255}).current.srgb == Srgba8{0,0,255,255}));
    assert((rig.apply(Swap{}).current.ink == Rgba16{0,0,1,1}));
    assert(rig.event(E::Activate, AlphaStrip).changed && rig.tools.foreground == Rgba16{});
    assert(rig.event(E::Activate, AlphaStrip).changed && rig.tools.foreground.a == 65535);
    rig.apply(Opacity{232});
    assert(rig.event(E::Activate, AlphaStrip).changed && rig.tools.foreground.a == 230*257);
    rig.untouched();
    std::cout << "transparent and faint alpha, all 256 opacities, isolated RGBA stroke and history\n";
}

void achromatic() {
    Rig rig;
    rig.tools.foreground = {};
    const auto blank = rig.apply(Inspect{});
    assert(blank.current.srgb == Srgba8{} && blank.previous.ink == white);
    rig.apply(Opacity{255});
    rig.apply(Hue{2150});
    rig.apply(SV{800,0});
    assert(rig.tools.foreground == black);
    const auto restored = rig.apply(Value{750});
    assert((restored.current.hsv == Hsv{2150,800,750}));
    rig.apply(Saturation{0});
    rig.render();
    assert(rig.apply(Saturation{800}).current == restored.current);
    rig.apply(Set{120,120,120,255});
    assert(rig.apply(Inspect{}).current.hsv.h == 2150);
    rig.untouched();

    for (int r = 0; r < 256; ++r)
        for (int g = 0; g < 256; ++g)
            for (int b = 0; b < 256; ++b) {
                const Srgba8 p{static_cast<std::uint8_t>(r), static_cast<std::uint8_t>(g),
                               static_cast<std::uint8_t>(b), 255};
                assert(detail::rgb(detail::hsv(p)) == p);
            }
    std::cout << "16,777,216 straight sRGB colors round-trip through HSV\n";
}

void invalid_requests() {
    Rig rig;
    const auto before = rig.apply(Set{23,45,67,89});
    const auto guide = parse(operation_guide());
    const auto request = guide.at("examples").list().front();
    const auto denied = [&](std::string_view json, std::string_view why = "invalid") {
        const auto result = rig.json(json);
        assert(result.at("verdict").str() == why && !result.at("changed").flag());
        assert(!result.at("message").str().empty() && !result.has("current"));
        assert(rig.tools.foreground == before.current.ink);
    };
    for (auto value : {"", "{}", "[]", "null", R"({"op":"x","op":"y"})", "{", "\xff"})
        denied(value);
    for (const auto& value : std::vector<Json>{true, nullptr, "255", -1, 256, parse("1.5"),
                                              parse("1e2"), UINT64_MAX}) {
        auto data = request;
        data["args"]["a"] = value;
        denied(dump(data));
    }
    for (const auto field : {"version","args","ifTarget","op"}) {
        auto data = request;
        data.obj().erase(field);
        denied(dump(data));
    }
    auto data = request;
    data["args"]["extra"] = 1;
    denied(dump(data));
    data = request;
    data["version"] = 2;
    denied(dump(data));
    data = request;
    data["op"] = "dock.color.missing";
    denied(dump(data));
    data = request;
    data["ifTarget"]["document"] = UINT64_MAX;
    denied(dump(data), "stale");
    data["ifTarget"]["document"] = 0;
    denied(dump(data));
    rig.context.busy = true;
    denied(dump(request), "busy");
    rig.context.busy = false;
    assert(rig.panel.execute(rig.context, rig.tools, static_cast<Origin>(33), rig.context.target,
                             Swap{}).result.verdict == Verdict::Invalid);
    assert(rig.apply(Inspect{}) == before);
    rig.untouched();
}

void imported_precision() {
    Rig rig;
    for (const Rgba16 ink : {Rgba16{28115,12000,1,65535}, Rgba16{19,7,5,23},
                             Rgba16{821,1278,5714,15001}, Rgba16{65534,1,3,65535}}) {
        rig.tools.foreground = ink;
        const auto initial = rig.apply(Inspect{});
        assert(initial.current.source == ink);
        for (int n = 0; n < 256; ++n) {
            const int a = n * 257;
            const auto p = rig.apply(Opacity{n}).current;
            const auto expected = [&](int c) { return std::lround(double(c)*a/ink.a); };
            assert(p.ink.a == a && p.ink.r == expected(ink.r) && p.ink.g == expected(ink.g));
            assert(p.ink.b == expected(ink.b) && p.source == ink);
        }
        const auto full = rig.tools.foreground;
        if (ink.a == 65535) assert(full == ink);
        rig.tools.foreground = {};
        rig.render();
        assert(rig.apply(Opacity{255}).current.ink == full);
        assert(!rig.apply(Set{18,74,25,128}).current.source);
    }
    const auto v = rig.render();
    for (Id id : {SaturationTrack, ValueTrack}) {
        const auto track = box(v, id);
        rig.click(id, track.x, mid_y(track));
        assert(sample(rig.render(), track.x, bottom(track)-1) == workbench::Palette{}.rule);
        rig.click(id, right(track)-1, mid_y(track));
        assert(sample(rig.render(), right(track)-1, bottom(track)-1) == workbench::Palette{}.dim);
    }
    rig.untouched();
}

void palette_presets() {
    using List = std::vector<std::uint32_t>;
    Rig rig;
    const auto initial = rig.apply(Set{21, 42, 63, 128});
    const auto original = rig.render();
    const auto install = [&](List entries) {
        rig.tools.palette = std::make_shared<const List>(std::move(entries));
    };
    // Never expose a partial set of controls for an out-of-contract list.
    for (const auto& list : {List{}, List{0x112233, 0x1000000}, List(palette_limit + 1, 0)}) {
        install(list);
        same_view(original, rig.render());
        assert(rig.event(E::Activate, FirstPreset).verdict == Verdict::Invalid);
    }

    List colors{0x345678, 0x345678, 0x000000, 0xffffff};
    while (colors.size() < palette_limit) colors.push_back(0x802000 + unsigned(colors.size()));
    install(colors);
    for (const int dpi : {48, 96, 119, 144, 192, 768}) {
        const auto px = [=](int dip) { return (dip * dpi + 48) / 96; };
        for (const int h : {304, 399, 400, 462, 540, 670}) {
            const Rect area{17, 23, px(232), px(h)};
            const auto v = rig.render(area, dpi);
            assert(v.controls.size() == 6 + palette_limit);
            readable(v);
            std::vector<Rect> hits;
            for (const auto& control : v.controls) {
                const auto [id, b, enabled] = control.hit;
                assert(enabled && workbench::intersect(b, area) == b);
                assert(b.width >= px(20) && b.height >= px(20));
                for (auto other : hits) assert(!workbench::intersect(b, other).visible());
                hits.push_back(b);
                if (id < FirstPreset) continue;
                assert(control.operation == "dock.color.palette.select");
                assert(sample(v, mid_x(b), mid_y(b)) == colors.at(id - FirstPreset));
            }
            for (const auto& d : v.paint) assert(workbench::intersect(area, d.bounds) == d.bounds);
        }
    }
    assert(rig.apply(Inspect{}) == initial);
    const auto v = rig.render();
    const auto first = box(v, static_cast<Id>(FirstPreset));
    const int x = mid_x(first), y = mid_y(first);
    const auto down = [&] { assert(rig.event(E::Down, FirstPreset, x, y).verdict == Verdict::Ready); };
    down();
    assert(rig.tools.foreground == initial.current.ink);
    assert(rig.event(E::Up, FirstPreset, right(first), y).verdict == Verdict::Ready);
    down();
    assert(rig.event(E::Escape, FirstPreset).changed);
    assert(rig.apply(Inspect{}) == initial);
    down();
    install({0xaa3388});
    assert(rig.event(E::Up, FirstPreset, x, y).verdict == Verdict::Stale);
    assert(rig.event(E::Activate, FirstPreset).verdict == Verdict::Stale);
    rig.render();
    assert(rig.event(E::Activate, FirstPreset + 1).verdict == Verdict::Invalid);
    rig.context.busy = true;
    assert(rig.event(E::Activate, FirstPreset).verdict == Verdict::Busy);
    rig.context.busy = false;
    assert(rig.apply(Inspect{}) == initial);

    rig.click(static_cast<Id>(FirstPreset), x, y);
    const auto chosen = rig.apply(Inspect{});
    assert((chosen.current.srgb == Srgba8{170, 51, 136, 128}));
    assert(chosen.current.ink == color::from_srgb8(chosen.current.srgb));
    assert(chosen.previous == initial.current && rig.render().controls.back().selected);
    assert(rig.apply(Swap{}).current == initial.current);

    install(colors);
    rig.tools.foreground = {1, 2, 3, 15001};
    rig.render(tall);
    const auto last = FirstPreset + static_cast<surface::Id>(colors.size()) - 1;
    assert(rig.event(E::Activate, last).changed);
    assert(rig.tools.foreground == color::mix_swatches({}, color::from_srgb8({128,32,23,255}), 15001));
    rig.apply(Opacity{0});
    rig.render();
    assert(rig.event(E::Activate, FirstPreset).changed && rig.tools.foreground == Rgba16{});
    assert((rig.apply(Opacity{255}).current.srgb == Srgba8{52, 86, 120, 255}));
    rig.untouched();
}

void fractional_sizes() {
    Rig rig;
    rig.apply(Set{255,255,255,0});
    rig.apply(Hue{3600});
    rig.apply(SV{1000,1000});
    for (int dpi = 48; dpi <= 192; ++dpi) {
        const auto px = [=](int dip) { return (dip*dpi + 48) / 96; };
        for (auto r : {Rect{INT_MIN,0,px(232),px(304)}, Rect{51,3,px(240),px(600)},
                       Rect{0,INT_MAX-px(360),px(320),px(360)}}) {
            const auto v = rig.render(r, dpi);
            assert(v.controls.size() == 6);
            for (const auto& d : v.paint) assert(workbench::intersect(r, d.bounds) == d.bounds);
            readable(v);
        }
    }
    rig.untouched();
}
} // namespace slopigment::studio::dockui::picker::tests

int main() {
    using namespace slopigment::studio::dockui::picker::tests;
    factory();
    geometry();
    parity();
    keyboard();
    fractional_sizes();
    palette_presets();
    imported_precision();
    transparent_ink();
    achromatic();
    invalid_requests();
    capture();
    conflicts();
    white_reference();
    layer_order();
    orange_sweep();
    independent_axes();
    ground_comparison();
}
