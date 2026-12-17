// SPDX-License-Identifier: Apache-2.0
#include "fixture.hpp"
#include "modules/aihost/module.hpp"
#include "modules/aiprompt/module.hpp"
#include <array>

namespace uiqa {
void prompt() {
    namespace prompt = aiprompt;
    Page p;
    surface::Overlay modal;
    prompt::PromptEditor editor;
    constexpr surface::Id field = 101, confirm = 102;
    const auto canvas = p.ui.layout().canvas();
    // Isolate editor and overlay lifetime here. studio.cpp drives the actual F8 binding.
    const auto open_prompt = [&](bool repeat = false) {
        if (repeat || modal.active() || p.ui.drawing()) return false;
        return modal.open({{field, {canvas.x, canvas.y, 40, 32}},
                           {confirm, {canvas.x + 40, canvas.y, 40, 32}}},
                          static_cast<surface::Id>(p.ui.focus()) + 1);
    };
    const auto route = [&](Edge edge, int x, std::uint32_t id = 7) {
        const auto packet = p.packet(edge, x, 512, id);
        const auto kind = edge == Edge::Down ? Modal::Down : edge == Edge::Up ? Modal::Up
                        : edge == Edge::Update ? Modal::Move : Modal::Cancel;
        const auto result = modal.route({kind, packet.x, packet.y, id});
        if (!result.consumed) (void)p.session.pointer(packet);
        return result;
    };
    const auto prepare = [&](surface::Result r) {
        return r.consumed && r.invoke == confirm ? editor.prepare(p.doc) : 0;
    };
    CHECK(p.point(Edge::Down, 54, 0).damage.empty() && !open_prompt());
    CHECK(!p.point(Edge::Cancel, 54).committed);
    CHECK(!route(Edge::Down, 54).consumed && p.doc.drawing() && !open_prompt());
    CHECK(!route(Edge::Up, 54).consumed && p.doc.undo_depth() == 1);
    CHECK(p.click(Control::Layers) == Command::ChooseLayer);
    const auto prior = p.ui.focus();
    const auto before = p.state();
    CHECK(open_prompt() && !open_prompt(true) && !open_prompt() && modal.focus() == field);
    CHECK(route(Edge::Update, 54).consumed && modal.focus() == field);
    CHECK(route(Edge::Down, 54).consumed && !route(Edge::Up, 54, 8).invoke);
    CHECK(route(Edge::Cancel, 54).consumed && !route(Edge::Up, 54).invoke);
    CHECK(route(Edge::Down, 100).consumed && route(Edge::Update, 54).consumed);
    CHECK(!route(Edge::Up, 54).invoke && !p.doc.drawing() && p.state() == before);
    CHECK(route(Edge::Down, 54).consumed && modal.route({Modal::Escape}).dismissed);
    CHECK(modal.focus() == static_cast<surface::Id>(prior) + 1 && p.ui.focus() == prior);
    CHECK(!route(Edge::Up, 54).consumed && !open_prompt(true) && open_prompt());

    CHECK(editor.set_catalog({"offline", 1, {{prompt::Path::CodexDirect, "local", "fixture",
        prompt::Usage::Quota, true, {"low"}, "low", {}, "1 unit"}}}));
    CHECK(editor.configure({before.target, prompt::Mode::Redline, prompt::Path::CodexDirect,
                            "local", "low", {}, {}}));
    CHECK(editor.insert("構図を保ち、\r\n"));
    CHECK(editor.begin_composition() && !editor.insert("\n"));
    CHECK(route(Edge::Down, 54).consumed && !prepare(route(Edge::Up, 54)));
    CHECK(editor.composing() && !editor.review() && modal.focus() == confirm);
    CHECK(editor.cancel_composition() && editor.text() == "構図を保ち、\n");
    CHECK(modal.route({Modal::Previous}).consumed && modal.focus() == field);
    CHECK(editor.begin_composition() && editor.commit_composition("右の輪郭に修正線を"));
    CHECK(modal.route({Modal::Next}).consumed);
    const auto old = prepare(modal.route({Modal::Activate}));
    CHECK(old && !editor.dispatch(old, p.doc) && !editor.approve(old, {true, prompt::Usage::NoCharge}));
    CHECK(editor.approve(old, {true, prompt::Usage::Quota}));
    CHECK(editor.insert("。") && !editor.dispatch(old, p.doc));
    CHECK(route(Edge::Down, 54).consumed);
    const auto id = prepare(route(Edge::Up, 54));
    const auto review = editor.review();
    CHECK(id && id != old && review && review->text == "構図を保ち、\n右の輪郭に修正線を。");
    CHECK(review->options.target == before.target && review->options.effort == "low");
    const auto& context = review->options.context;
    CHECK(context.scope == prompt::Scope::SelectedLayer && context.references.empty());
    CHECK(context.region.left == 0 && context.region.top == 0 &&
          context.region.right == Page::width && context.region.bottom == Page::height);
    CHECK(review->destination == "offline" && review->model_name == "fixture" &&
          review->usage_detail == "1 unit" && review->options.path == prompt::Path::CodexDirect);
    CHECK(!editor.approve(id, {false, review->usage}) && editor.approve(id, {true, review->usage}));
    CHECK(!editor.dispatch_step(id, p.doc, 64) && editor.phase() == prompt::Phase::Collecting);
    CHECK(editor.cancel(id) && !editor.dispatch(id, p.doc));

    // Retry must return to a fresh review, with a separate consent action.
    const auto retry = editor.retry(id, p.doc);
    const auto current = editor.review();
    CHECK(retry && retry != id && current && current->id == retry && !editor.dispatch(retry, p.doc));
    constexpr surface::Id back = 103, grant = 104;
    CHECK(modal.open({{back, {canvas.x, canvas.y, 40, 32}},
                      {grant, {canvas.x + 40, canvas.y, 40, 32}}}) && modal.focus() == back);
    CHECK(modal.route({Modal::Next}).consumed && modal.route({Modal::Activate}).invoke == grant);
    CHECK(editor.approve(retry, {true, current->usage}));
    const auto out = editor.dispatch(retry, p.doc);
    CHECK(out && out->review && out->review->id == retry && out->review->text == review->text);
    CHECK(out->planes.size() == 1 && out->planes[0].layer == before.target.layer &&
          out->planes[0].alpha == before.layers[1].alpha && !editor.dispatch(retry, p.doc));
    modal.close();
    CHECK(p.ui.focus() == prior && p.state() == before && !p.doc.redo_depth());
    CHECK(editor.cancel(retry) && !editor.report(retry, before.target, prompt::Report::Completed));
    CHECK(!p.point(Edge::Down, 100).damage.empty());
    CHECK(editor.report(retry, before.target, prompt::Report::Stopped) && p.ui.owner() == 7);
    CHECK(p.point(Edge::Up, 100).committed && p.doc.undo_depth() == 2);
}

void consent() {
    Page p;
    auto& s = p.session;
    p.dot(12);
    CHECK(p.click(Control::Assistant) == Command::Handled);
    const auto before = p.state();
    const Bounds region{8, 8, 40, 24};
    const integration::Edit reply{{{30, 16, 1, 65535}}};
    const auto draft = [&] {
        const auto id = s.prepare({before.target, integration::Kind::Edit, "offline", "fixture", region});
        CHECK(id && s.present(id) && p.ui.phase() == desktop::Phase::Draft);
        const auto& scope = p.ui.scope().value();
        CHECK(scope.request == id && scope.target == before.target &&
              scope.region == desktop::Rect{8, 8, 32, 16});
        const auto message = scope.summary();
        CHECK(message.find(u8"offline") != message.npos && message.find(u8"fixture") != message.npos);
        CHECK(p.click(Control::Send) == Command::Ignored && !s.dispatch(id, Consent::Granted));
        CHECK(p.click(Control::Scope) == Command::Handled && p.ui.item(Control::Scope).value().checked);
        return id;
    };
    const auto withdrawn = draft();
    CHECK(s.key(Key::Escape) == Command::Handled && p.click(Control::Send) == Command::Ignored);
    CHECK(p.click(Control::Cancel) == Command::Handled && !s.dispatch(withdrawn, Consent::Granted));
    const auto send = [&] {
        const auto id = draft();
        CHECK(s.key(Key::Next) == Command::Handled && p.ui.focus() == Control::Send);
        CHECK(s.key(Key::Activate) == Command::Send && !s.dispatch(id, Consent::None));
        CHECK(!s.dispatch(withdrawn, Consent::Granted));
        const auto request = s.dispatch(id, Consent::Granted);
        CHECK(request && request->alpha.size() == 512 && request->scope.target == before.target);
        CHECK(request->alpha[8 * 32 + 4] == 32768 && !s.dispatch(id, Consent::Granted));
        return id;
    };
    const auto cancelled = send();
    CHECK(p.click(Control::Cancel) == Command::Cancel && !s.receive(cancelled, before.target, reply));
    const auto rejected = send();
    CHECK(s.receive(rejected, before.target, reply) && p.click(Control::Reject) == Command::Reject);
    CHECK(!s.accept(rejected).committed && p.state() == before);

    const auto id = send();
    CHECK(!p.point(Edge::Down, 64).committed);
    const auto live = p.state();
    CHECK(!s.receive(cancelled, before.target, reply) && s.receive(id, before.target, reply));
    CHECK(!s.receive(id, before.target, reply) && p.ui.unread() && p.ui.focus() == Control::Canvas);
    CHECK(p.ui.owner() == 7 && p.state() == live && s.accept(id).verdict == Verdict::Busy);
    CHECK(s.key(Key::Compare) == Command::Ignored && !p.point(Edge::Cancel, 64).committed);
    CHECK(p.click(Control::Accept) == Command::Ignored && !s.accept(id).committed);
    CHECK(s.key(Key::Compare) == Command::Compare && p.ui.comparing());
    auto pixels = before.gray;
    const rendering::Gray16View view{Page::sheet, pixels, Page::width};
    CHECK(!s.render(view, s.take_preview_damage(), Page::sheet).empty());
    CHECK(pixels[16 * Page::width + 30] == 0 && p.state() == before);
    const auto compared = pixels;
    CHECK(p.click(Control::Compare) == Command::Compare && !p.ui.comparing());
    CHECK(!s.render(view, s.take_preview_damage(), Page::sheet).empty() && pixels == before.gray);
    CHECK(p.click(Control::Accept) == Command::Ignored && s.key(Key::Compare) == Command::Compare);
    CHECK(p.click(Control::Accept) == Command::Accept && s.accept(id).committed);
    CHECK(!s.accept(id).committed && p.ui.phase() == desktop::Phase::Applied);
    const auto after = p.state();
    CHECK(after.undo == before.undo + 1 && after.layers.size() == before.layers.size() + 1);
    CHECK(after.layers[1] == before.layers[1] && after.target.layer == before.target.layer);
    CHECK(after.gray == compared);
    CHECK(s.key(Key::Undo) == Command::Undo && s.undo().committed);
    auto restored = before;
    restored.target.revision += 2;
    CHECK(p.state() == restored && p.doc.redo_depth() == 1);
    CHECK(p.click(Control::Redo) == Command::Redo && s.redo().committed);
    CHECK(p.state().gray == after.gray && p.state().layers.back().id != after.layers.back().id);

    // A reply remains bound to its original revision even after identical pixels return.
    const auto source = p.doc.target();
    const auto late = s.prepare({source, integration::Kind::Edit, "offline", "fixture", region});
    CHECK(late && s.present(late) && p.click(Control::Scope) == Command::Handled);
    CHECK(p.click(Control::Send) == Command::Send && s.dispatch(late, Consent::Granted));
    p.dot(75);
    CHECK(s.undo().committed && p.state().gray == compared && p.doc.redo_depth() == 1);
    CHECK(s.receive(late, source, reply) && s.key(Key::Compare) == Command::Compare);
    CHECK(p.click(Control::Accept) == Command::Ignored && s.accept(late).verdict == Verdict::Stale);
    CHECK(s.key(Key::Reject) == Command::Reject && p.doc.redo_depth() == 1);
}

void review() {
    namespace host = aihost;
    const std::array routes{host::Route{host::Method::Codex, "offline", "fixture", "low",
                                        "1 unit", {}, {}, {}}};
    for (const auto client : {host::Client::Gui, host::Client::Cli, host::Client::Mcp}) {
        Page p;
        p.dot(12);
        p.dot(28);
        const auto before = p.state();
        host::Dispatcher dispatcher(p.session);
        host::Draft draft{client, host::Mode::Partial, before.target, "選択した部分だけを直す",
                          routes[0], Bounds{8, 8, 40, 24}, std::vector<std::uint8_t>(512, 1)};
        draft.mask[8 * 32 + 4] = 0;
        const auto key = dispatcher.prepare(draft, routes).value();
        auto changed = routes;
        changed[0].usage = "changed";
        CHECK(!dispatcher.dispatch(key, Consent::Granted, changed));
        CHECK(!dispatcher.dispatch(key, Consent::None, routes));
        const auto* shown = dispatcher.confirmation(key);
        CHECK(shown && shown->client == client && shown->prompt == draft.prompt && shown->route == routes[0]);
        const auto payload = dispatcher.dispatch(key, Consent::Granted, routes).value();
        CHECK(payload.alpha.size() == 512 && !payload.alpha[8 * 32 + 4] &&
              payload.alpha[8 * 32 + 20] == 32768);
        const auto line = [](int x) { return host::Drawing{{{host::Tool::Brush, {x, 16, 1, 65535}}}}; };
        CHECK(!dispatcher.receive(key, line(12)) && dispatcher.receive(key, line(20)));
        const auto first = dispatcher.review(key, host::View::Proposal).value();
        CHECK(first.approval && dispatcher.hide_review(key) && !dispatcher.accept(first.approval).committed);
        const auto visible = dispatcher.review(key, host::View::Proposal).value();
        CHECK(visible.approval && visible.pixels == first.pixels && p.state() == before);
        CHECK(!dispatcher.accept(first.approval).committed);
        CHECK(dispatcher.accept(visible.approval).committed);
        const auto after = p.state();
        CHECK(after.undo == before.undo + 1 && after.layers[1] == before.layers[1]);
        for (int y = 0; y < Page::height; ++y) for (int x = 0; x < Page::width; ++x) {
            const auto i = static_cast<std::size_t>(y * Page::width + x);
            if (x >= 8 && x < 40 && y >= 8 && y < 24)
                CHECK(after.gray[i] == visible.pixels.at(static_cast<std::size_t>((y - 8) * 32 + x - 8)).r);
            else CHECK(after.gray[i] == before.gray[i]);
        }
        CHECK(p.session.undo().committed && p.state().layers == before.layers);
    }
}
} // namespace uiqa
