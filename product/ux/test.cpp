// SPDX-License-Identifier: Apache-2.0
#include "product/ux/module.hpp"
#include "test_support.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <climits>
#include <iostream>

namespace {
using namespace slopigment;
using namespace slopigment::studio;
using namespace slopigment::studio::ux;
using C = desktop::Control;
using E = surface::Event;
using Rect = surface::Rect;
using Session = integration::Session;

Rect bounds(const Workspace& ui, Id id) {
    const auto* i = ui.find(id);
    CHECK(i && i->action.enabled);
    return i->action.bounds;
}

Result tap(Workspace& ui, Session& s, Id id) {
    const auto r = bounds(ui, id);
    const auto a = ui.find(id)->action;
    const auto before = s.document().target();
    CHECK(ui.route(s, {E::Down, r.x, r.y, 0}).event.consumed);
    CHECK(ui.captured() && ui.focus() == id && s.document().target() == before);
    const auto result = ui.route(s, {E::Up, r.x + r.width - 1, r.y + r.height - 1, 0});
    CHECK(!ui.captured() && result.event.consumed && result.event.invoke == a.id);
    CHECK(result.invoked == id && result.verdict == Verdict::Ready);
    return result;
}

void focus(Workspace& ui, Session& s, Id id) {
    for (auto n = ui.items().size(); n && ui.focus() != id; --n)
        CHECK(ui.route(s, {E::Next}).event.consumed);
    CHECK(ui.focus() == id);
}

bool separate(Rect a, Rect b) {
    return a.x + a.width <= b.x || b.x + b.width <= a.x ||
           a.y + a.height <= b.y || b.y + b.height <= a.y;
}

int screens{};
int px(int dip, int dpi) { return (dip * dpi + 95) / 96; }

void verify(const Workspace& ui, const Session& s) {
    const auto& layout = s.workspace().layout();
    const auto [w, h, dpi] = layout.viewport;
    auto inside = [&](Rect r) {
        CHECK(r.visible() && r.x >= 0 && r.y >= 0 && r.width <= w - r.x && r.height <= h - r.y);
    };
    CHECK(ui.canvas() == layout.canvas());
    CHECK(ui.find(ui.focus()) && ui.find(ui.focus())->action.enabled);
    for (const auto& i : ui.items()) {
        const auto& a = i.action;
        const auto r = a.bounds;
        inside(r);
        CHECK(a.id && !i.label.empty() && !i.hint.empty());
        if (i.id != C::Canvas) CHECK(r.width >= px(48, dpi) && r.height >= px(48, dpi));
        for (const auto& j : ui.items()) {
            if (&j == &i) break;
            CHECK(i.id != j.id && a.id != j.action.id && separate(r, j.action.bounds));
        }
        for (int x : {r.x, r.x + r.width - 1})
            for (int y : {r.y, r.y + r.height - 1})
                CHECK(ui.hit_test(x, y) == (a.enabled ? i.id : Id{}));
        CHECK(ui.hit_test(r.x + r.width, r.y) != i.id);
        CHECK(ui.hit_test(r.x, r.y + r.height) != i.id);
    }
    CHECK(ui.hit_test(INT_MIN, INT_MAX) == Id{});
    const auto before = ui.focus();
    const auto list = ui.draw();
    for (const auto& d : list) {
        inside(d.bounds);
        CHECK(separate(d.bounds, ui.canvas()) && d.rgb <= 0xffffff);
        CHECK((d.op == surface::Op::Text) == !d.text.empty());
    }
    for (const auto& i : ui.items()) if (i.id != C::Canvas) {
        const Rect r = i.action.bounds;
        CHECK(std::any_of(list.begin(), list.end(), [&](const auto& d) {
            return d.op == surface::Op::Text && r.contains(d.bounds.x, d.bounds.y)
                && r.contains(d.bounds.x + d.bounds.width - 1, d.bounds.y + d.bounds.height - 1);
        }));
        CHECK((ui.focus() == i.id) == std::any_of(list.begin(), list.end(), [&](const auto& d) {
            return d.op == surface::Op::Outline && d.bounds == r;
        }));
    }
    CHECK(ui.focus() == before);
    ++screens;
}

void geometry() {
    Session s(1, 17, 13);
    Workspace ui(s);
    for (int dpi = 48; dpi <= 768; ++dpi) {
        const int width = px(1280, dpi);
        s.resize({width, px(800, dpi), dpi});
        ui.sync(s);
        const auto paper = ui.canvas();
        CHECK(paper.width * 10 >= width * 7 && !ui.find(C::Prompt));
        CHECK(ui.find({Part::Eye, 1}) && ui.find({Part::Lock, 1}));
        verify(ui, s);
        tap(ui, s, C::Assistant);
        CHECK(ui.canvas().width * 2 >= width && ui.canvas().width < paper.width && ui.find(C::Prompt));
        CHECK(s.proposals().phase() == integration::Phase::Idle);
        verify(ui, s);
        Workspace right = ui;
        tap(ui, s, C::LeftHand);
        verify(ui, s);
        for (const auto& i : right.items()) {
            auto mirror = i.action.bounds;
            mirror.x = width - mirror.x - mirror.width;
            CHECK(ui.find(i.id) && ui.find(i.id)->action.bounds == mirror);
        }
        tap(ui, s, C::LeftHand);
        tap(ui, s, C::Assistant);
        CHECK(ui.canvas() == paper && !ui.find(C::Prompt));
        tap(ui, s, C::Panels);
        CHECK(ui.canvas().width > paper.width && !ui.find({Part::Select, 1}));
        verify(ui, s);
        tap(ui, s, C::Panels);
        CHECK(ui.canvas() == paper);
    }
    for (int dpi : {48, 96, 120, 137, 144, 192, 768}) {
        const int u = px(48, dpi), pad = px(4, dpi);
        const int minimum_h = 6 * u + 7 * pad;
        for (int w : {1, 4 * (u + 2 * pad) - 1, 4 * (u + 2 * pad), px(320, dpi),
                      px(768, dpi), px(1087, dpi), px(1088, dpi), INT_MAX})
            for (int h : {1, minimum_h - 1, minimum_h, 10 * u - 1, 10 * u, px(800, dpi), INT_MAX}) {
                s.resize({w, h, dpi});
                ui.sync(s);
                verify(ui, s);
                const bool disclosure = ui.find(C::Layers) != nullptr;
                if (disclosure) {
                    CHECK(h < 10 * u);
                    tap(ui, s, C::Layers);
                    verify(ui, s);
                }
                if (ui.find({Part::Details, 1})) {
                    CHECK(ui.find({Part::Select, 1}));
                    tap(ui, s, {Part::Details, 1});
                    verify(ui, s);
                    tap(ui, s, Part::Back);
                    if (disclosure) tap(ui, s, Part::Back);
                } else if (!ui.find(Part::Create)) {
                    CHECK(ui.canvas() == Rect{0, 0, w, h} && ui.draw().empty());
                }
            }
    }
}

void editing() {
    Session s(2, 17, 13);
    const auto& doc = s.document();
    const auto& stack = doc.layers();
    Workspace ui(s);
    const auto one = doc.target().layer;
    const auto paper = ui.canvas();
    CHECK(!ui.route(s, {E::Down, paper.x + 2, 3, 4}).event.consumed);
    CHECK(s.pointer({input::Source::Pen, 4, input::Action::Down, paper.x + 2, 3, true, true, 1024}));
    CHECK(!ui.route(s, {E::Up, paper.x + 2, 3, 4}).event.consumed);
    CHECK(s.pointer({input::Source::Pen, 4, input::Action::Up})->committed);
    ui.sync(s);
    CHECK(stack.sample_gray(2, 3) == 0 && doc.undo_depth() == 1);
    tap(ui, s, Part::Create);
    const auto two = doc.target().layer;
    CHECK(two != one && stack.layer_count() == 3 && stack.layer_at(0).id == LayerModel::paper_id);
    CHECK(!ui.find({Part::Select, 0}) && !ui.find({Part::Lock, 0}));
    CHECK(bounds(ui, {Part::Select, two}).y < bounds(ui, {Part::Select, one}).y);
    tap(ui, s, {Part::Eye, one});
    CHECK(!stack.layer_at(1).visible && stack.sample_gray(2, 3) == 65535 && doc.target().layer == two);
    tap(ui, s, {Part::Lock, one});
    CHECK(doc.locked(one) && !doc.locked(two) && doc.target().layer == two);
    tap(ui, s, {Part::Eye, one});
    CHECK(stack.sample_gray(2, 3) == 0 && doc.target().layer == two);
    tap(ui, s, {Part::Select, one});
    CHECK(doc.check(doc.target()) == Verdict::Invalid && ui.find({Part::Select, one})->checked);
    CHECK(!ui.find(C::Undo)->action.enabled);
    tap(ui, s, {Part::Lock, one});
    CHECK(doc.check(doc.target()) == Verdict::Ready && doc.undo_depth() == 1);
    CHECK(tap(ui, s, C::Undo).request == desktop::Action::Undo);
    CHECK(s.undo().committed && stack.sample_gray(2, 3) == 65535);
    ui.sync(s);
    CHECK(tap(ui, s, C::Redo).request == desktop::Action::Redo);
    CHECK(s.redo().committed && stack.sample_gray(2, 3) == 0);
    ui.sync(s);
    tap(ui, s, C::Eraser);
    CHECK(!ui.route(s, {E::Down, paper.x + 2, 3, 5}).event.consumed);
    const Brush brush{1, 0, s.workspace().tool() == C::Eraser};
    CHECK(s.mapped_ink({Event::Begin, 5, {2, 3, 65535, true}}, brush).verdict == Verdict::Ready);
    CHECK(!ui.route(s, {E::Up, paper.x + 2, 3, 5}).event.consumed);
    CHECK(s.mapped_ink({Event::End, 5, {}}, brush).committed && stack.sample_gray(2, 3) == 65535);
    ui.sync(s);
    CHECK(tap(ui, s, C::Undo).request == desktop::Action::Undo);
    CHECK(s.undo().committed && stack.sample_gray(2, 3) == 0);
    ui.sync(s);
    tap(ui, s, C::Brush);
    const auto t = doc.target();
    CHECK(doc.redo_depth() == 1);
    CHECK(apply(s, {Edit::Visible, t, two, 1}) == Verdict::Ready && doc.target() == t && doc.redo_depth() == 1);
    CHECK(ui.activate(s, {Part::Eye, (LayerId{1} << 32) + one}).verdict == Verdict::Invalid);
    for (auto c : {Command{Edit::Select, t, 0}, {Edit::Locked, t, 0, 1},
                   {Edit::Visible, t, UINT64_MAX, 1}, {Edit::Visible, t, two, 2},
                   {Edit::Opacity, t, two, 65536}, {Edit::Opacity, t, two, -1},
                   {Edit::Create, t, one}, {static_cast<Edit>(99), t, two}})
        CHECK(apply(s, c) == Verdict::Invalid && doc.target() == t);
    CHECK(apply(s, {Edit::Opacity, t, two, 32768}) == Verdict::Ready);
    CHECK(stack.layer_at(2).opacity == 32768 && doc.target().layer == one);
    CHECK(doc.target().revision == t.revision + 3 && doc.redo_depth() == 0);
    CHECK(apply(s, {Edit::Select, t, two}) == Verdict::Stale);
    CHECK(apply(s, {Edit::Locked, {7, doc.target().revision, one}, two, 1}) == Verdict::Stale);
    CHECK(ui.activate(s, {Part::Lock, two}).verdict == Verdict::Stale && !doc.locked(two));
    CHECK(ui.find({Part::Select, two})->detail == u8"50%");
    for (int v : {1, 65534}) {
        CHECK(apply(s, {Edit::Opacity, doc.target(), one, v}) == Verdict::Ready);
        ui.sync(s);
        CHECK(ui.find({Part::Select, one})->detail == (v == 1 ? u8"<1%" : u8">99%"));
    }
}

void focus_and_opacity() {
    Session s(3, 17, 13);
    Workspace ui(s);
    std::vector<Id> order;
    for (const auto& i : ui.items()) if (i.action.enabled) order.push_back(i.id);
    for (const auto id : order) {
        CHECK(ui.focus() == id);
        CHECK(ui.route(s, {E::Next}).event.consumed);
    }
    CHECK(ui.focus() == C::Canvas);
    const auto undo = ui.find(C::Undo)->action.bounds;
    CHECK(ui.route(s, {E::Move, undo.x, undo.y}).event.consumed);
    CHECK(ui.hint() == s.workspace().item(C::Undo)->unavailable);
    for (auto it = order.rbegin(); it != order.rend(); ++it) {
        CHECK(ui.route(s, {E::Previous}).event.consumed && ui.focus() == *it);
    }
    const auto eraser = bounds(ui, C::Eraser);
    CHECK(ui.route(s, {E::Move, eraser.x, eraser.y}).event.consumed);
    CHECK(ui.hint() == u8"消しゴム  E" && ui.focus() == C::Canvas && s.workspace().tool() == C::Brush);
    focus(ui, s, C::Eraser);
    CHECK(ui.route(s, {E::Activate}).invoked == C::Eraser);
    CHECK(ui.focus() == C::Canvas && s.workspace().tool() == C::Eraser);
    const auto& doc = s.document();
    const auto before = doc.target();
    const auto layer = before.layer;
    const Id track{Part::Opacity, layer};
    const auto bar = bounds(ui, track);
    const int right = bar.x + bar.width - 1;
    CHECK(!ui.find({Part::More, layer})->action.enabled);
    auto value = [&] { return doc.layers().layer_at(1).opacity; };
    CHECK(ui.route(s, {E::Down, bar.x, bar.y, UINT32_MAX}).event.consumed);
    CHECK(ui.route(s, {E::Move, INT_MAX, bar.y, UINT32_MAX}).event.consumed);
    CHECK(ui.route(s, {E::Move, INT_MIN, bar.y, UINT32_MAX}).event.consumed);
    CHECK(ui.route(s, {E::Up, right + 1, bar.y, UINT32_MAX}).event.invoke == 0);
    CHECK(doc.target() == before && value() == 65535);
    CHECK(ui.route(s, {E::Down, right, bar.y, 0}).event.consumed);
    CHECK(ui.route(s, {E::Move, bar.x, bar.y, 0}).event.consumed && value() == 65535);
    CHECK(ui.route(s, {E::Up, bar.x, bar.y, 0}).invoked == track);
    CHECK(doc.target().revision == before.revision + 1 && value() == 0);
    CHECK(doc.check(doc.target()) == Verdict::Invalid && !ui.find({Part::Less, layer})->action.enabled);
    tap(ui, s, {Part::More, layer});
    CHECK(value() == 3277);
    focus(ui, s, track);
    CHECK(!ui.route(s, {E::Activate}).event.invoke);
    CHECK(ui.route(s, {E::Previous}).event.consumed && ui.focus() == track && value() == 3277);
    CHECK(ui.route(s, {E::Escape}).event.consumed && ui.focus() == track && value() == 3277);
    CHECK(!ui.route(s, {E::Activate}).event.invoke);
    CHECK(ui.route(s, {E::Next}).event.consumed && value() == 3277);
    CHECK(ui.route(s, {E::Activate}).invoked == track && value() == 3932);
    tap(ui, s, {Part::Less, layer});
    CHECK(value() == 655);
    tap(ui, s, track);
    CHECK(value() == 65535);
    tap(ui, s, C::LeftHand);
    const auto mirrored = bounds(ui, track);
    CHECK(mirrored.x + mirrored.width == bounds(ui, {Part::Less, layer}).x);
    tap(ui, s, track);
    CHECK(value() == 0);
    CHECK(ui.route(s, {E::Down, mirrored.x, mirrored.y, 1}).event.consumed);
    CHECK(ui.route(s, {E::Up, mirrored.x, mirrored.y, 1}).invoked == track && value() == 65535);
}

void pages() {
    Session s(4, 17, 13, {{320, 316, 96}, true});
    for (int i = 1; i < 35; ++i) CHECK(s.create_layer(s.document().target()) == Verdict::Ready);
    Workspace ui(s);
    tap(ui, s, C::Layers);
    const auto& doc = s.document();
    const auto before = doc.target();
    for (LayerId i = 35; i > 1; --i) {
        CHECK(ui.find({Part::Select, i}) && ui.items().size() < 20);
        tap(ui, s, Part::PageDown);
    }
    CHECK(doc.target() == before && !ui.find(Part::PageDown)->action.enabled);
    tap(ui, s, {Part::Select, 1});
    tap(ui, s, {Part::Details, 1});
    tap(ui, s, {Part::Lock, 1});
    tap(ui, s, {Part::Eye, 1});
    tap(ui, s, {Part::Less, 1});
    CHECK(doc.locked(1) && !doc.layers().layer_at(1).visible && doc.layers().layer_at(1).opacity == 62258);
    CHECK(ui.route(s, {E::Escape}).invoked == Part::Back && ui.focus() == Id{Part::Details, 1});
    tap(ui, s, Part::PageUp);
    CHECK(ui.find({Part::Select, 2}) && doc.target().layer == 1);
    CHECK(ui.route(s, {E::Escape}).invoked == Part::Back && ui.focus() == C::Layers);
    s.resize({});
    ui.sync(s);
    CHECK(ui.find({Part::Select, 1}) && ui.find({Part::Lock, 1})->checked);
    tap(ui, s, Part::Create);
    CHECK(ui.find({Part::Select, 36})->checked && !ui.find({Part::Select, 1}));
    s.resize({1280, 750, 96});
    ui.sync(s);
    tap(ui, s, Part::PageDown);
    const auto middle = bounds(ui, {Part::Select, 25});
    tap(ui, s, Part::PageDown);
    tap(ui, s, Part::PageUp);
    CHECK(bounds(ui, {Part::Select, 25}) == middle);
    for (int n = 0; n < 35 && ui.find(Part::PageDown)->action.enabled; ++n) tap(ui, s, Part::PageDown);
    CHECK(ui.find({Part::Select, 1}) && ui.focus() == Id{Part::Select, 1});
    tap(ui, s, {Part::Eye, 1});
    CHECK(doc.target().layer == 36 && ui.find({Part::Eye, 1})->checked);
}

void interruption() {
    Session s(5, 17, 13);
    const auto& doc = s.document();
    Workspace ui(s);
    const auto t = doc.target();
    const Id eye{Part::Eye, t.layer};
    const auto r = bounds(ui, eye);
    CHECK(!ui.route(s, {E::Down, -1, 0, 9}).event.invoke && !ui.captured());
    for (E e : {E::Escape, E::Cancel, E::Up}) {
        CHECK(ui.route(s, {E::Down, r.x, r.y, 9}).event.consumed);
        CHECK(!ui.route(s, {E::Up, r.x, r.y, 10}).event.invoke && ui.captured());
        CHECK(!ui.route(s, {E::Cancel, 0, 0, 10}).event.invoke && ui.captured());
        CHECK(!ui.route(s, {E::Activate}).event.invoke && ui.captured());
        CHECK(ui.activate(s, Part::Create).verdict == Verdict::Busy);
        CHECK(!ui.route(s, {e, ui.canvas().x, 0, 9}).event.invoke && !ui.captured());
        CHECK(!ui.route(s, {E::Up, r.x, r.y, 9}).event.invoke && doc.target() == t);
    }
    CHECK(ui.route(s, {E::Down, r.x, r.y, 0}).event.consumed);
    CHECK(s.create_layer(t) == Verdict::Ready);
    CHECK(ui.route(s, {E::Up, r.x, r.y, 0}).verdict == Verdict::Stale);
    CHECK(doc.layers().layer_at(1).visible && doc.layers().layer_at(2).visible);
    CHECK(ui.route(s, {E::Down, r.x, r.y, 0}).event.consumed);
    s.resize({1281, 801, 96});
    CHECK(ui.route(s, {E::Up, r.x, r.y, 0}).verdict == Verdict::Stale);
    CHECK(doc.layers().layer_at(2).visible && !ui.captured());

    const auto active = doc.target();
    const auto job = s.prepare({active, integration::Kind::Advice, "offline", "local-test", {}});
    CHECK(job && s.dispatch(job, integration::Consent::Granted));
    const auto canvas = ui.canvas();
    const int x = canvas.x + 3;
    CHECK(!ui.route(s, {E::Down, x, 4, 0}).event.consumed);
    CHECK(s.pointer({input::Source::Pen, 0, input::Action::Down, x, 4, true, true, 0}));
    CHECK(doc.drawing() && doc.layers().sample_gray(3, 4) == 65535);
    CHECK(s.receive(job, active, integration::Advice{"offline test"}));
    ui.sync(s);
    CHECK(s.workspace().unread() && ui.focus() == C::Canvas && ui.canvas() == canvas);
    CHECK(ui.route(s, {E::Down, r.x, r.y, 2}).event.consumed);
    CHECK(ui.route(s, {E::Next}).verdict == Verdict::Busy);
    CHECK(apply(s, {Edit::Locked, active, 1, 1}) == Verdict::Busy && !doc.locked(1));
    CHECK(ui.activate(s, C::Assistant).verdict == Verdict::Busy);
    CHECK(!ui.route(s, {E::Move, x, 4, 0}).event.consumed);
    CHECK(s.pointer({input::Source::Pen, 0, input::Action::Update, x, 4, true, true, 1024}));
    s.resize({480, 330, 96});
    CHECK(doc.layers().sample_gray(3, 4) == 0 && doc.target() == active);
    CHECK(!ui.route(s, {E::Up, r.x, r.y, 0}).event.consumed && ui.canvas() == canvas);
    CHECK(s.pointer({input::Source::Pen, 0, input::Action::Up, r.x, r.y})->committed);
    ui.sync(s);
    CHECK(ui.canvas() != canvas && s.workspace().unread() && doc.target().layer == active.layer);
    tap(ui, s, C::Assistant);
    CHECK(s.workspace().unread() && ui.find(C::Results));
    CHECK(tap(ui, s, C::Results).request == desktop::Action::ReviewResults);
    CHECK(!s.workspace().unread());
    CHECK(ui.route(s, {E::Escape}).invoked == C::Assistant && !ui.find(C::Results));
    const auto full = ui.canvas();
    tap(ui, s, C::Assistant);
    tap(ui, s, C::Layers);
    tap(ui, s, {Part::Details, active.layer});
    verify(ui, s);
    tap(ui, s, C::Prompt);
    CHECK(ui.route(s, {E::Escape}).invoked == C::Assistant && ui.canvas() == full);
    CHECK(ui.find(Part::Back) && ui.find({Part::Opacity, active.layer}));
}

// Only the test oracle recomposes the entire document. The host reuses the
// panel list during ink and passes the returned damage to Session::render.
void incremental_ink() {
    Session s(8, 64, 64);
    Workspace ui(s);
    const auto panels = ui.draw();
    const auto paper = ui.canvas();
    constexpr Bounds page{0, 0, 64, 64};
    std::array<std::uint16_t, 64 * 64> partial{}, reference{};
    partial.fill(65535);
    int updated = 0;
    for (int n = 0; n < 50; ++n) {
        const int x = paper.x + 5 + n, y = 5 + n / 2;
        const auto action = n == 0 ? input::Action::Down : n == 49 ? input::Action::Up : input::Action::Update;
        const auto kind = n == 0 ? E::Down : n == 49 ? E::Up : E::Move;
        const unsigned pressure = n == 0 || n == 24 || n == 49 ? 0u : 640u;
        CHECK(!ui.route(s, {kind, x, y, 7}).event.consumed);
        auto result = s.pointer({input::Source::Pen, 7, action, x, y, true, n != 49, pressure});
        CHECK(result && result->verdict == Verdict::Ready);
        const auto b = s.render({page, partial, 64}, result->damage, page);
        const int area = (b.right - b.left) * (b.bottom - b.top);
        CHECK(area < 64 * 64 && (pressure || area == 0));
        updated += area;
        CHECK(!s.render({page, reference, 64}, page, page).empty() && partial == reference);
    }
    CHECK(updated > 0 && !panels.empty() && s.document().undo_depth() == 1);
    std::cout << "50 ink packets, " << updated << " dirty pixels, full comparison matched\n";
}

// Optional CPU probe. No timing threshold in the correctness tests.
void measure() {
    using Clock = std::chrono::steady_clock;
    Session s(6, 4096, 4096);
    for (int i = 1; i < 8; ++i) CHECK(s.create_layer(s.document().target()) == Verdict::Ready);
    Workspace ui(s);
    auto probe = [](const char* label, auto operation) {
        std::array<std::int64_t, 1000> ns{};
        for (int i = 0; i < 20; ++i) operation();
        for (auto& sample : ns) {
            const auto start = Clock::now();
            operation();
            sample = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
        }
        std::sort(ns.begin(), ns.end());
        std::cout << label << " ns p50/p95/max " << ns[499] << '/' << ns[949] << '/' << ns.back() << '\n';
    };
    const auto count = ui.draw().size();
    std::cout << ui.items().size() << " actions, " << count << " draw commands\n";
    probe("sync + draw", [&] { ui.sync(s); CHECK(ui.draw().size() == count); });
    const auto lock = bounds(ui, {Part::Lock, 1});
    probe("hit", [&] { CHECK(ui.hit_test(lock.x, lock.y) == Id{Part::Lock, 1}); });
    CHECK(s.mapped_ink({Event::Begin, 9, {5, 6, 0, true}}, {16}).verdict == Verdict::Ready);
    probe("route", [&] { CHECK(!ui.route(s, {E::Move, lock.x, lock.y, 9}).event.consumed); });
    CHECK(s.capture_lost());
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 2 && std::string_view(argv[1]) == "--measure") {
            measure();
            return 0;
        }
        CHECK(argc == 1);
        geometry();
        editing();
        focus_and_opacity();
        pages();
        interruption();
        incremental_ink();
        std::cout << "Portable UX passed, " << screens << " layouts checked\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
