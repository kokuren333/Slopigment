// SPDX-License-Identifier: Apache-2.0
#include "modules/qa/module.hpp"
#include "modules/desktop/module.hpp"
#include "modules/integration/module.hpp"
#include "modules/rendering/module.hpp"
#include <algorithm>
#include <iostream>
#include <optional>
#include <set>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <variant>

#ifdef SLOPIGMENT_QA_ALLOCATIONS
#include <cstdlib>
#include <limits>
#include <new>

// This replacement is confined to an opt-in, single-threaded test binary.
// Count requested bytes only. Header storage and over-aligned new are excluded.
namespace slopigment::studio::qa {
namespace {
AllocationProbe* current{};
struct alignas(std::max_align_t) Header { std::size_t charged; };

void* allocate(std::size_t bytes) {
    if (!bytes) bytes = 1;
    if (current && (++current->calls == current->fail_at ||
                    bytes > current->byte_limit - current->live)) {
        ++current->denied;
        throw std::bad_alloc();
    }
    if (bytes > std::numeric_limits<std::size_t>::max() - sizeof(Header)) throw std::bad_alloc();
    auto* block = static_cast<Header*>(std::malloc(sizeof(Header) + bytes));
    if (!block) throw std::bad_alloc();
    block->charged = current ? bytes : 0;
    if (current) {
        current->live += bytes;
        current->peak = std::max(current->peak, current->live);
    }
    return block + 1;
}

void release(void* pointer) noexcept {
    if (!pointer) return;
    auto* block = static_cast<Header*>(pointer) - 1;
    if (current) current->live -= block->charged;
    std::free(block);
}
} // namespace

void AllocationProbe::measure(const std::function<void()>& operation) {
    require(!current && !calls, "allocation probe reuse");
    struct Reset { ~Reset() { current = nullptr; } } reset;
    current = this;
    operation();
}
} // namespace slopigment::studio::qa

void* operator new(std::size_t n) { return slopigment::studio::qa::allocate(n); }
void* operator new[](std::size_t n) { return slopigment::studio::qa::allocate(n); }
void operator delete(void* p) noexcept { slopigment::studio::qa::release(p); }
void operator delete[](void* p) noexcept { slopigment::studio::qa::release(p); }
void operator delete(void* p, std::size_t) noexcept { slopigment::studio::qa::release(p); }
void operator delete[](void* p, std::size_t) noexcept { slopigment::studio::qa::release(p); }
#endif

namespace slopigment::studio::qa {
namespace {
// The five identical slots preserve pen order. Each interruption is free to
// precede contact, race the other interruptions or follow lift.
std::set<std::string> interleave(std::string events) {
    constexpr std::string_view pen = "DLZRE";
    events.append(pen.size(), '-');
    std::sort(events.begin(), events.end());
    std::set<std::string> orders;
    do {
        auto order = events;
        std::size_t i = 0;
        for (auto& op : order)
            if (op == '-') op = pen[i++];
        require(orders.insert(order).second, "duplicate order");
    } while (std::next_permutation(events.begin(), events.end()));
    require(orders.size() == 336, "incomplete interleaving");
    return orders;
}

void check_order(std::string_view order) {
    std::ostringstream diagnostics;
    if (!replay_order(order, diagnostics)) throw std::runtime_error(diagnostics.str());
}

void permutations(const char* events) {
    // Retry a late reply, acceptance before and after review, then drain
    // the mixed history, including an Undo against an empty history.
    for (const auto& order : interleave(events)) check_order(order + "FAVAUUU");
}

void boundaries() {
    for (const auto* order : {
            "FVDULZARCAAVAUU",   // Interrupted comparison requires another review.
            "DLBNUFREUVAU",     // Foreign zero/cancel cannot break the live path.
            "DLZRZLZTFCFVAUU",  // Revisit a tile and allocate a new one before cancel.
            "DLZRZLZTFKKEVAUU", // Multiple capture losses, then a late lift.
            "DLZRZLZTUEUFVAU",  // Undo restores pixels but does not revive the old job.
            "FVAXFDDLNECUUAU",  // Adopt first, then commit a stroke over the original.
            "XDFLUREFVAUU",     // Cancel the job, not the hand.
            "DFUZEVAUFU",       // Dry contact, then adopt and undo.
            "DLFCDFRECUVAAUU",  // Fresh contact immediately after a cancellation.
            "DEUDFUZACVAU"})    // Old target and active pen at once.
        check_order(order);
}

void diagnostics() {
    constexpr auto trace = "DFULZARCVAAUU";
    std::ostringstream first, second, invalid, failure;
    require(replay_order(trace, first, true), "first trace failed");
    check_order("FVAU");
    require(replay_order(trace, second, true) && first.str() == second.str() &&
            first.str().find("step=3 event=U contact=1 revision=1 undo=1") != std::string::npos,
            "replay output lost its position or depends on previous runs");
    require(!valid_order("") && valid_order(std::string(64, 'U')) &&
            !valid_order(std::string(65, 'U')) && !replay_order("DF?", invalid, true) &&
            invalid.str().starts_with("FAIL invalid order") && invalid.str().find('?') == std::string::npos,
            "invalid trace accepted, executed or echoed");
    const auto wrong = [](const OrderStep& step) {
        if (step.event == 'U') expect(Verdict::Ready, step.gate, "probe");
    };
    require(!replay_order("DFUCE", failure, false, wrong) &&
            failure.str() == "FAIL order=DFUCE step=3 event=U - probe expected Busy, got Ready\n",
            "first divergence did not identify the failing prefix");
}
} // namespace

bool run_order_tests(std::ostream& report) {
    constexpr Case cases[]{
        {"R PEN_CANCEL 336", [] { permutations("CFU"); }},
        {"R CAPTURE_LOST 336", [] { permutations("KFU"); }},
        {"R JOB_CANCEL 336", [] { permutations("XFU"); }},
        {"R REVIEW 336", [] { permutations("FVA"); }},
        {"R BOUNDARIES", boundaries}, {"R DIAGNOSTICS", diagnostics}};
    return run_cases(report, cases);
}
} // namespace slopigment::studio::qa

namespace slopigment::studio::qa {
namespace {
namespace ai = integration;
constexpr Bounds page{0, 0, 33, 17}, region{3, 2, 29, 15};
const ai::Edit first{{{9, 7, 3, 25000}, {11, 7, 2, 31000}}};
const ai::Edit second{{{24, 9, 2, 40000}}};
const ai::Annotation pin{9, 7, "test"};

LayerModel artwork() {
    LayerModel model(page.right, page.bottom);
    const auto paint = model.selected_id();
    model.selected_canvas().dab({9, 7, 28000, true}, 2);
    model.set_opacity(paint, 47000);
    const auto hidden = model.create_layer();
    model.selected_canvas().dab({12, 7, 42000, true}, 3);
    model.set_visible(hidden, false);
    model.select_layer(paint);
    return model;
}

struct Work {
    LayerModel model = artwork();
    ai::Document doc;
    explicit Work(std::uint64_t id = 51) : doc(model, id, 7) {}
    Snapshot read() const { return snapshot(model, doc.target(), doc.undo_depth()); }
};

ai::RequestId request(ai::Controller& c, const Work& w, ai::Kind kind = ai::Kind::Edit) {
    ai::Scope scope{w.doc.target(), kind, "offline", "fixture", region};
    if (kind == ai::Kind::Advice) scope.region.reset();
    const auto id = c.prepare(w.doc, scope);
    require(id && c.phase() == ai::Phase::Prepared, "prepare");
    scope.destination.clear();
    scope.region.reset();
    const auto* saved = c.scope(id);
    require(saved && saved->destination == "offline" && saved->model == "fixture" &&
            saved->target == w.doc.target() && saved->kind == kind, "scope not retained");
    const auto& area = saved->region;
    require(kind == ai::Kind::Advice ? !area :
            area && area->left == region.left && area->top == region.top &&
            area->right == region.right && area->bottom == region.bottom, "wrong scope region");
    expect(c.dispatch(id, ai::Consent::None, w.doc), Verdict::Invalid, "no consent");
    require(c.phase() == ai::Phase::Prepared, "dispatched without consent");
    expect(c.dispatch(id, ai::Consent::Granted, w.doc), Verdict::Ready, "dispatch");
    require(c.dispatch(id, ai::Consent::Granted, w.doc) != Verdict::Ready &&
            c.phase() == ai::Phase::Pending, "duplicate dispatch");
    return id;
}

ai::RequestId show(ai::Controller& c, Work& w, const ai::Result& result, ai::Kind kind) {
    const auto id = request(c, w, kind);
    require(c.receive(id, w.doc.target(), result), "valid response refused");
    expect(c.apply(id, w.doc), Verdict::Invalid, "apply before preview");
    require(c.preview(id, w.doc), "preview refused");
    return id;
}

void stale_dispatch() {
    Work w;
    ai::Controller c, other;
    const ai::Scope s{w.doc.target(), ai::Kind::Edit, "offline", "fixture", region};
    const auto id = c.prepare(w.doc, s), foreign = other.prepare(w.doc, s);
    require(id && foreign && id != foreign, "request identities collided");
    expect(c.dispatch(foreign, ai::Consent::Granted, w.doc), Verdict::Invalid, "foreign consent");
    w.model.set_opacity(s.target.layer, 32000);
    ++w.doc.revision;
    const auto edited = w.read();
    expect(c.dispatch(id, ai::Consent::Granted, w.doc), Verdict::Stale, "edit before dispatch");
    require(c.phase() == ai::Phase::Prepared && !c.receive(id, s.target, first) &&
            c.cancel(id) && w.read() == edited, "stale dispatch accepted a reply");
}

void discarded() {
    Work w;
    auto original = w.read();
    ai::Controller c;
    const auto seed = show(c, w, second, ai::Kind::Edit);
    expect(c.apply(seed, w.doc), Verdict::Ready, "seed adoption");
    const auto before = w.read();
    const auto t = before.target;
    const auto advice = request(c, w, ai::Kind::Advice);
    require(!c.receive(advice, t, first) && c.receive(advice, t, ai::Advice{"text"}) &&
            c.preview(advice, w.doc) && !c.compare(advice, w.doc, 9, 7), "advice type");
    const auto* reply = std::get_if<ai::Advice>(c.result(advice));
    require(reply && reply->text == "text", "advice content lost");
    expect(c.apply(advice, w.doc), Verdict::Invalid, "apply advice");
    require(c.reject(advice) && w.read() == before, "advice changed work");

    const auto old = request(c, w);
    require(c.cancel(old) && c.phase() == ai::Phase::Cancelled, "cancel pending edit");
    const auto id = request(c, w);
    require(id != old && !c.receive(old, t, second) && !c.cancel(old), "cancelled ID revived");
    for (const Target wrong : {Target{t.document + 1, t.revision, t.layer},
                               Target{t.document, t.revision - 1, t.layer},
                               Target{t.document, t.revision, original.target.layer}})
        require(!c.receive(id, wrong, first), "wrong response target accepted");
    // Last dab crosses the right edge of the authorized region by one pixel.
    const ai::Edit crossed{{{9, 7, 1, 40000}, {28, 8, 1, 40000}}};
    require(!c.receive(id, t, crossed) && !c.receive(id, t, pin) &&
            c.phase() == ai::Phase::Pending && !c.result(id), "invalid response displaced request");
    require(c.receive(id, t, first) && !c.receive(old, t, second) && !c.receive(id, t, second) &&
            c.preview(id, w.doc), "response replaced or lost");
    const auto comparison = c.compare(id, w.doc, 9, 7);
    require(comparison && comparison->proposed < comparison->original && w.read() == before,
            "preview lost edit or modified work");
    require(c.reject(id) && c.phase() == ai::Phase::Rejected && !c.result(id) &&
            !c.receive(id, t, first) && !c.preview(id, w.doc) &&
            c.apply(id, w.doc) != Verdict::Ready && w.read() == before, "rejected edit revived");
    const auto viewed = show(c, w, pin, ai::Kind::Annotation);
    require(c.cancel(viewed) && !c.receive(viewed, t, pin) && !c.compare(viewed, w.doc, 9, 7) &&
            c.apply(viewed, w.doc) != Verdict::Ready && w.read() == before, "cancelled pin revived");
    expect(w.doc.undo(), Verdict::Ready, "undo seed after rejection");
    original.target.revision += 2;
    require(w.read() == original, "rejection replaced existing undo");
}

void adopt(ai::Kind kind) {
    Work w;
    auto before = w.read();
    ai::Controller c;
    const bool annotation = kind == ai::Kind::Annotation;
    const auto id = show(c, w, annotation ? ai::Result{pin} : ai::Result{first}, kind);
    Canvas overlay(page.right, page.bottom);
    if (annotation)
        overlay.dab({pin.x, pin.y, 65535, true}, 1);
    else
        for (auto dab : first.dabs)
            overlay.dab({dab.x, dab.y, dab.alpha, true}, dab.radius);
    auto expected = before.gray;
    (void)rendering::render(w.model, {page, expected, page.right}, page, page, {&overlay});
    std::vector<std::uint16_t> alpha;
    for (int y = 0; y < page.bottom; ++y)
        for (int x = 0; x < page.right; ++x) {
            const auto i = alpha.size();
            const auto view = c.compare(id, w.doc, x, y);
            require(view && view->verdict == Verdict::Ready && view->original == before.gray[i] &&
                    view->proposed == expected[i], "comparison and rendered preview differ");
            alpha.push_back(overlay.alpha(x, y));
        }
    require(expected != before.gray && w.read() == before, "no isolated preview");
    w.doc.drawing = true;
    expect(c.apply(id, w.doc), Verdict::Busy, "contact after preview");
    w.doc.drawing = false;
    w.doc.locked = true;
    expect(c.apply(id, w.doc), Verdict::Invalid, "lock after preview");
    w.doc.locked = false;
    require(w.read() == before && c.phase() == ai::Phase::Preview, "deferred auto-apply");
    expect(c.apply(id, w.doc), Verdict::Ready, "explicit adoption");
    const auto after = w.read();
    const auto& added = after.layers.back();
    require(after.layers.size() == before.layers.size() + 1 &&
            std::equal(before.layers.begin(), before.layers.end(), after.layers.begin()) &&
            added.alpha == alpha && added.visible && added.opacity == 65535 && after.gray == expected &&
            after.target.revision == before.target.revision + 1 && after.undo == before.undo + 1,
            "adoption changed original layers, preview or history count");
    const auto record = w.doc.adoption(added.id);
    require(record && record->request == id && record->source == before.target &&
            record->kind == kind && record->annotation.has_value() == annotation, "adoption metadata");
    if (annotation)
        require(record->annotation->x == pin.x && record->annotation->y == pin.y &&
                record->annotation->note == pin.note, "pin data lost");
    require(c.phase() == ai::Phase::Applied && c.apply(id, w.doc) != Verdict::Ready &&
            !c.cancel(id) && w.read() == after, "double adoption or late cancellation");
    expect(w.doc.undo(), Verdict::Ready, "undo adoption");
    before.target.revision += 2;
    require(!w.doc.adoption(added.id) && c.apply(id, w.doc) != Verdict::Ready &&
            w.read() == before, "adoption survived undo");
}

void retargeted() {
    Work w, other(52);
    const auto before = w.read(), untouched = other.read();
    ai::Controller c;
    const auto id = show(c, w, first, ai::Kind::Edit);
    expect(c.apply(id, other.doc), Verdict::Stale, "different document at apply");
    require(!c.compare(id, other.doc, 9, 7) && other.read() == untouched && w.read() == before,
            "preview crossed documents");
    w.model.create_layer();
    ++w.doc.revision;
    w.model.delete_layer(before.target.layer);
    ++w.doc.revision;
    const auto replaced = w.read();
    expect(c.apply(id, w.doc), Verdict::Stale, "deleted source at apply");
    require(!c.compare(id, w.doc, 9, 7) && w.read() == replaced,
            "deleted source rebound to current layer");
}

void protected_undo() {
    Work w;
    ai::Controller c;
    const auto a = show(c, w, first, ai::Kind::Edit);
    expect(c.apply(a, w.doc), Verdict::Ready, "adopt before hand edit");
    w.model.selected_canvas().dab({18, 14, 20000, true}, 1);
    ++w.doc.revision;
    auto marked = w.read();
    expect(w.doc.undo(), Verdict::Stale, "undo across manual edit");
    require(w.read() == marked, "manual edit lost on first undo");
    const auto b = show(c, w, second, ai::Kind::Edit);
    expect(c.apply(b, w.doc), Verdict::Ready, "adopt after hand edit");
    expect(w.doc.undo(), Verdict::Ready, "undo latest adoption");
    marked.target.revision += 2;
    require(w.read() == marked, "undo removed more than latest proposal");
    expect(w.doc.undo(), Verdict::Stale, "older undo after adoption round trip");
    require(w.read() == marked, "manual work lost after adoption round trip");
}

void during_ink() {
    Work w;
    const auto source = w.doc.target();
    ai::Controller c;
    const auto id = request(c, w);
    desktop::Workspace ui;
    require(ui.set_target(source), "set active document");
    constexpr Sample path[]{{4, 7, 12000, true}, {10, 7, 39000, true}, {22, 8, 24000, true}};
    Stroke pen(w.model.selected_canvas(), {2});
    require(ui.route({Event::Begin, 4, path[0]}), "capture");
    w.doc.drawing = ui.drawing();
    pen.append(path[0]);
    const auto live = w.read();
    const auto focus = ui.focus();
    const auto layout = ui.layout();
    require(c.receive(id, source, first), "response lost during stroke");
    ui.result_arrived();
    expect(c.status(w.doc), Verdict::Busy, "arrival during stroke");
    require(!c.preview(id, w.doc) && c.apply(id, w.doc) != Verdict::Ready &&
            ui.focus() == focus && ui.layout() == layout && ui.target() == source &&
            ui.owner() == 4 && ui.unread() && w.read() == live, "arrival disrupted ink");
    for (auto sample : {path[1], path[2]}) {
        require(ui.route({Event::Move, 4, sample}), "move lost after arrival");
        pen.append(sample);
    }
    require(ui.route({Event::End, 4, {}}), "lift lost after arrival");
    pen.finish();
    w.doc.drawing = ui.drawing();
    ++w.doc.revision; // The adapter's host owns manual revisions.
    auto reference = artwork();
    draw_stroke(reference.selected_canvas(), {2}, path);
    const auto drawn = snapshot(reference, {source.document, source.revision + 1, source.layer}, 0);
    require(w.read() == drawn && c.preview(id, w.doc), "hand stroke or stale preview lost");
    const auto stale = c.compare(id, w.doc, 9, 7);
    require(stale && stale->verdict == Verdict::Stale &&
            stale->original == reference.sample_gray(9, 7), "old result replaced current gray");
    expect(c.apply(id, w.doc), Verdict::Stale, "apply after manual commit");
    require(c.reject(id) && w.read() == drawn, "stale result changed hand stroke");
}

enum class Arrival { BeforeCommit, AfterCommit, AfterUndo };

void competing(bool newer_wins) {
    for (auto when : {Arrival::BeforeCommit, Arrival::AfterCommit, Arrival::AfterUndo}) {
        Work w;
        auto before = w.read();
        const auto source = before.target;
        ai::Controller a, b;
        const auto aid = request(a, w), bid = request(b, w);
        require(aid != bid && !a.receive(bid, source, second) && !b.receive(aid, source, first),
                "cross-request response accepted");
        auto& winner = newer_wins ? b : a;
        auto& loser = newer_wins ? a : b;
        const auto win = newer_wins ? bid : aid, lose = newer_wins ? aid : bid;
        const auto receive_other = [&] {
            require(loser.receive(lose, source, newer_wins ? first : second), "delayed reply lost");
        };
        require(winner.receive(win, source, newer_wins ? second : first) && winner.preview(win, w.doc),
                "winning preview");
        if (when == Arrival::BeforeCommit) {
            receive_other();
            require(loser.preview(lose, w.doc), "competing preview");
            expect(loser.status(w.doc), Verdict::Ready, "before competing commit");
        }
        expect(winner.apply(win, w.doc), Verdict::Ready, "first commit");
        const auto applied = w.read();
        require(applied.undo == 1 && applied.layers.size() == before.layers.size() + 1 &&
                applied.target.revision == source.revision + 1, "first commit count");
        const auto& ink = w.model.canvas(applied.layers.back().id);
        require((ink.alpha(9, 7) > 0) == !newer_wins &&
                ink.alpha(24, 9) == (newer_wins ? 40000 : 0), "wrong proposal committed");
        if (when == Arrival::AfterCommit) receive_other();
        expect(loser.status(w.doc), Verdict::Stale, "sibling after commit");
        if (when == Arrival::BeforeCommit)
            expect(loser.apply(lose, w.doc), Verdict::Stale, "second commit");
        require(w.read() == applied, "sibling changed winner");
        expect(w.doc.undo(), Verdict::Ready, "undo winner");
        before.target.revision += 2;
        if (when == Arrival::AfterUndo) receive_other();
        if (when != Arrival::BeforeCommit)
            require(loser.preview(lose, w.doc), "old revision unavailable for comparison");
        const auto cmp = loser.compare(lose, w.doc, newer_wins ? 9 : 24, newer_wins ? 7 : 9);
        require(cmp && cmp->verdict == Verdict::Stale && cmp->proposed < cmp->original,
                "undo lost or revived stale comparison");
        expect(loser.apply(lose, w.doc), Verdict::Stale, "retry after undo");
        require(w.read() == before, "late result changed restored work");
    }
}

// Keep the detached handoff path separate from adoption into live history.
std::optional<std::uint16_t> session_order(std::string_view raw, std::ostream* trace = nullptr) {
    // Only the reference path treats missing pressure as a segment break.
    // Deliver the actual missing field to Session without filling it in.
    std::string order(raw);
    std::replace(order.begin(), order.end(), 'M', 'Z');
    ai::Session session(71, 69, 7);
    const auto& doc = session.document();
    const auto& ui = session.workspace();
    const auto canvas = ui.layout().canvas();
    using input::Action;
    const auto send = [&](Action action, int x, std::optional<unsigned> pressure, bool foreign = false) {
        return session.pointer({input::Source::Pen, foreign ? 8u : 7u, action,
                                canvas.x + x, canvas.y + 3, true,
                                action == Action::Down || action == Action::Update, pressure, true});
    };
    require(send(Action::Down, 5, 256) && send(Action::Up, 5, 0).value().committed, "session seed");
    const auto source = doc.target();
    const auto id = session.prepare({source, ai::Kind::Edit, "offline", "fixture", Bounds{0, 0, 69, 7}});
    require(id && session.dispatch(id, ai::Consent::Granted), "session dispatch");
    auto phase = ai::Phase::Pending;
    std::optional<std::uint16_t> middle;
    std::size_t position = 0;
    const auto check = [&](const OrderStep& step) {
        const auto before = ui.focus();
        const bool held = doc.drawing();
        const char op = raw[position++];
        switch (op) {
        case 'F': {
            const bool pending = phase == ai::Phase::Pending;
            const bool unread = ui.unread();
            require(session.receive(id, source, ai::Edit{{{5, 3, 2, 42000}}}) == pending,
                    "session completion");
            require(ui.unread() == (pending || unread) && ui.focus() == before, "arrival stole focus");
            if (pending) phase = ai::Phase::Received;
            break;
        }
        case 'X':
            // Direct host cancellation, independent of the desktop button.
            require(session.cancel(id) == (phase != ai::Phase::Cancelled), "cancel job");
            phase = ai::Phase::Cancelled;
            break;
        case 'U': {
            const auto verdict = held ? Verdict::Busy : doc.undo_depth() ? Verdict::Ready : Verdict::Invalid;
            expect(session.undo().verdict, verdict, "session undo");
            break;
        }
        case 'D': require(send(Action::Down, 15, 0).has_value() == !held, "zero down"); break;
        case 'L': require(send(Action::Update, 5, 512).has_value() == held, "left ink"); break;
        case 'R': require(send(Action::Update, 25, 512).has_value() == held, "right ink"); break;
        case 'T': require(send(Action::Update, 68, 1024).has_value() == held, "edge ink"); break;
        case 'Z': require(send(Action::Update, 15, 0).has_value() == held, "zero gap"); break;
        case 'M': require(send(Action::Update, 15, {}).has_value() == held, "missing pressure"); break;
        case 'B': require(!send(Action::Update, 15, 0, true), "foreign gap"); break;
        case 'N': require(!send(Action::Cancel, 15, 0, true), "foreign cancel"); break;
        case 'E': require(send(Action::Up, 25, 0).has_value() == held, "lift"); break;
        case 'C': require(send(Action::Cancel, 25, 0).has_value() == held, "cancel pen"); break;
        case 'K': require(session.capture_lost().has_value() == held, "capture lost"); break;
        default: throw std::logic_error("unsupported session event");
        }
        expect(session.status(), phase == ai::Phase::Cancelled ? Verdict::Invalid : step.gate,
               "session target");
        if (phase == ai::Phase::Received) {
            require(session.preview(id) == !step.drawing, "preview during contact or missing preview");
            if (!step.drawing) phase = ai::Phase::Preview;
        }
        require(session.proposals().phase() == phase, "unexpected job transition");
        const bool allowed = phase == ai::Phase::Preview && step.gate == Verdict::Ready;
        if (position == order.size() || !allowed) {
            require(session.handoff(id).has_value() == allowed && !session.handoff(id),
                    "missing, repeated or unapproved handoff");
        }
        require(doc.drawing() == step.drawing && ui.drawing() == step.drawing &&
                (!step.drawing || ui.owner() == 7u) && ui.target() == step.expected.target,
                "session capture or target");
        require(doc.redo_depth() == step.redo, "session redo depth");
        expect(snapshot(doc.layers(), doc.target(), doc.undo_depth()), step.expected);
        const auto alpha = doc.layers().canvas(source.layer).alpha(15, 3);
        if (op == 'R' && held) middle = alpha;
        if (trace)
            *trace << "step=" << position << " event=" << op << " contact=" << doc.drawing()
                   << " revision=" << doc.target().revision << " undo=" << doc.undo_depth()
                   << " mid_alpha=" << alpha << " handed_off="
                   << (session.proposals().phase() == ai::Phase::HandedOff) << '\n';
    };
    std::ostringstream report;
    if (!replay_order(order, report, false, check))
        throw std::runtime_error("session=" + std::string(raw) + " " + report.str());
    return middle;
}

void session_orders() {
    std::size_t observed = 0;
    for (const auto* events : {"CFU", "KFU", "XFU"}) {
        for (auto order : interleave(events)) {
            order += 'F'; // Duplicate or late reply, including after cancellation.
            const auto at = order.find('Z');
            const auto zero = session_order(order);
            order.at(at) = 'M';
            const auto missing = session_order(order);
            order.at(at) = 'B';
            const auto foreign = session_order(order);
            if (!zero && !missing && !foreign) continue;
            require(zero == 0 && missing == 0 && foreign == 32768, "midpoint control failed");
            ++observed;
        }
    }
    require(observed == 672, "wrong number of uninterrupted right endpoints");
}
} // namespace

bool run_controller_tests(std::ostream& out) {
    constexpr Case cases[]{{"Q5 STALE_DISPATCH", stale_dispatch}, {"Q5 DISCARD", discarded},
                           {"Q6 ANNOTATION", [] { adopt(ai::Kind::Annotation); }},
                           {"Q6 EDIT", [] { adopt(ai::Kind::Edit); }},
                           {"Q6 RETARGET", retargeted}, {"Q6 PROTECTED_UNDO", protected_undo},
                           {"Q7 ARRIVAL", during_ink},
                           {"Q7 FIRST_WINS", [] { competing(false); }},
                           {"Q7 SECOND_WINS", [] { competing(true); }},
                           {"R SESSION 3024", session_orders}};
    return run_cases(out, cases);
}

void matrix_coverage() {
    std::ostringstream report;
    write_acceptance_matrix(report);
    std::istringstream rows(report.str());
    std::string line;
    std::getline(rows, line);
    require(line.find("create\tedit\tinspect\tcorrect\tsave\treopen\treedit\texport") != line.npos,
            "missing workflow stage");
    std::set<std::string> expected;
    for (const auto* m : {"illustration", "comic_webtoon", "animation", "pixel_art"})
        for (const auto* r : {"gui_pen", "cli", "mcp", "handoff"})
            expected.insert(std::string(m) + '\t' + r);
    while (std::getline(rows, line)) {
        const auto at = line.find("\tGAP\t");
        require(at != line.npos && expected.erase(line.substr(0, at)) == 1 &&
                std::count(line.begin(), line.end(), '\t') == 12, "unverified or duplicate route");
        const auto key = std::string_view(line).substr(0, at);
        if (key.ends_with("\tcli")) require(line.ends_with("\texecutable_missing"), "CLI entry gap");
        if (key.ends_with("\tmcp")) require(line.ends_with("\tlist_and_call_missing"), "MCP discovery gap");
        if (key.ends_with("\thandoff"))
            require(line.ends_with("\tshared_document_route_missing"), "handoff evidence gap");
        if (key.ends_with("\tgui_pen"))
            require(line.ends_with("\tdevice_run_unverified"), "physical pen evidence gap");
        if (key.starts_with("comic_webtoon\t"))
            require(line.find("pages,panels,dialogue,tone,bleed,split") != line.npos, "comic gaps");
        if (key.starts_with("animation\t"))
            require(line.find("cuts,timeline,cel_refs,exposure,inbetweens,sequence_export") != line.npos,
                    "animation gaps");
        for (std::size_t i = 0; i < 8; ++i) {
            const auto pos = at + 5 + 2 * i;
            require(std::string_view("UMB").find(line.at(pos)) != line.npos && line.at(pos+1) == '\t',
                    "unexpected workflow status");
        }
    }
    require(expected.empty(), "incomplete media matrix");
    std::set<std::string_view> ids;
    for (const auto& c : codec_cases())
        require(c.run && c.name && *c.name && ids.insert(c.name).second, "invalid QA case ID");
}
} // namespace slopigment::studio::qa

int main(int argc, char** argv) {
    namespace qa = slopigment::studio::qa;
#ifdef SLOPIGMENT_QA_ALLOCATIONS
    if (argc == 2 && std::string_view(argv[1]) == "--check-allocations") {
        try {
            const auto meter = qa::check_export_allocations();
            std::cout << "PASS allocation_chain failures=" << meter.calls
                      << " peak_bytes=" << meter.peak << '\n';
            return 0;
        } catch (const std::exception& error) {
            std::cout << "FAIL allocation_chain - " << error.what() << '\n';
            return 1;
        }
    }
#endif
    if (argc == 2 && std::string_view(argv[1]) == "--matrix") {
        qa::write_acceptance_matrix(std::cout);
        return std::cout ? 0 : 1;
    }
    if (argc == 2 && std::string_view(argv[1]) == "--list-codecs") {
        for (const auto& c : qa::codec_cases()) std::cout << c.name << '\n';
        return std::cout ? 0 : 1;
    }
    if (argc == 2 && std::string_view(argv[1]) == "--check-memory")
        return qa::run_memory_checks(std::cout) ? 0 : 1;
    if (argc == 2 && std::string_view(argv[1]) == "--check-packets")
        return qa::run_packet_checks(std::cout) ? 0 : 1;
    if ((argc == 2 || argc == 3) && std::string_view(argv[1]) == "--check-codecs") {
        for (const auto& c : qa::codec_cases())
            if (argc == 3 && std::string_view(argv[2]) == c.name)
                return qa::run_cases(std::cout, {&c, 1}) ? 0 : 1;
        if (argc == 2) return qa::run_cases(std::cout, qa::codec_cases()) ? 0 : 1;
    }
    if (argc == 2 && std::string_view(argv[1]) == "--check-gaps")
        return qa::run_gap_checks(std::cout) ? 0 : 1;
    if (argc == 2 && std::string_view(argv[1]) == "--check-input-mix")
        return qa::run_input_mix_checks(std::cout) ? 0 : 1;
    if (argc == 3 && std::string_view(argv[1]) == "--replay" && qa::valid_order(argv[2]))
        return qa::replay_order(argv[2], std::cout, true) ? 0 : 1;
    if (argc == 3 && std::string_view(argv[1]) == "--session") {
        const std::string_view raw(argv[2]);
        if (!raw.empty() && raw.size() <= 64 && raw.find_first_not_of("DLRTZMBNECKFXU") == raw.npos) {
            try {
                qa::session_order(raw, &std::cout);
                std::cout << "PASS session=" << raw << '\n';
                return 0;
            } catch (const std::exception& error) {
                std::cout << "FAIL " << error.what() << '\n';
                return 1;
            }
        }
    }
    if (argc != 1) {
        std::cerr << "usage: test_qa [--check-gaps | --check-input-mix | --replay ORDER | --session RAW\n"
#ifdef SLOPIGMENT_QA_ALLOCATIONS
                     "                | --check-allocations\n"
#endif
                     "                | --matrix | --check-memory | --check-packets | --list-codecs | --check-codecs [ID]]\n"
                     "ORDER: 1..64 events from DLRTZBNECKFXVAU\n"
                     "RAW:   1..64 events from DLRTZMBNECKFXU\n";
        return 2;
    }
    bool passed = qa::run_regressions(std::cout);
    passed = qa::run_order_tests(std::cout) && passed;
    passed = qa::run_controller_tests(std::cout) && passed;
    passed = qa::run_session_checks(std::cout) && passed;
    constexpr qa::Case matrix[]{{"S5 MATRIX", qa::matrix_coverage}};
    passed = qa::run_cases(std::cout, matrix) && passed;
    passed = qa::run_cases(std::cout, qa::codec_cases()) && passed;
    return passed ? 0 : 1;
}
