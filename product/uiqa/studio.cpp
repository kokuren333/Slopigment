// SPDX-License-Identifier: Apache-2.0
#include "studio.hpp"
#include "product/workbench/tests/check.hpp"
#include <utility>

namespace uiqa {
using namespace slopigment::studio;
using namespace gui::probe;
using K = gui::Key;
using AI = aiworkspace::Command;

void workbench_path() {
    gui::App app;
    CHECK(app.workbench() && app.assistant().studio());
    const auto& ui = *app.workbench();
    CHECK(&ui.session() == &app.session() && app.assistant().studio()->controller().session() == &app.session());
    const auto& doc = app.session().document();
    const auto& ink = doc.layers().canvas(doc.target().layer);
    const auto paper = ui.layout().visible;
    CHECK(paper.visible() && doc.layers().layer_count() == 2 && !ink.tile_count());
    const auto first = app.paint(true);
    CHECK(contains(first, u8"Slopigment") && contains(first, u8"白い用紙"));
    workbench::tests::Retained display(ui.layout().client);
    display.apply(first);
    const int cx = x(paper), cy = y(paper);
    const auto alpha = [&](int dx) {
        const auto p = ui.layout().pixel_at(cx+dx, cy).value();
        return ink.alpha(p.x, p.y);
    };
    const auto feed = [&](A a, int dx, unsigned pressure, unsigned seq, unsigned device = 23) {
        app.pointer({input::Source::Pen, 7, a, cx+dx, cy, true, a == A::Down || a == A::Update,
                     pressure, true, {5, 1, seq}}, {device, 1});
    };
    const auto before = ui.counters();
    feed(A::Down, -60, 0, 1);
    app.key({K::F8});
    app.key({K::N, true, true});
    CHECK(ui.inking() && !doc.drawing() && !app.editing() && !ink.tile_count());
    feed(A::Update, -60, 512, 2);
    CHECK(doc.drawing() && alpha(-60) == 32768 && app.session().workspace().owner() == 7);
    feed(A::Cancel, 0, 0, 3, 24); // same ID and stamp, different device
    feed(A::Update, 0, 0, 2);     // replay must not break interpolation
    mouse(app, A::Up, cx, cy, false);
    app.capture_lost(8);
    feed(A::Update, -20, 512, 3);
    feed(A::Update, 0, 0, 4);
    feed(A::Update, 40, 640, 5);
    CHECK(ui.inking() && alpha(-40) && !alpha(0) && alpha(40));
    const auto damage = app.damage();
    const auto patch = app.paint();
    CHECK(patch.foreground.empty() && patch.background.empty() && patch.images.size() == 1);
    CHECK(patch.images.front().bounds == damage.front() && damage.front() != paper);
    CHECK(ui.counters().ink_packets == before.ink_packets+5 && ui.counters().builds == before.builds);
    CHECK(ui.counters().measurements == before.measurements && ui.counters().full_frames == before.full_frames);
    display.apply(patch);
    display.compare(app);
    app.pointer({input::Source::Pen, 99, A::Disconnect, 0, 0, false, false, {}, false, {5, 0, 0}}, {23, 1});
    CHECK(!ui.captured() && !doc.drawing() && !doc.undo_depth() && !ink.tile_count() && !app.unsaved());
    display.apply(app.paint());
    display.compare(app);
    feed(A::Down, 0, 512, 1);
    CHECK(!ui.captured());
    app.pointer({input::Source::Pen, 7, A::Down, cx, cy, true, true, 512, true, {6, 1, 1}}, {23, 1});
    feed(A::Up, 0, 0, 6);
    CHECK(ui.inking() && doc.drawing());
    app.pointer({input::Source::Pen, 7, A::Up, cx, cy, true, false, 0, true, {6, 1, 2}}, {23, 1});
    CHECK(!ui.captured() && doc.undo_depth() == 1 && alpha(0) == 32768);
    app.key({K::Z, true});
    CHECK(!ink.tile_count() && doc.redo_depth() == 1);
}

namespace {
auto send(gui::App& app, gui::View method, gui::View scope) {
    app.key({K::Enter, true});
    CHECK(app.page() == gui::Page::Consent && app.focus() == gui::Back && !app.take_packet());
    const auto frame = app.paint();
    for (auto text : {u8"CodexCLI", u8"利用枠", u8"test-ink", u8"推論強度"})
        CHECK(contains(frame, text));
    CHECK(contains(frame, method) && contains(frame, scope));
    press(app, gui::SendNow);
    auto packet = app.take_packet();
    CHECK(packet && packet->key.id == app.running() && packet->key.target == app.session().document().target());
    CHECK(!app.take_packet() && !app.take_submission() && !app.workbench()->pending());
    return std::move(*packet);
}
} // namespace

void f8() {
    gui::App app;
    CHECK(app.workbench() && app.assistant().studio());
    const auto& doc = app.session().document();
    const auto target = doc.target();
    app.key({K::F8, false, false, true});
    CHECK(!app.editing());
    app.key({K::F8});
    CHECK(app.editing() && app.focus() == gui::Field && app.workbench()->pending().value().command == gui::FreeText);
    CHECK(app.text(u8"夜の路地で") && app.preedit(u8"しせん"));
    app.key({K::Enter, true});
    CHECK(app.composing() && app.input_text() == gui::bytes(u8"夜の路地で") && !app.take_packet());
    CHECK(app.commit(u8"視線") && app.text(u8"を奥へ導くには？"));
    app.key({K::Enter, true});
    CHECK(contains(app.paint(), u8"利用できるモデルがありません") && !app.poll() && !app.take_packet());
    CHECK(app.set_catalog(offers()));
    app.key({K::Enter, true});
    CHECK(app.page() == gui::Page::Consent && app.focus() == gui::Back);
    const auto abandoned = app.assistant().id();
    app.key({K::Enter}); // default action is Back
    CHECK(app.editing() && !app.running() && !app.take_packet());
    const auto question = send(app, u8"自由相談", u8"画像なし");
    CHECK(question.key.id != abandoned && question.key.output == aiprovider::Output::Text);
    CHECK(question.alpha.empty() && !question.region && question.mask.empty());
    CHECK(question.json.find(gui::bytes(u8"夜の路地で視線を奥へ導くには？")) != std::string::npos);
    app.reply(abandoned, target, {}, u8"以前の回答");
    CHECK(app.running() == question.key.id);
    app.reply(question.key.id, target, {}, u8"奥の窓に明暗差をつけてください。");
    app.key({K::F8});
    CHECK(contains(app.paint(), u8"奥の窓") && !app.bounds(gui::control(gui::C::Accept)).visible());
    press(app, gui::assistant_id(AI::Reject));
    CHECK(doc.target() == target && !doc.undo_depth() && !doc.redo_depth() && !app.unsaved());
    accept_edit(app);
}

void accept_edit(gui::App& app) {
    CHECK(app.workbench() && app.set_catalog(offers(2)));
    const auto& ui = *app.workbench();
    const auto& doc = app.session().document();
    const auto& layers = doc.layers();
    const int cx = x(ui.layout().visible), cy = y(ui.layout().visible);
    const auto lower = ui.layout().pixel_at(cx-65, cy).value();
    const auto upper = ui.layout().pixel_at(cx, cy).value();
    click(app, gui::Rect{cx-65, cy, 1, 1});
    press(app, gui::NewLayer);
    pen(app, A::Down, cx, cy, 512);
    pen(app, A::Up, cx, cy, 0, 11, false);
    click(app, ux::Id(ux::Part::Eye, 1));
    const auto target = doc.target();
    CHECK(!layers.layer_at(1).visible && layers.canvas(1).alpha(lower.x, lower.y));
    CHECK(target.layer == 2 && layers.canvas(2).alpha(upper.x, upper.y) == 32768 && doc.undo_depth() == 2);
    const auto original = copy(app);
    app.key({K::F8});
    app.key({K::A, true});
    constexpr auto text = u8"構図を維持し、人体のデッサンを修正して厚塗りで仕上げる";
    CHECK(app.text(text));
    press(app, gui::assistant_id(AI::Edit));
    const auto job = send(app, u8"直接描画", u8"1920×1080");
    CHECK(job.key.output == aiprovider::Output::Tools && job.region && aiworkspace::same(*job.region, gui::App::whole));
    CHECK(job.json.find(gui::bytes(text)) != std::string::npos && job.mask.empty() && job.workflow.empty());
    CHECK(job.alpha.size() == gui::App::width * gui::App::height);
    const auto sent = [&](auto p) { return job.alpha.at(static_cast<std::size_t>(p.y * gui::App::width + p.x)); };
    CHECK(!sent(lower) && sent(upper) == 32768);

    // An interrupted stroke restores the reviewed version. The waiting
    // envelope may then be inspected, but can never commit by itself.
    pen(app, A::Down, cx, cy, 0);
    // Native pen packets also arrive without a sequence stamp.
    app.pointer({input::Source::Pen, 11, A::Cancel}, {42, 1});
    CHECK(ui.inking() && !doc.drawing());
    app.reply(job.key.id, target, {{{upper.x+40, upper.y, 5, 55000}}}, u8"輪郭の候補");
    pen(app, A::Update, cx+20, cy, 730);
    app.key({K::F8});
    CHECK(app.poll() && ui.inking() && doc.drawing() && app.running() == job.key.id && !app.assistant().active());
    app.capture_lost(11);
    CHECK(!app.poll() && !app.running() && copy(app) == original && doc.target() == target);
    app.key({K::F8});
    const auto accept = gui::control(gui::C::Accept);
    CHECK(app.page() == gui::Page::Results && !action(app, accept).enabled);
    press(app, gui::control(gui::C::Compare));
    CHECK(app.assistant().preview_id() == job.key.id && doc.target() == target && doc.undo_depth() == 2);
    const auto preview = copy(app);
    CHECK(preview != original && layers.layer_count() == 3);
    press(app, accept);
    const auto added = layers.layer_at(3).id;
    CHECK(layers.canvas(added).alpha(upper.x+40, upper.y) == 55000 && !layers.canvas(2).alpha(upper.x+40, upper.y));
    CHECK(doc.undo_depth() == 3 && layers.selected_id() == target.layer && copy(app) == preview);
    app.key({K::Z, true});
    CHECK(layers.layer_count() == 3 && doc.undo_depth() == 2 && copy(app) == original);
    app.key({K::Y, true});
    CHECK(layers.layer_at(3).id != added && !doc.redo_depth() && copy(app) == preview);
}
} // namespace uiqa
