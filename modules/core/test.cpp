// SPDX-License-Identifier: Apache-2.0
#include "modules/core/module.hpp"
#include "test_support.hpp"
#include <climits>
#include <iostream>
#include <iterator>
#include <limits>
#include <type_traits>
#include <utility>
#include <vector>

namespace slopigment::studio::core {
namespace {
static_assert(!std::is_copy_constructible_v<Document> && !std::is_move_constructible_v<Document>);
static_assert(std::is_same_v<decltype(std::declval<Document&>().layers()), const LayerModel&>);
static_assert(!std::is_aggregate_v<Proposal> && !std::is_default_constructible_v<Proposal>);
static_assert(std::is_same_v<decltype(std::declval<Proposal&>().ink()), const Canvas&>);
static_assert(std::is_nothrow_copy_assignable_v<Proposal>);

const Canvas& selected(const Document& doc) {
    return doc.layers().canvas(doc.target().layer);
}

void same_layer(const Document& doc, LayerId layer, const Canvas& reference) {
    const auto& actual = doc.layers().canvas(layer);
    CHECK(actual.tile_count() == reference.tile_count());
    for (int y = 0; y < doc.layers().height(); ++y)
        for (int x = 0; x < doc.layers().width(); ++x)
            CHECK(actual.alpha(x, y) == reference.alpha(x, y));
}

void same_ink(const Document& doc, const Canvas& reference) {
    same_layer(doc, doc.target().layer, reference);
}

bool same_area(Bounds a, Bounds b) {
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

void refused(Result r, Verdict reason) {
    CHECK(r.verdict == reason && r.damage.empty() && !r.committed && !r.history_limit_exceeded);
}

void exceeded(Result r, Bounds restored = {}) {
    CHECK(r.verdict == Verdict::Invalid && r.history_limit_exceeded && !r.committed);
    CHECK(same_area(r.damage, restored));
}

void dot(Document& doc, Sample sample, std::size_t evicted = 0) {
    const auto before = doc.target();
    const auto depth = doc.undo_depth();
    const auto down = doc.ink(before, {Event::Begin, 4, sample});
    CHECK(down.verdict == Verdict::Ready && !down.damage.empty() && !down.committed);
    CHECK(doc.target() == before && doc.undo_depth() == depth);
    const auto up = doc.ink(before, {Event::End, 4});
    CHECK(up.verdict == Verdict::Ready && up.committed && up.damage.empty());
    CHECK(doc.target().revision == before.revision + 1 && doc.undo_depth() + evicted == depth + 1);
}

void input_and_ownership() {
    CHECK(rejects([] { Document invalid(0, 9, 9); }));
    CHECK(rejects([] { Document invalid(1, 0, 9); }));
    Document doc(7, 30, 20);
    const auto t = doc.target();
    CHECK(t.document == 7 && t.revision == 0 && t.layer != 0);
    CHECK(doc.layers().layer_count() == 2 && doc.check(t) == Verdict::Ready);
    const Sample hover{10, 10, 65535, false}, zero{10, 10, 0, true}, tip{7, 6, 5678, true};
    refused(doc.ink(t, {Event::Begin, 0, hover}), Verdict::Invalid);
    for (const auto kind : {Event::Move, Event::End, Event::Cancel})
        refused(doc.ink(t, {kind, 0, tip}), Verdict::Invalid);
    for (Brush b : {Brush{0}, Brush{Canvas::max_radius + 1}, Brush{2, -1}, Brush{2, 3}})
        refused(doc.ink(t, {Event::Begin, 0, zero}, b), Verdict::Invalid);

    for (Sample blank : {zero, Sample{INT_MIN, INT_MAX, 65535, true}, Sample{30, 19, 1, true}}) {
        const auto down = doc.ink(t, {Event::Begin, 0, blank});
        CHECK(down.verdict == Verdict::Ready && down.damage.empty() && doc.drawing());
        const auto up = doc.ink(t, {Event::End, 0, hover});
        CHECK(up.verdict == Verdict::Ready && !up.committed && up.damage.empty());
        CHECK(!doc.drawing() && doc.target() == t && !doc.undo_depth() && !selected(doc).tile_count());
    }

    CHECK(doc.ink(t, {Event::Begin, 0, zero}, {2}).verdict == Verdict::Ready);
    CHECK(doc.check(t) == Verdict::Busy && doc.drawing());
    refused(doc.ink(t, {Event::Begin, 0, tip}), Verdict::Busy);
    CHECK(!selected(doc).tile_count());
    const auto move = doc.ink(t, {Event::Move, 0, tip}, {9});
    CHECK(move.verdict == Verdict::Ready && same_area(move.damage, {5, 4, 10, 9}));
    CHECK(selected(doc).alpha(7, 6) == tip.pressure && !doc.undo_depth() && !doc.undo_layer());
    const Sample foreign{28, 17, 65535, true};
    for (const auto kind : {Event::Begin, Event::Move, Event::End, Event::Cancel})
        refused(doc.ink(t, {kind, 8, foreign}), Verdict::Busy);
    refused(doc.ink(t, {static_cast<Event>(99), 0, foreign}), Verdict::Invalid);
    refused(doc.undo(t), Verdict::Busy);
    CHECK(doc.create_layer(t) == Verdict::Busy && doc.select_layer(t, t.layer) == Verdict::Busy);
    CHECK(doc.set_locked(t, true) == Verdict::Busy && !doc.locked(t.layer));
    CHECK(doc.set_visible(t, false) == Verdict::Busy && doc.set_opacity(t, 0) == Verdict::Busy);
    CHECK(doc.drawing() && doc.target() == t && !selected(doc).alpha(28, 17));
    CHECK(selected(doc).alpha(7, 6) == tip.pressure && doc.layers().layer_count() == 2);
    const auto cancel = doc.ink(t, {Event::Cancel, 0, foreign});
    CHECK(cancel.verdict == Verdict::Ready && !cancel.committed && same_area(cancel.damage, move.damage));
    CHECK(!doc.drawing() && doc.target() == t && !doc.undo_depth() && !selected(doc).tile_count());
    refused(doc.undo(t), Verdict::Invalid);
}

void transaction_boundaries() {
    constexpr Brush brush{4, 3};
    constexpr Sample first{20, 20, 17000, true};
    constexpr Sample path[]{
        {20, 20, 32000, true}, {64, 63, 20000, true}, {64, 63, 20000, true},
        {88, 80, 0, true}, {133, 91, 47000, true}, {201, 85, 65535, false},
        {20, 20, 27000, true}, {-1, 51, 5000, true}, {228, 115, 2200, true},
        {256, 128, 65535, true}
    };
    Canvas a(257, 129), ab(257, 129);
    for (auto* canvas : {&a, &ab}) draw_stroke(*canvas, {}, {&first, 1});
    const auto total = draw_stroke(ab, brush, path);

    Document doc(2, 257, 129);
    for (bool cancel : {true, false}) {
        dot(doc, first);
        const auto t = doc.target();
        same_ink(doc, a);
        Bounds damage;
        for (std::size_t i = 0; i + 1 < std::size(path); ++i) {
            const auto step = doc.ink(t, {i ? Event::Move : Event::Begin, 5, path[i]}, brush);
            CHECK(step.verdict == Verdict::Ready && !step.committed);
            damage.include(step.damage);
            CHECK(doc.target() == t && doc.undo_depth() == 1);
        }
        CHECK(selected(doc).alpha(20, 20) > first.pressure && !selected(doc).alpha(100, 78));
        CHECK(selected(doc).tile_count() > a.tile_count() && doc.saved_tile_count() == 2);
        refused(doc.undo(t), Verdict::Busy);
        const auto last = doc.ink(t, {cancel ? Event::Cancel : Event::End, 5, path[std::size(path) - 1]});
        CHECK(last.verdict == Verdict::Ready && !doc.drawing() && last.committed == !cancel);
        if (cancel) {
            CHECK(same_area(last.damage, damage) && doc.target() == t);
        } else {
            damage.include(last.damage);
            CHECK(same_area(total, damage) && doc.undo_depth() == 2);
            CHECK(doc.target().revision == t.revision + 1);
            same_ink(doc, ab);
            refused(doc.undo(t), Verdict::Stale);
            const auto undo = doc.undo(doc.target());
            CHECK(undo.verdict == Verdict::Ready && undo.committed && same_area(undo.damage, total));
            CHECK(doc.target().revision == t.revision + 2 && doc.check(t) == Verdict::Stale);
            same_ink(doc, a);
            CHECK(doc.redo_depth() == 1 && doc.saved_tile_count() == 0);
            const auto redo = doc.redo(doc.target());
            CHECK(redo.verdict == Verdict::Ready && redo.committed && same_area(redo.damage, total));
            CHECK(doc.target().revision == t.revision + 3 && !doc.redo_depth());
            CHECK(doc.saved_tile_count() == 2);
            same_ink(doc, ab);
            CHECK(doc.undo(doc.target()).committed);
        }
        same_ink(doc, a);
        CHECK(doc.undo_depth() == 1 && doc.saved_tile_count() == 0);
        CHECK(doc.undo(doc.target()).committed && !selected(doc).tile_count());
        CHECK(!doc.undo_depth() && !doc.drawing());
        refused(doc.undo(doc.target()), Verdict::Invalid);
    }
}

void targets_and_layers() {
    Document doc(11, 64, 64);
    const auto start = doc.target();
    const auto a = start.layer;
    const Sample tip{10, 9, 13000, true};
    CHECK(doc.select_layer(start, 0) == Verdict::Invalid);
    CHECK(doc.select_layer(start, 99) == Verdict::Invalid);
    CHECK(doc.set_opacity(start, -1) == Verdict::Invalid && doc.set_opacity(start, 65536) == Verdict::Invalid);
    CHECK(doc.set_visible(start, true) == Verdict::Ready && doc.set_opacity(start, 65535) == Verdict::Ready);
    CHECK(doc.select_layer(start, a) == Verdict::Ready && doc.target() == start);
    refused(doc.ink({0, 0, a}, {Event::Begin, 3, tip}), Verdict::Invalid);
    refused(doc.ink({11, 0, 0}, {Event::Begin, 3, tip}), Verdict::Invalid);
    dot(doc, tip);
    CHECK(doc.create_layer(doc.target()) == Verdict::Ready);
    const auto t = doc.target();
    const auto b = t.layer;
    CHECK(b != a && t.revision == 2);
    for (auto stale : {Target{12, 2, b}, Target{11, 1, b}, Target{11, 2, a}}) {
        CHECK(doc.check(stale) == Verdict::Stale);
        refused(doc.ink(stale, {Event::Begin, 3, tip}), Verdict::Stale);
        refused(doc.undo(stale), Verdict::Stale);
        CHECK(doc.create_layer(stale) == Verdict::Stale && doc.select_layer(stale, a) == Verdict::Stale);
        CHECK(doc.set_visible(stale, false) == Verdict::Stale && doc.set_opacity(stale, 0) == Verdict::Stale);
    }
    CHECK(doc.ink(t, {Event::Begin, 3, {10, 9, 48000, true}}).verdict == Verdict::Ready);
    CHECK(doc.undo_layer() == a);
    for (auto kind : {Event::Move, Event::End, Event::Cancel})
        refused(doc.ink(start, {kind, 3, tip}), Verdict::Stale);
    CHECK(doc.drawing() && doc.ink(t, {Event::End, 3}).committed && doc.undo_depth() == 2);
    CHECK(doc.set_visible(doc.target(), false) == Verdict::Ready);
    const auto hidden = doc.target();
    CHECK(hidden.revision == 4 && doc.check(hidden) == Verdict::Invalid);
    refused(doc.ink(hidden, {Event::Begin, 3, tip}), Verdict::Invalid);
    CHECK(doc.select_layer(hidden, a) == Verdict::Ready);
    refused(doc.undo(doc.target()), Verdict::Invalid); // Hidden last edit cannot be skipped.
    CHECK(doc.undo_depth() == 2 && doc.undo_layer() == b);
    CHECK(doc.layers().canvas(b).alpha(10, 9) == 48000);
    CHECK(doc.select_layer(doc.target(), b) == Verdict::Ready && doc.check(hidden) == Verdict::Stale);
    CHECK(doc.set_visible(doc.target(), true) == Verdict::Ready);
    CHECK(doc.set_opacity(doc.target(), 0) == Verdict::Ready);
    refused(doc.ink(doc.target(), {Event::Begin, 3, tip}), Verdict::Invalid);
    refused(doc.undo(doc.target()), Verdict::Invalid);
    CHECK(doc.set_opacity(doc.target(), 32000) == Verdict::Ready);
    CHECK(doc.select_layer(doc.target(), a) == Verdict::Ready && doc.target().revision == 10);
    CHECK(doc.undo(doc.target()).committed && doc.target().layer == a && doc.undo_layer() == a);
    CHECK(!doc.layers().canvas(b).tile_count() && selected(doc).alpha(10, 9) == tip.pressure);
    CHECK(doc.undo(doc.target()).committed && !selected(doc).tile_count());
    CHECK(doc.target().revision == 12 && !doc.undo_depth() && doc.check(start) == Verdict::Stale);
}

Proposal candidate(const Document& doc, Dab dab = {3, 4, 2, 27000}) {
    const Bounds area{0, 0, doc.layers().width(), doc.layers().height()};
    auto proposal = doc.validate_proposal(doc.target(), area, {&dab, 1});
    CHECK(proposal && proposal->target() == doc.target());
    return std::move(*proposal);
}

void proposal_limits() {
    Document doc(21, 32768, 32768);
    const auto t = doc.target();
    constexpr Bounds area{0, 0, 1024, 1024};
    constexpr Dab corner{0, 0, 1, 1};
    const auto valid = [&](Bounds region, Dab dab) {
        const Dab pair[]{corner, dab};
        return doc.validate_proposal(t, region, pair).has_value();
    };
    CHECK(valid(area, {1022, 1022, 1, 65535}));
    CHECK(valid({0, 0, 2, 2}, corner)); // Paper clips the footprint.
    CHECK(!valid({0, 0, 1, 2}, corner)); // Center inside, ink outside consent.
    CHECK(valid({0, 0, 1920, 1080}, corner));
    CHECK(!valid({0, 0, 1920, 1081}, corner));
    CHECK(!valid({INT_MIN, 0, INT_MAX, 2}, corner));
    CHECK(!valid({0, 0, 0, 2}, corner));
    CHECK(!valid({0, 0, 32769, 2}, corner));
    CHECK(!doc.validate_proposal(t, area, {}));
    for (Dab bad : {Dab{-1, 2, 1, 1}, Dab{INT_MAX, INT_MIN, 1, 1}, Dab{1023, 2, 1, 1},
                    Dab{2, 2, -1, 1}, Dab{2, 2, 0, 1}, Dab{2, 2, INT_MAX, 1},
                    Dab{2, 2, 1, 0}, Dab{2, 2, 1, 65536}, Dab{2, 2, 1, -1}})
        CHECK(!valid(area, bad));
    std::vector<Dab> batch(Proposal::max_dabs, corner);
    CHECK(doc.validate_proposal(t, area, batch));
    batch.push_back(corner);
    CHECK(!doc.validate_proposal(t, area, batch));
    batch.assign(2, {500, 500, 400, 65535}); // Each fits, sum exceeds budget.
    CHECK(!doc.validate_proposal(t, area, batch));
    CHECK(doc.target() == t && !doc.undo_depth() && !doc.redo_depth());
    CHECK(doc.layers().layer_count() == 2 && !selected(doc).tile_count());
    const Dab last{32767, 32767, 1, 65535};
    const auto tip = doc.validate_proposal(t, {32766, 32766, 32768, 32768}, {&last, 1});
    CHECK(tip && doc.accept(*tip).committed && doc.undo_layer());
    CHECK(doc.layers().canvas(doc.undo_layer().value()).tile_count() == 1);
    CHECK(doc.undo(doc.target()).committed && doc.redo(doc.target()).committed);
    CHECK(doc.layers().canvas(doc.undo_layer().value()).alpha(32767, 32767) == 65535);
}

void separate_layer() {
    Document doc(22, 129, 67);
    const auto lower = doc.target().layer;
    dot(doc, {63, 64, 14000, true});
    const Canvas first = selected(doc);
    CHECK(doc.create_layer(doc.target()) == Verdict::Ready);
    const auto upper = doc.target().layer;
    dot(doc, {63, 64, 52000, true});
    const Canvas second = selected(doc);
    CHECK(doc.set_opacity(doc.target(), 32100) == Verdict::Ready);
    CHECK(doc.select_layer(doc.target(), lower) == Verdict::Ready);
    const auto t = doc.target();
    std::vector<std::uint16_t> before;
    for (int y = 0; y < 67; ++y)
        for (int x = 0; x < 129; ++x) before.push_back(doc.layers().sample_gray(x, y));

    Dab dabs[]{{63, 64, 3, 21000}, {65, 64, 2, 32000}, {128, 0, 1, 65535}};
    Canvas overlay(129, 67);
    for (auto d : dabs)
        overlay.dab({d.x, d.y, static_cast<std::uint16_t>(d.alpha), true}, d.radius);
    const Bounds damage{60, 0, 129, 67};
    const auto proposal = doc.validate_proposal(t, damage, dabs);
    CHECK(proposal && same_area(proposal->damage(), damage));
    dabs[0] = {0, 0, 1, 1}; // The reviewed pixels must be independent of this storage.

    const auto verify = [&](bool adopted, std::uint64_t revision, std::size_t redo) {
        CHECK(doc.target() == Target{t.document, revision, lower});
        CHECK(doc.undo_depth() == (adopted ? 3u : 2u) && doc.redo_depth() == redo);
        CHECK(doc.layers().layer_count() == (adopted ? 4u : 3u));
        const auto a = doc.layers().layer_at(1), b = doc.layers().layer_at(2);
        CHECK(doc.layers().layer_at(0).id == LayerModel::paper_id);
        CHECK(a.id == lower && a.visible && a.opacity == 65535);
        CHECK(b.id == upper && b.visible && b.opacity == 32100);
        same_layer(doc, lower, first);
        same_layer(doc, upper, second);
        if (adopted) {
            const auto top = doc.layers().layer_at(3);
            CHECK(top.id == doc.undo_layer() && top.visible && top.opacity == 65535);
            same_layer(doc, top.id, overlay);
        } else {
            CHECK(doc.undo_layer() == upper);
        }
        std::size_t i = 0;
        for (int y = 0; y < 67; ++y) for (int x = 0; x < 129; ++x) {
            const auto alpha = overlay.alpha(x, y);
            CHECK(proposal->ink().alpha(x, y) == alpha);
            const auto gray = before[i++];
            CHECK(doc.layers().sample_gray(x, y) ==
                  (adopted ? (gray * (65535u - alpha) + 32767u) / 65535u : gray));
        }
    };
    verify(false, t.revision, 0);
    const auto accepted = doc.accept(*proposal);
    CHECK(accepted.verdict == Verdict::Ready && accepted.committed && same_area(accepted.damage, damage));
    const auto original_id = doc.undo_layer();
    refused(doc.accept(*proposal), Verdict::Stale);
    refused(doc.undo(t), Verdict::Stale);
    verify(true, t.revision + 1, 0);
    const auto undo = doc.undo(doc.target());
    CHECK(undo.committed && same_area(undo.damage, damage));
    refused(doc.accept(*proposal), Verdict::Stale);
    verify(false, t.revision + 2, 1);
    const auto waiting = candidate(doc);
    const auto redo = doc.redo(doc.target());
    CHECK(redo.committed && same_area(redo.damage, damage));
    CHECK(doc.undo_layer() != original_id && rejects([&] { (void)doc.layers().canvas(*original_id); }));
    refused(doc.accept(waiting), Verdict::Stale);
    refused(doc.redo(doc.target()), Verdict::Invalid);
    verify(true, t.revision + 3, 0);
}

void replace_review() {
    Document doc(31, 132, 8);
    auto review = candidate(doc);
    const auto old = review;
    CHECK(doc.accept(old).committed && doc.undo(doc.target()).committed);
    const auto replacement = candidate(doc, {127, 3, 2, 45000});
    review = replacement;
    CHECK(review.target() == doc.target() && same_area(review.damage(), replacement.damage()));
    refused(doc.accept(old), Verdict::Stale);
    CHECK(doc.redo_depth() == 1 && doc.accept(review).committed);
    const auto added = doc.undo_layer().value();
    CHECK(doc.select_layer(doc.target(), added) == Verdict::Ready);
    dot(doc, {3, 4, 16000, true});
    CHECK(old.ink().alpha(3, 4) == 27000 && !review.ink().alpha(3, 4));
    CHECK(doc.undo(doc.target()).committed && doc.undo(doc.target()).committed);
    CHECK(doc.redo(doc.target()).committed && doc.undo_layer() != added);
    same_layer(doc, doc.undo_layer().value(), replacement.ink());
}

void revision_checks() {
    constexpr auto high = std::uint64_t{1} << 63;
    for (bool reverse : {false, true}) {
        Document doc(23, 12, 10), other(23 + high, 12, 10);
        const auto t = doc.target();
        const auto left = candidate(doc), right = candidate(doc, {9, 4, 1, 65535});
        const auto& winner = reverse ? right : left;
        const auto& late = reverse ? left : right;
        refused(other.accept(winner), Verdict::Stale);
        CHECK(other.target().revision == 0 && other.layers().layer_count() == 2);
        CHECK(doc.accept(winner).committed);
        refused(doc.accept(late), Verdict::Stale);
        refused(doc.accept(winner), Verdict::Stale);
        CHECK(doc.undo_depth() == 1 && doc.layers().layer_count() == 3);
        same_layer(doc, doc.undo_layer().value(), winner.ink());
        CHECK(doc.undo(doc.target()).committed);
        refused(doc.accept(late), Verdict::Stale);
        CHECK(doc.target() == Target{t.document, 2, t.layer} && doc.redo_depth() == 1);
        const auto live = doc.target();
        const auto ready = candidate(doc);
        const auto reject = [&](Target target, Verdict reason) {
            const Dab tip{3, 4, 1, 1};
            CHECK(doc.check(target) == reason);
            CHECK(!doc.validate_proposal(target, {0, 0, 12, 10}, {&tip, 1}));
            refused(doc.undo(target), reason);
            refused(doc.redo(target), reason);
        };
        for (bool active : {false, true}) {
            if (active)
                CHECK(doc.ink(live, {Event::Begin, 9, {1, 1, 0, true}}).verdict == Verdict::Ready);
            reject({0, high, t.layer}, Verdict::Invalid);
            reject({t.document, 2, 0}, Verdict::Invalid);
            reject({t.document + high, 2, t.layer}, Verdict::Stale);
            reject({t.document, 2, t.layer + high}, Verdict::Stale);
            reject({t.document, high + 2, t.layer}, Verdict::Stale);
            reject({t.document, std::numeric_limits<std::uint64_t>::max(), t.layer}, Verdict::Stale);
            reject(t, Verdict::Stale);
            refused(doc.accept(late), Verdict::Stale);
        }
        reject(live, Verdict::Busy);
        refused(doc.accept(ready), Verdict::Busy);
        CHECK(doc.ink(live, {Event::Move, 9, {1, 1, 12345, true}}).verdict == Verdict::Ready);
        CHECK(doc.ink(live, {Event::Move, 9, {2, 1, 0, true}}).verdict == Verdict::Ready);
        refused(doc.accept(ready), Verdict::Busy);
        reject(live, Verdict::Busy);
        CHECK(doc.drawing() && selected(doc).alpha(1, 1) == 12345);
        CHECK(doc.ink(live, {Event::Cancel, 9}).verdict == Verdict::Ready);
        CHECK(doc.ink(live, {Event::Begin, 9, {1, 1, 0, true}}).verdict == Verdict::Ready);
        CHECK(!doc.ink(live, {Event::End, 9}).committed);
        CHECK(doc.target() == live && doc.layers().layer_count() == 2 && !selected(doc).tile_count());
        CHECK(!doc.undo_depth() && doc.redo_depth() == 1);
        if (reverse) {
            CHECK(doc.redo(live).committed);
            same_layer(doc, doc.undo_layer().value(), winner.ink());
            CHECK(doc.undo(doc.target()).committed);
            dot(doc, {4, 3, 1, true});
        } else {
            CHECK(doc.accept(ready).committed);
        }
        refused(doc.accept(ready), Verdict::Stale);
        refused(doc.redo(doc.target()), Verdict::Invalid);
        CHECK(doc.undo_depth() == 1 && !doc.redo_depth());
    }
}

void changing_target() {
    Document doc(24, 16, 10);
    const auto old = candidate(doc);
    dot(doc, {2, 3, 5, true});
    refused(doc.accept(old), Verdict::Stale);
    const auto a = doc.target().layer;
    CHECK(doc.create_layer(doc.target()) == Verdict::Ready);
    const auto b = doc.target().layer;
    const auto selected_b = candidate(doc);
    CHECK(doc.select_layer(doc.target(), a) == Verdict::Ready);
    refused(doc.accept(selected_b), Verdict::Stale);
    CHECK(doc.select_layer(doc.target(), b) == Verdict::Ready);
    refused(doc.accept(selected_b), Verdict::Stale);
    const auto visible = candidate(doc);
    const Dab dab{3, 4, 2, 31000};
    const auto validate = [&](Target base) {
        return doc.validate_proposal(base, {0, 0, 16, 10}, {&dab, 1});
    };
    CHECK(doc.set_visible(doc.target(), false) == Verdict::Ready);
    CHECK(!validate(doc.target()) && !validate(visible.target()));
    CHECK(doc.set_visible(doc.target(), true) == Verdict::Ready);
    refused(doc.accept(visible), Verdict::Stale);
    const auto opaque = candidate(doc);
    CHECK(doc.set_opacity(doc.target(), 0) == Verdict::Ready);
    CHECK(!validate(doc.target()));
    CHECK(doc.set_opacity(doc.target(), 65535) == Verdict::Ready);
    refused(doc.accept(opaque), Verdict::Stale);
    const auto unlocked = candidate(doc);
    CHECK(doc.set_locked(doc.target(), true) == Verdict::Ready);
    const auto locked = doc.target();
    CHECK(doc.locked(b) && !doc.locked(a) && !validate(locked));
    CHECK(doc.set_locked(locked, true) == Verdict::Ready && doc.target() == locked);
    CHECK(doc.set_locked(unlocked.target(), false) == Verdict::Stale);
    refused(doc.accept(unlocked), Verdict::Stale);
    refused(doc.ink(locked, {Event::Begin, 0, {3, 3, 1, true}}), Verdict::Invalid);
    CHECK(doc.set_locked(locked, false) == Verdict::Ready);
    refused(doc.accept(unlocked), Verdict::Stale);
    CHECK(doc.target().revision == unlocked.target().revision + 2);
    CHECK(doc.layers().layer_count() == 3 && doc.undo_depth() == 1 && !doc.redo_depth());
    const auto branch = [&](auto change) {
        CHECK(doc.accept(candidate(doc)).committed && doc.undo(doc.target()).committed);
        const auto t = doc.target();
        CHECK(doc.set_opacity(t, -1) == Verdict::Invalid && doc.redo_depth() == 1);
        CHECK(change(t) == Verdict::Ready);
        CHECK(!doc.redo_depth() && doc.target().revision == t.revision + 1);
    };
    branch([&](Target t) { return doc.set_opacity(t, 12345); });
    branch([&](Target t) { return doc.create_layer(t); });
    branch([&](Target t) { return doc.set_visible(t, false); });
}

void interrupted_history() {
    constexpr Sample path[]{{4, 4, 0, true}, {4, 4, 25000, true}, {28, 4, 0, true},
                            {52, 4, 25000, true}, {-1, 4, 9000, true}, {130, 6, 15000, true},
                            {52, 5, 6000, false}, {4, 4, 25000, true}};
    for (bool foreign : {false, true}) {
        Document doc(32, 133, 11, {.max_edits = 2});
        dot(doc, {4, 4, 11000, true});
        const Canvas original = selected(doc);
        const auto prior = candidate(doc);
        CHECK(doc.accept(prior).committed && doc.undo(doc.target()).committed);
        const auto bytes = doc.history_bytes();
        // Cancel at every prefix, including after all samples. Only the last run commits.
        for (std::size_t cut = 1; cut <= std::size(path) + 1; ++cut) {
            const auto t = doc.target();
            const auto ready = candidate(doc);
            Bounds painted;
            for (std::size_t i = 0; i < cut && i < std::size(path); ++i) {
                const bool other = foreign && i == 2;
                const auto r = doc.ink(t, {i ? Event::Move : Event::Begin, other ? 7u : 6u, path[i]});
                if (other) refused(r, Verdict::Busy);
                else CHECK(r.verdict == Verdict::Ready && !r.committed);
                painted.include(r.damage);
                CHECK(doc.drawing() && doc.pending_bytes() && doc.history_bytes() == bytes);
                CHECK(doc.undo_depth() == 1 && doc.redo_depth() == 1 && doc.target() == t);
                refused(doc.accept(ready), Verdict::Busy);
                refused(doc.undo(t), Verdict::Busy);
                refused(doc.redo(t), Verdict::Busy);
                if (i == 3) {
                    CHECK((selected(doc).alpha(28, 4) > 0) == foreign);
                    CHECK(selected(doc).alpha(4, 4) > 11000 && selected(doc).alpha(52, 4) == 25000);
                }
            }
            if (cut <= std::size(path)) {
                const auto cancel = doc.ink(t, {Event::Cancel, 6});
                CHECK(cancel.verdict == Verdict::Ready && !cancel.committed);
                CHECK(same_area(cancel.damage, painted) && doc.target() == t);
                CHECK(!doc.pending_bytes() && !doc.drawing() && !doc.saved_tile_count());
                CHECK(doc.history_bytes() == bytes && doc.undo_layer() == t.layer);
                CHECK(doc.undo_depth() == 1 && doc.redo_depth() == 1 && doc.layers().layer_count() == 2);
                same_ink(doc, original);
                CHECK(doc.redo(t).committed);
                same_layer(doc, doc.undo_layer().value(), prior.ink());
                CHECK(doc.undo(doc.target()).committed);
            } else {
                CHECK(doc.ink(t, {Event::End, 6}).committed);
                CHECK(doc.undo_depth() == 2 && !doc.redo_depth() && !doc.pending_bytes());
                refused(doc.accept(ready), Verdict::Stale);
                const auto undo = doc.undo(doc.target());
                CHECK(undo.committed && same_area(undo.damage, painted));
                CHECK(doc.target().revision == t.revision + 2 && !doc.saved_tile_count());
                same_ink(doc, original);
            }
        }
    }
}

void mixed_history(std::size_t retained) {
    Document doc(25, 70, 16, {.max_edits = retained});
    const bool keep_original_dot = retained == 5;
    const bool keep_first_adoption = retained >= 4;
    const auto root = doc.target().layer;
    const auto choose = [&](LayerId id) {
        CHECK(doc.select_layer(doc.target(), id) == Verdict::Ready);
    };
    const auto step = [&](bool redo) {
        const auto t = doc.target();
        const auto bytes = doc.history_bytes();
        const auto result = redo ? doc.redo(t) : doc.undo(t);
        CHECK(result.verdict == Verdict::Ready && result.committed && !result.damage.empty());
        CHECK(doc.target().revision == t.revision + 1 && doc.history_bytes() == bytes);
        CHECK(doc.undo_depth() + doc.redo_depth() == retained);
    };
    dot(doc, {5, 5, 20000, true});
    const Canvas original = selected(doc);
    const auto one = candidate(doc);
    CHECK(doc.accept(one).committed);
    auto p = doc.undo_layer().value();
    choose(p);
    const Sample points[]{{3, 4, 5000, true}, {6, 4, 0, true}, {4, 4, 23000, true}};
    CHECK(doc.ink(doc.target(), {Event::Begin, 1, points[0]}).verdict == Verdict::Ready);
    CHECK(doc.ink(doc.target(), {Event::Move, 1, points[1]}).verdict == Verdict::Ready);
    CHECK(doc.ink(doc.target(), {Event::End, 1, points[2]}).committed);
    Canvas drawn = one.ink();
    draw_stroke(drawn, {}, points);
    same_ink(doc, drawn);
    const auto two = candidate(doc, {64, 9, 3, 52000});
    CHECK(doc.accept(two).committed);
    auto q = doc.undo_layer().value();
    choose(q);
    CHECK(doc.set_locked(doc.target(), true) == Verdict::Ready);
    choose(root);
    refused(doc.undo(doc.target()), Verdict::Invalid);
    CHECK(doc.undo_layer() == q && !doc.redo_depth());
    choose(q);
    CHECK(doc.set_locked(doc.target(), false) == Verdict::Ready);
    dot(doc, {63, 8, 33000, true}, keep_original_dot ? 0 : 1);
    const Canvas top = selected(doc);
    CHECK(doc.set_opacity(doc.target(), 12345) == Verdict::Ready);
    CHECK(doc.create_layer(doc.target()) == Verdict::Ready);
    const auto extra = doc.target().layer;
    for (int cycle = 0; cycle < 2; ++cycle) {
        choose(q);
        step(false);
        same_ink(doc, two.ink());
        step(false);
        CHECK(doc.target().layer == p);
        same_ink(doc, drawn);
        step(false);
        same_ink(doc, one.ink());
        if (keep_first_adoption) {
            step(false);
            CHECK(doc.target().layer == root);
        }
        same_layer(doc, root, original);
        if (keep_original_dot) {
            step(false);
            CHECK(!selected(doc).tile_count());
        }
        CHECK(doc.layers().layer_count() == (keep_first_adoption ? 3u : 4u));
        CHECK(!doc.undo_depth() && doc.redo_depth() == retained);
        refused(doc.undo(doc.target()), Verdict::Invalid);
        choose(extra); // Selection is independent of the history cursor.
        const auto t = doc.target();
        CHECK(doc.set_visible(t, true) == Verdict::Ready && doc.set_opacity(t, 65535) == Verdict::Ready);
        CHECK(doc.target() == t && doc.redo_depth() == retained);
        if (keep_original_dot) step(true);
        same_layer(doc, root, original);
        if (keep_first_adoption) {
            step(true);
            CHECK(doc.undo_layer() != p);
            p = doc.undo_layer().value();
        }
        same_layer(doc, p, one.ink());
        step(true);
        same_layer(doc, p, drawn);
        step(true);
        CHECK(doc.undo_layer() != q);
        q = doc.undo_layer().value();
        same_layer(doc, q, two.ink());
        step(true);
        same_layer(doc, q, top);
        CHECK(doc.target().layer == extra && !selected(doc).tile_count());
        CHECK(doc.layers().layer_at(2).id == p && doc.layers().layer_at(3).id == q);
        CHECK(doc.layers().layer_at(3).opacity == 12345 && doc.layers().layer_at(4).id == extra);
        CHECK(doc.undo_depth() == retained && !doc.redo_depth());
    }
}

void history_limits() {
    constexpr Sample tip{8, 8, 11000, true};
    constexpr Dab wide{64, 64, 3, 32000};
    Document probe(33, 130, 70);
    dot(probe, tip);
    const auto one = probe.history_bytes();
    CHECK(one >= Canvas::tile_bytes() && probe.accept(candidate(probe, wide)).committed);
    const auto four = probe.history_bytes() - one;
    CHECK(four >= 4 * Canvas::tile_bytes());

    for (auto limit : {HistoryLimits{0, one}, HistoryLimits{1, 0}, HistoryLimits{1, 1}}) {
        Document doc(34, 130, 70, limit);
        const auto t = doc.target();
        exceeded(doc.ink(t, {Event::Begin, 1, tip}));
        exceeded(doc.accept(candidate(doc)));
        CHECK(doc.target() == t && !doc.drawing() && !doc.pending_bytes() && !doc.history_bytes());
    }

    Document full(38, 130, 70, {3, four});
    for (int i = 0; i < 3; ++i) dot(full, tip);
    const Canvas lower = selected(full);
    CHECK(full.saved_tile_count() == 2 && full.accept(candidate(full, wide)).committed);
    CHECK(!full.saved_tile_count() && full.undo_depth() == 1 && full.history_bytes() == four);
    CHECK(full.undo(full.target()).committed && !full.undo_depth());
    same_ink(full, lower);

    for (auto cap : {four - 1, four}) {
        Document doc(35, 130, 70, {.max_bytes = cap});
        dot(doc, tip);
        const Canvas original = selected(doc);
        const auto small = candidate(doc);
        CHECK(doc.accept(small).committed && doc.undo(doc.target()).committed);
        const auto t = doc.target();
        const auto bytes = doc.history_bytes();
        const auto large = candidate(doc, wide);
        const auto unchanged = [&] {
            CHECK(doc.target() == t && !doc.drawing() && doc.layers().layer_count() == 2);
            CHECK(doc.undo_depth() == 1 && doc.redo_depth() == 1 && doc.undo_layer() == t.layer);
            CHECK(doc.history_bytes() == bytes && !doc.pending_bytes() && !doc.saved_tile_count());
            same_ink(doc, original);
        };
        // Same tile, separate segments. Neither Move nor a final point may leave a partial line.
        for (Event terminal : {Event::Move, Event::End}) {
            auto part = doc.ink(t, {Event::Begin, 3, tip});
            CHECK(part.verdict == Verdict::Ready && selected(doc).alpha(8, 8) > tip.pressure);
            const auto area = part.damage;
            for (std::size_t n = 1; n <= 3; ++n) {
                CHECK(doc.saved_tile_count() == n && doc.pending_bytes() >= n * Canvas::tile_bytes());
                CHECK(doc.pending_bytes() <= cap && doc.history_bytes() == bytes);
                CHECK(doc.ink(t, {Event::Move, 3, {8, 8, 0, true}}).verdict == Verdict::Ready);
                part = doc.ink(t, {n == 3 ? terminal : Event::Move, 3, tip});
                if (n < 3) CHECK(part.verdict == Verdict::Ready);
            }
            exceeded(part, area);
            unchanged();
        }
        if (cap < four) {
            exceeded(doc.accept(large));
            unchanged();
            CHECK(doc.redo(t).committed && doc.history_bytes() == bytes);
            same_layer(doc, doc.undo_layer().value(), small.ink());
            CHECK(doc.undo(doc.target()).committed && doc.undo(doc.target()).committed);
            CHECK(!selected(doc).tile_count() && doc.redo_depth() == 2);
        } else {
            CHECK(doc.accept(large).committed);
            const auto added = doc.undo_layer().value();
            CHECK(doc.undo_depth() == 1 && !doc.redo_depth() && doc.history_bytes() == cap);
            CHECK(doc.undo(doc.target()).committed && doc.history_bytes() == cap);
            CHECK(!doc.undo_depth() && doc.redo_depth() == 1 && doc.layers().layer_count() == 2);
            same_ink(doc, original);
            CHECK(doc.redo(doc.target()).committed && doc.history_bytes() == cap);
            CHECK(doc.undo_layer() != added && doc.layers().layer_at(2).id == doc.undo_layer());
            same_layer(doc, doc.undo_layer().value(), large.ink());
        }
    }

    Document tight(36, 130, 70, {.max_bytes = one});
    const auto t = tight.target();
    const auto down = tight.ink(t, {Event::Begin, 1, tip});
    CHECK(down.verdict == Verdict::Ready && tight.pending_bytes() == one);
    for (int i = 0; i < 4096; ++i) {
        const auto repeat = tight.ink(t, {Event::Move, 1, tip});
        CHECK(repeat.verdict == Verdict::Ready && repeat.damage.empty() && tight.pending_bytes() == one);
    }
    CHECK(tight.ink(t, {Event::End, 1}).committed && tight.history_bytes() == one);
    const auto next = tight.target();
    CHECK(tight.ink(next, {Event::Begin, 1, tip}).verdict == Verdict::Ready);
    // Extra replay storage alone exceeds the limit, without touching another tile.
    exceeded(tight.ink(next, {Event::Move, 1, {8, 8, 18000, true}}), down.damage);
    CHECK(tight.target() == next && selected(tight).alpha(8, 8) == tip.pressure);
    CHECK(tight.history_bytes() == one && !tight.saved_tile_count());
    dot(tight, tip, 1);
    CHECK(tight.saved_tile_count() == 1 && tight.undo(tight.target()).committed);
    CHECK(!tight.saved_tile_count() && !tight.undo_depth() && selected(tight).alpha(8, 8) == tip.pressure);
    CHECK(tight.set_locked(tight.target(), true) == Verdict::Ready);
    CHECK(!tight.redo_depth() && !tight.history_bytes());
}

void replay_storage() {
    // 1,025 distinct consecutive inputs in one tile force a buffer replacement.
    auto cap = std::numeric_limits<std::size_t>::max();
    for (bool short_by_one : {false, true}) {
        Document doc(39, 16, 16, {1, cap});
        const auto t = doc.target();
        Bounds painted;
        for (int i = 0; i <= 1024; ++i) {
            const Sample s{6, 6, static_cast<std::uint16_t>(9000 + i), true};
            const auto r = doc.ink(t, {i ? Event::Move : Event::Begin, 1, s});
            if (short_by_one && i == 1024) {
                exceeded(r, painted);
                CHECK(doc.target() == t && !doc.pending_bytes() && !doc.history_bytes());
                CHECK(!selected(doc).tile_count());
            } else {
                CHECK(r.verdict == Verdict::Ready && doc.pending_bytes() <= cap);
                painted.include(r.damage);
            }
        }
        if (short_by_one) continue;
        CHECK(doc.pending_bytes() >= Canvas::tile_bytes() + (1024 + 2048) * sizeof(Sample));
        cap = doc.pending_bytes() - 1;
        CHECK(doc.ink(t, {Event::End, 1}).committed && doc.history_bytes() == cap + 1);
        CHECK(doc.undo(doc.target()).committed && doc.redo(doc.target()).committed);
        CHECK(selected(doc).alpha(6, 6) == 10024);
    }
}

void count_eviction() {
    for (HistoryLimits limits : {HistoryLimits{}, HistoryLimits{.max_edits = 2}}) {
        Document doc(37, 32, 24, limits);
        const auto cap = doc.history_limits().max_edits;
        Canvas retained(32, 24);
        for (std::size_t i = 0; i < cap + 3; ++i) {
            dot(doc, {5, 5, 450, true}, i >= cap ? 1 : 0);
            if (i == 2) retained = selected(doc);
            CHECK(doc.saved_tile_count() == (i < cap ? i : cap));
            CHECK(doc.history_bytes() <= limits.max_bytes && !doc.pending_bytes());
        }
        const Canvas last = selected(doc);
        const auto bytes = doc.history_bytes();
        for (std::size_t i = 0; i < cap; ++i) {
            CHECK(doc.undo(doc.target()).committed && doc.history_bytes() == bytes);
            CHECK(doc.saved_tile_count() == cap - i - 1);
        }
        refused(doc.undo(doc.target()), Verdict::Invalid);
        same_ink(doc, retained);
        for (std::size_t i = 0; i < cap; ++i) {
            CHECK(doc.redo(doc.target()).committed && doc.history_bytes() == bytes);
            CHECK(doc.saved_tile_count() == i + 1);
        }
        same_ink(doc, last);
    }
}

void sparse_history() {
    Document doc(1, 32768, 32768, {.max_edits = 385});
    for (int i = 0; i < 128; ++i)
        dot(doc, {16 + 128 * i, 16 + 128 * i, 10000, true});
    CHECK(selected(doc).tile_count() == 128 && !doc.saved_tile_count());
    const auto t = doc.target();
    CHECK(doc.ink(t, {Event::Begin, 1, {16, 16, 7000, true}}).verdict == Verdict::Ready);
    for (int i = 0; i < 200; ++i)
        CHECK(doc.ink(t, {Event::Move, 1, {16 + i % 20, 16, 23000, true}}).verdict == Verdict::Ready);
    CHECK(doc.saved_tile_count() == 1 && doc.undo_depth() == 128);
    CHECK(doc.ink(t, {Event::End, 1}).committed && doc.saved_tile_count() == 1);
    CHECK(doc.ink(doc.target(), {Event::Begin, 1, {16, 16, 22000, true}}).verdict == Verdict::Ready);
    CHECK(doc.saved_tile_count() == 2 && doc.undo_depth() == 129);
    CHECK(doc.ink(doc.target(), {Event::Cancel, 1}).verdict == Verdict::Ready);
    CHECK(doc.saved_tile_count() == 1 && doc.undo_depth() == 129);
    // Force growth of the canvas tile map while the old rollback data is live.
    for (int i = 0; i < 256; ++i) dot(doc, {16 + 64 * i, 32767, 1, true});
    CHECK(selected(doc).tile_count() == 384 && doc.undo_depth() == 385);
    for (int i = 0; i < 257; ++i) CHECK(doc.undo(doc.target()).committed);
    CHECK(!doc.saved_tile_count() && selected(doc).tile_count() == 128);
    CHECK(selected(doc).alpha(16, 16) == 10000 && !selected(doc).alpha(30, 16));
    while (doc.undo_depth()) CHECK(doc.undo(doc.target()).committed);
    CHECK(selected(doc).tile_count() == 0 && doc.target().revision == 770);
    CHECK(doc.redo_depth() == 385);
    while (doc.redo_depth()) CHECK(doc.redo(doc.target()).committed);
    CHECK(selected(doc).tile_count() == 384 && doc.target().revision == 1155);
    CHECK(doc.undo_depth() == 385 && doc.saved_tile_count() == 1);
}
} // namespace
} // namespace slopigment::studio::core

int main() {
    using namespace slopigment::studio::core;
    try {
        input_and_ownership();
        transaction_boundaries();
        targets_and_layers();
        proposal_limits();
        separate_layer();
        replace_review();
        revision_checks();
        changing_target();
        interrupted_history();
        mixed_history(5);
        mixed_history(4);
        mixed_history(3);
        history_limits();
        replay_storage();
        count_eviction();
        sparse_history();
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
    std::cout << "PASS input, proposals, revisions, layers, interruptions and bounded undo/redo\n";
}
