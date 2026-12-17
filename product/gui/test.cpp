// SPDX-License-Identifier: Apache-2.0
#include "product/gui/probe.hpp"
#include "product/gui/diagnostics.hpp"
#include "product/gui/export.hpp"
#include "modules/psd/module.hpp"
#include "test_support.hpp"
#include <atomic>
#include <chrono>
#include <iostream>
#include <thread>

namespace {
using namespace slopigment;
using namespace studio;
using namespace gui;
using namespace probe;
using AI = aw::Command;
using Phase = api::Phase;
void settle(App& app) {
    const auto limit = std::chrono::steady_clock::now()+std::chrono::seconds(10);
    while (app.poll()) {
        CHECK(std::chrono::steady_clock::now() < limit);
        std::this_thread::yield();
    }
}

void geometry(const App& app) {
    const auto client = app.layout().client;
    std::vector<Rect> controls;
    for (Id id=1; id<Row+8; ++id) {
        const auto r = app.bounds(id);
        if (!r.visible()) continue;
        CHECK(client.contains(r.x,r.y) && client.contains(r.x+r.width-1,r.y+r.height-1));
        for (auto b : controls)
            CHECK(r.x+r.width <= b.x || b.x+b.width <= r.x || r.y+r.height <= b.y || b.y+b.height <= r.y);
        controls.push_back(r);
    }
    if (app.page() == Page::None) for (const auto& item : app.controls().items()) {
        if (item.id.part == ux::Part::Desktop) continue;
        const auto r = app.bounds(item.id);
        CHECK(client.contains(r.x,r.y) && client.contains(r.x+r.width-1,r.y+r.height-1));
        for (auto b : controls)
            CHECK(r.x+r.width <= b.x || b.x+b.width <= r.x || r.y+r.height <= b.y || b.y+b.height <= r.y);
        controls.push_back(r);
    }
    CHECK(controls.size() >= 2 || app.page() == Page::Help);
}

void layout_and_capture() {
    App app({},Presentation::Standalone);
    const auto& doc = app.session().document();
    for (auto viewport : {desktop::Viewport{1080,700,96},{1360,870,120},{1920,1080,192},
                          {400,228,48},{800,440,96},{1184,741,96},{1440,900,144},
                          {800,400,96},{640,360,120},{1680,945,192},{2560,1440,288}}) {
        app.resize(viewport);
        geometry(app);
        const auto brush = app.bounds(control(C::Brush));
        const auto tools = app.paint();
        CHECK(brush.visible() && contains(tools,u8"ブラシ"));
        CHECK(std::ranges::count_if(tools.foreground,[&](const auto& d) {
            return d.op == surface::Op::Fill && brush.contains(d.bounds.x,d.bounds.y);
        }) >= 8);
        auto r = app.bounds(FileMenu);
        pen(app,A::Update,x(r),y(r),0,11,false);
        CHECK(app.hover() == FileMenu && !app.unsaved());
        pen(app,A::Down,x(r),y(r));
        mouse(app,A::Up,x(r),y(r),false);
        CHECK(app.page() == Page::None);
        pen(app,A::Up,x(r),y(r));
        CHECK(app.page() == Page::File);
        geometry(app);
        CHECK(contains(app.paint(),u8"レイヤー付き PSD"));
        const auto p = app.layout().paper;
        // The six-row file menu now covers the centre on compact viewports.
        const int outside = p.x+p.width-1;
        CHECK(p.contains(outside,y(p)) && outside < viewport.width);
        mouse(app,A::Down,outside,y(p));
        mouse(app,A::Up,outside,y(p),false);
        CHECK(app.page() == Page::None && !doc.drawing() && !doc.undo_depth() && app.focus() == FileMenu);
        for (Id id : {EditMenu,LayerMenu,ViewMenu,AiMenu,HelpMenu,FreeText}) {
            click(app,id);
            CHECK(app.page() != Page::None);
            geometry(app);
            const auto zoom = app.zoom();
            app.wheel(1);
            app.key({Key::N,true,true});
            app.key({Key::S,true});
            app.key({Key::Escape});
            CHECK(app.focus() == id && app.page() == Page::None);
            CHECK(!app.picker() && app.zoom() == zoom && doc.layers().layer_count() == 2);
        }
        app.key({Key::F8});
        app.key({Key::Enter,true});
        CHECK(app.editing() && !app.assistant().id() && !app.take_submission());
        geometry(app);
        app.key({Key::Escape});
        click(app,control(C::Assistant));
        CHECK(app.session().workspace().layout().assistant.visible());
        geometry(app);
        click(app,control(C::Assistant));
    }
    app.key({Key::F10});
    CHECK(app.focus() == FileMenu);
    app.key({Key::Right});
    app.key({Key::Enter});
    CHECK(app.page() == Page::Edit && app.focus() == control(C::Brush));
    app.key({Key::Tab,false,true});
    CHECK(app.focus() == Practice);
    app.key({Key::Escape});
    CHECK(app.focus() == EditMenu);
    app.key({Key::Escape});
    CHECK(app.focus() == control(C::Canvas));
    click(app,Size20);
    CHECK(app.diameter() == 20);
    auto e = app.bounds(control(C::Eraser));
    mouse(app,A::Down,x(e),y(e));
    CHECK(app.mouse_captured());
    app.focus_lost();
    CHECK(!app.mouse_captured());
    mouse(app,A::Up,x(e),y(e),false);
    CHECK(app.session().workspace().tool() == C::Brush);
}

void editor() {
    Text clipboard;
    bool writable = true;
    Services services;
    services.copy = [&](View value) { if (writable) clipboard = value; return writable; };
    services.paste = [&] { return clipboard; };
    App app(services);
    CHECK(app.set_catalog(offers()));
    app.key({Key::F8});
    CHECK(app.editing() && app.caret().visible());
    app.paint();
    CHECK(app.text(u8"か\u3099仮"));
    CHECK(app.damage().back().visible() && app.damage().back().width < app.layout().client.width);
    CHECK(app.paint().images.empty());
    app.key({Key::Left,false,true});
    clipboard = u8"\r\n𠮷";
    app.key({Key::V,true});
    CHECK(app.input_text() == bytes(u8"か\u3099\n𠮷"));
    app.key({Key::Left,false,true});
    auto range = app.selection();
    auto before = std::string(app.input_text());
    CHECK(!app.text(View(u8"X\0Y",3)));
    CHECK(!app.text(View(u8"\xed\xa0\x80",3)));
    CHECK(!app.text(Text(aiprompt::PromptEditor::max_text_bytes,u8'A')));
    CHECK(app.selection() == range && app.input_text() == before);
    app.key({Key::C,true});
    CHECK(clipboard == u8"𠮷");
    writable = false;
    app.key({Key::X,true});
    CHECK(app.selection() == range && app.input_text() == before);
    writable = true;
    app.key({Key::X,true});
    CHECK(app.input_text() == bytes(u8"か\u3099\n"));
    app.key({Key::Back});
    app.key({Key::Back});
    CHECK(app.input_text().empty());
    CHECK(app.preedit(u8"候補"));
    auto r = app.bounds(ApplyText);
    mouse(app,A::Down,x(r),y(r));
    app.key({Key::Enter,true});
    app.key({Key::Tab});
    app.key({Key::V,true});
    CHECK(app.composing() && app.input_text().empty() && app.focus() == Field);
    CHECK(app.commit(u8"候補"));
    CHECK(!app.commit(u8"候補"));
    mouse(app,A::Up,x(r),y(r),false);
    CHECK(app.page() == Page::Prompt && app.input_text() == bytes(u8"候補"));
    app.key({Key::Enter});
    CHECK(app.input_text() == bytes(u8"候補\n"));
    app.key({Key::A,true});
    CHECK(app.text(Text(500,u8'K')));
    app.key({Key::Up});
    CHECK(app.selection().caret < 500);
    app.key({Key::Down});
    CHECK(app.selection().caret == 500);
    CHECK(app.text(u8"!"));
    app.key({Key::A,true});
    CHECK(app.text(Text(aiprompt::PromptEditor::max_text_bytes,u8'K')));
    CHECK(!app.text(u8"!"));
    app.key({Key::A,true});
    clipboard.assign(aiprompt::PromptEditor::max_text_bytes+1,u8'A');
    app.key({Key::V,true});
    CHECK(app.input_text() == std::string(aiprompt::PromptEditor::max_text_bytes,'K'));
    CHECK(app.text(u8"先頭\n二\n三\n四\n五\n六\n七\n八\n末尾"));
    CHECK(contains(app.paint(),u8"末尾"));
    app.wheel(1);
    app.wheel(1);
    CHECK(contains(app.paint(),u8"先頭"));
    app.key({Key::A,true});
    CHECK(app.text(u8"Test"));
    const auto field = app.bounds(Field);
    const int left = field.x+app.assistant().text_px()/3, top = field.y+app.layout().px(10);
    mouse(app,A::Down,left,top);
    mouse(app,A::Update,left+14,top);
    mouse(app,A::Up,left+14,top,false);
    app.key({Key::C,true});
    CHECK(clipboard == u8"Te");
    app.key({Key::Enter,true,false,true});
    CHECK(app.page() == Page::Prompt);
    app.key({Key::Enter,true});
    CHECK(app.page() == Page::Consent && app.plan().instruction == "Test" && !app.take_submission());
    app.key({Key::Escape});
    app.key({Key::F8});
    app.key({Key::A,true});
    CHECK(app.text(u8"破棄する下書き"));
    CHECK(app.preedit(u8"未確定"));
    app.key({Key::Escape});
    CHECK(app.editing() && !app.composing() && !app.commit(u8"確定の遅延"));
    CHECK(app.preedit(u8"変換中"));
    app.focus_lost();
    CHECK(!app.composing() && app.input_text() == bytes(u8"破棄する下書き"));
    app.key({Key::Escape});
    CHECK(app.plan().instruction == "Test" && !app.take_submission());
}

void layers_and_pressure() {
    App app({},Presentation::Standalone);
    const auto& doc = app.session().document();
    const auto& layers = doc.layers();
    for (int i=0; i<7; ++i) app.key({Key::N,true,true});
    CHECK(layers.layer_count() == 9 && app.unsaved());
    click(app,LayerMenu);
    geometry(app);
    CHECK(app.bounds(Next).visible());
    click(app,Next);
    CHECK(contains(app.paint(),u8"層 1"));
    click(app,Row+1);
    CHECK(layers.selected_id() == 1);
    click(app,LayerMenu);
    CHECK(contains(app.paint(),u8"選択　層 1"));
    click(app,Opacity25);
    click(app,Lock);
    click(app,Back);
    CHECK(layers.layer_at(1).opacity == 16384 && doc.locked(1));
    auto p = app.layout().paper;
    pen(app,A::Down,x(p),y(p));
    CHECK(!doc.drawing());
    click(app,LayerMenu);
    click(app,NewLayer);
    click(app,Back);
    CHECK(layers.selected_id() == 9);
    app.pointer({input::Source::PromotedMouse,0,A::Down,x(p),y(p),true,true});
    app.pointer({input::Source::Touch,1,A::Down,x(p),y(p),true,true});
    CHECK(!doc.drawing());
    pen(app,A::Down,x(p),y(p),0);
    mouse(app,A::Down,x(p),y(p));
    app.key({Key::E});
    app.key({Key::N,true,true});
    CHECK(!doc.drawing() && layers.selected_id() == 9);
    pen(app,A::Update,x(p),y(p),512);
    CHECK(doc.drawing());
    pen(app,A::Update,x(p)+20,y(p),0);
    pen(app,A::Update,x(p)+40,y(p));
    app.capture_lost(99);
    CHECK(doc.drawing());
    CHECK(!layers.canvas(9).alpha(960+20*1920/p.width,540));
    app.focus_lost();
    CHECK(!doc.drawing() && layers.canvas(9).tile_count() == 0);
    app.pointer({input::Source::Pen,11,A::Down,x(p),y(p),true,true,std::nullopt,true});
    CHECK(!doc.drawing());
    app.capture_lost();
    app.pointer({input::Source::Pen,11,A::Down,x(p),y(p),true,true});
    CHECK(!doc.drawing()); // missing packet on a device with a known axis
    app.capture_lost();
    app.pointer({input::Source::Pen,11,A::Down,x(p),y(p),true,true},{2,1});
    CHECK(doc.drawing());
    // Leaving the page must break the line without inventing a pressure
    // axis. Fixed-pressure pens can continue with the same contact.
    app.pointer({input::Source::Pen,11,A::Update,-1,-1,true,true},{2,1});
    app.pointer({input::Source::Pen,11,A::Update,x(p)+40,y(p),true,true},{2,1});
    const auto mapped = [&](int u) { return (u-p.x)*App::width/p.width; };
    const int row = (y(p)-p.y)*App::height/p.height;
    CHECK(!layers.canvas(9).alpha(mapped(x(p)+20),row));
    CHECK(layers.canvas(9).alpha(mapped(x(p)+40),row) == 65535);
    app.capture_lost();
    app.key({Key::P});
    app.key({Key::D});
    app.key({Key::Escape});
    CHECK(!app.practicing() && doc.undo_depth() == 0);
}

void damage_equivalence() {
    for (int scale : {100,250}) for (bool dots : {false,true}) {
        int measures = 0;
        Services services;
        services.measure = [&](View,int) { ++measures; return 0; };
        App app(services,Presentation::Standalone);
        if (dots) app.key({Key::F6});
        while (app.zoom() < scale) app.wheel(1);
        const auto& l = app.layout();
        CHECK(dots || l.tools.width <= l.px(64));
        const auto full = app.paint(true);
        if (!dots) CHECK(measures > 0);
        measures = 0;
        const auto paper = full.images.back().bounds;
        std::vector<std::uint32_t> display(full.images.back().pixels.begin(),full.images.back().pixels.end());
        for (int i=0; i<=130; ++i) {
            pen(app,!i ? A::Down : i==130 ? A::Up : A::Update,
                x(paper)+(i-65)*2,y(paper)+std::abs(i%40-20)*2,328+i*5);
            const auto changes = app.damage();
            const auto frame = app.paint();
            CHECK(frame.background.empty());
            if (i < 130) CHECK(!measures && !changes[2].visible());
            for (auto r : changes) CHECK(r != l.client);
            if (i && i<130) {
                for (const auto& op : frame.foreground) {
                    CHECK(l.gauge.contains(op.bounds.x,op.bounds.y));
                    CHECK(l.gauge.contains(op.bounds.x+op.bounds.width-1,op.bounds.y+op.bounds.height-1));
                }
            }
            for (const auto& image : frame.images) {
                auto r = image.bounds;
                if (image.stride) {
                    CHECK(r.x+r.width <= l.view.x || r.x >= l.view.x+l.view.width);
                    continue;
                }
                CHECK(r != paper && paper.contains(r.x,r.y));
                CHECK(paper.contains(r.x+r.width-1,r.y+r.height-1));
                CHECK(changes[0].contains(r.x,r.y) && changes[0].contains(r.x+r.width-1,r.y+r.height-1));
                for (int row=0; row<r.height; ++row) {
                    const int dest = (r.y+row-paper.y)*paper.width + r.x-paper.x;
                    std::copy_n(image.pixels.begin()+row*r.width,r.width,display.begin()+dest);
                }
            }
        }
        CHECK(app.session().document().undo_depth() == 1);
        const auto rebuilt = app.paint(true);
        CHECK(std::ranges::equal(display,rebuilt.images.back().pixels));
        measures = 0;
        for (auto action : {A::Down,A::Update,A::Up}) {
            pen(app,action,x(paper),y(paper)+72);
            CHECK(!app.damage()[2].visible() && app.paint().background.empty() && !measures);
        }
        CHECK(app.session().document().undo_depth() == 2);
        const auto tool = app.bounds(control(C::Eraser));
        pen(app,A::Update,x(tool),y(tool),0,11,false);
        CHECK(app.hover() == control(C::Eraser));
        app.paint();
        measures = 0;
        pen(app,A::Down,x(paper),y(paper)-64);
        CHECK(!app.damage()[2].visible() && app.paint().background.empty() && !measures);
        pen(app,A::Up,0,0);
        CHECK(app.damage()[2].visible() && !app.hover());
    }
}

void keyboard_review() {
    App app({},Presentation::Standalone);
    CHECK(app.set_catalog(offers()));
    const auto& session = app.session();
    const auto enter = [&] { app.key({Key::Enter}); };
    const auto next = [&](int n) { while (n--) app.key({Key::Tab}); };
    app.key({Key::F10});
    for (int i=0; i<4; ++i) app.key({Key::Right});
    CHECK(app.focus() == AiMenu);
    enter();
    CHECK(app.focus() == FreeText);
    enter();
    CHECK(app.editing() && app.text(u8"輪郭を確認"));
    next(2);
    CHECK(app.focus() == Line);
    enter();
    app.key({Key::Enter,true});
    CHECK(app.page() == Page::Consent && app.focus() == Back && !app.take_submission());
    next(1);
    CHECK(app.focus() == SendNow);
    enter();
    const auto sent = app.take_submission();
    CHECK(sent && app.focus() == AiMenu && sent->plan.line && !app.assistant().active());
    app.reply(sent->request.id,sent->request.scope.target,{{{20,20,2,50000},{22,22,2,50000}}},u8"比較");
    enter();
    enter();
    CHECK(app.page() == Page::Results);
    next(3);
    CHECK(app.focus() == control(C::Compare));
    enter();
    CHECK(app.assistant().preview_id() == sent->request.id);
    next(3);
    CHECK(app.focus() == control(C::Accept));
    enter();
    CHECK(app.focus() == AiMenu && session.document().layers().layer_count() == 3 && app.unsaved());
    app.key({Key::Z,true});
    CHECK(session.document().layers().layer_count() == 2);
}

void workflow() {
    std::atomic<int> loads{};
    Services services;
    services.models = [&] {
        ++loads;
        std::vector<Model> list{{"bad name",{"bad"}},{"empty",{}}};
        for (int i=0;i<9;++i) list.push_back({"model-"+std::to_string(i),{"a","b","c","d","e","f","high","low"}});
        list.push_back({"model-7",{"different"}});
        return list;
    };
    App app(services,Presentation::Standalone);
    const auto& session = app.session();
    const auto& ws = session.workspace();
    const auto& doc = session.document();
    CHECK(!loads);
    click(app,AiMenu);
    click(app,FreeText);
    settle(app);
    CHECK(loads == 1 && app.editing());
    geometry(app);
    for (int n=0; n<7; ++n) click(app,Models);
    for (int n=0; n<6; ++n) click(app,Efforts);
    CHECK(contains(app.paint(),u8"model-7") && contains(app.paint(true),u8"high"));
    click(app,AI::Points);
    click(app,Center);
    CHECK(app.editing());
    Text instruction = u8"厚塗りで仕上げる"+Text(19,u8'\n')+u8"末尾は $() と \" 引用";
    CHECK(app.text(instruction));
    click(app,ApplyText);
    CHECK(app.page() == Page::Consent && !app.take_submission());
    CHECK(!app.plan().full && app.plan().topic == aw::free_topic && !app.plan().line);
    CHECK(app.plan().model == "model-7" && app.plan().effort == "high");
    CHECK(session.proposals().phase() == Phase::Prepared && app.focus() == Back);
    geometry(app);
    auto intro = app.paint();
    CHECK(contains(intro,u8"Codex CLI") && contains(intro,u8"model-7") && contains(intro,u8"利用枠"));
    CHECK(contains(intro,u8"960×540") && contains(intro,u8"厚塗りで仕上げる"));
    click(app,SendNow); // The last page has not been reviewed.
    CHECK(!app.take_submission());
    app.key({Key::PageDown});
    CHECK(contains(app.paint(),u8"末尾は"));
    auto send = app.bounds(SendNow);
    pen(app,A::Down,x(send),y(send));
    pen(app,A::Up,x(send),y(send),1024,23);
    app.pointer({input::Source::Pen,11,A::Up,x(send),y(send),true,false},{99,1});
    app.key({Key::Enter});
    CHECK(!app.take_submission());
    app.resize({1280,720,120});
    pen(app,A::Up,x(send),y(send));
    CHECK(app.focus() == Back && !app.take_submission());
    app.key({Key::PageDown});
    send = app.bounds(SendNow);
    mouse(app,A::Down,x(send),y(send));
    mouse(app,A::Up,1,1,false);
    CHECK(app.focus() == Back && !app.take_submission());
    app.key({Key::Enter});
    CHECK(!app.take_submission() && session.proposals().phase() == Phase::Cancelled);
    click(app,ApplyText);
    click(app,Next);
    click(app,SendNow);
    auto submission = app.take_submission();
    CHECK(submission && !app.take_submission() && app.running());
    CHECK(submission->plan.instruction == bytes(instruction));
    const auto& req = submission->request;
    const auto b = *req.scope.region;
    CHECK(b.left == 480 && b.top == 270 && b.right == 1440 && b.bottom == 810);
    CHECK(req.scope.model == "model-7 high" && req.alpha.size() == 960*540);
    app.key({Key::F8});
    CHECK(app.page() == Page::Running);
    app.key({Key::Escape});
    CHECK(app.page() == Page::None);
    const auto p = app.layout().paper;
    pen(app,A::Down,x(p),y(p));
    CHECK(doc.drawing());
    const auto focus = app.focus();
    api::Edit edit{{{500,300,3,52000}}};
    app.reply(req.id+1,req.scope.target,edit,u8"無関係");
    CHECK(app.running() == req.id);
    app.reply(req.id,req.scope.target,edit,u8"確認してください");
    CHECK(app.focus() == focus && doc.drawing() && ws.unread());
    pen(app,A::Up,x(p),y(p));
    auto before = copy(app);
    app.key({Key::F8});
    CHECK(contains(app.paint(),u8"旧版"));
    click(app,control(C::Compare));
    CHECK(!app.assistant().preview_id() && copy(app) == before);
    app.key({Key::S,true});
    CHECK(!app.picker());
    click(app,control(C::Accept));
    CHECK(!app.assistant().preview_id() && doc.layers().layer_count() == 2 && doc.undo_depth() == 1);
    click(app,control(C::Reject));
    CHECK(!ws.comparing() && doc.undo_depth() == 1 && copy(app) == before);
    app.reply(req.id,req.scope.target,edit,u8"遅延");
    CHECK(session.proposals().phase() == Phase::Rejected && app.assistant().answer().empty());
}

void errors_and_cancel() {
    App app;
    const auto& ws = app.session().workspace();
    CHECK(app.set_catalog(offers()));
    auto start = [&] {
        app.key({Key::F8});
        if (app.input_text().empty()) CHECK(app.text(u8"構図の質問"));
        app.key({Key::Enter,true});
        click(app,SendNow);
        auto sub = app.take_submission();
        CHECK(sub && app.running());
        return sub->request.id;
    };
    const auto first = start();
    app.key({Key::F8});
    click(app,control(C::Cancel));
    CHECK(!app.running() && app.session().proposals().phase() == Phase::Cancelled);
    app.failed(first);
    const auto retry = start();
    CHECK(retry > first);
    app.failed(retry);
    CHECK(!app.running() && !ws.layout().assistant.visible());
    const auto active = start();
    app.key({Key::Tab});
    CHECK(!ws.layout().assistant.visible());
    const auto p = app.layout().paper;
    pen(app,A::Down,x(p),y(p));
    app.failed(active);
    CHECK(app.session().document().drawing());
    pen(app,A::Up,x(p),y(p));
    CHECK(!app.running() && !ws.layout().assistant.visible());
    CHECK(app.session().document().undo_depth() == 1);
    const auto id = start();
    CHECK(id > active);
    app.reply(id,app.session().document().target(),{{{2,2,1,1}}},u8"無効");
    CHECK(app.session().proposals().phase() == Phase::Cancelled && !ws.unread());
    app.close_requested();
    CHECK(app.page() == Page::Unsaved && app.focus() == Back);
    app.close_requested();
    app.key({Key::Enter,false,false,true});
    CHECK(app.page() == Page::Unsaved && !app.exiting());
    const auto discard = app.bounds(Discard);
    mouse(app,A::Down,x(discard),y(discard));
    app.capture_lost();
    mouse(app,A::Up,x(discard),y(discard),false);
    CHECK(!app.exiting() && app.focus() == Back);
    click(app,SaveClose);
    CHECK(app.picker() == Format::Slpj && !app.exiting());
    app.picked({});
    CHECK(!app.exiting() && app.unsaved());
    app.close_requested();
    click(app,Discard);
    CHECK(app.exiting());
}

void service_turns() {
    using namespace std::chrono;
    std::atomic<int> calls{};
    std::atomic<bool> stopped{};
    Services services;
    services.review = [&](const Submission& job, std::stop_token token) -> Reply {
        if (++calls == 1) {
            const auto limit = steady_clock::now()+seconds(5);
            while (!token.stop_requested() && steady_clock::now() < limit) std::this_thread::yield();
            stopped = token.stop_requested();
            return {job.request.scope.target,{},u8"中止した古い結果"};
        }
        return {job.request.scope.target,{},u8"今回の結果"};
    };
    App app(services);
    CHECK(app.set_catalog(offers()));
    const auto start = [&] {
        app.key({Key::F8});
        if (app.input_text().empty()) CHECK(app.text(u8"明暗の質問"));
        app.key({Key::Enter,true});
        CHECK(!app.running());
        click(app,SendNow);
        CHECK(app.running() && app.poll());
    };
    CHECK(!app.poll() && !calls);
    start();
    const auto r = app.layout().paper;
    pen(app,A::Down,x(r),y(r));
    CHECK(app.session().document().drawing() && app.poll());
    app.capture_lost();
    app.key({Key::F8});
    click(app,control(C::Cancel));
    CHECK(!app.running());
    start();
    const auto limit = steady_clock::now()+seconds(10);
    while (app.poll()) {
        CHECK(steady_clock::now() < limit);
        std::this_thread::yield();
    }
    CHECK(stopped && calls == 2 && app.session().workspace().unread());
    app.key({Key::F8});
    CHECK(contains(app.paint(),u8"今回の結果"));
    CHECK(!app.unsaved() && !app.session().document().undo_depth());
}

void psd_adapter() {
    api::Session session(17,3,2);
    CHECK(session.create_layer(session.document().target()) == Verdict::Ready);
    CHECK(session.set_opacity(session.document().target(),32768) == Verdict::Ready);
    CHECK(session.set_visible(session.document().target(),false) == Verdict::Ready);
    const auto target = session.document().target();
    auto snapshot = bridge::capture(session.document());
    CHECK(snapshot && snapshot->layers.size() == 2);
    snapshot->layers[0].pixels[0] = 65535;
    snapshot->layers[1].pixels[2] = 12336;
    snapshot->layers[1].name = bytes(u8"線の修正");
    const auto data = encode_psd(std::move(*snapshot));
    psd::Rgba8 first[6]{}, second[6]{};
    first[0].a = 255;
    second[2].a = 48;
    psd::Layer expected[]{{u8"Layer 1",0,0,3,2,first},{u8"線の修正",0,0,3,2,second,false,128}};
    CHECK(data == psd::write_psd({3,2,expected}));
    CHECK(session.document().target() == target && !session.document().undo_depth());
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 2 && std::string_view(argv[1]) == "--bench-stroke") {
            App app;
            const auto report = benchmark(app,[](const Frame&){});
            std::cout << report;
            return report.empty() ? 1 : 0;
        }
        if (auto line = self_test()) {
            std::cerr << "self_test.cpp:" << line << '\n';
            return 1;
        }
        layout_and_capture();
        editor();
        layers_and_pressure();
        damage_equivalence();
        workflow();
        keyboard_review();
        errors_and_cancel();
        service_turns();
        psd_adapter();
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
