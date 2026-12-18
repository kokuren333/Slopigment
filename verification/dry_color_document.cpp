// SPDX-License-Identifier: Apache-2.0
#include "modules/core/module.hpp"
#include "test_support.hpp"
#include <iostream>

using namespace slopigment;
using namespace slopigment::studio;

static void dot(core::Document& doc, int x, int y, Brush brush = {}, core::BrushPaint paint = {}) {
    const auto target = doc.target();
    CHECK(doc.ink(target, {Event::Begin, 1, {x, y, 65535, true}}, brush, paint).verdict
          == Verdict::Ready);
    const auto end = doc.ink(target, {Event::End, 1, {}});
    CHECK(end.verdict == Verdict::Ready && end.committed);
}

static auto pixel(const core::Document& doc, LayerId layer, int x, int y) {
    return doc.layer_pixels(layer).pixel(x, y);
}

int main() {
    core::Document doc(1, 96, 64);
    core::BrushPaint red;
    red.foreground = {65535, 0, 0, 65535};
    constexpr color::Rgba16 black{0, 0, 0, 65535};
    constexpr color::Rgba16 clear{};
    constexpr Brush eraser{1, 1, true};
    const auto reference = doc.target().layer;
    dot(doc, 20, 20);
    CHECK(doc.create_layer(doc.target()) == Verdict::Ready);
    const auto layer = doc.target().layer;
    dot(doc, 16, 20); // Grey under an RGBA override in the first tile.
    dot(doc, 84, 20); // Grey fallback in a separate tile.
    CHECK(!doc.layer_pixels(layer).is_color());
    const auto original_depth = doc.undo_depth();
    dot(doc, 22, 20, {}, red);
    CHECK(doc.undo_depth() == original_depth + 1);
    CHECK(doc.layer_pixels(layer).is_color());
    CHECK(pixel(doc, layer, 22, 20) == red.foreground);
    CHECK(pixel(doc, layer, 16, 20) == black && pixel(doc, layer, 84, 20) == black);
    CHECK(pixel(doc, reference, 20, 20) == black && pixel(doc, reference, 22, 20) == clear);

    CHECK(doc.undo(doc.target()).committed);
    CHECK(!doc.layer_pixels(layer).is_color() && pixel(doc, layer, 22, 20) == clear);
    CHECK(doc.redo(doc.target()).committed);
    CHECK(pixel(doc, layer, 22, 20) == red.foreground);

    dot(doc, 22, 20, eraser);
    CHECK(pixel(doc, layer, 22, 20) == clear && pixel(doc, layer, 16, 20) == black);
    CHECK(doc.undo(doc.target()).committed && pixel(doc, layer, 22, 20) == red.foreground);
    CHECK(doc.redo(doc.target()).committed && pixel(doc, layer, 22, 20) == clear);

    // An all-transparent RGBA tile must hide its latent original ink.
    dot(doc, 84, 20, eraser);
    CHECK(pixel(doc, layer, 84, 20) == clear && doc.layer_pixels(layer).color_tile_count() == 2);
    CHECK(doc.undo(doc.target()).committed && pixel(doc, layer, 84, 20) == black);
    CHECK(doc.redo(doc.target()).committed && pixel(doc, layer, 84, 20) == clear);

    const auto target = doc.target();
    const auto depth = doc.undo_depth();
    CHECK(doc.ink(target, {Event::Begin, 1, {28, 20, 65535, true}}, {}, red).verdict
          == Verdict::Ready);
    CHECK(pixel(doc, layer, 28, 20) == red.foreground);
    CHECK(doc.ink(target, {Event::Cancel, 1, {}}).verdict == Verdict::Ready);
    CHECK(pixel(doc, layer, 28, 20) == clear && doc.target() == target && doc.undo_depth() == depth);
    red.wet = true;
    CHECK(doc.ink(target, {Event::Begin, 1, {28, 20, 65535, true}}, {}, red).verdict
          == Verdict::Invalid);
    CHECK(!doc.drawing() && doc.target() == target && doc.undo_depth() == depth);
    CHECK(pixel(doc, reference, 20, 20) == black);
    std::cout << "PASS: dry Round color/eraser, gray fallback, empty RGBA override, Undo/Redo, Cancel\n";
}
