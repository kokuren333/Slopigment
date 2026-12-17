// SPDX-License-Identifier: Apache-2.0
#include "product/gui/probe.hpp"
#include "product/gui/diagnostics.hpp"
#include "test_support.hpp"
#include <atomic>
#include <chrono>
#include <iostream>
#include <thread>
#include <utility>

namespace {
using namespace slopigment;
using namespace studio;
using namespace gui;
using namespace probe;
using Part = ux::Part;
using AI = aw::Command;

bool caption(const Frame& f, Rect box, View value) {
    return std::ranges::any_of(f.foreground,[&](const auto& op) {
        return op.op == surface::Op::Text && box.contains(op.bounds.x,op.bounds.y) && op.text == value;
    });
}

void inspector() {
    App app({},Presentation::Standalone);
    const auto& doc = app.session().document();
    const auto& layers = doc.layers();
    const auto& l = app.layout();
    const auto first = app.paint();
    CHECK(contains(first,u8"白紙") && contains(first,u8"ブラシ") && contains(first,u8"層を追加"));
    CHECK(l.tools.width <= l.px(64));
    const auto mark = [&] {
        const auto r = l.paper;
        pen(app,A::Down,x(r),y(r));
        pen(app,A::Up,x(r),y(r));
    };
    mark();
    const auto original = copy(app);
    click(app,ux::Id(Part::Create));
    CHECK(layers.layer_count() == 3 && layers.selected_id() == 2 && original == copy(app));
    for (bool left : {false,true}) {
        if (left) click(app,control(C::LeftHand));
        CHECK(app.session().workspace().left_handed() == left);
        // A drag out of a narrowed tool slot into reclaimed paper must cancel.
        const auto tool = app.bounds(control(C::Eraser));
        const int paper = left ? l.view.x+l.view.width-1 : l.view.x;
        mouse(app,A::Down,x(tool),y(tool));
        mouse(app,A::Up,paper,y(tool),false);
        CHECK(app.session().workspace().tool() == C::Brush);
        click(app,control(C::Eraser));
        CHECK(app.session().workspace().tool() == C::Eraser);
        click(app,control(C::Brush));

        const ux::Id eye(Part::Eye,1), lock(Part::Lock,1);
        CHECK(app.bounds(eye).visible() && app.bounds(lock).visible());
        const auto target = doc.target();
        click(app,eye);
        CHECK(!layers.layer_at(1).visible && layers.selected_id() == 2);
        CHECK(doc.target().revision == target.revision+3 && copy(app) != original);
        click(app,eye);
        click(app,lock);
        CHECK(doc.locked(1) && layers.selected_id() == 2 && copy(app) == original);
        click(app,EditMenu);
        CHECK(app.focus() != Undo);
        click(app,Undo);
        CHECK(app.page() == Page::Edit && doc.undo_depth() == 1);
        app.key({Key::Escape});
        click(app,lock);
        click(app,ux::Id(Part::Select,1));
        CHECK(layers.selected_id() == 1 && !doc.locked(1));
        const auto r = app.bounds(ux::Id(Part::Opacity,1));
        CHECK(r.visible());
        const auto before = doc.target();
        mouse(app,A::Down,x(r),y(r));
        mouse(app,A::Update,left ? r.x+r.width-1 : r.x,y(r));
        CHECK(caption(app.paint(),r,u8"0%") && doc.target() == before && copy(app) == original);
        mouse(app,A::Up,x(l.paper),y(l.paper),false);
        CHECK(doc.target() == before && !doc.drawing());
        const int last = r.width-1;
        const int midpoint = left ? last-r.width/2 : r.width/2;
        const int pc = (midpoint*100+last/2)/last;
        mouse(app,A::Down,x(r),y(r));
        CHECK(caption(app.paint(),r,number(pc)+u8"%") && doc.target() == before);
        mouse(app,A::Up,x(r),y(r),false);
        CHECK(layers.layer_at(1).opacity == (pc*65535+50)/100 && original != copy(app));
        const auto half = doc.target();
        app.key({Key::Enter});
        app.key({Key::Left});
        app.key({Key::Escape});
        CHECK(doc.target() == half);
        app.key({Key::Enter});
        app.key({Key::Right});
        app.key({Key::Enter});
        CHECK(layers.layer_at(1).opacity == ((pc+1)*65535+50)/100);
        const int full = left ? r.x : r.x+r.width-1;
        mouse(app,A::Down,full,y(r));
        mouse(app,A::Up,full,y(r),false);
        CHECK(layers.layer_at(1).opacity == 65535 && copy(app) == original);
        click(app,ux::Id(Part::Select,2));
        const auto width = l.view.width;
        click(app,control(C::Assistant));
        CHECK(l.view.width < width && contains(app.paint(),u8"相談・添削"));
        click(app,control(C::Results));
        CHECK(app.page() == Page::Help);
        app.key({Key::Escape});
        click(app,control(C::Assistant));
        CHECK(l.view.width == width);
    }
    const auto stale = app.bounds(ux::Id(Part::Create));
    mouse(app,A::Down,x(stale),y(stale));
    app.resize({960,660,96});
    mouse(app,A::Up,x(stale),y(stale),false);
    CHECK(!app.mouse_captured() && layers.layer_count() == 3);
    click(app,ux::Id(Part::Details,2));
    click(app,ux::Id(Part::Lock,2));
    CHECK(doc.locked(2));
    click(app,ux::Id(Part::Back));
    CHECK(app.bounds(ux::Id(Part::Details,2)).visible());
    app.key({Key::F6});
    click(app,ux::Id(Part::Create));
    CHECK(layers.selected_id() == 3 && doc.undo_depth() == 1);
}

void ownership() {
    App app;
    const auto& doc = app.session().document();
    const auto r = app.layout().paper;
    const auto original = copy(app);
    const auto send = [&](A action, int dx, unsigned pressure, unsigned seq, unsigned connection = 1) {
        app.pointer({input::Source::Pen,action == A::Disconnect ? 0u : 7u,action,x(r)+dx,y(r),true,true,
                     pressure,true,{connection,1,seq}},{17,1});
    };
    send(A::Down,-40,0,1);
    app.key({Key::F8});
    click(app,ux::Id(Part::Create));
    app.resize({1440,900,120});
    CHECK(!doc.drawing() && !app.assistant().active() && app.layout().paper == r);
    send(A::Update,-40,512,2);
    send(A::Update,-30,512,3);
    send(A::Update,-30,512,3); // ignored duplicate, no break
    send(A::Update,30,512,4);
    const auto& ink = doc.layers().canvas(1);
    CHECK(ink.alpha(960,540) == 32768 && doc.drawing());
    for (auto edge : {A::Update,A::Up,A::Cancel}) {
        app.pointer({input::Source::Mouse,7,edge,0,0,true,true});
        app.pointer({input::Source::Pen,7,edge,0,0,true,true,0},{18,1});
        CHECK(doc.drawing() && app.session().workspace().owner() == 7);
    }
    send(A::Cancel,30,0,2);
    CHECK(doc.drawing());
    send(A::Disconnect,0,0,0);
    CHECK(!doc.drawing() && !doc.undo_depth() && app.layout().dpi == 120 && copy(app) == original);
    send(A::Down,0,900,1); // retired connection
    CHECK(!doc.drawing());
    send(A::Down,0,900,1,2);
    send(A::Up,0,0,2,2);
    CHECK(doc.undo_depth() == 1 && copy(app) != original);
    app.key({Key::Z,true});
    CHECK(copy(app) == original);
    send(A::Disconnect,0,0,0,3); // detach before the first packet arrived
    send(A::Down,0,900,1,3);
    CHECK(!doc.drawing());

    app.key({Key::P});
    const auto sheet = app.layout().sheets[0];
    app.pointer({input::Source::Pen,7,A::Down,x(sheet),y(sheet),true,true,100,true,{4,1,1}});
    CHECK(app.trial().busy());
    app.capture_lost(7);
    CHECK(!app.trial().busy() && copy(app) == original);
}

void compare_and_reject(Presentation presentation) {
    App app({},presentation);
    const auto results = app.workbench() ? Id(FreeText) : control(C::Results);
    const auto& doc = app.session().document();
    CHECK(app.set_catalog(offers()));
    const auto original = copy(app);
    const auto base = doc.target();
    click(app,control(C::Assistant));
    app.key({Key::F8});
    CHECK(app.text(u8"構図を維持し、人体のデッサンを修正して厚塗りで仕上げる"));
    click(app,AI::Correct);
    click(app,AI::Check);
    app.key({Key::Tab});
    CHECK(app.focus() == SendNow);
    app.key({Key::Enter,true});
    CHECK(app.page() == Page::Consent && !app.take_submission());
    app.focus_lost();
    CHECK(app.focus() == Back && !app.take_submission());
    click(app,AI::Send);
    const auto sent = app.take_submission();
    CHECK(sent && sent->plan.line && sent->plan.instruction == app.input_text());
    // Arrival must not turn an existing press (Help or status) into Review.
    const auto rail = app.bounds(results);
    CHECK(rail.visible());
    mouse(app,A::Down,x(rail),y(rail));
    app.reply(sent->request.id,base,{{{480,270,6,60000},{490,276,6,60000}}},u8"候補を比較");
    mouse(app,A::Up,x(rail),y(rail),false);
    CHECK(!app.mouse_captured() && app.page() == Page::None && copy(app) == original);
    click(app,results);
    click(app,AI::Compare);
    CHECK(app.assistant().preview_id() && copy(app) != original);
    app.key({Key::S,true});
    CHECK(!app.picker());
    const auto adopt = app.bounds(control(C::Accept));
    mouse(app,A::Down,x(adopt),y(adopt));
    mouse(app,A::Up,0,0,false);
    CHECK(app.focus() == assistant_id(AI::Close));
    app.key({Key::Enter});
    CHECK(app.page() == Page::None && !app.assistant().preview_id() && copy(app) == original);
    app.key({Key::F8});
    click(app,AI::Compare);
    click(app,AI::Comment);
    CHECK(app.assistant().preview_id() && copy(app) != original);
    click(app,AI::Reject);
    CHECK(app.page() == Page::None && app.session().proposals().phase() == api::Phase::Rejected);
    CHECK(copy(app) == original && !app.unsaved() && doc.target() == base && !doc.history_bytes());
}

// Exercise the exact callback signatures used by the host, without a cache,
// provider, process, files, or a second document.
void services(Presentation presentation) {
    const auto thread = std::this_thread::get_id();
    std::atomic<int> reads{};
    std::optional<aw::Submission> job;
    int launches = 0, stops = 0, completion = 0, polls = 0;
    bool fail = false;
    Services platform;
    platform.offers = [&](std::uint64_t revision) {
        if (thread != std::this_thread::get_id()) ++reads;
        return offers(revision);
    };
    platform.launch = [&](aw::Submission submission) {
        ++launches;
        if (job || fail) return false;
        job = std::move(submission);
        return true;
    };
    platform.cancel = [&](api::RequestId id) {
        if (!job || id != job->request().id) return false;
        ++stops;
        completion = -1;
        return true;
    };
    platform.poll = [&](aw::Reply& out) {
        ++polls;
        if (!job || !completion) return 0;
        const auto& r = job->request();
        out = {r.id,r.scope.target,"一行目\n二行目",{}};
        job.reset();
        return std::exchange(completion,0);
    };
    App app(platform,presentation);
    const auto prompt = app.workbench() ? Id(FreeText) : control(C::Prompt);
    const auto results = app.workbench() ? Id(FreeText) : control(C::Results);
    const auto& doc = app.session().document();
    const auto r = app.layout().paper;
    pen(app,A::Down,x(r),y(r));
    pen(app,A::Up,x(r),y(r));
    app.key({Key::Z,true});
    const auto base = doc.target();
    const auto paper = copy(app);
    const auto history = doc.history_bytes();
    CHECK(!app.poll() && !reads && !launches && doc.redo_depth() == 1);
    click(app,control(C::Assistant));
    CHECK(!reads && !launches);
    click(app,prompt);
    CHECK(app.editing());
    const auto limit = std::chrono::steady_clock::now()+std::chrono::seconds(5);
    while (app.poll()) {
        CHECK(std::chrono::steady_clock::now() < limit);
        std::this_thread::yield();
    }
    CHECK(reads == 1 && app.text(u8"厚塗りの質感について\n視線の流れも見てください"));
    click(app,AI::Model);
    click(app,AI::Layer);
    CHECK(contains(app.paint(),u8"画像に未対応"));
    click(app,AI::Check);
    CHECK(!app.assistant().id());
    click(app,AI::TextOnly);
    click(app,AI::Check);
    const auto old = app.assistant().id();
    CHECK(old && app.page() == Page::Consent);
    const auto send = app.bounds(SendNow);
    pen(app,A::Down,x(send),y(send));
    CHECK(app.set_catalog(offers(2)));
    pen(app,A::Up,x(send),y(send));
    CHECK(!app.assistant().id() && !app.poll() && !job && !launches);
    click(app,AI::Effort);
    click(app,AI::Check);
    const auto confirm = app.paint();
    CHECK(confirm.left_px == app.assistant().text_px() && confirm.left_from < confirm.foreground.size());
    CHECK(contains(confirm,u8"画像なし") && contains(confirm,u8"high") && contains(confirm,u8"利用枠"));
    CHECK(!launches && app.assistant().id() != old && app.focus() == Back);
    click(app,AI::Send);
    CHECK(app.poll() && job && launches == 1 && !app.assistant().active());
    CHECK(job->request().scope.kind == api::Kind::Advice && job->request().alpha.empty());
    CHECK(job->review()->options.effort == "high" && job->review()->catalog_revision == 2);
    CHECK(job->review()->text == app.input_text() && job->request().scope.target == base);
    CHECK(app.focus() == prompt && app.poll() && launches == 1);
    if (app.workbench()) {
        app.key({Key::Tab});
        CHECK(!app.bounds(results).visible());
        app.paint();
    }
    completion = 1;
    const auto turns = polls;
    pen(app,A::Down,x(r),y(r),0);
    CHECK(app.poll() && polls == turns && !doc.drawing());
    pen(app,A::Update,x(r),y(r),500);
    CHECK(app.poll() && polls == turns && doc.drawing());
    app.capture_lost();
    CHECK(!app.poll() && !job && app.page() == Page::None);
    if (app.workbench()) {
        // The footer is the only notification when the inspector is folded.
        CHECK(contains(app.paint(),u8"結果が届きました"));
        app.key({Key::Tab});
    }
    CHECK(contains(app.paint(),u8"結果あり"));
    click(app,results);
    CHECK(app.page() == Page::Results && contains(app.paint(),u8"二行目"));
    CHECK(!app.bounds(control(C::Compare)).visible() && !app.bounds(control(C::Accept)).visible());
    click(app,AI::Back);
    CHECK(app.editing() && app.text(u8"もう一つ質問"));
    app.key({Key::Enter,true});
    click(app,AI::Send);
    CHECK(app.poll() && job && launches == 2);
    app.key({Key::F8});
    click(app,AI::Stop);
    CHECK(stops == 1 && !app.running());
    CHECK(app.assistant().answer().empty() && doc.target() == base && copy(app) == paper);
    CHECK(!doc.undo_depth() && doc.redo_depth() == 1 && doc.history_bytes() == history);
    // While the cancelled worker is unwinding, a new confirmation can age.
    completion = 0;
    app.key({Key::F8});
    click(app,AI::Check);
    click(app,AI::Send);
    CHECK(app.running() && app.poll() && launches == 2);
    app.key({Key::Y,true});
    CHECK(doc.undo_depth() == 1 && copy(app) != paper);
    completion = -1;
    CHECK(!app.poll() && !job && !app.running() && launches == 2);
    fail = true;
    app.key({Key::F8});
    click(app,AI::Check);
    click(app,AI::Send);
    CHECK(!app.poll() && !app.poll() && !app.running() && launches == 3);
    CHECK(doc.undo_depth() == 1 && app.assistant().answer().empty());
}

void offline_diagnostic() {
    App app;
    CHECK(app.set_catalog(offers()));
    LiveTest test;
    CHECK(test.begin(app) && app.editing() && !test.check(app));
    CHECK(!app.take_submission() && app.text(u8"線を見てください"));
    click(app,AI::Check);
    CHECK(!test.check(app) && !app.take_submission());
    click(app,AI::Send);
    const auto sent = app.take_submission();
    CHECK(sent && sent->plan.line && !test.check(app));
    app.reply(sent->request.id,sent->request.scope.target,{{{10,12,6,55000},{20,12,6,55000}}},u8"修正線");
    CHECK(!test.check(app) && !app.assistant().preview_id());
    app.key({Key::F8});
    click(app,AI::Compare);
    CHECK(!test.check(app) && app.session().document().layers().layer_count() == 2);
    click(app,AI::Accept);
    CHECK(test.check(app) == 0);
}
} // namespace

int main() {
    try {
        inspector();
        ownership();
        for (auto ui : {Presentation::Standalone,Presentation::Studio}) {
            compare_and_reject(ui);
            services(ui);
        }
        offline_diagnostic();
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
