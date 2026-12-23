// SPDX-License-Identifier: Apache-2.0
#include "modules/animation/module.hpp"
#include "test_support.hpp"
#include <iostream>
#include <stdexcept>
#include <vector>

using namespace slopigment;
using namespace slopigment::studio;
using namespace slopigment::studio::animation;

static auto pixels(const Timeline& timeline, CelId id) {
    const auto& doc = *timeline.document(id);
    const auto& canvas = doc.layers().canvas(doc.target().layer);
    std::vector<std::uint16_t> result;
    for (int y = 0; y < doc.layers().height(); ++y)
        for (int x = 0; x < doc.layers().width(); ++x)
            result.push_back(canvas.alpha(x, y));
    return result;
}

static void stroke(Timeline& timeline, const CelTarget& target, int y) {
    const Brush pen{3, 1, false, TipShape::Ink};
    CHECK(timeline.ink(target, {Event::Begin, 1, {9, y, 8192, true}}, pen).verdict == Verdict::Ready);
    CHECK(timeline.ink(target, {Event::Move, 1, {24, y, 61440, true}}, pen).verdict == Verdict::Ready);
    CHECK(timeline.ink(target, {Event::End, 1, {}}, pen).committed);
}

int main() {
    Timeline timeline(9, 96, 64, 8, {48000, 2002});
    CHECK(timeline.rate().numerator == 24000 && timeline.rate().denominator == 1001);
    CHECK(timeline.frame_count() == 8);
    CHECK(timeline.add_track(0, 1, TrackRole::Character) == Verdict::Ready);
    CHECK(timeline.add_track(0, 2, TrackRole::Background) == Verdict::Stale);
    CHECK(timeline.add_track(timeline.revision(), 2, TrackRole::Background) == Verdict::Ready);
    CHECK(timeline.add_track(timeline.revision(), 3, TrackRole::Effects) == Verdict::Ready);
    for (auto id : {10, 11, 12, 20})
        CHECK(timeline.create_cel(timeline.revision(), id) == Verdict::Ready);
    CHECK(timeline.create_cel(timeline.revision(), 10) == Verdict::Invalid);
    CHECK(timeline.expose(timeline.revision(), 1, {0, 2}, 10) == Verdict::Ready);
    CHECK(timeline.expose(timeline.revision(), 1, {2, 6}, 11) == Verdict::Ready);
    CHECK(timeline.expose(timeline.revision(), 1, {6, 8}, 12) == Verdict::Ready);
    CHECK(timeline.expose(timeline.revision(), 2, {0, 8}, 20) == Verdict::Ready);
    CHECK(timeline.expose(timeline.revision(), 1, {1, 3}, 10) == Verdict::Invalid);
    CHECK(timeline.expose(timeline.revision(), 3, {0, 9}, 20) == Verdict::Invalid);
    CHECK(timeline.target_at(1, 0)->document.document == 10);
    CHECK(timeline.target_at(1, 1)->document.document == 10);
    CHECK(timeline.target_at(1, 2)->document.document == 11);
    CHECK(timeline.target_at(1, 5)->document.document == 11);
    CHECK(timeline.target_at(1, 6)->document.document == 12);
    CHECK(!timeline.target_at(1, 8));
    CHECK(!timeline.target_at(3, 0)); // no implicit exposure
    const auto blank = pixels(timeline, 11);
    stroke(timeline, *timeline.target_at(1, 0), 12);
    stroke(timeline, *timeline.target_at(1, 6), 39);
    stroke(timeline, *timeline.target_at(2, 0), 24);
    const auto key_a = pixels(timeline, 10), key_b = pixels(timeline, 12);
    const auto background = pixels(timeline, 20);
    CHECK(key_a != blank && key_b != blank && background != blank);
    const auto old = *timeline.target_at(1, 2);
    CHECK(timeline.add_reference(timeline.revision(), {{0,8}, ReferenceKind::Storyboard, "story-01"}) == Verdict::Ready);
    CHECK(timeline.add_reference(timeline.revision(), {{0,8}, ReferenceKind::Draft3D, "mesh-shot-01"}) == Verdict::Ready);
    CHECK(timeline.references().size() == 2);
    CHECK(timeline.protect(timeline.revision(), 10, true) == Verdict::Ready);
    CHECK(timeline.protect(timeline.revision(), 12, true) == Verdict::Ready);
    CHECK(timeline.protect(timeline.revision(), 20, true) == Verdict::Ready);
    CHECK(timeline.ink(old, {Event::Begin, 1, {8, 9, 65535, true}}).verdict == Verdict::Stale);
    auto target = *timeline.target_at(1, 1);
    CHECK(timeline.ink(target, {Event::Begin, 1, {8, 9, 65535, true}}).verdict == Verdict::Invalid);
    CHECK(timeline.undo(target).verdict == Verdict::Invalid);
    CHECK(timeline.create_layer(target) == Verdict::Invalid);
    CHECK(timeline.set_opacity(target, 1) == Verdict::Invalid);
    CHECK(timeline.clear_exposure(timeline.revision(), 1, 0) == Verdict::Invalid);
    target = *timeline.target_at(1, 2);
    const Brush pen{3, 1, false, TipShape::Ink};
    CHECK(timeline.ink(target, {Event::Begin, 1, {8, 28, 65535, true}}, pen).verdict == Verdict::Ready);
    CHECK(timeline.drawing());
    CHECK(timeline.protect(timeline.revision(), 11, true) == Verdict::Busy);
    CHECK(timeline.ink(*timeline.target_at(1, 3), {Event::Move, 1, {10, 28, 65535, true}}, pen).verdict == Verdict::Stale);
    CHECK(timeline.ink(target, {Event::Cancel, 1, {}}, pen).verdict == Verdict::Ready);
    CHECK(!timeline.drawing() && pixels(timeline, 11) == blank);
    stroke(timeline, target, 28);
    const auto middle = pixels(timeline, 11);
    CHECK(middle != blank);
    CHECK(timeline.target_at(1, 5)->document == timeline.target_at(1, 2)->document);
    CHECK(timeline.ink(target, {Event::Begin, 1, {8, 28, 65535, true}}, pen).verdict == Verdict::Stale);
    CHECK(timeline.undo(*timeline.target_at(1, 5)).committed);
    CHECK(pixels(timeline, 11) == blank);
    CHECK(timeline.redo(*timeline.target_at(1, 2)).committed);
    CHECK(pixels(timeline, 11) == middle);
    CHECK(pixels(timeline, 10) == key_a && pixels(timeline, 12) == key_b);
    CHECK(pixels(timeline, 20) == background);
    CHECK(timeline.clear_exposure(timeline.revision(), 1, 2) == Verdict::Ready);
    CHECK(!timeline.target_at(1, 2) && !timeline.target_at(1, 5));
    CHECK(timeline.expose(timeline.revision(), 1, {3,6}, 11) == Verdict::Ready);
    CHECK(!timeline.target_at(1, 2) && timeline.target_at(1, 3)->document.document == 11);
    CHECK(pixels(timeline, 11) == middle);
    CHECK(timeline.references()[0].asset == "story-01" && timeline.references()[1].asset == "mesh-shot-01");
    std::cout << "PASS: exact frame holds, two protected key cels, protected background, independent middle cel, stale target, Cancel and Undo/Redo, reference metadata separate\n";
}
