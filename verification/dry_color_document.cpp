// SPDX-License-Identifier: Apache-2.0
#include "modules/core/module.hpp"
#include "test_support.hpp"
#include <array>
#include <iostream>
#include <vector>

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


static void pencil_on_color_layer() {
    core::Document doc(2, 128, 64), gray(3, 128, 64), smooth(4, 128, 64);
    constexpr Brush pencil{5, 1, false, TipShape::Round, 100};
    constexpr Brush plain{5, 1};
    constexpr Brush eraser{1, 1, true};
    constexpr color::Rgba16 black{0, 0, 0, 65535};
    core::BrushPaint red;
    red.foreground = {65535, 0, 0, 65535};
    const auto reference = doc.target().layer;
    dot(doc, 85, 20);
    CHECK(doc.create_layer(doc.target()) == Verdict::Ready);
    const auto layer = doc.target().layer;
    dot(doc, 90, 30); // Untouched fallback ink in the second tile.
    dot(doc, 20, 20, {}, red);
    dot(doc, 24, 20, {}, red); // Nearby but outside the overlapping pencil's center.
    const auto capture = [&]() {
        std::vector<color::Rgba16> result;
        for (int y = 0; y < 64; ++y)
            for (int x = 0; x < 128; ++x)
                result.push_back(pixel(doc, layer, x, y));
        return result;
    };
    const auto before = capture();

    // Pencil elsewhere on the same already-colored layer. Its coverage must
    // match the old mono brush, not a silent grain-free Round fallback.
    dot(gray, 80, 20, pencil);
    dot(smooth, 80, 20, plain);
    dot(doc, 80, 20, pencil);
    bool grain_visible = false;
    for (int y = 15; y <= 25; ++y) {
        for (int x = 75; x <= 85; ++x) {
            const auto with_grain = pixel(gray, gray.target().layer, x, y);
            const auto without_grain = pixel(smooth, smooth.target().layer, x, y);
            CHECK(pixel(doc, layer, x, y) == with_grain);
            grain_visible |= with_grain != without_grain;
        }
    }
    CHECK(grain_visible && pixel(doc, layer, 90, 30) == black);
    CHECK(pixel(doc, layer, 20, 20) == red.foreground);
    const auto separated = capture();
    CHECK(doc.undo(doc.target()).committed && capture() == before);
    CHECK(doc.redo(doc.target()).committed && capture() == separated);

    // A real overlap darkens red exactly once using the document-space mask.
    dot(gray, 20, 20, {1, 1, false, TipShape::Round, 100});
    const Brush overlap{1, 1, false, TipShape::Round, 100};
    const auto amount = pixel(gray, gray.target().layer, 20, 20);
    CHECK(amount.a > 0);
    const auto expected = color::source_over(amount, red.foreground);
    CHECK(expected != red.foreground);
    const auto target = doc.target();
    CHECK(doc.ink(target, {Event::Begin, 1, {20, 20, 65535, true}}, overlap).verdict == Verdict::Ready);
    CHECK(pixel(doc, layer, 20, 20) == expected);
    CHECK(doc.ink(target, {Event::Cancel, 1, {}}).verdict == Verdict::Ready);
    CHECK(doc.target() == target && capture() == separated);
    dot(doc, 20, 20, overlap);
    CHECK(pixel(doc, layer, 20, 20) == expected && pixel(doc, layer, 24, 20) == red.foreground);
    const auto crossed = capture();
    CHECK(doc.undo(doc.target()).committed && capture() == separated);
    CHECK(doc.redo(doc.target()).committed && capture() == crossed);
    dot(doc, 20, 20, eraser);
    CHECK(pixel(doc, layer, 20, 20) == color::Rgba16{});
    CHECK(doc.undo(doc.target()).committed && capture() == crossed);
    CHECK(pixel(doc, reference, 85, 20) == black);
}

static void nonround_color() {
    constexpr int w = 132, h = 68;
    constexpr std::array points{Sample{55, 22, 22000, true}, Sample{71, 30, 63317, true},
        Sample{81, 39, 0, true}, Sample{102, 44, 48703, true}, Sample{113, 48, 34000, true}};
    for (auto shape : {TipShape::Ink, TipShape::Flat, TipShape::Soft}) {
        for (auto deposition : {Deposition::Uniform, Deposition::Buildup}) {
            core::Document doc(1, w, h);
            const auto reference = doc.target().layer;
            dot(doc, 24, 20);
            CHECK(doc.create_layer(doc.target()) == Verdict::Ready);
            const auto layer = doc.target().layer;
            dot(doc, 126, 20); // Unaffected fallback ink in an edited tile.
            const auto capture = [&]() {
                std::vector<color::Rgba16> image;
                for (int y = 0; y < h; ++y)
                    for (int x = 0; x < w; ++x)
                        image.push_back(pixel(doc, layer, x, y));
                return image;
            };
            const auto doc_before = capture();
            const auto revision_before = doc.target();
            const auto depth_before = doc.undo_depth();
            const Brush brush{6, 1, false, shape, 47, deposition};
            core::BrushPaint paint;
            paint.foreground = {19325, 9921, 22807, 32771};
            paint.deposit = 40219;
            paint.width = {true, true, 87};
            Canvas mask(w, h), round(w, h);
            Stroke coverage(mask, brush, paint.width, paint.deposit);
            auto round_brush = brush;
            round_brush.shape = TipShape::Round;
            Stroke circle(round, round_brush, paint.width, paint.deposit);

            const auto path = [&](bool cancel) {
                const auto target = doc.target();
                for (std::size_t i = 0; i < points.size(); ++i) {
                    const auto r = doc.ink(target, {i ? Event::Move : Event::Begin, 13, points[i]},
                                           brush, paint);
                    CHECK(r.verdict == Verdict::Ready && !r.committed);
                }
                return doc.ink(target, {cancel ? Event::Cancel : Event::End, 13, {}});
            };

            CHECK(path(true).verdict == Verdict::Ready);
            CHECK(capture() == doc_before && !doc.layer_pixels(layer).is_color());
            CHECK(doc.target() == revision_before && doc.undo_depth() == depth_before);
            CHECK(path(false).committed && doc.layer_pixels(layer).is_color());
            for (auto s : points) {
                coverage.append(s);
                circle.append(s);
            }

            constexpr std::uint64_t denominator = 65535ULL * 65535ULL;
            const auto committed = capture();
            bool different_from_round = false;
            std::size_t modified = 0;
            for (int y = 0; y < h; ++y) {
                for (int x = 0; x < w; ++x) {
                    const auto a = mask.alpha(x, y);
                    different_from_round |= a != round.alpha(x, y);
                    const auto component = [&](auto c) {
                        const auto amount = brush.builds_up() ? 65535 : paint.deposit;
                        return std::uint16_t((std::uint64_t(c) * amount * a + denominator / 2)
                                             / denominator);
                    };
                    const auto i = std::size_t(y) * w + x;
                    const auto p = paint.foreground;
                    const color::Rgba16 src{component(p.r), component(p.g),
                                            component(p.b), component(p.a)};
                    const auto actual = committed[i];
                    CHECK(actual == color::source_over(src, doc_before[i]));
                    CHECK(actual.r <= actual.a && actual.g <= actual.a && actual.b <= actual.a);
                    modified += actual != doc_before[i];
                }
            }
            CHECK(different_from_round && modified > 20);
            CHECK(pixel(doc, layer, 92, 42) == color::Rgba16{}); // Gap never bridged.
            CHECK(pixel(doc, reference, 24, 20) == color::Rgba16{0, 0, 0, 65535});
            CHECK(doc.undo(doc.target()).committed && capture() == doc_before);
            CHECK(doc.redo(doc.target()).committed && capture() == committed);
        }
    }
}

static void unsupported_paint_leaves_no_contact() {
    core::Document doc(1, 96, 64);
    constexpr Brush ink{3, 1, false, TipShape::Ink};
    constexpr Brush eraser{3, 1, true, TipShape::Round};
    const auto target = doc.target();
    const auto begin = InkEvent{Event::Begin, 1, {28, 20, 65535, true}};
    const auto refuse = [&](Brush brush, core::BrushPaint paint) {
        CHECK(doc.ink(target, begin, brush, paint).verdict == Verdict::Invalid);
        CHECK(!doc.drawing() && doc.target() == target && doc.undo_depth() == 0);
        CHECK(pixel(doc, target.layer, 28, 20) == color::Rgba16{});
    };
    core::BrushPaint paint;
    paint.wet = true;
    refuse(ink, paint);
    refuse(eraser, paint);
    paint.wet = false;
    paint.pickup = 100;
    refuse(ink, paint);
    refuse(eraser, paint);
    paint.pickup = 0;
    paint.foreground = {32772, 0, 0, 32771};
    refuse(ink, paint);
    paint.foreground = {32771, 0, 0, 32771};
    auto invalid = ink;
    invalid.shape = static_cast<TipShape>(99);
    refuse(invalid, paint);
    dot(doc, 28, 20, ink, paint);
    const auto color_target = doc.target();
    const auto center = pixel(doc, target.layer, 28, 20);
    CHECK(center.a > 0);
    for (auto invalid_eraser : {Brush{3, 1, true, TipShape::Flat},
                                Brush{3, 1, true, TipShape::Round, 23}}) {
        CHECK(doc.ink(color_target, begin, invalid_eraser).verdict == Verdict::Invalid);
        CHECK(!doc.drawing() && doc.target() == color_target && doc.undo_depth() == 1);
        CHECK(pixel(doc, target.layer, 28, 20) == center);
    }
}

int main() {
    nonround_color();
    unsupported_paint_leaves_no_contact();
    pencil_on_color_layer();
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
    std::cout << "PASS: dry Round/Ink/Flat/Soft RGBA16, dry mask/flow, flat eraser exclusion, Undo/Redo, Cancel\n";
}
