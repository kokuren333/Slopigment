// SPDX-License-Identifier: Apache-2.0
#include "modules/integration/module.hpp"
#include "test_support.hpp"
#include <iostream>
#include <limits>
#include <tuple>
#include <utility>

namespace {
using namespace slopigment;
using namespace slopigment::studio;
using namespace slopigment::studio::integration;

const Annotation note{6, 5, "pin"};
const Edit edit{{{6, 5, 2, 32768}, {7, 5, 2, 17000}, {12, 9, 2, 65535}}};

struct Snapshot {
    Target target;
    std::size_t depth;
    std::vector<std::tuple<LayerId, bool, std::uint16_t>> layers;
    std::vector<std::uint16_t> pixels;
    bool operator==(const Snapshot&) const = default;
};

struct Fixture {
    LayerModel layers{17, 13};
    Document doc{layers, 7};
    Controller jobs;

    Scope scope(Kind kind = Kind::Edit) const {
        return {doc.target(), kind, "offline", "test", Bounds{2, 1, 15, 12}};
    }

    RequestId start(Kind kind = Kind::Edit) {
        const auto id = jobs.prepare(doc, scope(kind));
        CHECK(id && jobs.dispatch(id, Consent::Granted, doc) == Verdict::Ready);
        CHECK(jobs.phase() == Phase::Pending);
        return id;
    }

    Snapshot snapshot() const {
        Snapshot state{doc.target(), doc.undo_depth(), {}, {}};
        for (std::size_t i = 0; i < layers.layer_count(); ++i) {
            const auto info = layers.layer_at(i);
            state.layers.emplace_back(info.id, info.visible, info.opacity);
            for (int y = 0; y < layers.height(); ++y)
                for (int x = 0; x < layers.width(); ++x)
                    state.pixels.push_back(i ? layers.canvas(info.id).alpha(x, y)
                                             : layers.sample_gray(x, y));
        }
        return state;
    }
};

void consent_and_scope() {
    Fixture f;
    auto& c = f.jobs;
    const auto before = f.snapshot();
    CHECK(c.phase() == Phase::Idle && !c.scope(0));
    CHECK(c.dispatch(0, Consent::Granted, f.doc) == Verdict::Invalid);
    auto request = f.scope();
    for (Target t : {Target{}, Target{7, 0, 0}, Target{7, 1, 1}, Target{8, 0, 1}}) {
        request.target = t;
        CHECK(!c.prepare(f.doc, request));
    }
    request = f.scope();
    for (Bounds b : {Bounds{}, Bounds{0, -1, 4, 2}, Bounds{3, 2, 1, 5},
                     Bounds{0, 0, 18, 3}, Bounds{2, 2, 5, 14}}) {
        request.region = b;
        CHECK(!c.prepare(f.doc, request));
    }
    request.region.reset();
    CHECK(!c.prepare(f.doc, request));
    request.kind = Kind::Annotation;
    CHECK(!c.prepare(f.doc, request));
    request = f.scope(static_cast<Kind>(99));
    CHECK(!c.prepare(f.doc, request));
    for (const auto& label : {std::string{}, std::string("  "), std::string("x\0y", 3),
                              std::string(129, 'a')}) {
        request = f.scope();
        request.destination = label;
        CHECK(!c.prepare(f.doc, request));
        request = f.scope();
        request.model = label;
        CHECK(!c.prepare(f.doc, request));
    }

    request = f.scope();
    const auto id = c.prepare(f.doc, request);
    request = {Target{}, Kind::Advice, "other", "other", std::nullopt};
    const auto* frozen = c.scope(id);
    CHECK(id && frozen && frozen->target == f.doc.target() && frozen->kind == Kind::Edit);
    CHECK(frozen->destination == "offline" && frozen->model == "test" && frozen->region.value().left == 2);
    CHECK(!c.prepare(f.doc, f.scope()) && !c.receive(id, f.doc.target(), edit));
    CHECK(c.dispatch(id, Consent{}, f.doc) == Verdict::Invalid);
    CHECK(c.dispatch(id + 1, Consent::Granted, f.doc) == Verdict::Invalid);
    f.doc.drawing = true;
    CHECK(c.dispatch(id, Consent::Granted, f.doc) == Verdict::Busy);
    f.doc.drawing = false;
    f.doc.locked = true;
    CHECK(c.dispatch(id, Consent::Granted, f.doc) == Verdict::Invalid);
    f.doc.locked = false;
    CHECK(c.phase() == Phase::Prepared && f.snapshot() == before);
    ++f.doc.revision;
    CHECK(c.dispatch(id, Consent::Granted, f.doc) == Verdict::Stale);
    CHECK(c.cancel(id) && !c.scope(id));
    const auto next = c.prepare(f.doc, f.scope());
    CHECK(next != id && c.dispatch(id, Consent::Granted, f.doc) == Verdict::Invalid);
    CHECK(c.dispatch(next, Consent::Granted, f.doc) == Verdict::Ready);
    CHECK(c.dispatch(next, Consent::Granted, f.doc) == Verdict::Invalid);
}

void advice_is_read_only() {
    Fixture f;
    auto& c = f.jobs;
    f.doc.locked = true;
    const auto before = f.snapshot();
    auto request = f.scope(Kind::Advice);
    request.region.reset();
    const auto id = c.prepare(f.doc, request);
    CHECK(id && c.dispatch(id, Consent::Granted, f.doc) == Verdict::Ready);
    CHECK(!c.receive(id, request.target, edit) && !c.receive(id, request.target, note));
    CHECK(!c.receive(id, request.target, Advice{std::string(4097, 'a')}));
    CHECK(c.receive(id, request.target, Advice{"test reply"}));
    CHECK(c.preview(id, f.doc) && c.result(id));
    CHECK(std::get<Advice>(*c.result(id)).text == "test reply");
    f.doc.locked = false;
    CHECK(!c.compare(id, f.doc, 6, 5) && c.apply(id, f.doc) == Verdict::Invalid);
    CHECK(c.reject(id) && c.phase() == Phase::Rejected && !c.result(id));
    CHECK(f.snapshot() == before);
}

void independent_requests() {
    Fixture f;
    const auto first = f.start();
    Controller second;
    auto scope = f.scope();
    scope.model = "alternative";
    const auto next = second.prepare(f.doc, scope);
    CHECK(next && second.dispatch(first, Consent::Granted, f.doc) == Verdict::Invalid);
    CHECK(second.dispatch(next, Consent::Granted, f.doc) == Verdict::Ready);
    CHECK(!second.receive(first, scope.target, edit) && !f.jobs.cancel(next));
    CHECK(f.jobs.receive(first, scope.target, edit) && f.jobs.preview(first, f.doc));
    CHECK(second.receive(next, scope.target, edit) && second.preview(next, f.doc));
    CHECK(f.jobs.apply(first, f.doc) == Verdict::Ready);
    CHECK(second.apply(next, f.doc) == Verdict::Stale && f.doc.undo_depth() == 1);
    CHECK(f.doc.undo() == Verdict::Ready && second.apply(next, f.doc) == Verdict::Stale);
}

void invalid_and_late_results() {
    Fixture f;
    auto& c = f.jobs;
    const auto before = f.snapshot();
    const auto t = f.doc.target();
    const auto old = f.start();
    CHECK(!c.reject(old) && c.cancel(old) && c.phase() == Phase::Cancelled);
    const auto id = f.start();
    CHECK(!c.receive(old, t, edit) && !c.cancel(old) && !c.preview(id, f.doc));
    CHECK(!c.receive(id, Target{t.document, t.revision + 1, t.layer}, edit));
    CHECK(!c.receive(id, t, note) && !c.receive(id, t, Advice{"wrong"}));
    CHECK(!c.receive(id, t, Edit{}));
    CHECK(!c.receive(id, t, Edit{std::vector<Dab>(257, {5, 5, 1, 1})}));
    constexpr int big = std::numeric_limits<int>::max();
    for (auto bad : {Dab{3, 4, 2, 1}, Dab{13, 4, 2, 1}, Dab{6, 10, 2, 1}, Dab{4, 1, 1, 1},
                     Dab{big, 4, 1, 1}, Dab{4, -1, 1, 1}, Dab{5, 3, big, 1}, Dab{5, 3, 0, 1},
                     Dab{5, 3, 1, 0}}) {
        CHECK(!c.receive(id, t, Edit{{edit.dabs.front(), bad}}));
    }
    CHECK(c.phase() == Phase::Pending && !c.result(id));
    Edit response = edit;
    CHECK(c.receive(id, t, response) && c.phase() == Phase::Received);
    response.dabs.clear();
    CHECK(!c.receive(id, t, Edit{{{5, 3, 1, 1}}}) && !c.result(id));
    CHECK(c.apply(id, f.doc) == Verdict::Invalid && c.preview(id, f.doc));
    CHECK(c.result(id) && std::get<Edit>(*c.result(id)).dabs.size() == 3);
    CHECK(!c.compare(id, f.doc, -1, 0) && !c.compare(id, f.doc, 0, 13));
    CHECK(c.compare(id, f.doc, 6, 5).value().proposed != 65535);
    CHECK(c.reject(id) && !c.reject(id) && !c.receive(id, t, edit));
    CHECK(!c.compare(id, f.doc, 6, 5) && c.apply(id, f.doc) == Verdict::Invalid);
    const auto a = f.start(Kind::Annotation);
    CHECK(!c.receive(a, t, edit) && !c.receive(a, t, Annotation{2, 3, "outside"}));
    CHECK(!c.receive(a, t, Annotation{6, 5, ""}) && c.receive(a, t, note));
    CHECK(c.preview(a, f.doc) && c.cancel(a) && c.apply(a, f.doc) == Verdict::Invalid);
    CHECK(f.snapshot() == before);
}

void stroke_and_target_changes() {
    Fixture f;
    auto& c = f.jobs;
    const auto other_layer = f.layers.create_layer();
    f.layers.select_layer(f.layers.layer_at(1).id);
    const auto t = f.doc.target();
    const auto id = f.start();
    Stroke pen(f.layers.selected_canvas(), {1});
    pen.append({3, 5, 31000, true});
    f.doc.drawing = pen.active();
    const auto in_progress = f.snapshot();
    CHECK(c.receive(id, t, edit) && c.status(f.doc) == Verdict::Busy);
    CHECK(!c.preview(id, f.doc) && f.snapshot() == in_progress && pen.active());
    pen.append({10, 5, 31000, true});
    CHECK(f.layers.selected_canvas().alpha(9, 5) != 0);
    pen.cancel();
    f.doc.drawing = pen.active();
    CHECK(c.preview(id, f.doc) && c.status(f.doc) == Verdict::Ready);

    LayerModel second(17, 13);
    Document other(second, 8), invalid(second, 0);
    CHECK(c.apply(id, other) == Verdict::Stale && !c.compare(id, other, 3, 5));
    CHECK(c.apply(id, invalid) == Verdict::Invalid && second.layer_count() == 2);
    f.layers.select_layer(other_layer);
    CHECK(c.apply(id, f.doc) == Verdict::Stale && !c.compare(id, f.doc, 3, 5));
    f.layers.select_layer(t.layer);
    f.doc.locked = true;
    CHECK(c.apply(id, f.doc) == Verdict::Invalid);
    f.doc.locked = false;
    pen.append({6, 5, 19000, true});
    f.doc.drawing = pen.active();
    const auto busy = f.snapshot();
    CHECK(c.apply(id, f.doc) == Verdict::Busy && f.snapshot() == busy);
    pen.finish();
    f.doc.drawing = pen.active();
    ++f.doc.revision;
    const auto changed = f.snapshot();
    const auto pair = c.compare(id, f.doc, 6, 5).value();
    CHECK(pair.verdict == Verdict::Stale && pair.original != pair.proposed);
    CHECK(c.apply(id, f.doc) == Verdict::Stale && c.reject(id));
    CHECK(f.snapshot() == changed);

    const auto late = f.start();
    const auto base = f.doc.target();
    ++f.doc.revision;
    CHECK(c.receive(late, base, edit) && c.preview(late, f.doc));
    CHECK(c.status(f.doc) == Verdict::Stale && c.apply(late, f.doc) == Verdict::Stale);
    CHECK(c.cancel(late) && f.doc.undo_depth() == 0);
}

void review_apply_undo(Kind kind, const Result& result) {
    Fixture f;
    auto& c = f.jobs;
    const auto source = f.layers.selected_id();
    f.layers.selected_canvas().dab({6, 5, 25000, true}, 1);
    const auto top = f.layers.create_layer();
    f.layers.selected_canvas().dab({8, 5, 45000, true}, 3);
    f.layers.set_opacity(top, 17000);
    f.layers.select_layer(source);
    auto before = f.snapshot();
    const auto id = f.start(kind);
    CHECK(c.receive(id, f.doc.target(), result) && c.preview(id, f.doc));
    CHECK(!c.preview(id + 1, f.doc) && c.apply(id + 1, f.doc) == Verdict::Invalid);
    std::vector<std::uint16_t> expected;
    for (int y = 0; y < f.layers.height(); ++y) {
        for (int x = 0; x < f.layers.width(); ++x) {
            const auto pair = c.compare(id, f.doc, x, y).value();
            CHECK(pair.verdict == Verdict::Ready && pair.original == f.layers.sample_gray(x, y));
            if (x == 6 && y == 5) CHECK(pair.proposed < pair.original);
            if (x < 2 || x >= 15 || y < 1 || y >= 12) CHECK(pair.proposed == pair.original);
            expected.push_back(pair.proposed);
            CHECK(c.compare(id, f.doc, x, y).value().original == pair.original);
        }
    }
    f.doc.drawing = true;
    CHECK(c.apply(id, f.doc) == Verdict::Busy && !c.compare(id, f.doc, 6, 5));
    f.doc.drawing = false;
    CHECK(c.phase() == Phase::Preview && f.snapshot() == before);
    CHECK(c.apply(id, f.doc) == Verdict::Ready && c.phase() == Phase::Applied);
    CHECK(f.doc.undo_depth() == 1 && f.doc.revision == 1 && f.layers.layer_count() == 4);
    const auto added = f.layers.selected_id();
    CHECK(added == f.layers.layer_at(3).id && added != source);
    const auto record = f.doc.adoption(added).value();
    CHECK(record.request == id && record.kind == kind && record.source == before.target);
    CHECK(!f.doc.adoption(source) && record.annotation.has_value() == (kind == Kind::Annotation));
    if (record.annotation) CHECK(record.annotation->note == note.note && record.annotation->x == note.x);
    CHECK(f.layers.canvas(source).alpha(6, 5) == 25000);
    std::size_t i = 0;
    for (int y = 0; y < f.layers.height(); ++y)
        for (int x = 0; x < f.layers.width(); ++x)
            CHECK(f.layers.sample_gray(x, y) == expected.at(i++));
    const auto applied = f.snapshot();
    CHECK(c.apply(id, f.doc) == Verdict::Invalid && !c.reject(id) && !c.cancel(id));
    CHECK(!c.receive(id, before.target, result) && !c.result(id) && f.snapshot() == applied);
    const auto discard = f.start();
    CHECK(c.receive(discard, f.doc.target(), edit) && c.reject(discard) && f.snapshot() == applied);
    f.doc.drawing = true;
    CHECK(f.doc.undo() == Verdict::Busy && f.snapshot() == applied);
    f.doc.drawing = false;
    f.doc.locked = true;
    CHECK(f.doc.undo() == Verdict::Invalid && f.snapshot() == applied);
    f.doc.locked = false;
    CHECK(f.doc.undo() == Verdict::Ready && f.doc.undo() == Verdict::Invalid);
    before.target.revision += 2;
    CHECK(f.snapshot() == before && !f.doc.adoption(added) && c.apply(id, f.doc) == Verdict::Invalid);
}

void history_and_limits() {
    Fixture f;
    auto apply = [&] {
        const auto id = f.start();
        CHECK(f.jobs.receive(id, f.doc.target(), edit) && f.jobs.preview(id, f.doc));
        return f.jobs.apply(id, f.doc);
    };
    for (int i = 0; i < 3; ++i) CHECK(apply() == Verdict::Ready);
    CHECK(f.doc.undo_depth() == 3);
    for (int i = 0; i < 3; ++i) CHECK(f.doc.undo() == Verdict::Ready);
    CHECK(f.layers.layer_count() == 2 && f.doc.revision == 6);
    CHECK(apply() == Verdict::Ready);
    f.layers.selected_canvas().dab({0, 0, 12000, true}, 1);
    ++f.doc.revision;
    CHECK(apply() == Verdict::Ready && f.doc.undo() == Verdict::Ready);
    CHECK(f.doc.undo() == Verdict::Stale && f.layers.selected_canvas().alpha(0, 0) == 12000);
    f.doc.revision = std::numeric_limits<std::uint64_t>::max() - 1;
    const auto last = f.snapshot();
    CHECK(apply() == Verdict::Invalid && f.snapshot() == last);

    LayerModel large(32768, 32768);
    Document doc(large, 5);
    Controller c;
    Scope scope{doc.target(), Kind::Edit, "offline", "test", Bounds{0, 0, 32768, 32768}};
    CHECK(!c.prepare(doc, scope));
    scope.region = Bounds{0, 0, 1024, 1024};
    const auto id = c.prepare(doc, scope);
    CHECK(id && c.dispatch(id, Consent::Granted, doc) == Verdict::Ready);
    CHECK(!c.receive(id, doc.target(), Edit{{{0, 0, 512, 1}}}));
    CHECK(c.receive(id, doc.target(), Edit{{{0, 0, 1, 1}}}) && c.preview(id, doc));
    CHECK(c.compare(id, doc, 0, 0).value().proposed == 65534);
    CHECK(c.apply(id, doc) == Verdict::Ready && large.selected_canvas().tile_count() == 1);
    CHECK(doc.undo() == Verdict::Ready && large.selected_canvas().tile_count() == 0);

    Fixture many;
    for (int i = 0; i < 257; ++i) {
        const auto job = many.start();
        CHECK(many.jobs.receive(job, many.doc.target(), edit) && many.jobs.preview(job, many.doc));
        CHECK(many.jobs.apply(job, many.doc) == Verdict::Ready);
    }
    CHECK(many.doc.undo_depth() == 256 && many.layers.layer_count() == 259);
    CHECK(!many.doc.adoption(many.layers.layer_at(2).id));
    for (int i = 0; i < 256; ++i) CHECK(many.doc.undo() == Verdict::Ready);
    CHECK(many.doc.undo() == Verdict::Invalid && many.layers.layer_count() == 3);
}

using input::Action;
using input::Source;
using desktop::Control;
constexpr int width = 133, height = 17, row = 8;
constexpr Bounds page{0, 0, width, height};

input::PointerInput pen(const Session& s, Action action, int x,
                        std::optional<unsigned> pressure = 512) {
    const auto canvas = s.workspace().layout().canvas();
    return {Source::Pen, 0, action, canvas.x + x, canvas.y + row, true, true, pressure};
}

core::Result send(Session& s, Action action, int x, std::optional<unsigned> pressure = 512) {
    const auto result = s.pointer(pen(s, action, x, pressure));
    CHECK(result && result->verdict == Verdict::Ready);
    CHECK(s.document().target() == s.workspace().target());
    CHECK(s.document().drawing() == s.workspace().drawing());
    return *result;
}

const Canvas& ink(const Session& s) {
    return s.document().layers().canvas(s.document().target().layer);
}

void contact_and_practice() {
    Session s(10, width, height);
    const auto initial = s.document().target();
    auto p = pen(s, Action::Down, 5, 1024);
    p.contact = false;
    CHECK(!s.pointer(p));
    p.contact = true;
    p.source = Source::PromotedMouse;
    CHECK(!s.pointer(p));
    CHECK(!s.pointer(pen(s, Action::Update, 5)));
    CHECK(!s.pointer(pen(s, Action::Down, -1)));
    CHECK(!s.pointer(pen(s, Action::Down, width)));
    CHECK(s.key(desktop::Key::Eraser) == desktop::Action::Handled);
    CHECK(!s.pointer(pen(s, Action::Down, 5)));
    CHECK(s.key(desktop::Key::Brush) == desktop::Action::Handled);
    CHECK(!s.workspace().drawing() && ink(s).tile_count() == 0);

    for (bool known : {false, true}) {
        p = pen(s, Action::Down, 5, std::nullopt);
        p.pressure_expected = known;
        CHECK(s.pointer(p).value().damage.empty() && s.document().drawing());
        CHECK(send(s, Action::Update, 22, 0).damage.empty());
        CHECK(!send(s, Action::Up, 22).committed && !s.document().drawing());
    }
    Session practice(11, width, height, {.pressure = {.fixed = true}});
    CHECK(send(practice, Action::Down, 5, 0).damage.empty());
    CHECK(!send(practice, Action::Update, 10, 1).damage.empty());
    CHECK(send(practice, Action::Up, 10).committed);
    CHECK(!send(practice, Action::Down, 20, std::nullopt).damage.empty());
    CHECK(ink(practice).alpha(5, row) == 0 && ink(practice).alpha(20, row) == 65535);
    CHECK(send(practice, Action::Up, 20).committed && practice.document().undo_depth() == 2);
    CHECK(ink(s).tile_count() == 0 && s.document().target() == initial && !s.document().undo_depth());

    p = pen(s, Action::Down, 4, std::nullopt);
    p.source = Source::Mouse;
    p.in_range = false;
    CHECK(s.pointer(p) && ink(s).alpha(4, row) == 65535);
    p.action = Action::Up;
    CHECK(s.pointer(p).value().committed);
    CHECK(s.undo().committed && !ink(s).tile_count());

    Session calibrated(15, width, height, {.pressure = {{100, 400, 800}}});
    CHECK(!send(calibrated, Action::Down, 9, 400).damage.empty());
    CHECK(ink(calibrated).alpha(9, row) == 32768 && calibrated.capture_lost());
    Session bad_brush(16, width, height, {.brush = {0, 0}});
    CHECK(bad_brush.pointer(pen(bad_brush, Action::Down, 5)).value().verdict == Verdict::Invalid);
    CHECK(!bad_brush.document().drawing() && !bad_brush.workspace().drawing());
    CHECK(!bad_brush.pointer(pen(bad_brush, Action::Update, 6)));
}

// Reuse one padded output. Repainting only the reported damage must suffice
// even after the last segment has crossed onto a previously empty tile.
void gaps_and_restoration() {
    Session s(12, width, height, {.brush = {2, 1}});
    constexpr int stride = width + 2;
    std::vector<std::uint16_t> pixels(stride * height, 123);
    const rendering::Gray16View view{page, pixels, stride};
    auto repaint = [&](Bounds damage) {
        (void)s.render(view, damage, page);
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < stride; ++x) {
                const auto expected = x < width ? s.document().layers().sample_gray(x, y) : 123;
                CHECK(pixels.at(std::size_t(y * stride + x)) == expected);
            }
        }
    };
    repaint(page);
    auto point = [&](Action action, int x, std::optional<unsigned> pressure = 512) {
        auto result = send(s, action, x, pressure);
        repaint(result.damage);
        return result.committed;
    };
    CHECK(!point(Action::Down, 10, 256) && point(Action::Up, 10));
    const auto before = pixels;
    const auto target = s.document().target();
    CHECK(ink(s).tile_count() == 1 && ink(s).alpha(10, row) == 16384);
    CHECK(!point(Action::Down, 20) && !point(Action::Update, 30) && !point(Action::Update, 40));
    CHECK(ink(s).alpha(30, row) == 32768 && !point(Action::Cancel, 40) && pixels == before);
    for (int end = 0; end < 3; ++end) {
        CHECK(!point(Action::Down, 4, 0) && s.workspace().owner() == 0);
        CHECK(s.undo().verdict == Verdict::Busy && pixels == before);
        CHECK(!point(Action::Update, 10));
        for (auto source : {Source::Pen, Source::Mouse, Source::PromotedMouse}) {
            for (auto a : {Action::Down, Action::Update, Action::Up, Action::Cancel}) {
                auto foreign = pen(s, a, 80, 0);
                foreign.source = source;
                foreign.pointer = source == Source::Pen ? 9 : 0;
                CHECK(!s.pointer(foreign));
            }
        }
        CHECK(!s.pointer(pen(s, Action::Down, 20, 0)));
        CHECK(!point(Action::Update, 20) && ink(s).alpha(15, row) == 32768);
        CHECK(!point(Action::Update, 30, 0) && !point(Action::Update, 40));
        CHECK(!point(Action::Update, 50, std::nullopt) && !point(Action::Update, 60));
        CHECK(!point(Action::Update, -1) && !point(Action::Update, 10));
        CHECK(!point(Action::Update, width) && !point(Action::Update, width - 1));
        for (int x : {4, 30, 50, 90}) CHECK(ink(s).alpha(x, row) == 0);
        for (int x : {40, 60, width - 1}) CHECK(ink(s).alpha(x, row) == 32768);
        CHECK(ink(s).alpha(10, row) == 53248 && ink(s).tile_count() == 2);
        CHECK(s.document().target() == target && s.document().undo_depth() == 1);
        if (end == 0) {
            CHECK(!point(Action::Cancel, 20));
        } else if (end == 1) {
            repaint(s.capture_lost().value().damage);
            CHECK(!s.capture_lost());
        } else {
            CHECK(point(Action::Up, 20) && s.document().undo_depth() == 2);
            CHECK(s.document().target().revision == target.revision + 1);
            CHECK(s.activate(Control::Undo) == desktop::Action::Undo);
            const auto undone = s.undo();
            CHECK(undone.committed && s.document().target().revision == target.revision + 2);
            repaint(undone.damage);
            CHECK(s.activate(Control::Redo) == desktop::Action::Redo);
            const auto redone = s.redo();
            CHECK(redone.committed && s.document().undo_depth() == 2);
            repaint(redone.damage);
            CHECK(s.activate(Control::Undo) == desktop::Action::Undo);
            const auto restored = s.undo();
            CHECK(restored.committed);
            repaint(restored.damage);
        }
        if (end != 2) CHECK(s.document().target() == target);
        CHECK(!s.document().drawing() && !s.workspace().drawing());
        CHECK(!s.pointer(pen(s, Action::Update, 40)) && s.workspace().target() == s.document().target());
        CHECK(pixels == before && ink(s).tile_count() == 1 && s.document().undo_depth() == 1);
    }
    repaint(s.undo().damage);
    CHECK(ink(s).tile_count() == 0);
}

Scope review(const Session& s, Kind kind = Kind::Edit) {
    return {s.document().target(), kind, "offline", "test", Bounds{2, 1, 15, 12}};
}

std::vector<std::uint16_t> frame(const Session& s, RequestId overlay = 0) {
    std::vector<std::uint16_t> pixels(width * height);
    const auto painted = s.render({page, pixels, width}, page, page, overlay);
    CHECK(painted.left == 0 && painted.top == 0 && painted.right == width && painted.bottom == height);
    return pixels;
}

void arrival_during_ink() {
    std::uint64_t next = 100;
    for (bool left : {false, true}) for (int scale : {1, 2}) {
        const desktop::Viewport size{1280 * scale, 800 * scale, 96 * scale};
        for (bool panel : {false, true}) {
            const auto replay = [&](Phase phase) {
                Session s(++next, width, height, {.viewport = size, .left_handed = left});
                if (panel) CHECK(s.activate(Control::Assistant) == desktop::Action::Handled);
                const auto layout = s.workspace().layout();
                const auto initial = s.document().target();
                const auto id = phase == Phase::Idle ? 0 : s.prepare(review(s));
                if (phase == Phase::Pending || phase == Phase::Received)
                    CHECK(s.dispatch(id, Consent::Granted));
                CHECK(send(s, Action::Down, 5, 0).damage.empty());
                CHECK(!id || s.status() == Verdict::Busy);
                const desktop::Viewport resized{1040, 740, 120};
                s.resize(resized);
                CHECK(s.key(desktop::Key::Panels) == desktop::Action::Ignored);
                CHECK(!send(s, Action::Update, 15).damage.empty());
                CHECK(send(s, Action::Update, 30, 0).damage.empty());
                if (phase == Phase::Received) {
                    const auto original = frame(s);
                    CHECK(s.receive(id, initial, edit) && !s.preview(id) && !s.handoff(id));
                    CHECK(s.status() == Verdict::Busy && frame(s) == original);
                }
                const auto& ui = s.workspace();
                CHECK(ui.unread() == (phase == Phase::Received) && ui.layout() == layout);
                CHECK(ui.focus() == Control::Canvas && ui.owner() == 0 && ui.target() == initial);
                CHECK(s.document().undo_depth() == 0 && s.proposals().phase() == phase);
                CHECK(!send(s, Action::Update, 60, 256).damage.empty());
                CHECK(!send(s, Action::Update, 110, 1024).damage.empty());
                CHECK(send(s, Action::Up, 110).committed && ui.layout().viewport == resized);
                CHECK(!ui.owner() && ui.target().layer == initial.layer && s.document().undo_depth() == 1);
                CHECK(ink(s).alpha(15, row) == 32768 && ink(s).alpha(30, row) == 0);
                CHECK(ink(s).alpha(60, row) == 16384 && ink(s).alpha(110, row) == 65535);
                if (id) CHECK(s.status() == Verdict::Stale && !s.dispatch(id, Consent::Granted));
                if (phase == Phase::Received) {
                    CHECK(s.preview(id) && !s.handoff(id) && s.reject(id));
                }
                return frame(s);
            };
            const auto control = replay(Phase::Idle);
            for (auto phase : {Phase::Prepared, Phase::Pending, Phase::Received})
                CHECK(replay(phase) == control);
        }
    }
}

void detached_handoff() {
    Session s(13, width, height);
    CHECK(!send(s, Action::Down, 7, 256).committed && send(s, Action::Up, 7).committed);
    const auto original = frame(s);
    const auto target = s.document().target();
    const auto id = s.prepare(review(s));
    CHECK(id && s.proposals().scope(id) && s.proposals().scope(id)->target == target);
    CHECK(!s.dispatch(id, Consent::None) && !s.dispatch(id + 1, Consent::Granted));
    CHECK(send(s, Action::Down, 0, 0).damage.empty() && !s.dispatch(id, Consent::Granted));
    CHECK(!send(s, Action::Up, 0).committed);
    auto job = s.dispatch(id, Consent::Granted).value();
    CHECK(job.id == id && job.scope.target == target && job.alpha.size() == 13 * 11);
    std::size_t i = 0;
    for (int y = 1; y < 12; ++y)
        for (int x = 2; x < 15; ++x) CHECK(job.alpha.at(i++) == ink(s).alpha(x, y));
    job.scope.region = page;
    job.alpha.clear();
    CHECK(!s.dispatch(id, Consent::Granted) && !s.receive(id + 1, target, edit));
    CHECK(!s.receive(id, {target.document, target.revision, 55}, edit));
    CHECK(!s.receive(id, target, Edit{{{20, row, 1, 65535}}}) && !s.workspace().unread());
    CHECK(s.receive(id, target, edit) && !s.handoff(id) && frame(s, id) == original);
    CHECK(s.activate(Control::Assistant) == desktop::Action::Handled);
    CHECK(s.activate(Control::Results) == desktop::Action::ReviewResults);
    CHECK(!s.receive(id, target, edit) && !s.workspace().unread());
    CHECK(s.preview(id) && frame(s, id + 1) == original);
    const auto proposed = frame(s, id);
    CHECK(proposed != original && frame(s) == original);
    std::vector<std::uint16_t> clipped(width * height, 1);
    const auto rect = s.render({page, clipped, width}, page, {6, 5, 7, 6}, id);
    CHECK(rect.left == 6 && rect.right == 7 && rect.top == 5 && rect.bottom == 6);
    for (std::size_t j = 0; j < clipped.size(); ++j)
        CHECK(clipped[j] == (j == 5 * width + 6 ? proposed[j] : 1));

    CHECK(send(s, Action::Down, 5, 0).damage.empty());
    CHECK(!s.handoff(id) && s.status() == Verdict::Busy && frame(s, id) == original);
    CHECK(!send(s, Action::Update, 10).damage.empty() && !s.handoff(id));
    CHECK(send(s, Action::Update, 30, 0).damage.empty() && s.status() == Verdict::Busy);
    CHECK(!s.handoff(id) && !send(s, Action::Update, 50).damage.empty());
    CHECK(ink(s).alpha(30, row) == 0);
    CHECK(!send(s, Action::Cancel, 10).committed && s.status() == Verdict::Ready);
    CHECK(s.proposals().phase() == Phase::Preview && frame(s, id) == proposed);
    auto transfer = s.handoff(id).value();
    CHECK(transfer.id == id && transfer.scope.target == target && transfer.scope.region.value().left == 2);
    CHECK(std::get<Edit>(transfer.result).dabs.size() == edit.dabs.size());
    CHECK(s.proposals().phase() == Phase::HandedOff && !s.handoff(id) && !s.cancel(id));
    CHECK(frame(s, id) == original && s.document().target() == target);
    CHECK(s.document().layers().layer_count() == 2 && s.document().undo_depth() == 1);
    std::vector<std::uint16_t> copy(width * height);
    (void)rendering::render(s.document().layers(), {page, copy, width}, page, page, {transfer.overlay.get()});
    CHECK(copy == proposed);

    const auto pin = s.prepare(review(s, Kind::Annotation));
    CHECK(s.dispatch(pin, Consent::Granted) && s.receive(pin, target, note) && s.preview(pin));
    CHECK(s.activate(Control::Results) == desktop::Action::ReviewResults && !s.workspace().unread());
    CHECK(frame(s, pin) != original && s.reject(pin) && frame(s, pin) == original);
    const auto late = s.prepare(review(s));
    CHECK(s.dispatch(late, Consent::Granted) && s.cancel(late) && !s.receive(late, target, edit));
    CHECK(!s.workspace().unread() && s.proposals().phase() == Phase::Cancelled);
    auto text = review(s, Kind::Advice);
    text.region.reset();
    const auto advice = s.prepare(text);
    CHECK(s.dispatch(advice, Consent::Granted).value().alpha.empty());
    CHECK(s.receive(advice, target, Advice{"test"}) && s.preview(advice) && !s.handoff(advice));
    CHECK(s.proposals().result(advice) && s.cancel(advice) && frame(s) == original);
    CHECK(s.document().target() == target && s.document().undo_depth() == 1);
    const auto old = s.prepare(review(s));
    CHECK(s.dispatch(old, Consent::Granted) && s.undo().committed);
    CHECK(s.receive(old, target, edit) && s.preview(old) && s.status() == Verdict::Stale);
    CHECK(!s.handoff(old) && s.reject(old) && ink(s).tile_count() == 0);
}

void layer_scope() {
    Session s(14, width, height);
    CHECK(!send(s, Action::Down, 6).committed && send(s, Action::Up, 6).committed);
    const auto lower = s.workspace().target();
    CHECK(s.activate(Control::Layers) == desktop::Action::ChooseLayer);
    CHECK(s.create_layer(lower) == Verdict::Ready);
    const auto upper = s.workspace().target();
    CHECK(upper == s.document().target() && upper.layer != lower.layer);
    CHECK(s.select_layer(lower, lower.layer) == Verdict::Stale);
    const auto id = s.prepare(review(s));
    const auto job = s.dispatch(id, Consent::Granted).value();
    CHECK(s.document().layers().sample_gray(6, row) < 65535);
    for (auto alpha : job.alpha) CHECK(alpha == 0);
    CHECK(s.receive(id, upper, edit) && s.preview(id));
    CHECK(send(s, Action::Down, 6, 0).damage.empty());
    CHECK(s.select_layer(upper, lower.layer) == Verdict::Busy && s.create_layer(upper) == Verdict::Busy);
    CHECK(!send(s, Action::Update, 6).damage.empty());
    auto lost = pen(s, Action::Update, 20);
    lost.in_range = false;
    CHECK(!s.pointer(lost).value().damage.empty() && ink(s).tile_count() == 0);
    CHECK(s.select_layer(upper, lower.layer) == Verdict::Ready);
    CHECK(s.status() == Verdict::Stale && !s.handoff(id) && frame(s, id) == frame(s));
    CHECK(s.select_layer(s.workspace().target(), upper.layer) == Verdict::Ready);
    CHECK(s.status() == Verdict::Stale && !s.handoff(id) && s.reject(id));
    CHECK(s.undo().committed && s.workspace().target().layer == upper.layer);
    CHECK(s.document().layers().canvas(lower.layer).tile_count() == 0);
}

// The mock owns only the detached payload. The test chooses a later event
// at which to deliver the answer (and may replay it after cancellation).
struct Mock {
    Request request;
    Result answer;
    bool deliver(Session& session) const {
        return session.receive(request.id, request.scope.target, answer);
    }
};

using Command = desktop::Action;
using Key = desktop::Key;
using Display = desktop::Phase;

Mock submit(Session& s, Kind kind) {
    auto scope = review(s, kind);
    if (kind == Kind::Advice) scope.region.reset();
    const auto id = s.prepare(scope);
    scope.destination.clear();
    CHECK(id && !s.present(id + 1) && s.present(id) && !s.present(id));
    const auto& ui = s.workspace();
    const auto& shown = ui.scope().value();
    CHECK(shown.request == id && shown.target == scope.target && shown.destination == u8"offline");
    CHECK(shown.model == u8"test" && ui.phase() == Display::Draft);
    CHECK(!s.dispatch(id, Consent::Granted) && s.activate(Control::Send) == Command::Ignored);
    CHECK(s.activate(Control::Scope) == Command::Handled && ui.phase() == Display::Confirmed);
    CHECK(s.activate(Control::Send) == Command::Send && ui.phase() == Display::Running);
    CHECK(!s.dispatch(id, Consent::None) && !s.dispatch(id + 1, Consent::Granted));
    auto request = s.dispatch(id, Consent::Granted).value();
    CHECK(!s.dispatch(id, Consent::Granted) && s.activate(Control::Send) == Command::Ignored);
    if (kind == Kind::Advice) {
        CHECK(!shown.region && request.alpha.empty() && shown.purpose == desktop::Purpose::Consult);
        return {std::move(request), Advice{"test"}};
    }
    CHECK(shown.region == desktop::Rect{2, 1, 13, 11} && request.alpha.size() == 13 * 11);
    std::size_t i = 0;
    for (int y = 1; y < 12; ++y)
        for (int x = 2; x < 15; ++x) CHECK(request.alpha.at(i++) == ink(s).alpha(x, y));
    if (kind == Kind::Annotation) {
        CHECK(shown.purpose == desktop::Purpose::Annotate);
        return {std::move(request), note};
    }
    CHECK(shown.purpose == desktop::Purpose::Edit);
    return {std::move(request), edit};
}

void check_damage(const Session& s, std::vector<std::uint16_t> previous,
                  core::Result change, const std::vector<std::uint16_t>& expected) {
    CHECK(change.verdict == Verdict::Ready && change.committed && !change.damage.empty());
    CHECK(!s.render({page, previous, width}, change.damage, page).empty());
    CHECK(previous == expected && frame(s) == expected);
    CHECK(s.workspace().target() == s.document().target());
}

void integrated_adoption(Kind kind) {
    Session s(20, width, height);
    const auto& doc = s.document();
    const auto& ui = s.workspace();
    const auto& layers = doc.layers();
    CHECK(s.activate(Control::Assistant) == Command::Handled);
    const auto blank = frame(s);
    CHECK(!send(s, Action::Down, 5, 256).damage.empty());
    CHECK(!send(s, Action::Update, 12, 256).damage.empty() && send(s, Action::Up, 12).committed);
    const auto source = doc.target();
    const auto original = frame(s);
    CHECK(original != blank && doc.undo_depth() == 1);
    auto mock = submit(s, kind);
    const auto id = mock.request.id;
    CHECK(!s.receive(id, source, Edit{{{2, 1, 1, 1}}}) && !ui.unread());
    CHECK(!send(s, Action::Down, 40).damage.empty());
    const auto live = frame(s);
    CHECK(mock.deliver(s) && !mock.deliver(s) && ui.unread());
    mock.answer = Advice{"changed after delivery"};
    CHECK(frame(s) == live && ui.owner() == 0 && s.accept(id).verdict == Verdict::Busy);
    CHECK(!send(s, Action::Update, 75).damage.empty() && !send(s, Action::Cancel, 75).committed);
    CHECK(ui.phase() == Display::Ready && frame(s) == original && ui.focus() == Control::Canvas);
    CHECK(!s.accept(id).committed && s.activate(Control::Accept) == Command::Ignored);
    CHECK(s.key(Key::Compare) == Command::Compare && ui.comparing() && !ui.unread());
    const auto compared = frame(s);
    CHECK(compared != original && frame(s, id + 1) == original);
    auto screen = original;
    const auto repaint = [&](Bounds bounds, const auto& expected) {
        CHECK(!s.render({page, screen, width}, bounds, page).empty());
        CHECK(screen == expected && s.take_preview_damage().empty());
    };
    repaint(s.take_preview_damage(), compared);
    CHECK(!s.handoff(id) && !s.accept(id).committed && !s.accept(id + 1).committed);
    CHECK(s.activate(Control::Compare) == Command::Compare && frame(s, id) == original);
    repaint(s.take_preview_damage(), original);
    CHECK(s.activate(Control::Accept) == Command::Ignored && !s.preview(id));
    CHECK(s.activate(Control::Compare) == Command::Compare && frame(s) == compared);
    repaint(s.take_preview_damage(), compared);

    // Contact dismisses comparison. Also interrupt an unconsumed Accept.
    for (bool interrupted : {false, true}) {
        if (interrupted) CHECK(s.activate(Control::Accept) == Command::Accept);
        repaint(send(s, Action::Down, 6, 0).damage, original);
        CHECK(s.accept(id).verdict == Verdict::Busy && !ui.comparing() && frame(s) == original);
        CHECK(!send(s, Action::Update, 42).damage.empty() && s.capture_lost());
        CHECK(ui.phase() == Display::Ready && frame(s) == original && !s.accept(id).committed);
        CHECK(s.activate(Control::Accept) == Command::Ignored && doc.target() == source);
        CHECK(s.key(Key::Compare) == Command::Compare && frame(s) == compared);
        repaint(s.take_preview_damage(), compared);
        CHECK(layers.layer_count() == 2 && doc.undo_depth() == 1 && doc.target() == source);
    }

    CHECK(s.activate(Control::Accept) == Command::Accept && ui.phase() == Display::Applying);
    const auto accepted = s.accept(id);
    check_damage(s, original, accepted, compared);
    CHECK(ui.phase() == Display::Applied && !ui.comparing() && s.proposals().phase() == Phase::Applied);
    CHECK(layers.layer_count() == 3 && doc.undo_depth() == 2 && !doc.redo_depth());
    const auto added = layers.layer_at(2).id;
    CHECK(doc.undo_layer() == added && added != source.layer);
    CHECK(doc.target() == Target{source.document, source.revision + 1, source.layer});
    Canvas reference(width, height);
    if (kind == Kind::Annotation) reference.dab({note.x, note.y, 65535, true}, 1);
    else for (auto d : edit.dabs) reference.dab({d.x, d.y, d.alpha, true}, d.radius);
    for (int y = 0; y < height; ++y) for (int x = 0; x < width; ++x) {
        const auto i = std::size_t(y * width + x);
        CHECK(ink(s).alpha(x, y) == 65535u - original.at(i));
        CHECK(layers.canvas(added).alpha(x, y) == reference.alpha(x, y));
        CHECK(layers.sample_gray(x, y) == compared.at(i));
    }
    CHECK(!s.accept(id).committed && !s.cancel(id) && !s.reject(id) && !mock.deliver(s));
    CHECK(s.key(Key::Undo) == Command::Undo);
    check_damage(s, compared, s.undo(), original);
    CHECK(layers.layer_count() == 2 && doc.undo_depth() == 1 && doc.redo_depth() == 1);
    CHECK(doc.target() == Target{source.document, source.revision + 2, source.layer});
    CHECK(!s.accept(id).committed && s.activate(Control::Undo) == Command::Undo);
    check_damage(s, original, s.undo(), blank);
    CHECK(s.key(Key::Undo) == Command::Ignored && s.key(Key::Redo) == Command::Redo);
    check_damage(s, blank, s.redo(), original);
    check_damage(s, original, s.redo(), compared);
    const auto fresh = layers.layer_at(2).id;
    CHECK(fresh != added && doc.undo_layer() == fresh && doc.target().layer == source.layer);
    CHECK(s.select_layer(doc.target(), fresh) == Verdict::Ready);
    CHECK(!send(s, Action::Down, 66).damage.empty() && send(s, Action::Up, 66).committed);
    const auto marked = frame(s);
    CHECK(doc.undo_depth() == 3 && marked != compared);
    check_damage(s, marked, s.undo(), compared);
    CHECK(layers.layer_count() == 3 && doc.target().layer == fresh);
    check_damage(s, compared, s.undo(), original);
    CHECK(layers.layer_count() == 2 && doc.target().layer == source.layer);
}

void delivery_during_contact() {
    std::uint64_t sequence = 200;
    for (const auto kind : {Kind::Annotation, Kind::Edit})
    for (const bool foreign : {false, true})
    for (const bool cancel : {false, true})
    for (int arrival = 0; arrival < 3; ++arrival) {
        Session s(++sequence, width, height);
        const auto& doc = s.document();
        const auto& ui = s.workspace();
        CHECK(s.activate(Control::Assistant) == Command::Handled);
        CHECK(!send(s, Action::Down, 6, 256).damage.empty() && send(s, Action::Up, 6).committed);
        const auto original = frame(s);
        const auto target = doc.target();
        const auto mock = submit(s, kind);
        const auto id = mock.request.id;
        const auto checkpoint = [&](int point) {
            const auto live = frame(s);
            if (point == arrival) CHECK(mock.deliver(s));
            CHECK(ui.unread() == (point >= arrival) && frame(s) == live);
            CHECK(ui.focus() == Control::Canvas && ui.owner() == 0 && doc.target() == target);
            CHECK(s.status() == Verdict::Busy && s.accept(id).verdict == Verdict::Busy);
            CHECK(s.activate(Control::Accept) == Command::Ignored && !s.preview(id));
            CHECK(s.key(Key::Compare) == Command::Ignored && s.undo().verdict == Verdict::Busy);
            CHECK(doc.layers().layer_count() == 2 && doc.undo_depth() == 1 && !doc.redo_depth());
        };
        CHECK(send(s, Action::Down, 6, 0).damage.empty());
        checkpoint(0);
        CHECK(!send(s, Action::Update, 6).damage.empty());
        checkpoint(1);
        auto gap = pen(s, Action::Update, 26, 0);
        if (foreign) gap.pointer = 9;
        CHECK(s.pointer(gap).has_value() == !foreign);
        checkpoint(2);
        CHECK(!send(s, Action::Update, 46).damage.empty());
        CHECK(ink(s).alpha(6, row) > 16384 && ink(s).alpha(46, row) == 32768);
        CHECK(ink(s).alpha(26, row) == (foreign ? 32768 : 0));
        CHECK(send(s, cancel ? Action::Cancel : Action::Up, 46).committed == !cancel);
        CHECK(!ui.owner() && !ui.comparing() && doc.layers().layer_count() == 2);
        CHECK(doc.target().revision == target.revision + (cancel ? 0u : 1u));
        CHECK(doc.undo_depth() == (cancel ? 1u : 2u) && (frame(s) == original) == cancel);
        CHECK(s.status() == (cancel ? Verdict::Ready : Verdict::Stale));
        CHECK(!s.accept(id).committed && s.key(Key::Compare) == Command::Compare);
        auto screen = frame(s);
        CHECK(!s.take_preview_damage().empty());
        if (cancel) {
            CHECK(ui.item(Control::Accept)->enabled() && s.cancel(id));
            CHECK(!s.render({page, screen, width}, s.take_preview_damage(), page).empty());
            CHECK(screen == original);
        } else {
            CHECK(!ui.item(Control::Accept)->enabled() && s.accept(id).verdict == Verdict::Stale);
            check_damage(s, screen, s.undo(), original);
            CHECK(s.status() == Verdict::Stale);
            CHECK(s.accept(id).verdict == Verdict::Stale && s.key(Key::Reject) == Command::Reject);
        }
        CHECK(!mock.deliver(s) && !ui.unread() && frame(s) == original);
        CHECK(doc.undo_depth() == 1 && doc.layers().layer_count() == 2);
    }
}

void cancellation_and_consent() {
    Session s(30, width, height);
    const auto& doc = s.document();
    const auto& ui = s.workspace();
    CHECK(s.activate(Control::Assistant) == Command::Handled);
    CHECK(!send(s, Action::Down, 7).damage.empty() && send(s, Action::Up, 7).committed);
    const auto original = frame(s);
    CHECK(!send(s, Action::Down, 90).damage.empty() && send(s, Action::Up, 90).committed);
    CHECK(s.undo().committed && doc.redo_depth() == 1);
    const auto source = doc.target();
    const auto draft = s.prepare(review(s));
    CHECK(s.present(draft) && s.activate(Control::Scope) == Command::Handled);
    CHECK(s.activate(Control::Cancel) == Command::Handled && !s.dispatch(draft, Consent::Granted));
    CHECK(s.proposals().phase() == Phase::Cancelled && ui.phase() == Display::Cancelled);
    const auto late = submit(s, Kind::Edit);
    CHECK(s.activate(Control::Cancel) == Command::Cancel && !late.deliver(s));
    const auto pin = submit(s, Kind::Annotation);
    CHECK(!late.deliver(s) && !s.cancel(late.request.id) && !ui.unread());
    CHECK(!s.receive(pin.request.id, {source.document + 1, source.revision, source.layer}, note));
    CHECK(pin.deliver(s) && s.reject(pin.request.id) && !pin.deliver(s));
    CHECK(ui.phase() == Display::Rejected && !s.accept(pin.request.id).committed);
    const auto text = submit(s, Kind::Advice);
    CHECK(text.deliver(s) && s.activate(Control::Results) == Command::ReviewResults);
    CHECK(s.proposals().result(text.request.id) && s.key(Key::Compare) == Command::Ignored);
    CHECK(!s.accept(text.request.id).committed && s.cancel(text.request.id));
    CHECK(frame(s) == original && doc.target() == source && doc.layers().layer_count() == 2);
    CHECK(doc.undo_depth() == 1 && doc.redo_depth() == 1 && s.redo().committed);
    CHECK(ink(s).alpha(90, row) == 32768);

    // Deliver a lock change between the user command and the final write.
    const auto delayed = submit(s, Kind::Edit);
    const auto manual = frame(s);
    CHECK(delayed.deliver(s) && s.key(Key::Compare) == Command::Compare);
    auto displayed = frame(s);
    CHECK(displayed != manual && !s.take_preview_damage().empty());
    CHECK(s.activate(Control::Accept) == Command::Accept);
    CHECK(s.set_locked(doc.target(), true) == Verdict::Ready);
    const auto refused = s.accept(delayed.request.id);
    CHECK(refused.verdict == Verdict::Stale && !refused.committed);
    CHECK(!s.render({page, displayed, width}, refused.damage, page).empty() && displayed == manual);
    CHECK(ui.phase() == Display::Ready && !ui.comparing() && frame(s) == manual);
    CHECK(!ui.item(Control::Undo)->enabled() && !s.pointer(pen(s, Action::Down, 6)));
    CHECK(s.reject(delayed.request.id) && !s.prepare(review(s)));
    CHECK(s.set_locked(doc.target(), false) == Verdict::Ready && ui.item(Control::Undo)->enabled());
    CHECK(doc.undo_depth() == 2 && doc.layers().layer_count() == 2 && frame(s) == manual);
}

void direct_adoption() {
    Session s(31, width, height);
    const auto& doc = s.document();
    const auto start = [&] {
        const auto id = s.prepare(review(s));
        CHECK(s.dispatch(id, Consent::Granted) && s.receive(id, doc.target(), edit));
        CHECK(!s.accept(id).committed && s.preview(id));
        return id;
    };
    const auto id = start();
    const auto first = doc.target();
    CHECK(s.create_layer(first) == Verdict::Ready && s.accept(id).verdict == Verdict::Stale);
    CHECK(s.select_layer(doc.target(), first.layer) == Verdict::Ready);
    CHECK(!s.accept(id).committed && s.reject(id));
    const auto next = start();
    const auto compared = frame(s, next);
    CHECK(!send(s, Action::Down, 5).damage.empty() && send(s, Action::Update, 8, 0).damage.empty());
    CHECK(s.accept(next).verdict == Verdict::Busy && !send(s, Action::Cancel, 8).committed);
    CHECK(!s.accept(next).committed && s.preview(next) && !s.accept(id).committed);
    CHECK(s.accept(next).committed && frame(s) == compared && !s.handoff(next));
    CHECK(doc.undo_depth() == 1 && doc.layers().layer_count() == 4 && s.undo().committed);
    CHECK(doc.undo_depth() == 0 && doc.layers().layer_count() == 3);
}
} // namespace

int main() {
    try {
        consent_and_scope();
        advice_is_read_only();
        independent_requests();
        invalid_and_late_results();
        stroke_and_target_changes();
        review_apply_undo(Kind::Annotation, note);
        review_apply_undo(Kind::Edit, edit);
        history_and_limits();
        contact_and_practice();
        gaps_and_restoration();
        arrival_during_ink();
        detached_handoff();
        layer_scope();
        integrated_adoption(Kind::Annotation);
        integrated_adoption(Kind::Edit);
        delivery_during_contact();
        cancellation_and_consent();
        direct_adoption();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    std::cout << "PASS studio stroke, delayed review, layer adoption and shared history\n";
}
