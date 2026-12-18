// SPDX-License-Identifier: Apache-2.0
#include "modules/core/module.hpp"
#include "test_support.hpp"
#include <cstdint>
#include <iostream>
#include <utility>
#include <vector>

using namespace slopigment;
using namespace slopigment::studio;

static auto scan(const core::Document& doc, LayerId layer) {
    std::vector<std::uint16_t> pixels;
    const auto& canvas = doc.layers().canvas(layer);
    for (int y = 0; y < 64; ++y)
        for (int x = 0; x < 96; ++x)
            pixels.push_back(canvas.alpha(x, y));
    return pixels;
}

static void draw(core::Document& doc, int y) {
    const auto target = doc.target();
    const Brush pen{5, 1, false, TipShape::Ink};
    CHECK(doc.ink(target, {Event::Begin, 1, {9, y, 8192, true}}, pen).verdict == Verdict::Ready);
    CHECK(doc.ink(target, {Event::Move, 1, {24, y, 61440, true}}, pen).verdict == Verdict::Ready);
    CHECK(doc.ink(target, {Event::Move, 1, {40, y, 8192, true}}, pen).verdict == Verdict::Ready);
    CHECK(doc.ink(target, {Event::End, 1, {}}, pen).verdict == Verdict::Ready);
}

int main() {
    core::Document doc(1, 96, 64);
    const auto original_layer = doc.target().layer;
    draw(doc, 12);
    const auto original_ink = scan(doc, original_layer);
    CHECK(original_ink[12 * 96 + 24] != 0);
    CHECK(doc.create_layer(doc.target()) == Verdict::Ready);
    const auto edit_layer = doc.target().layer;
    CHECK(edit_layer != original_layer);
    const auto blank = scan(doc, edit_layer);
    const auto undo_depth = doc.undo_depth();
    draw(doc, 39);
    CHECK(scan(doc, original_layer) == original_ink);
    CHECK(scan(doc, edit_layer) != blank);
    CHECK(doc.undo_depth() == undo_depth + 1);
    CHECK(doc.undo(doc.target()).verdict == Verdict::Ready);
    CHECK(scan(doc, edit_layer) == blank && scan(doc, original_layer) == original_ink);
    auto snapshot = doc.snapshot();
    CHECK(snapshot.has_value());
    core::Document restored(2, std::move(*snapshot));
    CHECK(restored.target().layer == edit_layer);
    CHECK(restored.undo_depth() == 0);
    CHECK(scan(restored, edit_layer) == blank && scan(restored, original_layer) == original_ink);
    std::cout << "PASS: one-stroke Undo, original layer unchanged, in-memory snapshot restored (12288 alpha samples)\n";
}
