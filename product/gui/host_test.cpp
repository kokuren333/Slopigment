// SPDX-License-Identifier: Apache-2.0
#include "product/gui/diagnostics.hpp"
#include "product/gui/probe.hpp"
#include "product/workbench/tests/check.hpp"
#include <iostream>

namespace {
using namespace slopigment;
using namespace studio;
using namespace gui;
using namespace gui::probe;
namespace wb = workbench;
using AI = aw::Command;

// Drive only the public App entry points used by the window. The read-only
// workbench is evidence of routing, never a second input or drawing path.
void paint_and_capture(desktop::Viewport viewport) {
    unsigned measurements{};
    Services services;
    services.measure = [&](View text,int em) {
        ++measurements;
        int width = 0;
        for (char8_t c : text) if ((c&192) != 128) width += c < 128 ? (em+1)/2 : em;
        return width;
    };
    App app(services);
    app.resize(viewport);
    const auto* ui = app.workbench();
    CHECK(ui && &ui->session() == &app.session());
    const auto& doc = app.session().document();
    const auto& l = ui->layout();
    CHECK(l.rail == app.layout().tools && app.layout().paper == l.paper && l.map.visible());
    const auto first = app.paint();
    CHECK(contains(first,u8"ナビゲーター") && contains(first,u8"ブラシサイズ") && contains(first,u8"白い用紙"));
    CHECK(!app.status().empty() && app.status() == ui->status());
    CHECK(first.measured == first.foreground.size() && measurements > 0);
    wb::tests::Retained display(l.client);
    display.apply(first);
    const int u = x(l.visible)-100, v = y(l.visible);
    const auto at = *l.pixel_at(u,v);
    pen(app,A::Update,u,v,512,11,false);
    app.pointer({input::Source::Touch,11,A::Down,u,v,true,true});
    app.pointer({input::Source::PromotedMouse,11,A::Down,u,v,true,true});
    CHECK(!ui->captured() && !doc.drawing());
    const auto before = ui->counters();
    const auto metrics = measurements;
    pen(app,A::Down,u,v,0);
    CHECK(ui->inking() && !doc.drawing() && !app.mouse_captured());
    app.key({Key::F8});
    app.key({Key::N,true,true});
    app.wheel(1,u,v);
    mouse(app,A::Down,u,v);
    CHECK(!app.editing() && !doc.drawing() && app.paint().images.empty());
    for (int i=0;i<96;++i) {
        pen(app,A::Update,u+i*2,v+i%5,512+i*4);
        if (i == 0) CHECK(doc.layers().canvas(1).alpha(at.x,at.y) == 32768);
        CHECK(doc.drawing() && !app.poll());
        const auto invalid = app.damage();
        const auto frame = app.paint();
        CHECK(frame.images.size() == 1 && frame.foreground.empty() && frame.background.empty());
        CHECK(invalid[0] == frame.images[0].bounds && invalid[0].width < 64 && invalid[0].height < 64);
        for (std::size_t j=1;j<invalid.size();++j) CHECK(!invalid[j].visible());
        CHECK(ui->damage().size() == 1 && ui->damage().front() == invalid[0]);
        display.apply(frame);
    }
    const auto after = ui->counters();
    CHECK(after.ink_packets == before.ink_packets+97 && measurements == metrics);
    CHECK(after.builds == before.builds && after.thumbnails == before.thumbnails);
    CHECK(after.symbols == before.symbols && after.brush_strips == before.brush_strips);
    CHECK(after.ui_pixels == before.ui_pixels && after.full_frames == before.full_frames);
    pen(app,A::Up,u+190,v,0,11,false);
    CHECK(doc.undo_depth() == 1 && app.unsaved() && ui->unsaved() && !ui->captured());
    const auto release = app.damage();
    display.apply(app.paint());
    for (auto r : release) CHECK(r != l.client);
    for (auto r : ui->damage())
        CHECK(std::ranges::any_of(release,[&](Rect b) { return wb::tests::inside(b,r); }));
    CHECK(ui->counters().thumbnails > after.thumbnails && ui->counters().full_frames == before.full_frames);
    display.compare(app);
    const auto ink = copy(app);
    mouse(app,A::Down,u,v+64);
    CHECK(app.mouse_captured() && doc.drawing());
    display.apply(app.paint());
    app.capture_lost(11);
    CHECK(doc.drawing());
    app.capture_lost(0);
    display.apply(app.paint());
    CHECK(!doc.drawing() && !app.mouse_captured() && copy(app) == ink);
    display.compare(app);
    click(app,Undo);
    CHECK(!doc.undo_depth() && !doc.layers().canvas(1).tile_count());
    app.key({Key::Z,true,true});
    CHECK(doc.undo_depth() == 1 && copy(app) == ink);
}

void tools_and_navigation() {
    App app;
    const auto& ui = *app.workbench();
    const auto& l = ui.layout();
    const auto& doc = app.session().document();
    const auto& layers = doc.layers();
    const auto& desktop = app.session().workspace();
    const auto canvas = l.paper;
    const auto point = *l.pixel_at(x(canvas),y(canvas));
    click(app,Size20);
    CHECK(app.diameter() == 20);
    const auto track = ui.find(C::Size)->track;
    mouse(app,A::Down,x(track),y(track));
    mouse(app,A::Update,track.x+track.width-1,y(track));
    CHECK(app.diameter() == 20 && ui.find(C::Size)->value == 64);
    mouse(app,A::Up,track.x+track.width-1,y(track),false);
    CHECK(app.diameter() == 64);
    click(app,wb::Tone+5);
    CHECK(ui.density() == 50);
    click(app,canvas);
    const auto& ink = layers.canvas(1);
    CHECK(ink.alpha(point.x,point.y) == 32767 && doc.undo_depth() == 1);
    app.key({Key::E});
    CHECK(desktop.tool() == C::Eraser);
    click(app,canvas);
    CHECK(!ink.alpha(point.x,point.y) && doc.undo_depth() == 2);
    app.key({Key::Z,true});
    CHECK(ink.alpha(point.x,point.y) == 32767);
    app.key({Key::B});
    click(app,wb::Tone);
    click(app,control(C::Picker));
    click(app,canvas);
    CHECK(ui.density() == 50 && desktop.tool() == C::Picker);
    click(app,control(C::Brush));
    click(app,wb::Pressure);
    CHECK(!ui.pressure_enabled());
    pen(app,A::Down,x(canvas)+60,y(canvas),0);
    CHECK(!doc.drawing());
    pen(app,A::Update,x(canvas)+60,y(canvas),40);
    const auto p = *l.pixel_at(x(canvas)+60,y(canvas));
    CHECK(ink.alpha(p.x,p.y) == 32767);
    app.key({Key::Escape});
    CHECK(!doc.drawing() && !ink.alpha(p.x,p.y) && doc.undo_depth() == 1);

    const int mx = x(canvas)-70, my = y(canvas)+40;
    const auto anchor = *l.pixel_at(mx,my);
    app.wheel(5,mx,my);
    const auto zoomed = *l.pixel_at(mx,my);
    CHECK(std::abs(zoomed.x-anchor.x) <= 2 && std::abs(zoomed.y-anchor.y) <= 2);
    CHECK(l.paper.width > canvas.width && l.window.width < l.map.width);
    const auto window = l.window, paper = l.paper;
    mouse(app,A::Down,x(window),y(window));
    mouse(app,A::Update,x(window)+10,y(window));
    mouse(app,A::Up,x(window)+10,y(window),false);
    CHECK(l.paper.x < paper.x && l.window.x > window.x && app.layout().paper == l.paper);
    click(app,wb::Actual);
    CHECK(app.zoom() == 100 && l.paper.width == App::width);
    const auto centered = l.paper;
    app.key({Key::Space});
    mouse(app,A::Down,x(l.view),y(l.view));
    mouse(app,A::Update,x(l.view)+25,y(l.view)-10);
    app.key({Key::Space,false,false,false,false});
    mouse(app,A::Up,x(l.view)+25,y(l.view)-10,false);
    CHECK(l.paper.x == centered.x+25 && app.layout().paper == l.paper);
    CHECK(desktop.tool() == C::Brush && !doc.drawing() && doc.undo_depth() == 1);
    click(app,wb::Fit);
    CHECK(l.paper == canvas);
    click(app,control(C::LeftHand));
    CHECK(desktop.left_handed() && l.rail.x > l.view.x);
    app.key({Key::Tab});
    CHECK(!l.layers.visible() && !l.brushes.visible() && l.rail.visible());
    app.key({Key::Tab});
    CHECK(l.layers.visible() && l.brushes.visible());
    click(app,wb::FoldNavigator);
    CHECK(!l.map.visible());
    click(app,wb::FoldNavigator);
    CHECK(l.map.visible());

    click(app,NewLayer);
    CHECK(layers.selected_id() == 2 && layers.layer_count() == 3);
    click(app,ux::Id(ux::Part::Lock,1));
    CHECK(doc.locked(1) && layers.selected_id() == 2);
    click(app,ux::Id(ux::Part::Lock,1));
    click(app,ux::Id(ux::Part::Eye,1));
    CHECK(!layers.layer_at(1).visible && layers.selected_id() == 2);
    click(app,ux::Id(ux::Part::Eye,1));
    click(app,Row+1);
    CHECK(layers.selected_id() == 1);
    click(app,wb::Opacity);
    CHECK(layers.layer_at(1).opacity > 30000 && layers.layer_at(1).opacity < 35000);
    for (int i=0;i<9;++i) app.key({Key::N,true,true});
    const auto layer = layers.selected_id();
    const int zoom = app.zoom();
    CHECK(ui.find(Row)->binding.layer == layer);
    app.wheel(-1,x(l.layers),y(l.layers));
    CHECK(ui.find(Row)->binding.layer < layer && app.zoom() == zoom && layers.selected_id() == layer);
    app.key({Key::PageUp});
    CHECK(ui.find(Row)->binding.layer == layer);
}

void menus_and_trial() {
    App app;
    const auto& ui = *app.workbench();
    const auto& doc = app.session().document();
    const auto paper = ui.layout().paper;
    app.key({Key::F10});
    CHECK(app.focus() == FileMenu);
    app.key({Key::Enter});
    CHECK(app.page() == Page::File && app.focus() == Save);
    app.key({Key::Enter});
    CHECK(app.picker() == Format::Slpj && ui.pending() && ui.pending()->command == Save);
    const auto token = ui.pending()->token;
    click(app,paper);
    app.key({Key::N,true,true});
    CHECK(!doc.undo_depth() && doc.layers().layer_count() == 2);
    app.picked({});
    CHECK(!ui.pending() && !app.picker() && app.focus() == FileMenu);
    click(app,FileMenu);
    click(app,Export);
    CHECK(ui.pending() && ui.pending()->token != token && ui.pending()->command == Export);
    CHECK(app.page() == Page::Export && app.focus() == Back);
    app.key({Key::S,true});
    app.wheel(2,x(paper),y(paper));
    CHECK(!app.picker() && ui.layout().paper == paper);
    click(app,WritePsd);
    CHECK(app.picker() == Format::Psd);
    app.picked({});
    CHECK(!ui.pending() && !app.picker());
    click(app,HelpMenu);
    CHECK(app.page() == Page::Help && contains(app.paint(),u8"ナビゲーター"));
    app.key({Key::PageDown});
    CHECK(contains(app.paint(),u8"提案へ"));
    app.key({Key::Escape});
    CHECK(app.focus() == HelpMenu && !ui.pending());
    app.key({Key::P});
    CHECK(app.practicing() && ui.pending() && ui.pending()->command == Practice);
    const auto sheet = app.layout().sheets[0];
    app.paint();
    for (int line=0; line<3; ++line) {
        for (int j=0;j<10;++j)
            pen(app,j ? A::Update : A::Down,sheet.x+15+j*6,sheet.y+10+line*15,100+line*300);
        for (auto r : app.damage()) CHECK(r != app.layout().client);
        pen(app,A::Up,0,0,0,11,false);
    }
    CHECK(app.trial().candidate() && app.paint().images.size() == 2 && !app.unsaved());
    app.key({Key::Enter});
    CHECK(!app.practicing() && !ui.pending() && !doc.undo_depth());
    const auto point = *ui.layout().pixel_at(x(paper),y(paper));
    pen(app,A::Down,x(paper),y(paper),400);
    CHECK(doc.layers().canvas(1).alpha(point.x,point.y) == 32768);
    pen(app,A::Up,0,0,0,11,false);
    click(app,FileMenu);
    click(app,Quit);
    CHECK(app.page() == Page::Unsaved && app.focus() == Back && !app.exiting());
    app.key({Key::Escape});
    CHECK(!ui.pending() && app.unsaved() && !app.exiting());
    // The compact workbench may show just paper. The host's confirmation
    // and practice controls must still fit at the old minimum client size.
    app.resize({400,228,48});
    app.close_requested();
    for (Id id : {Back, SaveClose, Discard})
        CHECK(wb::tests::inside(app.layout().client,app.bounds(id)));
    app.key({Key::Escape});
    app.key({Key::P});
    CHECK(app.practicing() && app.bounds(DefaultTrial).x+app.bounds(DefaultTrial).width <= app.bounds(ApplyTrial).x);
    app.key({Key::Escape});
    app.key({Key::F8});
    CHECK(app.editing() && wb::tests::inside(app.layout().client,app.bounds(Field)));
}

void pen_device() {
    App app;
    const auto& doc = app.session().document();
    const auto& l = app.workbench()->layout();
    const auto a = *l.pixel_at(x(l.paper),y(l.paper));
    const auto b = *l.pixel_at(x(l.paper)+60,y(l.paper));
    const auto packet = [&](A action,int dx,std::optional<unsigned> pressure) {
        app.pointer({input::Source::Pen,7,action,x(l.paper)+dx,y(l.paper),true,true,pressure},{23,1});
    };
    packet(A::Down,0,{}); // axis not reported on this device
    CHECK(doc.layers().canvas(1).alpha(a.x,a.y) == 65535);
    packet(A::Update,30,0);
    packet(A::Update,60,512);
    CHECK(doc.layers().canvas(1).alpha(b.x,b.y) == 32768);
    app.focus_lost();
    CHECK(!doc.drawing() && !doc.layers().canvas(1).tile_count());
    packet(A::Down,0,{}); // the axis is now known, wait for a positive sample
    CHECK(!doc.drawing() && app.workbench()->inking());
    packet(A::Update,0,512);
    app.close_requested();
    CHECK(app.page() == Page::Unsaved && !app.exiting() && !doc.drawing());
    CHECK(doc.undo_depth() == 1 && doc.layers().canvas(1).alpha(a.x,a.y) == 32768);
}

void modal_replay() {
    App app;
    const auto& doc = app.session().document();
    const auto paper = app.layout().paper;
    const auto down = [&](unsigned contact) {
        app.pointer({input::Source::Pen,7,A::Down,x(paper),y(paper),true,true,512,true,{1,contact,1}});
    };
    app.key({Key::S,true});
    CHECK(app.picker() == Format::Slpj);
    down(1);
    app.picked({});
    down(1); // a retransmission after the picker has closed
    CHECK(!doc.drawing() && !app.workbench()->captured());
    app.key({Key::F8});
    CHECK(app.editing());
    down(2);
    app.capture_lost();
    app.key({Key::Escape});
    down(2);
    CHECK(app.page() == Page::None && !doc.drawing() && !app.workbench()->captured());
    down(3);
    CHECK(doc.drawing());
    app.capture_lost();
    CHECK(!doc.undo_depth() && !doc.layers().canvas(1).tile_count());
}

void assistant_overlay() {
    App app;
    const auto& ui = *app.workbench();
    const auto& doc = app.session().document();
    const auto blank = copy(app);
    CHECK(!app.poll() && !app.running() && !app.assistant().active());
    CHECK(app.set_catalog(offers()));
    const auto paper = ui.layout().paper;
    click(app,control(C::Assistant));
    CHECK(app.bounds(FreeText).visible() && ui.layout().paper == paper);
    click(app,FreeText);
    CHECK(app.editing() && ui.pending() && ui.pending()->command == FreeText);
    CHECK(app.text(u8"線を") && app.preedit(u8"かくにん") && app.commit(u8"確認"));
    CHECK(app.input_text() == bytes(u8"線を確認"));
    click(app,AI::Correct);
    app.key({Key::Enter,true});
    CHECK(app.page() == Page::Consent && app.focus() == Back && !app.take_submission());
    click(app,AI::Send);
    auto request = app.take_submission();
    CHECK(request && request->request.scope.target == doc.target() && !ui.pending());
    CHECK(request->request.alpha.size() == App::width*App::height && app.running());
    CHECK(app.focus() == FreeText && contains(app.paint(),u8"処理中"));
    click(app,EditMenu);
    const auto focus = app.focus();
    app.reply(request->request.id,doc.target(),{{{960,540,9,60000},{974,540,9,60000}}},u8"中央の候補");
    CHECK(!app.running() && !app.assistant().active() && !app.unsaved() && copy(app) == blank);
    CHECK(contains(app.paint(),u8"結果あり"));
    CHECK(app.page() == Page::Edit && app.focus() == focus);
    app.key({Key::Escape});
    app.key({Key::F8});
    CHECK(app.page() == Page::Results && contains(app.paint(),u8"中央の候補"));
    click(app,AI::Compare);
    const auto preview = copy(app);
    CHECK(app.assistant().preview_id() && preview != blank && !doc.undo_depth() && !app.unsaved());
    const auto frame = app.paint();
    CHECK(frame.left_px == app.assistant().text_px() && frame.left_from == frame.measured);
    const auto image = std::ranges::find(frame.images,paper,&Bitmap::bounds);
    CHECK(image != frame.images.end() && image->pixels[paper.height/2*paper.width+paper.width/2] != 0xffffffu);
    click(app,paper);
    app.key({Key::S,true});
    app.key({Key::N,true,true});
    CHECK(!app.picker() && doc.layers().layer_count() == 2 && !doc.drawing());
    app.key({Key::Escape});
    CHECK(!ui.pending() && !app.assistant().active() && !app.unsaved() && copy(app) == blank);
    click(app,FreeText);
    click(app,AI::Compare);
    click(app,AI::Accept);
    CHECK(!ui.pending() && doc.undo_depth() == 1 && doc.layers().layer_count() == 3);
    CHECK(app.unsaved() && ui.unsaved());
    app.close_requested();
    CHECK(app.page() == Page::Unsaved && !app.exiting());
    app.key({Key::Escape});
    CHECK(copy(app) == preview);
    app.key({Key::Z,true});
    CHECK(doc.layers().layer_count() == 2 && copy(app) == blank && !doc.undo_depth());
    app.key({Key::Y,true});
    CHECK(doc.layers().layer_count() == 3 && copy(app) == preview);
}
} // namespace

int main() {
    try {
        { App app; CHECK(!studio_self_test(app)); }
        for (auto viewport : {desktop::Viewport{800,440,96}, desktop::Viewport{1920,1200,144}}) {
            App app;
            app.resize(viewport);
            if (int line=studio_self_test(app))
                throw std::runtime_error("Studio diagnostics failed at line "+std::to_string(line));
        }
        paint_and_capture({1080,710,96});
        paint_and_capture({1920,1200,144});
        tools_and_navigation();
        menus_and_trial();
        pen_device();
        modal_replay();
        assistant_overlay();
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
