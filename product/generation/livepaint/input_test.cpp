// SPDX-License-Identifier: Apache-2.0
#include "product/generation/api.hpp"
#include "product/panels/api.hpp"
#include "product/workbench/tests/check.hpp"
#include <array>
#include <stdexcept>

namespace slopigment::studio::livepaint_test {
namespace {
using A = input::Action;
using color::Rgba16;
using generation::composite;
using generation::has_color;
using generation::layer_pixel;
namespace wb = workbench;
constexpr Rgba16 red{65535,0,0,65535}, blue{0,0,65535,65535}, white{65535,65535,65535,65535};

struct Sheet {
    integration::Session session;
    wb::Workspace ui;
    const core::Document& doc;

    Sheet(int width, int height) : session(55,width,height), ui(session), doc(session.document()) {
        CHECK(ui.activate(wb::Actual).verdict == Verdict::Ready && ui.zoom() == 1);
        CHECK(ui.command(gui::Size2).verdict == Verdict::Ready && ui.diameter() == 2);
        (void)ui.paint();
    }
    void select(Rgba16 fg, int deposit = 65535, int pickup = 0, bool wet = false) {
        const dockui::Tools tools{fg,ui.diameter()/2,pickup,deposit,wet};
        CHECK(ui.select_paint(doc.target(),tools) == Verdict::Ready);
    }
    wb::Result pen(A action, int x, int y, std::optional<unsigned> force = 1024,
                   input::PacketStamp stamp = {}, std::uint32_t owner = 7) {
        const auto paper = ui.layout().paper;
        return ui.pointer({input::Source::Pen,owner,action,paper.x+x,paper.y+y,true,
                           action==A::Down || action==A::Update,force,true,stamp});
    }
    void dot(int x, int y, unsigned force = 1024) {
        CHECK(pen(A::Down,x,y,force).verdict == Verdict::Ready);
        CHECK(pen(A::Up,x,y,0).committed);
    }
    Rgba16 pixel(int x, int y) const { return layer_pixel(doc,doc.target().layer,x,y); }
    void check(int x, int y, Rgba16 expected) const {
        CHECK(pixel(x,y) == expected);
        CHECK(composite(doc,x,y) == color::source_over(expected,white));
    }
};

void layers_of_paint() {
    Sheet s(12,5);
    s.select(red);
    s.dot(2,2);
    s.check(2,2,red);
    s.select(red,21845);
    const Rgba16 thin{21845,0,0,21845};
    std::array<Rgba16,4> passes{};
    for (std::size_t i=1; i<passes.size(); ++i) {
        passes[i] = color::source_over(thin,passes[i-1]);
        CHECK(passes[i-1].a < passes[i].a && passes[i].a < red.a);
        CHECK(!s.pen(A::Down,9,2).damage.empty());
        CHECK(s.pen(A::Update,9,2).damage.empty());
        s.check(9,2,passes[i]);
        CHECK(s.pen(A::Up,9,2,0).committed && s.doc.undo_depth() == i+1);
    }
    for (int i=2; i>=0; --i) {
        CHECK(s.ui.command(gui::Undo).committed);
        s.check(9,2,passes[std::size_t(i)]);
        s.check(2,2,red);
    }
    CHECK(s.ui.command(gui::Undo).committed && !has_color(s.doc));
    const auto target = s.doc.target();
    for (const bool transparent : {false,true}) {
        s.select(transparent ? Rgba16{} : blue,transparent ? 65535 : 0,65535,true);
        CHECK(s.pen(A::Down,2,2).damage.empty());
        CHECK(!s.pen(A::Up,2,2,0).committed);
        CHECK(target == s.doc.target() && !has_color(s.doc) && s.doc.redo_depth() == 4);
    }
    CHECK(s.ui.command(gui::Redo).committed);
    s.check(2,2,red);
}

void first_pressure() {
    Sheet s(17,80);
    s.select(blue);
    const auto before = s.ui.counters();
    for (unsigned i=0; i<40; ++i) {
        const auto raw = i%2 ? 4u : 1u;
        const auto alpha = std::uint16_t(raw*64);
        const int y = int(i)*2;
        CHECK(s.pen(A::Down,1,y,std::nullopt).damage.empty());
        CHECK(s.pen(A::Update,3,y,0).damage.empty());
        CHECK(s.ui.inking() && !s.doc.drawing() && s.doc.undo_depth() == i);
        CHECK(!s.pen(A::Update,6,y,raw).damage.empty());
        s.check(3,y,{});
        s.check(6,y,{0,0,alpha,alpha});
        CHECK(s.pen(A::Update,9,y,0).damage.empty());
        CHECK(!s.pen(A::Update,14,y,raw).damage.empty());
        CHECK(s.pen(A::Up,14,y,0).committed);
        s.check(10,y,{});
        s.check(14,y,{0,0,alpha,alpha});
    }
    const auto after = s.ui.counters();
    CHECK(s.doc.undo_depth() == 40 && after.ink_packets-before.ink_packets == 240);
    CHECK(after.builds == before.builds && after.thumbnails == before.thumbnails);
    CHECK(after.measurements == before.measurements && after.ui_pixels == before.ui_pixels);
}

// Reference uses one division for the complete 16-bit product. Rounding
// coverage or the swatch to an 8-bit intermediate loses faint channels.
Rgba16 scale(Rgba16 c, unsigned deposit, unsigned pressure) {
    const auto component = [=](unsigned value) {
        constexpr auto denominator = 65535ULL*65535;
        return std::uint16_t((std::uint64_t(value)*deposit*pressure + denominator/2)/denominator);
    };
    return {component(c.r),component(c.g),component(c.b),component(c.a)};
}

void faint_coverage() {
    constexpr Rgba16 tint{213,9487,43529,45731};
    Sheet s(17,13);
    CHECK(s.ui.command(gui::Size4).verdict == Verdict::Ready && s.ui.diameter() == 4);
    s.select(tint,513);
    Canvas mask(17,13);
    Stroke stroke(mask,{2});
    for (unsigned i : {0u,1u,2u}) {
        const auto force = 256u << i;
        const int x = 3+5*int(i);
        const auto p = std::uint16_t((force*65535+512)/1024);
        stroke.append({x,4,p,true});
        CHECK(!s.pen(i ? A::Update : A::Down,x,4,force).damage.empty());
    }
    CHECK(s.pen(A::Up,13,4,0).committed);
    for (int y=0; y<9; ++y) for (int x=0; x<17; ++x)
        s.check(x,y,scale(tint,513,mask.alpha(x,y)));
    CHECK(s.pixel(3,4).a < s.pixel(8,4).a && s.pixel(8,4).a < s.pixel(13,4).a);
    CHECK(s.pixel(3,6).a && s.pixel(3,6).a < s.pixel(13,6).a);
    CHECK(s.pixel(13,4).r == 2 && !s.pixel(13,7).a);
    s.select(tint,1);
    s.dot(4,10);
    s.check(4,10,{0,0,1,1});
    s.select(tint);
    CHECK(s.ui.activate(wb::Tone+5).verdict == Verdict::Ready && s.ui.density() == 50);
    s.dot(9,10,256);
    s.check(9,10,scale(tint,65535,8192));
    CHECK(s.ui.activate(wb::Pressure).verdict == Verdict::Ready && !s.ui.pressure_enabled());
    s.dot(14,10,1);
    s.check(14,10,scale(tint,65535,32767));
}

void pressure_width(Rgba16 color) {
    constexpr int width = 181, height = 49, y = 24;
    Sheet s(width,height);
    auto& ui = s.ui;
    CHECK(ui.command(gui::Size20).verdict == Verdict::Ready);
    CHECK(ui.activate(wb::Tone+5).verdict == Verdict::Ready && ui.density() == 50);
    s.select(color);
    auto toggle = [&] {
        const auto target = s.doc.target();
        const bool prior = ui.pressure_width_enabled();
        wb::tests::click(ui,gui::EditMenu);
        CHECK(ui.find(wb::PressureWidth) && ui.find(wb::PressureWidth)->checked == prior);
        wb::tests::click(ui,wb::PressureWidth);
        CHECK(!ui.menu() && ui.pressure_width_enabled() != prior && s.doc.target() == target);
    };
    auto line = [&](A end) {
        CHECK(s.pen(A::Down,12,y,0).damage.empty() && !s.doc.drawing());
        CHECK(ui.activate(gui::EditMenu).verdict == Verdict::Busy);
        for (int x : {12,36,90,144,168})
            CHECK(s.pen(A::Update,x,y,x == 90 ? 1024u : 128u).verdict == Verdict::Ready);
        CHECK(s.pen(end,168,y,0).committed == (end == A::Up));
        CHECK(!s.doc.drawing() && !ui.inking());
        ui.idle();
    };
    auto pixels = [&] {
        std::vector<Rgba16> values;
        for (int row = 0; row < height; ++row)
            for (int x = 0; x < width; ++x) values.push_back(s.pixel(x,row));
        return values;
    };
    const auto blank = pixels();
    for (bool opacity : {true,false}) {
        if (!opacity) wb::tests::click(ui,wb::Pressure);
        CHECK(ui.pressure_enabled() == opacity && !ui.pressure_width_enabled());
        // Off: compare all channels and every pixel with the previous fixed
        // spacing, including density rounding BEFORE pressure interpolation.
        Canvas original(width,height);
        Stroke fixed(original,{10});
        for (int x : {12,36,90,144,168})
            fixed.append({x,y,std::uint16_t(x == 90 || !opacity ? 32767 : 4096),true});
        line(A::Up);
        CHECK(has_color(s.doc) == (color == blue));
        for (int row = 0; row < height; ++row)
            for (int x = 0; x < width; ++x)
                CHECK(s.pixel(x,row) == scale(color,65535,original.alpha(x,row)));
        CHECK(ui.command(gui::Undo).committed && pixels() == blank);

        toggle();
        line(A::Cancel);
        CHECK(!s.doc.undo_depth() && pixels() == blank);
        line(A::Up);
        CHECK(s.doc.undo_depth() == 1 && has_color(s.doc) == (color == blue));
        CHECK(s.pixel(24,y).a == (opacity ? 4096 : 32767));
        CHECK(!s.pixel(24,y+5).a && s.pixel(90,y+8).a == 32767 && !s.pixel(156,y+5).a);
        const auto ink = pixels();
        CHECK(ui.command(gui::Undo).committed && pixels() == blank);
        toggle(); // Redo uses the captured dynamics, not the current checkbox.
        CHECK(ui.command(gui::Redo).committed && pixels() == ink);
        CHECK(ui.command(gui::Undo).committed);
    }

    // Eraser shares the width response, but never the brush's 50% density.
    line(A::Up);
    const auto before = pixels();
    CHECK(ui.key(desktop::Key::Eraser).verdict == Verdict::Ready);
    toggle();
    line(A::Cancel);
    CHECK(pixels() == before);
    line(A::Up);
    CHECK(s.doc.undo_depth() == 2 && !s.pixel(24,y).a && !s.pixel(90,y+8).a);
    CHECK(s.pixel(24,y+5).a == 32767 && s.pixel(156,y+5).a == 32767);
    const auto erased = pixels();
    CHECK(ui.command(gui::Undo).committed && pixels() == before);
    CHECK(ui.command(gui::Redo).committed && pixels() == erased);
}

void width_with_wet_paint() {
    Sheet s(140,40);
    s.select(blue);
    s.dot(12,20);
    CHECK(s.ui.command(gui::Size20).verdict == Verdict::Ready);
    wb::tests::click(s.ui,gui::EditMenu);
    wb::tests::click(s.ui,wb::PressureWidth);
    wb::tests::click(s.ui,wb::Pressure);
    CHECK(s.ui.set_stabilization(s.doc.target(),100) == Verdict::Ready);
    s.select(red,65535,65535,true);
    s.pen(A::Down,12,20,128);
    s.pen(A::Update,40,20,128);
    CHECK(s.pen(A::Update,70,20,0).damage.empty()); // break, reset pickup
    s.pen(A::Update,100,20,1024);
    CHECK(s.pen(A::Up,100,20,0).committed);
    s.check(40,20,blue); // fixed opacity also preserves the original pickup strength
    s.check(40,25,{});
    s.check(70,20,{});
    s.check(100,28,red);
}

void tile_crossing() {
    static_assert(Canvas::side == color::Surface::tile_side);
    constexpr int edge = Canvas::side, inside = 16;
    Sheet s(edge+10,edge+10);
    CHECK(s.ui.command(gui::Size4).verdict == Verdict::Ready);
    for (const int c : {inside,edge}) {
        s.select(blue);
        s.dot(c-5,c-4);
        s.select(red,41359,32901,true);
        s.pen(A::Down,c-5,c-4,512);
        s.pen(A::Update,c,c,1024);
        s.pen(A::Update,c+6,c+5,256);
        CHECK(s.pen(A::Up,c+6,c+5,0).committed);
    }
    // Include both sides of the horizontal and vertical tile seams,
    // the high-contrast edges of the dab, and undisturbed paper.
    for (int dy=-8; dy<=8; ++dy) for (int dx=-8; dx<=8; ++dx)
        s.check(edge+dx,edge+dy,s.pixel(inside+dx,inside+dy));
    const auto middle = s.pixel(edge,edge);
    CHECK(middle.r && middle.b && middle.a == 41359);
    s.check(edge,edge+5,{});
}

void pressure_and_pickup() {
    Sheet s(25,19);
    int y = 2;
    for (unsigned raw : {256u,512u,1024u}) {
        const auto p = std::uint16_t((raw*65535+512)/1024);
        s.select(blue);
        s.dot(2,y);
        s.select(red,30001,65535,true);
        s.pen(A::Down,2,y,raw/2);
        s.pen(A::Update,2,y,raw);
        CHECK(s.pen(A::Update,2,y,raw).damage.empty());
        s.pen(A::Update,10,y,1024);
        const Rgba16 carried{std::uint16_t(65535-p),0,p,65535};
        s.check(10,y,scale(carried,30001,65535));
        s.pen(A::Update,14,y,0);
        s.pen(A::Update,20,y,1024);
        CHECK(s.pen(A::Up,20,y,0).committed);
        s.check(14,y,{});
        s.check(20,y,scale(red,30001,65535));
        y += 4;
    }
    // A wet tip cannot pick up from a lower layer, even if it is opaque.
    s.select(blue);
    s.dot(2,15);
    CHECK(s.session.create_layer(s.doc.target()) == Verdict::Ready);
    s.ui.sync();
    s.select(red,65535,65535,true);
    s.pen(A::Down,2,15);
    s.pen(A::Update,10,15);
    CHECK(s.pen(A::Up,10,15,0).committed);
    s.check(2,15,red);
    s.check(10,15,red);
    CHECK(layer_pixel(s.doc,1,2,15) == blue);
    CHECK(s.ui.key(desktop::Key::Eraser).verdict == Verdict::Ready);
    s.dot(2,15);
    CHECK(s.pixel(2,15) == Rgba16{} && composite(s.doc,2,15) == blue);
    CHECK(s.ui.command(gui::Undo).committed);
    s.check(2,15,red);
}

void pickup_sites() {
    Sheet s(17,5);
    s.select(blue);
    s.dot(8,2);
    const auto line = [&](bool stop) {
        s.pen(A::Down,2,2);
        if (stop) s.pen(A::Update,8,2);
        s.pen(A::Update,14,2);
        CHECK(s.pen(A::Up,14,2,0).committed);
    };
    // Interpolated dabs cover the blue patch, but only an actual sample
    // there picks up blue. Both paths begin and end on transparent pixels.
    s.select(red,65535,65535,true);
    line(false);
    s.check(8,2,red);
    s.check(14,2,red);
    CHECK(s.ui.command(gui::Undo).committed);
    line(true);
    s.check(14,2,blue);
    CHECK(s.ui.command(gui::Undo).committed);
    for (const bool wet : {true,false}) {
        s.select(red,65535,wet ? 0 : 65535,wet);
        line(true);
        s.check(14,2,red);
        CHECK(s.ui.command(gui::Undo).committed);
    }
    for (const bool transparent : {true,false}) {
        s.select(transparent ? Rgba16{} : red,transparent ? 65535 : 0,65535,true);
        s.pen(A::Down,8,2);
        s.pen(A::Update,14,2);
        CHECK(!s.pen(A::Up,14,2,0).committed && s.doc.undo_depth() == 1);
        s.check(8,2,blue);
        s.check(14,2,{});
    }
    CHECK(s.ui.command(gui::Undo).committed);
    s.select({0,0,32768,32768});
    s.dot(8,2);
    s.select({32768,0,0,32768},65535,65535,true);
    line(true);
    constexpr Rgba16 mixed{16384,0,16384,32768};
    s.check(14,2,mixed);
    // Layer opacity affects display after the brush has sampled raw pixels.
    CHECK(s.ui.command(gui::Undo).committed);
    CHECK(s.session.set_opacity(s.doc.target(),16384) == Verdict::Ready);
    s.ui.sync();
    line(true);
    CHECK(s.pixel(14,2) == mixed);
    CHECK(composite(s.doc,14,2) == color::source_over({4096,0,4096,8192},white));
}

void guard_selection() {
    Sheet s(17,5);
    const auto target = s.doc.target();
    s.select(red);
    const dockui::Tools other{blue};
    CHECK(s.ui.select_paint({},other) == Verdict::Invalid);
    for (const auto t : {Target{56,target.revision,1},Target{55,target.revision+1,1},
                         Target{55,target.revision,2}})
        CHECK(s.ui.select_paint(t,other) == Verdict::Stale);
    for (const auto& bad : {dockui::Tools{{2,0,0,1}},dockui::Tools{blue,0},
                          dockui::Tools{blue,1,-1},dockui::Tools{blue,1,0,65536}})
        CHECK(s.ui.select_paint(target,bad) == Verdict::Invalid);
    CHECK(s.pen(A::Down,2,2,0).damage.empty());
    CHECK(s.ui.select_paint(target,other) == Verdict::Busy);
    // Even a direct writer changing the Session between contact and Begin
    // cannot displace the last committed selection for this stroke.
    generation::set_paint(s.session,{blue});
    CHECK(!s.pen(A::Update,2,2).damage.empty());
    s.check(2,2,red);
    CHECK(s.ui.select_paint(target,other) == Verdict::Busy);
    generation::set_paint(s.session,{blue});
    s.pen(A::Update,8,2);
    s.check(8,2,red);
    CHECK(s.pen(A::Up,8,2,0).committed);
    CHECK(s.ui.select_paint(target,other) == Verdict::Stale);
    s.dot(14,2);
    s.check(14,2,red);
    CHECK(s.doc.undo_depth() == 2);

    // External edits can land between two quick contacts, before idle().
    CHECK(s.session.create_layer(s.doc.target()) == Verdict::Ready);
    CHECK(s.pen(A::Down,2,2,1024,{1,1,1}).verdict == Verdict::Stale);
    CHECK(!s.ui.captured() && !s.doc.drawing());
    CHECK(s.pen(A::Down,2,2,1024,{1,1,1}).damage.empty() && !s.ui.captured());
    CHECK(s.pixel(2,2) == Rgba16{} && layer_pixel(s.doc,1,2,2) == red);
}

void guard_contact() {
    Sheet s(17,5);
    s.select(red);
    CHECK(s.pen(A::Down,2,2,0,{1,1,1}).damage.empty());
    CHECK(s.session.create_layer(s.doc.target()) == Verdict::Ready);
    const auto now = s.doc.target();
    CHECK(s.pen(A::Update,2,2,512,{1,1,2}).verdict == Verdict::Stale);
    CHECK(!s.ui.captured() && !s.doc.drawing() && !has_color(s.doc) && s.ui.idle());
    CHECK(s.doc.target() == now);
    s.pen(A::Down,2,2,0,{1,2,1});
    CHECK(s.session.mapped_ink({Event::Begin,8,{14,2,65535,true}},{1}).verdict == Verdict::Ready);
    s.ui.capture_lost(7);
    CHECK(!s.ui.inking() && s.doc.drawing() && s.session.workspace().owner() == 8);
    CHECK(s.session.capture_lost().has_value() && s.ui.idle());
    CHECK(!s.doc.drawing() && !s.session.workspace().drawing());
    // A late packet and an unrelated disconnect cannot end the real contact.
    s.pen(A::Down,2,2,512,{1,3,1});
    s.pen(A::Update,6,2,1024,{1,3,3});
    s.pen(A::Up,6,2,0,{1,3,2});
    s.pen(A::Disconnect,0,0,0,{2,0,0},99);
    CHECK(s.ui.inking() && s.doc.drawing());
    s.check(6,2,red);
    s.pen(A::Disconnect,0,0,0,{1,0,0},99);
    CHECK(!s.ui.inking() && !s.doc.drawing() && !has_color(s.doc) && s.doc.target() == now);
    CHECK(!s.pen(A::Down,2,2,1024,{1,4,1}).committed && !s.ui.inking());
    s.pen(A::Down,2,2,1024,{3,1,1});
    s.check(2,2,red);
    s.pen(A::Cancel,2,2,0,{3,1,2});
    CHECK(!s.ui.captured() && !has_color(s.doc) && s.doc.target() == now);

    // A delayed loss notification must not cancel a newer Session owner.
    s.pen(A::Down,2,2,1024,{3,2,1});
    CHECK(s.session.capture_lost().has_value());
    CHECK(s.session.mapped_ink({Event::Begin,8,{14,2,65535,true}},{1}).verdict == Verdict::Ready);
    s.ui.capture_lost(7);
    CHECK(!s.ui.captured() && s.doc.drawing() && s.session.workspace().owner() == 8);
    CHECK(s.session.capture_lost().has_value() && s.ui.idle());
    CHECK(!has_color(s.doc) && s.doc.target() == now);

    s.pen(A::Down,2,2,0,{3,3,1});
    CHECK(s.session.mapped_ink({Event::Begin,8,{14,2,65535,true}},{1}).verdict == Verdict::Ready);
    CHECK(s.pen(A::Update,2,2,512,{3,3,2}).verdict == Verdict::Busy);
    CHECK(!s.ui.captured() && s.session.workspace().owner() == 8);
    CHECK(s.session.capture_lost().has_value() && s.ui.idle());
    CHECK(!has_color(s.doc) && s.doc.target() == now);
}

void layer_and_pressure_controls() {
    Sheet s(19,5);
    const auto& doc = s.doc;
    auto& ui = s.ui;
    s.select(red);
    const auto setting = [&](auto setter, auto off, auto on) {
        CHECK((s.session.*setter)(doc.target(),off) == Verdict::Ready);
        ui.sync();
        const auto target = doc.target();
        s.pen(A::Down,2,2);
        CHECK(!ui.inking() && !doc.drawing());
        CHECK(!s.pen(A::Up,2,2,0).committed && doc.target() == target && !has_color(doc));
        CHECK((s.session.*setter)(doc.target(),on) == Verdict::Ready);
        ui.sync();
    };
    setting(&integration::Session::set_locked,true,false);
    setting(&integration::Session::set_visible,false,true);
    setting(&integration::Session::set_opacity,0,65535);
    CHECK(ui.calibrate({{128,256,900}}));
    s.dot(2,2,256);
    s.check(2,2,{32768,0,0,32768});
    CHECK(ui.idle());
    CHECK(ui.hold(desktop::Key::Picker,true).verdict == Verdict::Ready);
    s.pen(A::Down,2,2);
    s.pen(A::Up,2,2,0);
    CHECK(ui.density() == 39 && doc.undo_depth() == 1);
    CHECK(ui.hold(desktop::Key::Picker,false).verdict == Verdict::Ready);
    s.dot(8,2);
    s.check(8,2,scale(red,65535,65535*39/100));
    CHECK(ui.activate(wb::Tone).verdict == Verdict::Ready);
    s.pen(A::Down,14,2);
    CHECK(!ui.calibrate({}) && doc.drawing());
    ui.focus_lost();
    CHECK(!ui.captured() && !doc.drawing() && doc.undo_depth() == 2);
    s.check(14,2,{});
}

void retained_frames() {
    Sheet s(73,55);
    auto& ui = s.ui;
    wb::tests::Retained view(ui.layout().client);
    view.apply(ui.paint(true));
    s.select({0,0,0,65535});
    s.dot(11,12,512);
    CHECK(!has_color(s.doc) && s.doc.layers().canvas(1).alpha(11,12) == 32768);
    view.apply(ui.paint());
    CHECK(ui.idle());
    view.verify(ui);
    s.select({19303,1207,32766,32999},37653);
    for (int steps : {0,4,-4}) {
        CHECK(ui.activate(wb::Actual).verdict == Verdict::Ready);
        if (steps) CHECK(ui.wheel(steps).verdict == Verdict::Ready);
        view.verify(ui);
        const auto r = ui.layout().visible;
        const auto x = wb::tests::x(r), y = wb::tests::y(r);
        for (bool cancel : {true,false}) {
            wb::tests::pen(ui,A::Down,x,y,512);
            CHECK(has_color(s.doc));
            view.apply(ui.paint());
            wb::tests::pen(ui,A::Update,x+6,y-2);
            view.apply(ui.paint());
            view.compare(ui);
            const auto result = wb::tests::pen(ui,cancel ? A::Cancel : A::Up,x+6,y-2,0,17,false);
            CHECK(result.committed != cancel && has_color(s.doc) != cancel);
            view.apply(ui.paint());
            CHECK(ui.idle());
            view.verify(ui);
            // Rebuild all thumbnails and the canvas from the layer data.
            ui.sync();
            view.compare(ui);
        }
        bool refused = false;
        try { (void)ui.composite(); }
        catch (const std::invalid_argument&) { refused = true; }
        CHECK(refused && has_color(s.doc));
        CHECK(ui.command(gui::Undo).committed && !has_color(s.doc));
        view.verify(ui);
        ui.sync();
        view.compare(ui);
        CHECK(ui.composite()[12*73+11] == 32767);
        CHECK(ui.command(gui::Redo).committed && has_color(s.doc));
        view.verify(ui);
        ui.sync();
        view.compare(ui);
        CHECK(ui.command(gui::Undo).committed && !has_color(s.doc));
        view.verify(ui);
    }
}
} // namespace

void input_tests() {
    layers_of_paint();
    first_pressure();
    faint_coverage();
    pressure_width({0,0,0,65535});
    pressure_width(blue);
    width_with_wet_paint();
    tile_crossing();
    pressure_and_pickup();
    pickup_sites();
    guard_selection();
    guard_contact();
    layer_and_pressure_controls();
    retained_frames();
}
} // namespace slopigment::studio::livepaint_test
