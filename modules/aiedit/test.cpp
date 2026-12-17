// SPDX-License-Identifier: Apache-2.0
#include "modules/aiedit/module.hpp"
#include "modules/integration/module.hpp"
#include "test_support.hpp"
#include <algorithm>
#include <array>
#include <climits>
#include <cstdint>
#include <limits>
#include <vector>

namespace {
using namespace slopigment;
using namespace slopigment::studio;
using namespace slopigment::studio::aiedit;
using Pixels = std::vector<Rgba8>;
constexpr Target initial{17, 0, 7};
constexpr Rgba8 black{0, 0, 0, 255};
constexpr Rgba8 clear_red{255, 0, 0, 0};

bool same(Bounds a, Bounds b) {
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

struct SavedLayer {
    LayerId id;
    bool visible, locked;
    std::uint16_t opacity;
    Pixels pixels;
    bool operator==(const SavedLayer&) const = default;
};

struct Snapshot {
    Target target;
    std::size_t undo, redo, bytes;
    std::vector<SavedLayer> layers;
    bool operator==(const Snapshot&) const = default;
};

Snapshot save(const Document& doc) {
    Snapshot result{doc.target(), doc.undo_depth(), doc.redo_depth(), doc.history_bytes(), {}};
    for (std::size_t i = 0; i < doc.layer_count(); ++i) {
        const auto layer = doc.layer_at(i);
        const auto pixels = layer.image.pixels;
        result.layers.push_back({layer.info.id, layer.info.visible, layer.locked, layer.info.opacity,
                                 {pixels.begin(), pixels.end()}});
    }
    return result;
}

Review review(Document& doc, ImageView reply) {
    const auto input = doc.prepare(doc.target());
    CHECK(input);
    CHECK(doc.receive(input->id, input->target, reply) == Verdict::Ready);
    const auto view = doc.compare(input->id);
    CHECK(view);
    return view->review;
}

void whole_layer() {
    const Pixels paper(6, {255, 255, 255, 255}), other(6, {10, 200, 1, 99});
    Pixels original{black, {2, 8, 19, 127}, {45, 66, 80, 0}, black, {8, 7, 6, 5}, black};
    const Pixels next{clear_red, {2, 8, 20, 127}, {45, 13, 80, 0},
                      {0, 0, 0, 33}, {8, 7, 6, 255}, {0, 1, 0, 255}};
    const std::array layers{
        LayerView{{12}, {3, 2, paper}, true}, LayerView{{7, true, 41000}, {3, 2, original}},
        LayerView{{3, false}, {3, 2, other}}};
    Document doc(initial, layers);
    const auto before = save(doc);
    auto request = doc.prepare(initial);
    CHECK(request && request->target == initial && same(request->region, {0, 0, 3, 2}));
    CHECK(request->pixels == original && request->mask.empty());
    original.clear();
    request->pixels.clear();
    const auto id = request->id;
    CHECK(id && !doc.prepare(initial) && !doc.compare(id) && !doc.reject(id));
    auto reply = next;
    CHECK(doc.receive(id, initial, {3, 2, reply}) == Verdict::Ready);
    reply.clear();
    CHECK(doc.receive(id, initial, {3, 2, other}) == Verdict::Invalid);
    CHECK(!doc.accept({id, initial, 1}).committed);
    const auto comparison = doc.compare(id);
    CHECK(comparison && comparison->original.width == 3 && comparison->original.height == 2);
    CHECK(std::ranges::equal(comparison->original.pixels, before.layers[1].pixels));
    CHECK(std::ranges::equal(comparison->proposed.pixels, next));
    CHECK(std::ranges::equal(comparison->difference, std::array{255, 1, 53, 222, 250, 1}));
    CHECK(comparison->diff.changed == 6 && comparison->diff.selected == 6);
    CHECK(comparison->diff.removed == 1 && same(comparison->diff.bounds, {0, 0, 3, 2}));
    const auto again = doc.compare(id);
    CHECK(again && !doc.accept(comparison->review).committed);
    CHECK(save(doc) == before);

    const auto token = again->review;
    const auto accepted = doc.accept(token);
    CHECK(accepted.committed && same(accepted.damage, {0, 0, 3, 2}));
    CHECK(!doc.accept(token).committed && !doc.cancel(id) && !doc.compare(id));
    auto expected = before;
    expected.target.revision = 1;
    expected.undo = 1;
    expected.bytes = 24;
    expected.layers[1].visible = false;
    expected.layers.insert(expected.layers.begin() + 2, {13, true, false, 41000, next});
    CHECK(save(doc) == expected);
    CHECK(!doc.prepare(doc.target())); // previous selection is now hidden

    const auto undo = doc.undo(doc.target());
    CHECK(undo.committed && same(undo.damage, accepted.damage));
    auto restored = before;
    restored.target.revision = 2;
    restored.redo = 1;
    restored.bytes = 24;
    CHECK(save(doc) == restored && !doc.undo(doc.target()).committed);
    CHECK(doc.redo(doc.target()).committed);
    expected.target.revision = 3;
    expected.layers[2].id = 14;
    CHECK(save(doc) == expected && !doc.redo(doc.target()).committed);
}

void masked_crop() {
    Pixels original(24, black);
    original[0] = {29, 35, 255, 0};
    original[10] = {80, 0, 55, 9};
    const Bounds crop{1, 1, 5, 3};
    std::array<std::uint8_t, 8> coverage{0, 128, 255, 0, 255, 1, 254, 0};
    Document doc(initial, {6, 4, original});
    const auto before = save(doc);
    auto req = doc.prepare(initial, {crop, coverage});
    CHECK(req && std::ranges::equal(req->mask, coverage) && same(req->region, crop));
    CHECK(req->pixels == Pixels({{}, black, black, {}, black, black, black, {}}));
    // Mutating either caller's copy cannot widen the approved mask.
    coverage.fill(255);
    req->mask.clear();
    Pixels reply(8, clear_red);
    reply[4] = black;
    CHECK(doc.receive(req->id, initial, {4, 2, reply}) == Verdict::Ready);
    const auto view = doc.compare(req->id);
    CHECK(view && view->diff.selected == 5 && view->diff.changed == 4);
    CHECK(view->diff.removed == 1 && same(view->diff.bounds, {2, 1, 4, 3}));
    auto expected = original;
    expected[8].a = 127;
    expected[9] = clear_red;
    expected[14].a = 254;
    expected[15].a = 1;
    CHECK(std::ranges::equal(view->proposed.pixels, expected));
    for (std::size_t i = 0; i < expected.size(); ++i)
        CHECK(view->difference[i] == original[i].a - expected[i].a);
    CHECK(save(doc) == before);
    CHECK(doc.accept(view->review).committed);
    CHECK(std::ranges::equal(doc.layer_at(0).image.pixels, original));
    CHECK(std::ranges::equal(doc.layer_at(1).image.pixels, expected));
    CHECK(doc.undo(doc.target()).committed);
    CHECK(std::ranges::equal(doc.layer_at(0).image.pixels, original));
    CHECK(doc.redo(doc.target()).committed);
    CHECK(std::ranges::equal(doc.layer_at(1).image.pixels, expected));
}

void coverage_ramp() {
    // Independent rounding check: the chosen integer is within half a unit
    // of the exact rational value. A half-unit tie must round up.
    const auto nearest = [](int value, int numerator, int denominator) {
        const int error = 2 * (value * denominator - numerator);
        CHECK(-denominator < error && error <= denominator);
    };
    const std::array from{black, clear_red, Rgba8{4, 66, 234, 111}, Rgba8{3, 4, 5, 0}};
    const std::array to{clear_red, black, Rgba8{255, 0, 77, 173}, clear_red};
    for (std::size_t c = 0; c < from.size(); ++c) {
        Pixels original(256, from[c]), reply(256, to[c]);
        std::array<std::uint8_t, 256> ramp{};
        for (std::size_t j = 0; j < ramp.size(); ++j) ramp[j] = static_cast<std::uint8_t>(j);
        Document doc(initial, {256, 1, original});
        const auto req = doc.prepare(initial, {{}, ramp});
        CHECK(req && doc.receive(req->id, initial, {256, 1, reply}) == Verdict::Ready);
        const auto view = doc.compare(req->id);
        CHECK(view && view->diff.selected == 255);
        const auto pixels = view->proposed.pixels;
        CHECK(pixels.front() == from[c] && pixels.back() == to[c]);
        for (int m = 1; m < 255; ++m) {
            const int a = from[c].a * (255 - m), b = to[c].a * m;
            const auto p = pixels[static_cast<std::size_t>(m)];
            nearest(p.a, a + b, 255);
            if (!a && !b) { CHECK(p == from[c]); continue; }
            nearest(p.r, from[c].r * a + to[c].r * b, a + b);
            nearest(p.g, from[c].g * a + to[c].g * b, a + b);
            nearest(p.b, from[c].b * a + to[c].b * b, a + b);
        }
    }
}

void validation() {
    const Pixels pixels(6, black), erase(2, clear_red);
    const ImageView original{3, 2, pixels};
    CHECK(rejects([&] { Document bad({0, 0, 7}, original); }));
    CHECK(rejects([&] { Document bad({17, 0, 0}, original); }));
    CHECK(rejects([&] { Document bad(initial, {INT_MAX, INT_MAX, pixels}); }));
    CHECK(rejects([&] { Document bad(initial, {0, 2, pixels}); }));
    CHECK(rejects([&] { Document bad(initial, {3, 3, pixels}); }));
    CHECK(rejects([&] { Document bad(initial, original, {.max_pixels = 5}); }));
    const LayerView layer{{7}, original};
    CHECK(rejects([&] { Document bad(initial, std::array{layer, layer}); }));
    CHECK(rejects([&] { Document bad({17, 0, 5}, std::array{layer}); }));
    for (const auto input : {LayerView{{7, false}, original}, LayerView{{7, true, 0}, original},
                             LayerView{{7}, original, true}}) {
        Document doc(initial, std::array{input});
        CHECK(doc.check(initial) == Verdict::Invalid && !doc.prepare(initial));
    }

    Document doc(initial, original);
    const auto before = save(doc);
    for (const auto b : {Bounds{}, Bounds{1, 0, 0, 1}, Bounds{-1, 0, 2, 1}, Bounds{0, -1, 1, 1},
                         Bounds{1, 1, 4, 2}, Bounds{0, 1, 1, 3}, Bounds{INT_MIN, 0, INT_MAX, 1}})
        CHECK(!doc.prepare(initial, {b, {}}));
    const Bounds crop{1, 1, 3, 2};
    const std::array<std::uint8_t, 3> mask{0, 0, 255};
    for (std::size_t n = 0; n <= mask.size(); ++n)
        CHECK(!doc.prepare(initial, {crop, std::span{mask}.first(n)}));
    const auto request = doc.prepare(initial, {crop, {}});
    CHECK(request && request->pixels == Pixels(2, black));
    const auto id = request->id;
    for (const auto bad : {ImageView{2, 1, {}}, ImageView{2, 1, pixels}, ImageView{1, 2, erase},
                           ImageView{INT_MIN, INT_MAX, erase}, original})
        CHECK(doc.receive(id, initial, bad) == Verdict::Invalid);
    const ImageView valid{2, 1, erase};
    CHECK(doc.receive(0, initial, valid) == Verdict::Invalid);
    CHECK(doc.receive(id, {}, valid) == Verdict::Invalid);
    for (auto wrong : {Target{18, 0, 7}, Target{17, 1, 7}, Target{17, 0, 6}}) {
        CHECK(doc.check(wrong) == Verdict::Stale && !doc.prepare(wrong));
        CHECK(doc.receive(id, wrong, valid) == Verdict::Stale);
    }
    CHECK(doc.receive(id, initial, valid) == Verdict::Ready);
    const auto comparison = doc.compare(id);
    CHECK(comparison && comparison->diff.changed == 2 && same(comparison->diff.bounds, crop));
    CHECK(std::ranges::equal(comparison->proposed.pixels,
                             Pixels{black, black, black, black, clear_red, clear_red}));
    CHECK(doc.reject(id) && !doc.reject(id));
    CHECK(doc.receive(id, initial, valid) == Verdict::Invalid);
    CHECK(!doc.accept(comparison->review).committed && save(doc) == before);
    auto delayed = doc.prepare(initial);
    CHECK(delayed && doc.cancel(delayed->id) && !doc.cancel(delayed->id));
    const auto current = doc.prepare(initial);
    CHECK(current && current->id != delayed->id);
    CHECK(doc.receive(delayed->id, initial, original) == Verdict::Invalid);
    CHECK(doc.receive(current->id, initial, original) == Verdict::Ready);
    const auto unchanged = doc.compare(current->id);
    CHECK(unchanged && unchanged->diff.changed == 0 && unchanged->diff.bounds.empty());
    CHECK(!doc.accept(unchanged->review).committed && doc.reject(current->id));
    CHECK(save(doc) == before);
}

void guards() {
    const Pixels original(4, black), erase(4, clear_red);
    const ImageView reply{2, 2, erase};
    Document doc(initial, {2, 2, original});
    const auto before = save(doc);
    doc.set_drawing(true);
    CHECK(doc.check(initial) == Verdict::Busy && !doc.prepare(initial));
    CHECK(doc.check({}) == Verdict::Invalid && doc.check({17, 1, 7}) == Verdict::Stale);
    CHECK(doc.set_locked(initial, true) == Verdict::Busy);
    doc.set_drawing(false);
    const auto request = doc.prepare(initial);
    CHECK(request);
    doc.set_drawing(true);
    CHECK(doc.receive(request->id, initial, reply) == Verdict::Busy);
    doc.set_drawing(false);
    CHECK(doc.receive(request->id, initial, reply) == Verdict::Ready);
    const auto first = doc.compare(request->id);
    CHECK(first);
    doc.set_drawing(true);
    CHECK(!doc.compare(request->id) && doc.accept(first->review).verdict == Verdict::Busy);
    doc.set_drawing(false);
    CHECK(!doc.accept(first->review).committed && save(doc) == before);
    const auto second = doc.compare(request->id);
    CHECK(second && doc.accept(second->review).committed);
    const auto accepted = save(doc);
    doc.set_drawing(true);
    CHECK(doc.undo(initial).verdict == Verdict::Stale);
    CHECK(doc.undo(doc.target()).verdict == Verdict::Busy);
    CHECK(doc.redo(doc.target()).verdict == Verdict::Busy && save(doc) == accepted);
    doc.set_drawing(false);
    const auto added = doc.layer_at(1).info.id;
    CHECK(doc.select_layer(doc.target(), added) == Verdict::Ready);
    auto token = review(doc, {2, 2, original});
    CHECK(doc.set_locked(doc.target(), true) == Verdict::Ready);
    const auto locked = save(doc);
    CHECK(doc.accept(token).verdict == Verdict::Stale);
    CHECK(doc.check(doc.target()) == Verdict::Invalid && !doc.compare(token.id));
    CHECK(!doc.undo(doc.target()).committed && save(doc) == locked);
    CHECK(doc.cancel(token.id) && doc.set_locked(doc.target(), false) == Verdict::Ready);
    token = review(doc, {2, 2, original});
    CHECK(doc.select_layer(doc.target(), initial.layer) == Verdict::Ready);
    CHECK(doc.select_layer(doc.target(), added) == Verdict::Ready);
    CHECK(doc.accept(token).verdict == Verdict::Stale && doc.reject(token.id));
    token = review(doc, {2, 2, original});
    CHECK(doc.undo(doc.target()).committed); // the old comparison cannot revive the layer
    CHECK(doc.accept(token).verdict == Verdict::Stale && doc.cancel(token.id));
    CHECK(doc.set_locked(doc.target(), true) == Verdict::Ready);
    CHECK(!doc.redo(doc.target()).committed);
    CHECK(doc.set_locked(doc.target(), false) == Verdict::Ready && doc.redo(doc.target()).committed);
}

void budgets_and_branching() {
    const Pixels original(6, black), first(6, clear_red), second(6, {1, 7, 3, 70});
    const std::array<std::uint8_t, 6> mask{255, 255, 255, 255, 255, 255};
    const ImageView image{3, 2, original}, a{3, 2, first}, b{3, 2, second};
    Document small(initial, image, {6, 35});
    CHECK(!small.prepare(initial, {{}, mask}));
    CHECK(small.prepare(initial));
    const auto base = small.storage_bytes();
    const auto peak = base + 36 + sizeof(Request) + sizeof(ImageView) + 24 + 6 + 24;
    CHECK(rejects([&] { Document bad(initial, image, {.max_working_bytes = base - 1}); }));
    Document tight(initial, image, {.max_working_bytes = peak - 1});
    CHECK(!tight.prepare(initial, {{}, mask}));
    Document exact(initial, image, {.max_working_bytes = peak});
    CHECK(exact.prepare(initial, {{}, mask}));
    for (const auto budget : {core::HistoryLimits{0, 24}, core::HistoryLimits{1, 23}}) {
        Document doc(initial, image, {6, 36, budget});
        const auto before = save(doc);
        const auto token = review(doc, a);
        CHECK(doc.accept(token).history_limit_exceeded);
        CHECK(doc.compare(token.id) && save(doc) == before);
    }
    Document doc(initial, image, {6, 36, {2, 48}});
    const auto req = doc.prepare(initial, {{}, mask});
    CHECK(req && doc.receive(req->id, initial, a) == Verdict::Ready);
    const auto view = doc.compare(req->id);
    CHECK(view && doc.accept(view->review).committed);
    CHECK(doc.select_layer(doc.target(), doc.layer_at(1).info.id) == Verdict::Ready);
    CHECK(doc.accept(review(doc, b)).committed);
    CHECK(doc.select_layer(doc.target(), doc.layer_at(2).info.id) == Verdict::Ready);
    const auto full = save(doc);
    auto token = review(doc, image);
    CHECK(doc.accept(token).history_limit_exceeded && save(doc) == full && doc.reject(token.id));
    CHECK(doc.undo(doc.target()).committed && doc.undo(doc.target()).committed);
    CHECK(doc.layer_count() == 1 && doc.redo_depth() == 2 && doc.history_bytes() == 48);
    CHECK(doc.redo(doc.target()).committed && doc.redo(doc.target()).committed);
    CHECK(doc.layer_count() == 3 && doc.history_bytes() == 48);
    CHECK(doc.layer_at(1).info.id > full.layers[2].id && !doc.layer_at(1).info.visible);
    CHECK(std::ranges::equal(doc.layer_at(1).image.pixels, first));
    CHECK(std::ranges::equal(doc.layer_at(2).image.pixels, second));
    CHECK(doc.undo(doc.target()).committed);
    const auto fork = save(doc);
    CHECK(fork.undo == 1 && fork.redo == 1);
    token = review(doc, image);
    CHECK(doc.reject(token.id) && save(doc) == fork);
    token = review(doc, image);
    doc.set_drawing(true);
    doc.set_drawing(false);
    CHECK(!doc.accept(token).committed && save(doc) == fork);
    const auto fresh = doc.compare(token.id);
    CHECK(fresh && doc.accept(fresh->review).committed);
    CHECK(doc.undo_depth() == 2 && doc.redo_depth() == 0 && !doc.redo(doc.target()).committed);
    CHECK(std::ranges::equal(doc.layer_at(2).image.pixels, original));
    CHECK(doc.undo(doc.target()).committed && doc.redo(doc.target()).committed);
    CHECK(std::ranges::equal(doc.layer_at(2).image.pixels, original));

    constexpr auto maximum = std::numeric_limits<std::uint64_t>::max();
    for (auto target : {Target{17, maximum - 3, 7}, Target{17, 0, maximum - 1}}) {
        Document exhausted(target, image);
        const auto prior = save(exhausted);
        CHECK(!exhausted.accept(review(exhausted, a)).committed && save(exhausted) == prior);
    }
    Document last({17, maximum - 4, maximum - 2}, image);
    CHECK(last.accept(review(last, a)).committed && last.undo(last.target()).committed);
    CHECK(last.redo(last.target()).committed && last.layer_at(1).info.id == maximum);
    CHECK(last.undo(last.target()).committed && last.target().revision == maximum);
    CHECK(!last.redo(last.target()).committed && !last.prepare(last.target()));
}

void live_monochrome_source() {
    integration::Session session(55, 5, 3);
    const auto& source = session.document();
    const auto ink = [&](Event event, std::uint16_t pressure) {
        return session.mapped_ink({event, 1, {2, 1, pressure, event != Event::End}}, {});
    };
    CHECK(ink(Event::Begin, 32768).verdict == Verdict::Ready);
    CHECK(ink(Event::End, 0).committed);
    CHECK(session.set_opacity(source.target(), 40000) == Verdict::Ready);
    const auto selected = source.target();
    Document work(source, selected);
    const auto input = work.prepare(work.target());
    CHECK(input && input->pixels[7] == Rgba8{0, 0, 0, 128});
    CHECK(work.layer_at(0).info.opacity == 40000);
    const Pixels erase(15, clear_red);
    CHECK(work.receive(input->id, selected, {5, 3, erase}) == Verdict::Ready);
    const auto interrupted = work.compare(input->id);
    CHECK(interrupted && ink(Event::Begin, 0).verdict == Verdict::Ready);
    CHECK(!work.preview(interrupted->review, {0, 0, 5, 3}) && !work.progress()->reviewed);
    CHECK(ink(Event::Cancel, 0).verdict == Verdict::Ready && !work.accept(interrupted->review).committed);
    const auto preview = work.compare(input->id);
    CHECK(preview);
    CHECK(ink(Event::Begin, 0).verdict == Verdict::Ready && source.drawing());
    CHECK(rejects([&] { Document busy(source, selected); }));
    CHECK(work.accept(preview->review).verdict == Verdict::Busy);
    CHECK(ink(Event::Cancel, 0).verdict == Verdict::Ready && source.target() == selected);
    CHECK(!work.accept(preview->review).committed);
    const auto fresh = work.compare(input->id);
    CHECK(fresh && work.accept(fresh->review).committed);
    CHECK(work.layer_at(1).image.pixels[7] == clear_red && work.layer_at(1).info.opacity == 40000);
    CHECK(work.undo(work.target()).committed && work.redo(work.target()).committed);
    CHECK(source.target() == selected && source.undo_depth() == 1 && source.redo_depth() == 0);
    CHECK(source.layers().layer_count() == 2 && source.layers().layer_at(1).visible);
    CHECK(source.layers().canvas(selected.layer).alpha(2, 1) == 32768);

    Document delayed(source, selected);
    const auto token = review(delayed, {5, 3, erase});
    CHECK(ink(Event::Begin, 10000).verdict == Verdict::Ready && ink(Event::End, 0).committed);
    CHECK(delayed.accept(token).verdict == Verdict::Stale && !delayed.compare(token.id));
    CHECK(work.undo(work.target()).verdict == Verdict::Stale);
    CHECK(session.undo().committed && delayed.accept(token).verdict == Verdict::Stale);
    CHECK(session.set_locked(source.target(), true) == Verdict::Ready);
    CHECK(rejects([&] { Document locked(source, source.target()); }));
    CHECK(session.set_locked(source.target(), false) == Verdict::Ready);
    CHECK(session.set_visible(source.target(), false) == Verdict::Ready);
    CHECK(rejects([&] { Document hidden(source, source.target()); }));
}

void seams_and_row_delivery() {
    constexpr int w = 257, h = 129;
    constexpr Bounds crop{3, 2, 255, 128};
    constexpr int cw = crop.right - crop.left, ch = crop.bottom - crop.top;
    Pixels original(w * h), other, patch(cw * ch), different, padded(w * h, clear_red);
    std::vector<std::uint8_t> mask(cw * ch), full(w * h);
    for (std::size_t i = 0; i < original.size(); ++i)
        original[i] = {static_cast<std::uint8_t>(i), 70, 15, static_cast<std::uint8_t>(i * 37)};
    other = original;
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const auto i = static_cast<std::size_t>(y * w + x);
            if (x >= crop.left && x < crop.right && y >= crop.top && y < crop.bottom) {
                const auto j = static_cast<std::size_t>((y - crop.top) * cw + x - crop.left);
                // One-pixel hole at a tile corner and thin seams across rows.
                full[i] = mask[j] = (x == 64 && y == 64) || y == 91 ? 0 :
                    static_cast<std::uint8_t>((x * 13 + y * 43) % 256);
                padded[i] = patch[j] = {255, 0, 24, static_cast<std::uint8_t>(j * 19)};
            }
            if (!full[i]) other[i] = {41, 31, 88, 0};
        }
    }
    different = patch;
    for (std::size_t j = 0; j < mask.size(); ++j)
        if (!mask[j]) different[j] = {253, 187, 0, 255};

    const ImageView base{w, h, original};
    Document whole(initial, base), split(initial, base), banded(initial, base), changed_outside(initial, {w, h, other});
    const auto a = whole.prepare(initial, {{}, full});
    const auto b = split.prepare(initial, {crop, mask});
    const auto c = changed_outside.prepare(initial, {crop, mask});
    const auto d = banded.prepare(initial, {crop, mask});
    CHECK(a && b && c && b->pixels == c->pixels && b->mask == c->mask);
    CHECK(whole.receive(a->id, initial, {w, h, padded}) == Verdict::Ready);
    CHECK(changed_outside.receive(c->id, initial, {cw, ch, patch}) == Verdict::Ready);
    const auto before = save(split);
    const auto row = [&](int first, int count) {
        return ImageView{cw, count, std::span{different}.subspan(
            static_cast<std::size_t>(first * cw), static_cast<std::size_t>(count * cw))};
    };
    CHECK(split.receive_rows(b->id, initial, 1, row(1, 1)) == Verdict::Invalid);
    CHECK(split.receive_rows(b->id, initial, 0, {cw, INT_MAX, {}}) == Verdict::Invalid);
    CHECK(split.receive_rows(b->id, initial, 0, {cw, 0, {}}) == Verdict::Invalid);
    CHECK(split.receive_rows(b->id, initial, 0, row(0, 1)) == Verdict::Ready);
    CHECK(split.receive_rows(b->id, initial, 0, row(0, 1)) == Verdict::Invalid);
    CHECK(!split.compare(b->id) && !split.reject(b->id));
    CHECK(split.receive(b->id, initial, {cw, ch, patch}) == Verdict::Invalid);
    split.set_drawing(true);
    CHECK(split.receive_rows(b->id, initial, 1, row(1, 1)) == Verdict::Busy);
    split.set_drawing(false);
    CHECK(split.progress()->rows_received == 1 && save(split) == before);
    for (int y = 1; y < ch;) {
        const auto count = std::min(11, ch - y);
        CHECK(split.receive_rows(b->id, initial, y, row(y, count)) == Verdict::Ready);
        y += count;
        CHECK(split.progress()->rows_received == y);
    }
    CHECK(split.receive_rows(b->id, initial, ch, row(0, 1)) == Verdict::Invalid);
    CHECK(d);
    const Authority transport{initial, Access::Receive, {}, d->id};
    const auto band = [&](int top, int bottom, ImageView data) {
        return execute(banded, transport,
            {"aiedit.receive", 1, initial, op::Receive{d->id, data, {}, RowBand{top, bottom}}}).verdict;
    };
    CHECK(band(0, 1, row(0, 1)) == Verdict::Invalid && band(0, 1, {}) == Verdict::Ready);
    CHECK(band(0, 1, {}) == Verdict::Invalid && band(1, INT_MAX, {}) == Verdict::Invalid);
    CHECK(band(1, 5, {}) == Verdict::Invalid && band(1, 5, row(0, 3)) == Verdict::Ready);
    CHECK(banded.progress()->document_rows == 5 && banded.progress()->rows_received == 3);
    CHECK(band(5, crop.bottom, row(3, ch - 3)) == Verdict::Ready);
    CHECK(banded.progress()->rows_received == ch && !banded.compare(d->id) && !banded.reject(d->id));
    CHECK(band(crop.bottom, h, {}) == Verdict::Ready);
    const auto all = whole.compare(a->id), streamed = split.compare(b->id);
    const auto foreign = changed_outside.compare(c->id);
    CHECK(all && streamed && foreign);
    CHECK(std::ranges::equal(streamed->proposed.pixels, all->proposed.pixels));
    CHECK(std::ranges::equal(streamed->difference, all->difference));
    CHECK(same(all->diff.bounds, streamed->diff.bounds));
    const auto audit = measure(base, streamed->proposed, {crop, mask});
    CHECK(audit && audit->inside.selected == streamed->diff.selected && audit->outside_changed == 0);
    CHECK(audit->inside.changed == all->diff.changed && audit->inside.removed == all->diff.removed);
    CHECK(audit->boundary_changed > 0 && same(audit->inside.bounds, all->diff.bounds));
    for (std::size_t i = 0; i < original.size(); ++i) {
        if (!full[i]) {
            CHECK(streamed->proposed.pixels[i] == original[i]);
            CHECK(foreign->proposed.pixels[i] == other[i]);
        } else CHECK(foreign->proposed.pixels[i] == streamed->proposed.pixels[i]);
    }
    CHECK(whole.accept(all->review).committed && split.accept(streamed->review).committed);
    CHECK(banded.accept(banded.compare(d->id)->review).committed && save(banded) == save(whole));
    CHECK(save(whole) == save(split) && !split.progress());
    CHECK(split.undo(split.target()).committed && split.redo(split.target()).committed);
    CHECK(std::ranges::equal(whole.layer_at(1).image.pixels, split.layer_at(1).image.pixels));
}

void difference_is_not_correctness() {
    const Pixels before(25, black);
    auto red = before, green = before, spill = before;
    red[12] = {51, 0, 0, 255};
    green[12] = {0, 51, 0, 255};
    spill[0] = red[12];
    const auto stats = [&](const Pixels& p, std::uint8_t threshold = 0) {
        return measure({5, 5, before}, {5, 5, p}, {Bounds{1, 1, 4, 4}, {}}, threshold);
    };
    const auto expected = stats(red), wrong = stats(green), displaced = stats(spill);
    CHECK(expected && wrong && displaced);
    CHECK(expected->inside.changed == 1 && expected->boundary_changed == 0);
    CHECK(wrong->inside.changed == 1 && same(wrong->inside.bounds, expected->inside.bounds));
    CHECK(wrong->unchanged == 8 && wrong->outside_changed == 0 && red != green);
    CHECK(stats(red, 51)->inside.changed == 0 && stats(green, 50)->inside.changed == 1);
    CHECK(displaced->inside.changed == 0 && displaced->unchanged == 9 && displaced->outside_changed == 1);
    const ImageView image{5, 5, before};
    CHECK(!measure(image, {5, 4, red}, {}) && !measure(image, image, {Bounds{}, {}}));
    CHECK(!measure(image, image, {{}, std::span<const std::uint8_t>{}}));
    Document doc(initial, image);
    const auto original = save(doc);
    auto first = review(doc, {5, 5, red});
    CHECK(doc.reject(first.id));
    const auto second = review(doc, {5, 5, green});
    CHECK(!doc.accept(first).committed && doc.reject(second.id) && save(doc) == original);
}

void scoped_previews_and_review_lifetime() {
    constexpr Bounds crop{1, 0, 7, 1}, whole{0, 0, 8, 1};
    constexpr Rgba8 red{255, 0, 0, 255}, blue{0, 0, 255, 255}, faint{255, 0, 0, 1};
    const std::array<std::uint8_t, 6> mask{255, 0, 128, 1, 0, 255};
    const Selection scope{crop, mask};
    const auto check_pair = [&](Rgba8 outside) {
        const Pixels other(8, outside);
        const Pixels base{outside, {outside.r, 34, 0, 0}, outside, black, clear_red, outside, {}, outside};
        const Pixels reply{{12, 13, outside.b, 0}, outside, red, blue, outside, faint};
        const std::array layers{LayerView{{7}, {8, 1, base}}, LayerView{{11, false}, {8, 1, other}, true}};
        Document doc(initial, layers, {.max_preview_bytes = 8 * 5 + mask.size()});
        const auto before = save(doc);
        const auto input = doc.prepare(initial, scope);
        CHECK(input && doc.receive(input->id, initial, {6, 1, reply}) == Verdict::Ready);
        const auto id = input->id;
        const auto blocked = [&](Access access, Command cmd) {
            CHECK(execute(doc, {initial, access, scope, id}, cmd).error == Error::Denied);
        };
        blocked(Access::Read, {"aiedit.layer", 1, initial, op::Layer{0}});
        blocked(Access::Read, {"aiedit.layer", 1, initial, op::Layer{1}});
        blocked(Access::Review, {"aiedit.compare", 1, initial, op::Compare{id}});
        blocked(Access::ScopedPreview, {"aiedit.compare", 1, initial, op::Compare{id}});
        const auto raw = doc.compare(id);
        CHECK(raw && raw->original.pixels[0] == outside && raw->difference[1] != 0);
        CHECK(raw->diff.changed == 4 && raw->diff.selected == 4);
        const auto full = raw->review;
        const auto view = [&](Review token, int stride, Selection read) {
            const Authority grant{initial, Access::ScopedPreview, read, id, token.serial};
            const Command cmd{"aiedit.scoped_preview", 1, initial, op::ScopedPreview{token, whole, stride}};
            auto out = execute(doc, grant, cmd);
            CHECK(out.error == Error::None);
            CHECK(execute(doc, {initial, Access::ScopedPreview, {}, id, token.serial}, cmd).error == Error::Denied);
            return std::get<Preview>(std::move(out.output));
        };
        // Even an explicit whole-layer read through this API cannot widen the job.
        const auto pixels = view(full, 1, {});
        Pixels clean(8), placed(8);
        clean[3] = black;
        placed[3] = {128, 0, 0, 255};
        placed[4] = {0, 0, 255, 1};
        placed[6] = faint;
        CHECK(pixels.original == clean && pixels.proposed == placed && pixels.difference[1] == 0);
        const auto small = view(full, 3, scope);
        CHECK(small.original == Pixels{{}, {0, 0, 0, 85}, {}});
        CHECK(small.proposed == Pixels{{}, {128, 0, 1, 85}, faint});
        CHECK(small.difference == std::vector<std::uint8_t>{0, 128, 255});
        const auto tiny = doc.scoped_preview(full, scope, {5, 0, 8, 1}, 3);
        CHECK(tiny && tiny->proposed == Pixels(1) && tiny->difference.front() == 0);
        const std::array<std::uint8_t, 3> restrict{255, 0, 255};
        const auto less = view(full, 1, {Bounds{2, 0, 5, 1}, restrict});
        placed[3] = placed[6] = {};
        CHECK(less.original == Pixels(8) && less.proposed == placed);
        CHECK(!doc.scoped_preview(full, {crop, restrict}, whole));
        CHECK(!doc.scoped_preview(full, scope, whole, INT_MAX));
        const auto chosen = doc.choose_regions(full, std::array<RegionId, 1>{4});
        CHECK(chosen && !doc.scoped_preview(full, scope, whole));
        placed[3] = {128, 0, 0, 255};
        CHECK(view(chosen->review, 1, {}).proposed == placed);
        const auto again = doc.compare(id);
        CHECK(again && view(again->review, 1, {}).proposed == pixels.proposed);
        const auto latest = again->review;
        const Authority old{initial, Access::Discard, {}, id, chosen->review.serial};
        const Command reject{"aiedit.reject", 1, initial, op::Reject{id}};
        CHECK(execute(doc, old, reject).error == Error::Stale);
        CHECK(execute(doc, old, {"aiedit.cancel", 1, initial, op::Cancel{id}}).error == Error::Stale);
        const Authority current{initial, Access::Discard, {}, id, latest.serial, {}, "aiedit.reject"};
        CHECK(execute(doc, current, {"aiedit.cancel", 1, initial, op::Cancel{id}}).error == Error::Denied);
        CHECK(execute(doc, current, {"aiedit.reject", 1, initial,
              op::Reject{id, full.serial}}).error == Error::Denied);
        CHECK(doc.reviewed(latest) && !doc.accept(chosen->review).committed && save(doc) == before);
        CHECK(execute(doc, current, {"aiedit.reject", 1, initial, op::Reject{id, latest.serial}}).error == Error::None);
        CHECK(!doc.progress() && save(doc) == before);
        const auto asset = doc.prepare_asset(initial, scope);
        CHECK(asset && doc.receive(*asset, initial, {6, 1, reply}) == Verdict::Ready);
        const auto token = doc.compare(*asset)->review;
        const auto separate = doc.scoped_preview(token, {}, whole);
        CHECK(separate && separate->original == Pixels(8) && separate->proposed[3] == Rgba8{255, 0, 0, 128});
        CHECK(doc.cancel(*asset) && !doc.scoped_preview(token, {}, whole));
        return small;
    };
    const auto a = check_pair(red), b = check_pair(blue);
    CHECK(a.original == b.original && a.proposed == b.proposed && a.difference == b.difference);
}

void connected_review_and_correction() {
    constexpr int w = 7, h = 5;
    Pixels original(w * h, black), response(w * h, clear_red);
    original[6] = {1, 2, 3, 0}; // RGB-only change
    response[17] = {1, 0, 0, 255}; // rounds back to black
    const std::array<std::uint8_t, w * h> mask{
        255, 128, 254, 0,   0, 0, 255,
          1,   0, 127, 0,   0, 0,   0,
        255, 255, 255, 1,   0, 0,   0,
          0,   0,   0, 255, 1, 0,   0,
          0,   0,   0, 0, 255, 0,   0};
    const auto get = [&](Document& doc) {
        const auto job = doc.prepare(initial, {{}, mask});
        CHECK(job && doc.receive(job->id, initial, {w, h, response}) == Verdict::Ready);
        const auto view = doc.compare(job->id);
        CHECK(view && view->diff.selected == 13 && view->diff.changed == 12);
        return *view;
    };
    const ImageView image{w, h, original};
    Document full(initial, image), grouped(initial, image), partial(initial, image);
    const auto reference = get(full);
    const auto whole = get(grouped);
    const auto parts = grouped.regions(whole.review);
    CHECK(parts && parts->size() == 3);
    CHECK((*parts)[0].id == 1 && (*parts)[0].changed == 8 && (*parts)[0].removed == 4);
    CHECK((*parts)[1].id == 7 && (*parts)[1].changed == 1 && !(*parts)[1].removed);
    CHECK((*parts)[2].id == 25 && (*parts)[2].changed == 3);
    const auto all = grouped.choose_regions(whole.review, std::array<RegionId, 3>{1, 7, 25});
    CHECK(all && !grouped.accept(whole.review).committed);
    CHECK(full.accept(reference.review).committed && grouped.accept(all->review).committed);
    CHECK(save(grouped) == save(full));
    const auto before = save(partial);
    auto token = get(partial).review;
    for (const auto& bad : std::array<std::vector<RegionId>, 5>{
             std::vector<RegionId>{}, {1, 1}, {7, 1}, {2}, {1, 36}}) {
        CHECK(!partial.choose_regions(token, bad));
        CHECK(!partial.accept(token).committed && save(partial) == before);
        token = partial.compare(token.id)->review;
    }
    auto chosen = partial.choose_regions(token, std::array<RegionId, 1>{25});
    CHECK(chosen && !partial.preview(token, {0, 0, w, h}));
    const auto first = chosen->review;
    chosen = partial.choose_regions(first, std::array<RegionId, 1>{1});
    CHECK(chosen && chosen->diff.changed == 8 && same(chosen->diff.bounds, {0, 0, 3, 3}));
    CHECK(!partial.accept(first).committed && !partial.choose_regions(first, {}));
    auto expected = original;
    for (std::size_t i : std::array<std::size_t, 8>{0, 1, 2, 7, 9, 14, 15, 16})
        expected[i] = full.layer_at(1).image.pixels[i];
    const auto preview = partial.preview(chosen->review, {0, 0, w, h});
    CHECK(preview && preview->original == original && preview->proposed == expected);
    CHECK(preview->difference[24] == 0 && preview->difference[1] == 128);
    CHECK(!partial.preview(chosen->review, {0, 0, w, h}, 0));
    CHECK(!partial.preview(chosen->review, {-1, 0, w, h}));
    const auto small = partial.preview(chosen->review, {1, 0, w, h}, 2);
    CHECK(small && small->width == 3 && small->height == 3 && small->proposed[0] == expected[1]);
    const auto accepted = partial.accept(chosen->review);
    CHECK(accepted.committed && same(accepted.damage, chosen->diff.bounds));
    CHECK(partial.history_bytes() == 4 * w * h && partial.undo_depth() == 1);
    CHECK(std::ranges::equal(partial.layer_at(1).image.pixels, expected));
    CHECK(partial.select_layer(partial.target(), partial.layer_at(1).info.id) == Verdict::Ready);
    const Pixels blue(w * h, {0, 0, 255, 255});
    const Selection stroke{Bounds{0, 0, w, h}, {}};
    const auto drawn = partial.correct(partial.target(), stroke, {w, h, blue});
    CHECK(drawn.committed && same(drawn.damage, chosen->diff.bounds));
    auto revised = expected;
    for (std::size_t i = 0; i < revised.size(); ++i)
        if (expected[i] != original[i]) revised[i] = blue[i];
    CHECK(std::ranges::equal(partial.layer_at(1).image.pixels, revised));
    CHECK(std::ranges::equal(partial.layer_at(0).image.pixels, original));
    CHECK(partial.undo(partial.target()).committed);
    CHECK(std::ranges::equal(partial.layer_at(1).image.pixels, expected));
    CHECK(partial.undo(partial.target()).committed && save(partial).layers == before.layers);
    CHECK(partial.redo(partial.target()).committed);
    CHECK(std::ranges::equal(partial.layer_at(1).image.pixels, expected));
    CHECK(partial.redo(partial.target()).committed);
    CHECK(std::ranges::equal(partial.layer_at(1).image.pixels, revised));
    CHECK(partial.correct(partial.target(), stroke, image).committed);
    CHECK(partial.correct(partial.target(), stroke, {w, h, blue}).committed);
    CHECK(std::ranges::equal(partial.layer_at(1).image.pixels, revised));
}

void asset_manual_history() {
    constexpr int w = 8, h = 3;
    const Pixels paper(w * h, black), line(w * h, {31, 25, 12, 64});
    const std::array layers{LayerView{{7, true, 42000}, {w, h, paper}},
                            LayerView{{42}, {w, h, line}, true}};
    constexpr Bounds crop{1, 1, 7, 2};
    const std::array<std::uint8_t, 6> mask{255, 128, 0, 1, 254, 255};
    const Pixels asset(6, {10, 50, 240, 255}), paint(6, {255, 20, 0, 255});
    const std::array<std::uint8_t, 6> ends{255, 0, 255, 0, 0, 128};
    const ImageView patch{6, 1, paint};
    const Selection stroke{crop, ends};
    constexpr std::size_t adopted = w * h * 4, corrected = adopted + 2 * 8;
    for (const std::size_t limit : {adopted - 1, corrected - 1, corrected}) {
        Document doc(initial, layers, {.history = {4, limit}});
        const auto before = save(doc);
        CHECK(!doc.correct(initial, stroke, patch).committed);
        const auto id = doc.prepare_asset(initial, {crop, mask});
        CHECK(id && doc.progress()->placement == Placement::Asset);
        CHECK(!doc.prepare(initial) && !doc.prepare_asset(initial, {crop, {}}));
        CHECK(doc.receive(*id, initial, {6, 1, asset}) == Verdict::Ready);
        const auto view = doc.compare(*id);
        CHECK(view && view->diff.changed == 5 && view->diff.selected == 5);
        Pixels expected(w * h);
        for (std::size_t j = 0; j < mask.size(); ++j)
            if (mask[j]) expected[9 + j] = {10, 50, 240, mask[j]};
        CHECK(std::ranges::equal(view->proposed.pixels, expected));
        CHECK(doc.progress()->reviewed && save(doc) == before);
        const auto accepted = doc.accept(view->review);
        if (limit < adopted) {
            CHECK(accepted.history_limit_exceeded && save(doc) == before && doc.reject(*id));
            continue;
        }
        CHECK(accepted.committed && doc.layer_count() == 3 && doc.history_bytes() == adopted);
        CHECK(doc.target().layer == initial.layer && doc.layer_at(0).info.visible);
        CHECK(doc.layer_at(1).info.opacity == 65535 && doc.layer_at(1).info.id == 43);
        CHECK(save(doc).layers[0] == before.layers[0] && save(doc).layers[2] == before.layers[1]);
        CHECK(!doc.correct(doc.target(), stroke, patch).committed);
        CHECK(doc.select_layer(doc.target(), 43) == Verdict::Ready);
        CHECK(!doc.correct(doc.target(), {}, patch).committed);
        CHECK(!doc.correct(doc.target(), stroke, {1, 6, paint}).committed);
        CHECK(!doc.correct(doc.target(), {crop, std::span{ends}.first<5>()}, patch).committed);
        CHECK(!doc.correct(doc.target(), {Bounds{3, 1, 4, 2}, {}}, {1, 1, std::span{paint}.first<1>()}).committed);
        const auto prior = doc.target();
        const auto old = review(doc, {w, h, paper});
        doc.set_drawing(true);
        CHECK(doc.correct(prior, stroke, patch).verdict == Verdict::Busy);
        doc.set_drawing(false);
        const auto fresh = doc.compare(old.id)->review;
        const auto inserted = save(doc);
        const auto correction = doc.correct(prior, stroke, patch);
        if (limit < corrected) {
            CHECK(correction.history_limit_exceeded && save(doc) == inserted && doc.reject(old.id));
            continue;
        }
        CHECK(correction.committed && same(correction.damage, crop));
        CHECK(doc.correct(prior, stroke, patch).verdict == Verdict::Stale);
        CHECK(doc.accept(fresh).verdict == Verdict::Stale && doc.reject(old.id));
        auto revised = expected;
        revised[9] = paint[0];
        revised[14] = {133, 35, 120, 255};
        CHECK(std::ranges::equal(doc.layer_at(1).image.pixels, revised));
        CHECK(doc.undo_depth() == 2 && doc.history_bytes() == corrected);
        CHECK(doc.set_locked(doc.target(), true) == Verdict::Ready);
        CHECK(!doc.undo(doc.target()).committed && !doc.correct(doc.target(), stroke, patch).committed);
        CHECK(doc.set_locked(doc.target(), false) == Verdict::Ready);
        CHECK(doc.undo(doc.target()).committed && doc.history_bytes() == corrected);
        CHECK(save(doc).layers == inserted.layers);
        const auto branch = save(doc);
        const auto rejected = review(doc, {w, h, paper});
        CHECK(doc.accept(rejected).history_limit_exceeded && doc.reject(rejected.id));
        CHECK(save(doc) == branch && doc.redo(doc.target()).committed);
        CHECK(std::ranges::equal(doc.layer_at(1).image.pixels, revised));
        CHECK(doc.undo(doc.target()).committed && doc.undo(doc.target()).committed);
        CHECK(save(doc).layers == before.layers && doc.history_bytes() == corrected);
        CHECK(doc.redo(doc.target()).committed && doc.redo(doc.target()).committed);
        CHECK(doc.layer_at(1).info.id == 44 && doc.target().layer == 44);
        CHECK(std::ranges::equal(doc.layer_at(1).image.pixels, revised));
        CHECK(doc.undo(doc.target()).committed);
        CHECK(doc.correct(doc.target(), {Bounds{1, 1, 2, 2}, {}}, {1, 1, std::span{paint}.first<1>()}).committed);
        CHECK(doc.history_bytes() == adopted + 4 && !doc.redo_depth());
        CHECK(save(doc).layers[0] == before.layers[0] && save(doc).layers[2] == before.layers[1]);
    }
}

void late_replies_and_revision_reserve() {
    const Pixels base(4, black), pixels(4, clear_red);
    const ImageView image{2, 2, base}, reply{2, 2, pixels};
    Document doc(initial, image);
    const auto first = doc.prepare_asset(initial, {});
    CHECK(first && doc.receive_rows(*first, initial, 0, {2, 1, std::span{pixels}.first<2>()}) == Verdict::Ready);
    CHECK(doc.cancel(*first) && !doc.progress());
    const auto next = doc.prepare_asset(initial, {});
    CHECK(next && *first != *next);
    CHECK(doc.receive_rows(*first, initial, 1, {2, 1, std::span{pixels}.last<2>()}) == Verdict::Invalid);
    CHECK(doc.progress()->id == *next && !doc.progress()->rows_received);
    CHECK(doc.receive(*next, initial, reply) == Verdict::Ready);
    const auto old = doc.compare(*next)->review;
    CHECK(doc.selection_changed(initial) == Verdict::Ready);
    const auto changed = save(doc);
    CHECK(doc.selection_changed(initial) == Verdict::Stale && !doc.compare(*next));
    CHECK(doc.accept(old).verdict == Verdict::Stale && doc.reject(*next) && save(doc) == changed);
    const auto live = review(doc, reply);
    CHECK(doc.receive(*next, initial, reply) == Verdict::Invalid && !doc.cancel(*next));
    CHECK(doc.accept(live).committed && !doc.accept(live).committed);
    CHECK(doc.undo(doc.target()).committed);
    const auto pending = doc.prepare(doc.target());
    CHECK(pending && doc.redo(doc.target()).committed && doc.undo(doc.target()).committed);
    const auto restored = save(doc);
    CHECK(doc.receive(pending->id, pending->target, reply) == Verdict::Stale);
    CHECK(doc.receive(pending->id, doc.target(), reply) == Verdict::Stale);
    CHECK(!doc.accept(live).committed && doc.cancel(pending->id) && save(doc) == restored);

    constexpr auto last = std::numeric_limits<std::uint64_t>::max();
    Document locked({17, last - 4, 7}, image);
    CHECK(locked.accept(review(locked, reply)).committed);
    CHECK(locked.set_locked(locked.target(), true) == Verdict::Ready);
    const auto prior = save(locked);
    CHECK(locked.select_layer(locked.target(), 8) == Verdict::Invalid);
    CHECK(locked.selection_changed(locked.target()) == Verdict::Invalid && save(locked) == prior);
    CHECK(locked.set_locked(locked.target(), false) == Verdict::Ready);
    CHECK(locked.undo(locked.target()).committed && locked.target().revision == last);

    Document stacked({17, last - 9, 7}, image);
    CHECK(stacked.accept(review(stacked, reply)).committed);
    CHECK(stacked.select_layer(stacked.target(), 8) == Verdict::Ready);
    CHECK(stacked.accept(review(stacked, image)).committed);
    CHECK(stacked.select_layer(stacked.target(), 7) == Verdict::Ready);
    CHECK(stacked.selection_changed(stacked.target()) == Verdict::Ready);
    CHECK(stacked.set_locked(stacked.target(), true) == Verdict::Ready);
    const auto protected_stack = save(stacked);
    CHECK(!stacked.undo(stacked.target()).committed && save(stacked) == protected_stack);
    CHECK(stacked.set_locked(stacked.target(), false) == Verdict::Ready);
    CHECK(stacked.undo(stacked.target()).committed && stacked.undo(stacked.target()).committed);
    CHECK(stacked.target().revision == last);

    Document ids({17, 0, last - 3}, image);
    CHECK(ids.accept(review(ids, reply)).committed);
    CHECK(ids.select_layer(ids.target(), last - 2) == Verdict::Ready);
    const auto token = review(ids, image);
    CHECK(!ids.accept(token).committed && ids.reject(token.id));
    CHECK(ids.undo(ids.target()).committed && ids.redo(ids.target()).committed);
}

void protected_frames_and_stale_inbetweens() {
    const Inbetween open{initial, 21, 1, {21, 5, {100, 3}}, {21, 12, {101, 4}},
                         8, {222, 23}, FrameRole::Inbetween, false};
    Pixels shared(4, black);
    const Pixels next(4, {255, 47, 0, 187});
    const ImageView original{2, 2, shared}, reply{2, 2, next};
    for (int frame = 1; frame <= 24; ++frame) {
        auto live = open;
        live.frame = frame;
        if (frame == 6) live.role = FrameRole::Hold;
        if (frame == 7) live.role = FrameRole::Manual;
        if (frame == 10) live.role = FrameRole::Key;
        if (frame == 11) live.locked = true;
        if (frame == 8 || frame == 9) {
            Document doc(live, initial, original);
            CHECK(doc.check(initial) == Verdict::Ready);
        } else CHECK(rejects([&] { Document refused(live, initial, original); }));
    }
    for (int field = 0; field < 6; ++field) {
        auto live = open;
        if (field == 0) ++live.left.cut;
        if (field == 1) live.cell.id = live.left.cel.id;
        if (field == 2) live.role = FrameRole::Unknown;
        if (field == 3) live.epoch = 0;
        if (field == 4) live.right.cel.id = 0;
        if (field == 5) ++live.base.layer;
        CHECK(rejects([&] { Document refused(live, initial, original); }));
    }
    for (int field = 0; field < 12; ++field) {
        auto live = open;
        Document waiting(live, initial, original), reviewed(live, initial, original);
        const auto job = waiting.prepare(initial);
        const auto token = review(reviewed, reply);
        const auto before = save(waiting);
        switch (field) {
        case 0: ++live.left.cel.revision; break;
        case 1: ++live.right.cel.id; break;
        case 2: ++live.left.frame; break;
        case 3: ++live.cut; break;
        case 4: ++live.cell.revision; break;
        case 5: ++live.cell.id; break;
        case 6: ++live.frame; break;
        case 7: live.role = FrameRole::Manual; break;
        case 8: live.locked = true; break;
        case 9: ++live.base.revision; break;
        case 10: ++live.right.cel.revision; break;
        case 11: live.epoch += 2; break; // host edit and Undo restored all other values
        }
        CHECK(job && waiting.receive(job->id, initial, reply) == Verdict::Stale);
        CHECK(reviewed.accept(token).verdict == Verdict::Stale && !reviewed.compare(token.id));
        live = open; // even a host incorrectly rolling back its generation cannot revive an observed conflict
        CHECK(waiting.receive(job->id, initial, reply) == Verdict::Stale);
        CHECK(!reviewed.compare(token.id) && reviewed.accept(token).verdict == Verdict::Stale);
        CHECK(waiting.cancel(job->id) && reviewed.reject(token.id));
        CHECK(save(waiting) == before && save(reviewed) == before);
    }
    Document work(open, initial, original);
    const auto approved = review(work, reply);
    CHECK(work.accept(approved).committed && work.undo_depth() == 1);
    CHECK(work.select_layer(work.target(), work.layer_at(1).info.id) == Verdict::Ready);
    CHECK(work.correct(work.target(), {Bounds{0, 0, 1, 1}, {}}, {1, 1, std::span{shared}.first<1>()}).committed);
    CHECK(!work.prepare(work.target()) && !work.prepare_asset(work.target(), {}));
    CHECK(work.undo(work.target()).committed && work.undo(work.target()).committed);
    const auto restored = save(work);
    CHECK(!work.accept(approved).committed && work.receive(approved.id, initial, reply) != Verdict::Ready);
    CHECK(save(work) == restored && work.redo(work.target()).committed && work.redo(work.target()).committed);
    CHECK(shared == Pixels(4, black) && work.layer_at(1).image.pixels[0] == black);
    CHECK(work.layer_at(1).image.pixels[1] == next[1]);
}

void frame_dispatch_isolation() {
    Inbetween live{initial, 23, 5, {23, 5, {11, 2}}, {23, 12, {13, 2}},
                   8, {19, 4}, FrameRole::Inbetween, false};
    const auto binding = live;
    auto sibling = live;
    ++sibling.frame; // same shared cel, layer, document and revision
    const Pixels base(2, black), ink(2, clear_red);
    const ImageView image{2, 1, base}, proposed{2, 1, ink};
    const Selection crop{Bounds{0, 0, 2, 1}, {}};
    Document doc(live, initial, image), other(sibling, initial, image);
    const auto before = save(doc);
    const Authority allowed{initial, Access::Place, crop, 0, 0, binding};
    const Command begin{"aiedit.asset", 1, initial, op::Asset{crop}, binding};
    auto wrong = begin;
    wrong.frame = sibling;
    CHECK(execute(doc, allowed, wrong).error == Error::Denied);
    CHECK(execute(other, allowed, begin).error == Error::Denied);
    CHECK(execute(doc, {initial, Access::Place, crop},
          {"aiedit.asset", 1, initial, op::Asset{crop}}).error == Error::Denied);
    CHECK(!doc.progress() && !other.progress() && save(doc) == before && save(other) == before);
    const auto out = execute(doc, allowed, begin);
    const auto id = std::get<RequestId>(out.output);
    CHECK(doc.receive(id, initial, proposed) == Verdict::Ready);
    const auto token = doc.compare(id)->review;
    CHECK(execute(doc, {initial, Access::Accept, {}, id, token.serial, binding},
          {"aiedit.accept", 1, initial, op::Accept{token}, binding}).verdict == Verdict::Ready);
    CHECK(doc.select_layer(doc.target(), doc.layer_at(1).info.id) == Verdict::Ready);
    auto t = doc.target();
    const auto state = execute(doc, {t, Access::Read, {}, 0, 0, binding},
                               {"aiedit.state", 1, t, op::State{}, binding});
    CHECK(std::get<State>(state.output).frame == binding && t != binding.base);
    const auto adopted = save(doc);
    CHECK(execute(doc, {t, Access::Correct, crop, 0, 0, sibling},
          {"aiedit.correct", 1, t, op::Correct{crop, image}, sibling}).error == Error::Denied);
    CHECK(execute(doc, {t, Access::History, {}, 0, 0, sibling},
          {"aiedit.undo", 1, t, op::Undo{}, sibling}).error == Error::Denied);
    CHECK(save(doc) == adopted);
    CHECK(execute(doc, {t, Access::Correct, crop, 0, 0, binding},
          {"aiedit.correct", 1, t, op::Correct{crop, image}, binding}).verdict == Verdict::Ready);
    t = doc.target();
    const auto corrected = save(doc);
    ++live.epoch;
    CHECK(execute(doc, {t, Access::History, {}, 0, 0, binding},
          {"aiedit.undo", 1, t, op::Undo{}, binding}).error == Error::Stale);
    CHECK(save(doc) == corrected && save(other) == before && base == Pixels(2, black));
}

void operation_examples_and_replay() {
    const auto registry = operations();
    CHECK(registry.size() == std::variant_size_v<Arguments>);
    const auto types = schemas();
    const auto known = [&](std::string_view name) {
        if (name.ends_with("[]")) name.remove_suffix(2);
        for (std::string_view scalar : {"uint8", "uint16", "uint32", "uint64", "int", "size", "bool",
                                        "RequestId", "Verdict", "Placement", "FrameRole", "string", "Arguments", "Output", "Error"})
            if (name == scalar) return true;
        return std::ranges::count(types, name, &Schema::name) == 1;
    };
    CHECK(known("Target"));
    for (const auto& schema : types) {
        CHECK(known(schema.name) && !schema.fields.empty());
        for (const auto& field : schema.fields) {
            CHECK(!field.name.empty() && known(field.type) && !field.unit.empty() && field.min <= field.max);
            CHECK(std::ranges::count(schema.fields, field.name, &Field::name) == 1);
        }
    }
    std::array<unsigned, std::variant_size_v<Arguments>> calls{};
    for (const auto& def : registry) {
        CHECK(def.version == 1 && def.id.starts_with("aiedit.") && !def.purpose_ja.empty());
        CHECK(def.access != Access::None && known(def.result_type));
        CHECK(std::ranges::count(registry, def.id, &Operation::id) == 1);
        for (const auto& input : def.inputs)
            CHECK(!input.name.empty() && known(input.type) && !input.unit.empty() && input.min <= input.max);
    }

    CHECK(known("Command") && known("Outcome"));
    {
        const auto example = example_replay();
        Document doc(example.target, example.image);
        RequestId id{};
        Review review{};
        const Selection area{Bounds{0,0,2,1}, {}};
        CHECK(example.steps.size() == 6);
        for (auto step : example.steps) {
            auto def = std::ranges::find(registry, step, &Operation::id);
            CHECK(def != registry.end());
            const auto rules = def->rules();
            const auto cmd = def->example(doc.target(), id, review);
            Authority grant{doc.target(), def->access};
            if (rules.needs_scope) grant.scope = area;
            if (rules.needs_request) grant.request = id;
            if (rules.needs_review) grant.serial = review.serial;
            auto out = execute(doc, grant, cmd);
            CHECK(out.verdict == Verdict::Ready);
            if (auto value = std::get_if<RequestId>(&out.output)) id = *value;
            if (auto value = std::get_if<Comparison>(&out.output)) review = value->review;
            if (rules.revision == RevisionChange::Always)
                CHECK(doc.target().revision > cmd.target.revision && !rules.reverse_id.empty());
            else CHECK(doc.target() == cmd.target);
        }
        CHECK(doc.undo_depth() == 1 && doc.redo_depth() == 0);
    }

    // Replay the catalog's examples with live handles, against an independently
    // written sequence on another working copy. No coordinates from a GUI.
    const Pixels blank(2), color{{11, 37, 101, 255}, {90, 80, 70, 128}};
    const ImageView image{2, 1, blank}, reply{2, 1, color};
    const Selection scope{Bounds{0, 0, 2, 1}, {}};
    Document direct(initial, image), replay(initial, image);
    RequestId request{};
    Review token{};
    const auto run = [&](std::string_view id, Access access) {
        const auto def = std::ranges::find(registry, id, &Operation::id);
        CHECK(def != registry.end());
        const auto command = def->example(replay.target(), request, token);
        const Authority grant{replay.target(), access, scope, request, token.serial};
        CHECK(execute(replay, {}, command).error == Error::Denied);
        auto out = execute(replay, grant, command);
        CHECK(out.verdict == Verdict::Ready && out.error == Error::None);
        CHECK(save(direct) == save(replay));
        ++calls[command.arguments.index()];
        return std::move(out.output);
    };
    const auto state = std::get<State>(run("aiedit.state", Access::Read));
    CHECK(state.layers == 1 && state.limits.history.max_bytes == direct.limits().history.max_bytes);
    CHECK(std::get<LayerView>(run("aiedit.layer", Access::Read)).info.id == initial.layer);
    CHECK(std::get<Audit>(run("aiedit.measure", Access::Read)).inside.changed == 2);
    for (const bool reject : {false, true}) {
        const auto input = direct.prepare(direct.target(), scope);
        const auto prepared = std::get<Request>(run("aiedit.prepare", Access::ExportCrop));
        CHECK(input && input->pixels == prepared.pixels && prepared.id != input->id);
        request = prepared.id;
        if (!reject) {
            CHECK(direct.cancel(input->id));
            run("aiedit.cancel", Access::Discard);
        } else {
            CHECK(direct.receive(input->id, initial, reply) == Verdict::Ready);
            run("aiedit.receive", Access::Receive);
            CHECK(direct.reject(input->id));
            run("aiedit.reject", Access::Discard);
        }
    }
    const auto id = direct.prepare_asset(initial, scope);
    request = std::get<RequestId>(run("aiedit.asset", Access::Place));
    CHECK(id && *id != request && direct.receive(*id, initial, reply) == Verdict::Ready);
    run("aiedit.receive", Access::Receive);
    const auto compared = direct.compare(*id);
    const auto shown = std::get<Comparison>(run("aiedit.compare", Access::Review));
    CHECK(compared && std::ranges::equal(compared->difference, shown.difference));
    CHECK(same(compared->diff.bounds, shown.diff.bounds) && compared->diff.changed == shown.diff.changed);
    token = shown.review;
    CHECK(std::get<std::vector<Region>>(run("aiedit.regions", Access::Review)).size() == 1);
    const auto kept = direct.choose_regions(compared->review, std::array<RegionId, 1>{1});
    token = std::get<RegionReview>(run("aiedit.choose", Access::Review)).review;
    const auto displayed = std::get<Preview>(run("aiedit.preview", Access::Review));
    CHECK(kept && displayed.proposed == color && displayed.original == blank);
    const auto filtered = std::get<Preview>(run("aiedit.scoped_preview", Access::ScopedPreview));
    CHECK(filtered.width == 1 && filtered.height == 1 && filtered.original == Pixels(1));
    CHECK(filtered.proposed == Pixels{{37, 51, 91, 192}} && filtered.difference[0] == 192);
    const auto applied = direct.accept(kept->review);
    const auto via_id = std::get<core::Result>(run("aiedit.accept", Access::Accept));
    CHECK(applied.committed && via_id.committed && same(applied.damage, via_id.damage));
    CHECK(direct.select_layer(direct.target(), 8) == Verdict::Ready);
    run("aiedit.select", Access::Host);
    CHECK(direct.correct(direct.target(), scope, image).committed);
    CHECK(std::get<core::Result>(run("aiedit.correct", Access::Correct)).committed);
    CHECK(direct.undo(direct.target()).committed);
    run("aiedit.undo", Access::History);
    CHECK(direct.redo(direct.target()).committed);
    run("aiedit.redo", Access::History);
    CHECK(direct.selection_changed(direct.target()) == Verdict::Ready);
    run("aiedit.selection_changed", Access::Host);
    CHECK(direct.set_locked(direct.target(), true) == Verdict::Ready);
    run("aiedit.lock", Access::Host);
    direct.set_drawing(true);
    run("aiedit.drawing", Access::Host);
    CHECK(std::get<State>(run("aiedit.state", Access::Read)).readiness == Verdict::Busy);
    CHECK(std::ranges::all_of(calls, [](auto n) { return n > 0; }));
}

void dispatch_rejects_unapproved_input() {
    const Pixels blank(2), paint(2, black);
    const ImageView image{2, 1, blank}, reply{2, 1, paint};
    Document doc(initial, image);
    const auto before = save(doc);
    const std::array<std::uint8_t, 2> mask{255, 0}, widened{255, 1};
    const Selection scope{Bounds{0, 0, 2, 1}, mask};
    const Authority grant{initial, Access::ExportCrop, scope};
    const auto bad = [&](Command command, Error error) {
        const auto result = execute(doc, grant, command);
        CHECK(result.error == error && result.verdict != Verdict::Ready && !recovery_ja(error).empty());
        CHECK(!doc.progress() && save(doc) == before);
    };
    bad({"aiedit.raw_input", 1, initial, op::Drawing{}}, Error::UnknownOperation);
    bad({"aiedit.prepare", 2, initial, op::Prepare{scope}}, Error::UnsupportedVersion);
    bad({"aiedit.prepare", 1, initial, op::Asset{scope}}, Error::WrongArguments);
    bad({"aiedit.prepare", 1, initial, op::Prepare{}}, Error::Denied);
    bad({"aiedit.prepare", 1, initial, op::Prepare{{scope.region, widened}}}, Error::Denied);
    bad({"aiedit.prepare", 1, Target{18, 0, 7}, op::Prepare{scope}}, Error::Denied);
    bad({"aiedit.layer", 1, initial, op::Layer{}}, Error::Denied);
    const auto prepared = execute(doc, grant, {"aiedit.prepare", 1, initial, op::Prepare{scope}});
    const auto request = std::get<Request>(prepared.output).id;
    const Command receive{"aiedit.receive", 1, initial, op::Receive{request, reply, 0}};
    CHECK(execute(doc, {initial, Access::Receive, {}, request + 1}, receive).error == Error::Denied);
    const Authority transport{initial, Access::Receive, {}, request};
    CHECK(execute(doc, transport, {"aiedit.receive", 1, initial,
          op::Receive{request, reply, 0, RowBand{0, 1}}}).error == Error::Invalid);
    doc.set_drawing(true);
    CHECK(execute(doc, transport, receive).error == Error::Busy);
    doc.set_drawing(false);
    CHECK(execute(doc, transport, receive).verdict == Verdict::Ready);
    CHECK(execute(doc, transport, receive).error == Error::Invalid);
    const auto compared = execute(doc, {initial, Access::Review, {}, request},
                                  {"aiedit.compare", 1, initial, op::Compare{request}});
    const auto token = std::get<Comparison>(compared.output).review;
    const Command accept{"aiedit.accept", 1, initial, op::Accept{token}};
    CHECK(execute(doc, transport, accept).error == Error::Denied);
    CHECK(execute(doc, {initial, Access::Accept, {}, request, token.serial + 1}, accept).error == Error::Denied);
    CHECK(save(doc) == before);
    const Authority approved{initial, Access::Accept, {}, request, token.serial};
    CHECK(execute(doc, approved, accept).verdict == Verdict::Ready);
    const auto accepted = save(doc);
    CHECK(execute(doc, approved, accept).error == Error::Stale && save(doc) == accepted);
    CHECK(doc.select_layer(doc.target(), 8) == Verdict::Ready);
    const auto target = doc.target();
    const Authority manual{target, Access::Correct, scope};
    CHECK(execute(doc, manual, {"aiedit.correct", 1, target,
          op::Correct{{scope.region, {}}, image}}).error == Error::Denied);
    CHECK(execute(doc, manual, {"aiedit.correct", 1, target,
          op::Correct{scope, image}}).verdict == Verdict::Ready);
    CHECK(execute(doc, manual, {"aiedit.correct", 1, target,
          op::Correct{scope, reply}}).error == Error::Stale);
    CHECK(std::ranges::equal(doc.layer_at(1).image.pixels, blank));
}

void exhaustive_binary_masks() {
    constexpr int w = 4, h = 3;
    const Pixels base(w * h, black), red(w * h, clear_red);
    std::size_t empty = 0, nonempty = 0;
    const auto check = [&](Bounds b, unsigned bits) {
        Document doc(initial, {w, h, base});
        const int cols = b.right - b.left, rows = b.bottom - b.top;
        std::vector<std::uint8_t> mask(static_cast<std::size_t>(cols * rows));
        for (std::size_t j = 0; j < mask.size(); ++j) mask[j] = (bits >> j & 1u) ? 255 : 0;
        const auto job = doc.prepare(initial, {b, mask});
        if (!bits) {
            CHECK(!job);
            ++empty;
            return;
        }
        ++nonempty;
        CHECK(job && doc.receive(job->id, initial, {cols, rows, std::span{red}.first(mask.size())})
                         == Verdict::Ready);
        const auto view = doc.compare(job->id);
        CHECK(view);
        // Independent reference: repeatedly propagate the smallest adjacent
        // index, instead of visiting the candidate with a flood fill.
        std::array<RegionId, w * h> labels{};
        for (int i = 0; i < w * h; ++i) {
            const int x = i % w, y = i / w;
            const bool in = x >= b.left && x < b.right && y >= b.top && y < b.bottom &&
                mask[static_cast<std::size_t>((y - b.top) * cols + x - b.left)];
            const auto p = static_cast<std::size_t>(i);
            CHECK(view->proposed.pixels[p] == (in ? clear_red : black));
            if (in) labels[p] = static_cast<RegionId>(i + 1);
        }
        for (std::size_t pass = 0; pass < labels.size(); ++pass) {
            for (std::size_t i = 0; i < labels.size(); ++i) {
                const auto merge = [&](std::size_t j) {
                    if (labels[i] && labels[j]) labels[i] = labels[j] = std::min(labels[i], labels[j]);
                };
                if (i % w) merge(i - 1);
                if (i >= w) merge(i - w);
            }
        }
        const auto groups = doc.regions(view->review);
        CHECK(groups && !groups->empty());
        std::size_t k = 0;
        for (std::size_t i = 0; i < labels.size(); ++i) {
            if (labels[i] != i + 1) continue;
            const auto count = static_cast<std::size_t>(std::ranges::count(labels, labels[i]));
            CHECK(groups->at(k).id == labels[i] && groups->at(k).changed == count);
            ++k;
        }
        CHECK(k == groups->size());
        const auto first = groups->front().id;
        const auto picked = doc.choose_regions(view->review, std::array{first});
        CHECK(picked && doc.accept(picked->review).committed);
        CHECK(doc.select_layer(doc.target(), 8) == Verdict::Ready);
        const Selection brush{Bounds{0, 0, w, h}, {}};
        CHECK(doc.correct(doc.target(), brush, {w, h, base}).committed);
        CHECK(doc.correct(doc.target(), brush, {w, h, red}).committed);
        const auto output = doc.layer_at(1).image.pixels;
        for (std::size_t i = 0; i < labels.size(); ++i)
            CHECK(output[i] == (labels[i] == first ? clear_red : black));
    };
    for (int left = 0; left < w; ++left) for (int right = left + 1; right <= w; ++right)
        for (int top = 0; top < h; ++top) for (int bottom = top + 1; bottom <= h; ++bottom)
            for (unsigned bits = 0; bits < (1u << ((right - left) * (bottom - top))); ++bits)
                check({left, top, right, bottom}, bits);
    CHECK(empty == 60 && nonempty == 6336);
}

void branch_peak_and_region_limits() {
    const Pixels base(8, black), blue(8, {0, 0, 255, 255}), white(8, {255, 255, 255, 255});
    const ImageView original{8, 1, base}, patch{8, 1, white};
    const Selection stroke{Bounds{0, 0, 8, 1}, {}};
    const auto reserved = Document(initial, original).storage_bytes();
    // At the exact unmasked preview ceiling, a complete choice needs no
    // decision plane. A proper subset must fit before it can be confirmed.
    for (const bool split : {false, true}) {
        auto answer = white;
        if (split) answer[4] = black;
        Document doc(initial, original, {.max_preview_bytes = 8 * 5});
        const auto token = review(doc, {8, 1, answer});
        const auto groups = doc.regions(token);
        CHECK(groups && groups->size() == (split ? 2u : 1u));
        auto choice = doc.choose_regions(token, std::array<RegionId, 1>{1});
        if (split) {
            CHECK(!choice && !doc.accept(token).committed && !doc.history_bytes());
            const auto again = doc.compare(token.id);
            choice = doc.choose_regions(again->review, std::array<RegionId, 2>{1, 6});
        }
        CHECK(choice && doc.accept(choice->review).committed);
        CHECK(std::ranges::equal(doc.layer_at(1).image.pixels, answer));
    }
    // Live layer, undone correction, new patch and staged correction coexist.
    const auto peak = reserved + 4 * 8 * sizeof(Rgba8);
    for (auto budget : {peak - 1, peak}) {
        Document doc(initial, original, {.max_working_bytes = budget});
        const auto id = doc.prepare_asset(initial, {});
        CHECK(id && doc.receive(*id, initial, {8, 1, blue}) == Verdict::Ready);
        CHECK(doc.accept(doc.compare(*id)->review).committed);
        CHECK(doc.select_layer(doc.target(), 8) == Verdict::Ready);
        CHECK(doc.correct(doc.target(), stroke, patch).committed && doc.undo(doc.target()).committed);
        const auto before = save(doc);
        const auto forked = doc.correct(doc.target(), stroke, original);
        if (budget < peak) {
            CHECK(!forked.committed && save(doc) == before && doc.redo(doc.target()).committed);
            CHECK(std::ranges::equal(doc.layer_at(1).image.pixels, white));
        } else {
            CHECK(forked.committed && !doc.redo_depth());
            CHECK(std::ranges::equal(doc.layer_at(1).image.pixels, base));
        }
    }
    for (const auto count : {Document::max_regions, Document::max_regions + 1}) {
        Pixels pixels(count * 2, black), result = pixels;
        for (std::size_t i = 0; i < result.size(); i += 2) result[i] = clear_red;
        const auto width = static_cast<int>(pixels.size());
        Document doc(initial, {width, 1, pixels});
        const auto token = review(doc, {width, 1, result});
        const auto listed = doc.regions(token);
        const auto choice = doc.choose_regions(token, std::array<RegionId, 1>{1});
        if (count == Document::max_regions) {
            CHECK(listed && listed->size() == count && choice && choice->diff.changed == 1);
        } else {
            CHECK(!listed && !choice && !doc.accept(token).committed);
        }
        CHECK(doc.reject(token.id) && !doc.history_bytes());
    }
}

void interleaved_layer_permissions() {
    const Pixels base(8, black), red(8, clear_red), white(8, {255, 255, 255, 255});
    const std::array layers{LayerView{{3}, {8, 1, white}}, LayerView{{7}, {8, 1, base}}};
    Document doc(initial, layers);
    const auto before = save(doc);
    const Selection all{Bounds{0, 0, 8, 1}, {}};
    const std::array<std::uint8_t, 8> ends{255, 0, 0, 0, 0, 0, 0, 255};
    const auto input = doc.prepare(initial, {{}, ends});
    CHECK(input && doc.receive(input->id, initial, {8, 1, red}) == Verdict::Ready);
    CHECK(doc.accept(doc.compare(input->id)->review).committed);
    CHECK(doc.select_layer(doc.target(), 8) == Verdict::Ready);
    CHECK(doc.correct(doc.target(), all, {8, 1, base}).committed); // authorized points now match holes
    CHECK(doc.history_bytes() == 32 + 16);
    CHECK(doc.select_layer(doc.target(), 3) == Verdict::Ready);
    const auto id = doc.prepare_asset(doc.target(), {});
    CHECK(id && doc.receive(*id, doc.target(), {8, 1, red}) == Verdict::Ready);
    CHECK(doc.accept(doc.compare(*id)->review).committed);
    CHECK(doc.select_layer(doc.target(), 9) == Verdict::Ready);
    CHECK(doc.correct(doc.target(), all, {8, 1, base}).committed); // distinct permission at same coordinates
    CHECK(doc.select_layer(doc.target(), 8) == Verdict::Ready);
    CHECK(doc.correct(doc.target(), all, {8, 1, white}).committed);
    const auto verify = [&] {
        for (std::size_t i = 0; i < ends.size(); ++i)
            CHECK(doc.layer_at(3).image.pixels[i] == (ends[i] ? white[i] : base[i]));
        CHECK(std::ranges::equal(doc.layer_at(2).image.pixels, base));
        CHECK(std::ranges::equal(doc.layer_at(1).image.pixels, base));
    };
    verify();
    for (int i = 0; i < 5; ++i) CHECK(doc.undo(doc.target()).committed);
    CHECK(save(doc).layers == before.layers);
    for (int i = 0; i < 5; ++i) CHECK(doc.redo(doc.target()).committed);
    verify();
    CHECK(doc.target().layer != 8 && doc.correct(doc.target(), all, {8, 1, base}).committed);
    CHECK(doc.correct(doc.target(), all, {8, 1, white}).committed);
    verify();
}

void large_drawing() {
    constexpr int w = 4096, rows = 16;
    constexpr std::size_t n = w * w, plane = n * sizeof(Rgba8);
    constexpr Rgba8 blue{0, 0, 255, 255}, red{255, 0, 0, 255};
    Document doc(initial, {w, w, Pixels(n, black)});
    const Bounds tiny{37, 2000, 38, 2001};
    const auto spot = doc.prepare(initial, {tiny, {}});
    CHECK(spot);
    for (int y = 0; y < w; y += rows) {
        const auto data = y == tiny.top ? ImageView{1, 1, std::span{&red, 1}} : ImageView{};
        CHECK(doc.receive_band(spot->id, initial, {y, y + rows}, data) == Verdict::Ready);
        CHECK(doc.progress()->document_rows == y + rows);
    }
    const auto tiny_view = doc.compare(spot->id);
    CHECK(tiny_view && same(tiny_view->diff.bounds, tiny) && tiny_view->diff.changed == 1);
    CHECK(doc.reject(spot->id));
    const auto first = doc.prepare_asset(initial, {});
    Pixels strip(w * rows, blue);
    CHECK(first);
    for (int y = 0; y < w; y += rows)
        CHECK(doc.receive_rows(*first, initial, y, {w, rows, strip}) == Verdict::Ready);
    const auto first_view = doc.compare(*first);
    CHECK(first_view && first_view->diff.changed == n);
    const auto full = doc.regions(first_view->review);
    CHECK(full && full->size() == 1 && full->front().changed == n);
    const auto chosen = doc.choose_regions(first_view->review, std::array<RegionId, 1>{1});
    CHECK(chosen && doc.accept(chosen->review).committed);
    CHECK(doc.select_layer(doc.target(), 8) == Verdict::Ready);
    CHECK(doc.history_bytes() == plane);
    const auto selected = doc.target();
    const Selection dot{Bounds{w - 1, w - 1, w, w}, {}};
    CHECK(doc.correct(selected, dot, {1, 1, std::span{&red, 1}}).committed);
    CHECK(doc.history_bytes() == plane + 4 && doc.layer_at(1).image.pixels.back() == red);
    CHECK(doc.undo(doc.target()).committed && doc.layer_at(1).image.pixels.back() == blue);

    std::fill(strip.begin(), strip.end(), red);
    const auto second = doc.prepare_asset(doc.target(), {});
    CHECK(second);
    for (int y = 0; y < w; y += rows)
        CHECK(doc.receive_rows(*second, doc.target(), y, {w, rows, strip}) == Verdict::Ready);
    CHECK(doc.accept(doc.compare(*second)->review).committed);
    CHECK(doc.history_bytes() == plane * 2 && doc.redo_depth() == 0);
    CHECK(doc.correct(doc.target(), dot, {1, 1, std::span{&red, 1}}).history_limit_exceeded);
    CHECK(doc.undo(doc.target()).committed && doc.undo_depth() == 1 && doc.redo_depth() == 1);
    CHECK(doc.history_bytes() == plane * 2);

    constexpr std::array<std::uint8_t, 8> ramp{0, 1, 127, 128, 254, 255, 0, 255};
    std::vector<std::uint8_t> mask(n);
    for (std::size_t i = 0; i < n; ++i) mask[i] = ramp[(i + i / w) % ramp.size()];
    auto input = doc.prepare(doc.target(), {{}, mask});
    CHECK(input && input->pixels[0] == Rgba8{} && input->pixels[1] == blue);
    for (int y = 0; y < w; y += rows)
        CHECK(doc.receive_rows(input->id, input->target, y, {w, rows, strip}) == Verdict::Ready);
    const auto view = doc.compare(input->id);
    CHECK(view && view->diff.selected == n * 3 / 4 && view->diff.changed == view->diff.selected);
    CHECK(!doc.preview(view->review, {0, 0, w, w}));
    const auto thumbnail = doc.preview(view->review, {0, 0, w, w}, 8);
    CHECK(thumbnail && thumbnail->width == 512 && thumbnail->height == 512);
    for (std::size_t i = 0; i < n; ++i) {
        CHECK(view->proposed.pixels[i] == Rgba8{mask[i], 0, static_cast<std::uint8_t>(255 - mask[i]), 255});
        CHECK(view->difference[i] == mask[i]);
    }
    CHECK(doc.reject(input->id) && doc.history_bytes() == 2 * plane);
    input.reset();
    CHECK(doc.redo(doc.target()).committed && doc.layer_count() == 3);
    for (std::size_t i = 0; i < doc.layer_count(); ++i) {
        const auto color = i == 0 ? black : i == 1 ? blue : red;
        CHECK(std::ranges::all_of(doc.layer_at(i).image.pixels, [=](auto p) { return p == color; }));
    }
    CHECK(doc.undo(doc.target()).committed);
    // A full-height seam splits the two halves. The isolated hole is never
    // writable and the unchosen half stays transparent on the new plane.
    std::fill(mask.begin(), mask.end(), 255);
    for (int y = 0; y < w; ++y) mask[static_cast<std::size_t>(y * w + w / 2)] = 0;
    mask[64 * w + 64] = 0;
    const auto second_half = doc.prepare_asset(doc.target(), {{}, mask});
    CHECK(second_half);
    for (int y = 0; y < w; y += rows)
        CHECK(doc.receive_rows(*second_half, doc.target(), y, {w, rows, strip}) == Verdict::Ready);
    const auto compared = doc.compare(*second_half);
    const auto retained = doc.progress()->reserved_bytes;
    CHECK(compared);
    const auto half = doc.choose_regions(compared->review, std::array<RegionId, 1>{1});
    CHECK(half && half->diff.changed == n / 2 - 1 && doc.progress()->reserved_bytes == retained);
    const auto across = doc.scoped_preview(half->review, {}, {w / 2 - 1, 0, w / 2 + 2, 1});
    CHECK(across && across->proposed == Pixels{red, {}, {}});
    CHECK(doc.preview(half->review, {64, 64, 65, 65})->proposed[0] == Rgba8{});
    CHECK(doc.reject(*second_half) && doc.redo_depth() == 1 && doc.history_bytes() == 2 * plane);
    for (std::size_t i = 0; i < n; ++i) mask[i] = ramp[(i + i / w) % ramp.size()];
    input = doc.prepare(doc.target(), {{}, mask});
    CHECK(input);
    std::fill(input->pixels.begin(), input->pixels.end(), red);
    CHECK(doc.receive(input->id, doc.target(), {w, w, input->pixels}) == Verdict::Ready);
    const auto again = doc.compare(input->id);
    CHECK(again && doc.accept(again->review).committed);
    CHECK(!doc.redo_depth() && doc.history_bytes() == plane * 2);
    CHECK(doc.undo(doc.target()).committed && doc.redo(doc.target()).committed);
    const auto restored = doc.layer_at(2).image.pixels;
    for (std::size_t i = 0; i < n; ++i)
        CHECK(restored[i] == Rgba8{mask[i], 0, static_cast<std::uint8_t>(255 - mask[i]), 255});
}
} // namespace

int main() {
    whole_layer();
    masked_crop();
    coverage_ramp();
    validation();
    guards();
    budgets_and_branching();
    live_monochrome_source();
    seams_and_row_delivery();
    difference_is_not_correctness();
    scoped_previews_and_review_lifetime();
    connected_review_and_correction();
    asset_manual_history();
    late_replies_and_revision_reserve();
    protected_frames_and_stale_inbetweens();
    frame_dispatch_isolation();
    operation_examples_and_replay();
    dispatch_rejects_unapproved_input();
    exhaustive_binary_masks();
    branch_peak_and_region_limits();
    interleaved_layer_permissions();
    large_drawing();
}
