// SPDX-License-Identifier: Apache-2.0
#include "stroke.hpp"
#include "test_support.hpp"
#include <algorithm>
#include <climits>
#include <cmath>
#include <iostream>
#include <utility>
#include <vector>

using namespace slopigment;

namespace {
void contact_and_release() {
    Canvas c(80, 32);
    Stroke pen(c, {4, 4});
    CHECK(!pen.active() && pen.append(std::span<const Sample>{}).empty());
    CHECK(pen.append({12, 10, 65535, false}).empty());
    CHECK(pen.append({12, 10, 0, true}).empty());
    CHECK(c.tile_count() == 0);
    const auto first = pen.append({12, 10, 1, true});
    CHECK(first.left == 8 && first.top == 6 && first.right == 17 && first.bottom == 15);
    CHECK(pen.active() && c.alpha(12, 10) == 1);
    CHECK(pen.append({12, 10, 1, true}).empty());
    pen.append({12, 10, 32768, true});
    CHECK(c.alpha(12, 10) == 32768);
    pen.append({12, 10, 12000, true});
    CHECK(c.alpha(12, 10) == 32768);
    pen.append({13, 10, 32768, true}); // shorter than the next grid interval
    CHECK(c.alpha(17, 10) > 0 && c.alpha(18, 10) == 0);
    const auto preview = c;
    CHECK(pen.append({70, 30, 65535, false}).empty());
    CHECK(!pen.active() && pen.cancel().empty());
    for (int y = 0; y < 32; ++y)
        for (int x = 0; x < 80; ++x)
            CHECK(preview.alpha(x, y) == c.alpha(x, y));
    pen.append({12, 10, 32768, true});
    pen.finish();
    pen.finish();
    CHECK(c.alpha(12, 10) == 49152);
    CHECK(c.alpha(70, 30) == 0);
}

void interruptions() {
    for (Sample stop : {Sample{25, 3, 65535, false}, Sample{25, 3, 0, true},
                        Sample{-1, 3, 65535, true}, Sample{64, 3, 65535, true},
                        Sample{3, -1, 65535, true}, Sample{3, 7, 65535, true},
                        Sample{INT_MIN, INT_MAX, 65535, true}}) {
        Canvas c(64, 7);
        Stroke pen(c, {2});
        CHECK(pen.append(stop).empty() && !pen.active() && c.tile_count() == 0);
        pen.append({3, 3, 12345, true});
        CHECK(pen.append(stop).empty() && !pen.active());
        pen.append({60, 3, 65535, true});
        CHECK(c.alpha(3, 3) == 12345 && c.alpha(60, 3) == 65535);
        for (int x = 6; x < 58; ++x) CHECK(c.alpha(x, 3) == 0);
    }
}

void interpolation_and_phase() {
    Canvas c(24, 10);
    const Sample ramp[]{{2, 3, 10000, true}, {12, 3, 30000, true},
                        {12, 7, 0, false}, {12, 7, 30000, true}, {2, 7, 10000, true}};
    draw_stroke(c, {1}, ramp);
    for (int x = 2; x <= 12; ++x) {
        CHECK(c.alpha(x, 3) == 10000 + 2000 * (x - 2));
        CHECK(c.alpha(x, 7) == c.alpha(x, 3));
    }
    CHECK(c.alpha(1, 3) == 6250 && c.alpha(13, 3) == 18750);

    // At y=12 the edge of a radius-4 stamp has weights 17/32, 13/32
    // and 1/32 at horizontal offsets 0, 1 and 2. The contacts at x=11
    // and x=22 must not reset the grid starting at x=8.
    Canvas grid(32, 32);
    Stroke pen(grid, {4, 4});
    pen.append({8, 8, 32000, true});
    pen.append({11, 8, 32000, true});
    pen.append({22, 8, 32000, true});
    for (int x : {8, 11, 12, 16, 20, 22}) CHECK(grid.alpha(x, 12) == 17000);
    CHECK(grid.alpha(14, 12) == 1000 && grid.alpha(15, 12) == 13000);
    pen.append({22, 18, 32000, true});
    CHECK(grid.alpha(26, 10) == 17000 && grid.alpha(26, 12) == 1000);
}

void pressure_width() {
    Canvas c(161, 75);
    CHECK(rejects([&] { Stroke invalid(c, {12}, {true, true, 0}); }));
    CHECK(rejects([&] { Stroke invalid(c, {12}, {true, true, 101}); }));
    Stroke pen(c, {32}, {true, false, 50});
    CHECK(pen.append({8, 37, 0, true}).empty());
    // Sparse samples: a one-pixel radius must not leave gaps at the normal
    // spacing of a radius-32 brush. Opacity stays at 50% across the ramp.
    pen.append({8, 37, 1, true});
    pen.append({48, 37, 1, true});
    for (int x = 8; x <= 48; ++x) {
        CHECK(c.alpha(x, 37) == 32767);
        CHECK(c.alpha(x, 38) && !c.alpha(x, 39));
    }
    pen.append({112, 37, 65535, true});
    CHECK(c.alpha(112, 37) == 32767);
    CHECK(c.alpha(112, 69) && !c.alpha(112, 70));
    CHECK(c.alpha(80, 53) && !c.alpha(80, 60)); // a real interpolated width
    pen.cancel();
    CHECK(c.tile_count() == 0);

    // A stationary peak widens a dot. The latest (lighter) pressure starts
    // the next move without retracting the already committed peak.
    Stroke dot(c, {10}, {true, true, 50});
    dot.append({20, 37, 1, true});
    CHECK(c.alpha(20, 37) == 1 && !c.alpha(20, 40));
    dot.append({20, 37, 65535, true});
    dot.append({20, 37, 1, true});
    dot.append({140, 37, 1, true});
    CHECK(c.alpha(20, 45) == 32767);
    CHECK(c.alpha(60, 37) == 1 && !c.alpha(60, 39));
}

void expressive_tips() {
    Canvas soft(129, 129), flat(129, 129), paper(129, 129), half(129, 129);
    const Sample mark{64, 64, 65535, true};
    const Brush pencil{12, 1, false, TipShape::Round, 100};
    Stroke spray(soft, {12, 1, false, TipShape::Soft});
    spray.append(mark);
    CHECK(soft.alpha(64, 64) == 65535 && soft.alpha(77, 64) == 0);
    // A soft tip has no opaque plateau. Check both sides of a tile seam.
    for (int i = 1; i <= 12; ++i) {
        CHECK(soft.alpha(64 + i, 64) < soft.alpha(63 + i, 64));
        CHECK(soft.alpha(64 + i, 64) == soft.alpha(64, 64 - i));
    }
    Stroke chisel(flat, {12, 1, false, TipShape::Flat});
    chisel.append(mark);
    CHECK(flat.alpha(75, 67) == 65535 && flat.alpha(64, 69) == 0);
    CHECK(flat.alpha(64, 68) == 32768 && flat.alpha(76, 68) == 16384);
    Stroke textured(paper, pencil), lighter(half, {12, 1, false, TipShape::Round, 50});
    textured.append(mark);
    lighter.append(mark);
    const Canvas first = paper;
    textured.append({63, 64, 65535, true});
    textured.append(mark);
    unsigned low = 65535, high = 0;
    for (int y = 58; y <= 70; ++y) {
        for (int x = 58; x <= 70; ++x) {
            const unsigned a = first.alpha(x, y);
            low = std::min(low, a);
            high = std::max(high, a);
            CHECK(paper.alpha(x, y) == a); // no noise build-up as the nib moves
            CHECK(half.alpha(x, y) >= a && half.alpha(x, y) >= 32767);
        }
    }
    CHECK(low < 10000 && high > 55000);
    textured.cancel();
    CHECK(!paper.tile_count());

    for (auto shape : {TipShape::Round, TipShape::Soft, TipShape::Flat}) {
        Canvas edge(1, 1);
        Stroke large(edge, {1024, 0, false, shape, 100});
        large.append({0, 0, 1, true});
        CHECK(edge.alpha(0, 0) == 1);
        large.cancel();
        CHECK(!edge.tile_count() && !large.active());
        Canvas erase(129, 129);
        erase.dab(mark, 16);
        Stroke eraser(erase, {12, 0, true, shape, 100});
        eraser.append(mark);
        CHECK(!erase.alpha(64, 64) && !erase.alpha(64, 74));
        eraser.cancel();
        CHECK(erase.alpha(64, 74) == 65535);
    }
    CHECK(rejects([&] { Stroke bad(soft, {1, 0, false, TipShape::Round, 101}); }));
    CHECK(rejects([&] { Stroke bad(soft, {1, 0, false, static_cast<TipShape>(255)}); }));
}

void ink_dynamics() {
    const Brush fine{2, 0, false, TipShape::Ink};
    const Brush broad{6, 0, false, TipShape::Ink};
    const WidthDynamics dynamic{true, true, 100}, width_only{true, false, 100};
    const WidthDynamics opacity_only{false, true, 100}, reduced{true, true, 50};
    CHECK(dynamic.opacity(0, TipShape::Ink) == 0);
    CHECK(dynamic.opacity(6554, TipShape::Ink) < 6554);
    CHECK(dynamic.opacity(32768, TipShape::Ink) > 60000);
    CHECK(dynamic.opacity(39321, TipShape::Ink) == 65535);
    CHECK(dynamic.opacity(65535, TipShape::Ink) == 65535);
    CHECK(reduced.opacity(39321, TipShape::Ink) == 32767);
    CHECK(width_only.opacity(1, TipShape::Ink) == 65535);
    CHECK(dynamic.opacity(16384, TipShape::Round) == 16384);
    CHECK(dynamic.opacity(16384, TipShape::Soft) == 16384);
    CHECK(dynamic.opacity(16384, TipShape::Flat) == 16384);
    std::uint16_t previous = 0;
    for (unsigned p = 1; p <= 65535; ++p) {
        const auto coverage = dynamic.opacity(static_cast<std::uint16_t>(p), TipShape::Ink);
        CHECK(coverage >= previous);
        previous = coverage;
    }

    // A weak dot at the smallest nib has lower edge coverage than two
    // adjacent strong inputs. Solid opacity is independently selectable.
    Canvas dots(129, 64);
    Stroke thin(dots, fine, dynamic);
    thin.append({20, 10, 3277, true});
    CHECK(dots.alpha(20, 10) == dynamic.opacity(3277, TipShape::Ink));
    CHECK(dots.alpha(21, 10) == 0);
    thin.finish();
    thin.append({40, 10, 65535, true});
    CHECK(dots.alpha(40, 10) == 65535 && dots.alpha(42, 10) && !dots.alpha(43, 10));
    thin.finish();

    Stroke thick(dots, broad, width_only);
    thick.append({64, 32, 16000, true});
    thick.finish();
    thick.append({92, 32, 17000, true});
    thick.finish();
    CHECK(dots.alpha(64, 32) == 65535 && dots.alpha(92, 32) == 65535);
    CHECK(dots.alpha(66, 32) > 0 && dots.alpha(94, 32) > dots.alpha(66, 32));
    CHECK(!dots.alpha(67, 32) && !dots.alpha(95, 32));

    // Disabling width variation keeps a full-size footprint at low pressure.
    Stroke no_width(dots, broad, opacity_only);
    const auto mapped = opacity_only.opacity(6554, TipShape::Ink);
    no_width.append({20, 42, mapped, true});
    CHECK(dots.alpha(20, 42) == mapped && dots.alpha(25, 42) == mapped);
    no_width.cancel();
    CHECK(!dots.alpha(20, 42) && !dots.alpha(25, 42));

    // Width and opacity off are pixel-identical to legacy fixed round.
    Canvas a(129, 64), b(129, 64);
    Stroke legacy(a, {6}), ink(b, broad);
    const Sample trail[]{{3, 4, 65535, true}, {70, 43, 16000, true}, {128, 62, 23000, true}};
    legacy.append(trail);
    ink.append(trail);
    for (int y=0; y<64; ++y)
        for (int x=0; x<129; ++x) CHECK(a.alpha(x,y) == b.alpha(x,y));
}

void buildup_flow() {
    const Brush glaze{4, 2, false, TipShape::Round, 0, Deposition::Buildup};
    constexpr auto force = std::uint16_t{65535};
    constexpr auto flow = std::uint16_t{32768};
    constexpr Sample first{14, 63, force, true}, last{174, 63, force, true};
    Canvas a(200, 128), b(200, 128), c(200, 128);
    Stroke sparse(a, glaze, {}, flow), dense(b, glaze, {}, flow), batched(c, glaze, {}, flow);
    sparse.append(first);
    // 2px spacing, 4px radius: alpha = round(flow * 2 / 18).
    CHECK(a.alpha(14, 63) == 3641);
    for (int i = 0; i < 16; ++i)
        CHECK(sparse.append({14, 63, static_cast<std::uint16_t>(1000 + 2000 * i), true}).empty());
    CHECK(sparse.append(first).empty() && a.alpha(14, 63) == 3641);
    CHECK(sparse.append({15, 63, force, true}).empty()); // no non-grid stamp
    CHECK(!sparse.append(last).empty());
    std::vector<Sample> samples;
    for (int x = first.x; x <= last.x; ++x) {
        const Sample sample{x, 63, force, true};
        dense.append(sample);
        samples.push_back(sample);
    }
    for (std::size_t i = 0; i < samples.size(); i += 16)
        batched.append(std::span(samples).subspan(i, std::min<std::size_t>(16, samples.size() - i)));
    for (int y = 58; y <= 68; ++y) {
        for (int x = 0; x < 200; ++x)
            CHECK(a.alpha(x, y) == b.alpha(x, y) && a.alpha(x, y) == c.alpha(x, y));
    }
    const auto single = a.alpha(64, 63);
    CHECK(single > 10000 && single < 17000);
    CHECK(sparse.append(last).empty()); // exact grid endpoint painted once
    sparse.append(first);
    CHECK(a.alpha(64, 63) > single && a.alpha(64, 63) < 32768);
    sparse.cancel();
    CHECK(!a.tile_count() && !sparse.active());

    Stroke none(a, glaze, {}, 0);
    CHECK(none.append(first).empty() && none.append(last).empty() && !a.tile_count());
    Stroke uniform(a, {4, 2}, {}, 0); // flow argument is irrelevant to Uniform
    uniform.append(first);
    uniform.append(last);
    uniform.append(first);
    CHECK(a.alpha(64, 63) == force);
    uniform.finish();
    Stroke erase(a, {4, 2, true, TipShape::Soft, 100, Deposition::Buildup}, {}, 0);
    erase.append(first);
    CHECK(a.alpha(14, 63) == 0);
    erase.cancel();
    CHECK(a.alpha(14, 63) == force);
    CHECK(rejects([&] {
        Stroke invalid(a, {1, 0, false, TipShape::Round, 0, static_cast<Deposition>(255)});
    }));
}

void fractional_coverage() {
    // 9:12:15 triangle, five equal intervals. Check against a dense calculation
    // using distances in pixels, including the partially covered edge pixels.
    for (int radius : {3, 16, 65}) {
        Canvas c(137, 132);
        c.dab({64, 64, 17000, true}, 40);
        const auto base = c;
        const Sample path[]{{60, 58, 1000, true}, {69, 70, 61000, true}};
        draw_stroke(c, {radius, 3}, path);
        for (int y = 0; y < 132; ++y) {
            for (int x = 0; x < 137; ++x) {
                double strongest = 0;
                for (int i = 0; i <= 5; ++i) {
                    const double dx = x - 60 - std::round(256 * 9 * i / 5.0) / 256;
                    const double dy = y - 58 - std::round(256 * 12 * i / 5.0) / 256;
                    const double edge = (radius + 0.5) * (radius + 0.5) - dx * dx - dy * dy;
                    const double coverage = std::clamp(edge / (2 * radius), 0.0, 1.0);
                    strongest = std::max(strongest, std::round(coverage * (1000 + i * 12000)));
                }
                const double a = base.alpha(x, y);
                CHECK(c.alpha(x, y) == a + std::round(strongest * (1 - a / 65535)));
            }
        }
    }
}

void batching_and_translation() {
    const Sample events[]{{0, 0, 65535, false}, {3, 4, 1, true}, {7, 8, 800, true},
        {65, 63, 32768, true}, {67, 64, 23000, true}, {67, 64, 23000, true},
        {142, 13, 65535, true}, {250, 121, 1, true}, {125, 33, 0, true},
        {254, 3, 4000, true}, {2, 122, 51000, true}, {64, 64, 9000, false},
        {64, 64, 9000, true}, {164, 63, 24000, true}, {167, 55, 65535, true}};
    constexpr Brush brush{6, 3};
    Canvas once(257, 129), singles(257, 129), chunks(257, 129), shifted(300, 180);
    const auto area = draw_stroke(once, brush, events);
    CHECK(area.left == 0 && area.top == 0 && area.right == 257 && area.bottom == 129);
    Stroke live(singles, brush), replay(chunks, brush), translated(shifted, brush);
    for (auto s : events) {
        live.append(s);
        translated.append({s.x + 18, s.y + 29, s.pressure, s.contact});
    }
    std::span<const Sample> pending(events);
    for (std::size_t n : {2u, 1u, 0u, 6u, 4u, 2u}) {
        replay.append(pending.first(n));
        pending = pending.subspan(n);
    }
    CHECK(pending.empty());
    CHECK(singles.tile_count() == once.tile_count() && chunks.tile_count() == once.tile_count());
    for (int y = 0; y < 129; ++y) {
        for (int x = 0; x < 257; ++x) {
            const auto a = once.alpha(x, y);
            CHECK(a == singles.alpha(x, y) && a == chunks.alpha(x, y));
            CHECK(a == shifted.alpha(x + 18, y + 29));
        }
    }
}

void tiles_and_cancel() {
    Canvas c(257, 129);
    Stroke pen(c, {2});
    pen.append({62, 62, 65535, true});
    CHECK(c.tile_count() == 3); // bounding box touches a fourth tile, brush does not
    CHECK(c.alpha(64, 64) == 0 && c.alpha(64, 62) > 0);
    pen.append({64, 64, 65535, true});
    CHECK(c.tile_count() == 4 && pen.saved_tile_count() == 0);
    pen.finish();
    const auto original = c;
    pen.append({64, 64, 32768, true});
    CHECK(pen.saved_tile_count() == 4);
    pen.append({256, 128, 65535, true});
    CHECK(c.tile_count() > 4 && c.alpha(256, 128) == 65535);
    const auto damage = pen.cancel();
    CHECK(damage.left == 62 && damage.top == 62 && damage.right == 257 && damage.bottom == 129);
    CHECK(!pen.active() && c.tile_count() == 4 && pen.saved_tile_count() == 0);
    for (int y = 0; y < 129; ++y)
        for (int x = 0; x < 257; ++x)
            CHECK(original.alpha(x, y) == c.alpha(x, y));
    pen.append({0, 0, 65535, true});
    CHECK(c.alpha(30, 30) == 0);
    pen.cancel();
    CHECK(c.alpha(0, 0) == 0);
}

void alpha_rounding() {
    // Independent radius-1 dabs, one per possible starting alpha. Compare
    // the optimized 16-bit blend to the original integer division.
    Canvas c(768, 768);
    for (unsigned i = 0; i <= 65535; ++i) {
        const int x = 1 + 3 * static_cast<int>(i % 256);
        const int y = 1 + 3 * static_cast<int>(i / 256);
        c.dab({x, y, static_cast<std::uint16_t>(i), true}, 1);
        CHECK(c.alpha(x, y) == i);
        unsigned expected = i;
        for (unsigned alpha : {1u, 32767u, 32768u, 65535u - i, 65535u}) {
            c.dab({x, y, static_cast<std::uint16_t>(alpha), true}, 1);
            expected += ((65535u - expected) * alpha + 32767u) / 65535u;
            CHECK(c.alpha(x, y) == expected);
        }
    }
}

void limits_and_edges() {
    CHECK(rejects([] { Canvas c(32769, 1); }));
    CHECK(rejects([] { Canvas c(1, INT_MAX); }));
    CHECK(rejects([] { Canvas c(1, INT_MIN); }));
    Canvas small(1, 1);
    for (Brush b : {Brush{0}, Brush{-1}, Brush{1025}, Brush{INT_MAX}, Brush{3, -1}, Brush{2, 3}})
        CHECK(rejects([&] { Stroke invalid(small, b); }));
    CHECK(rejects([&] { small.dab({0, 0, 1, true}, INT_MAX); }));
    Stroke large(small, {1024});
    const auto bounds = large.append({0, 0, 65535, true});
    CHECK(bounds.left == 0 && bounds.top == 0 && bounds.right == 1 && bounds.bottom == 1);
    CHECK(small.alpha(0, 0) == 65535 && small.alpha(-1, 0) == 0 && small.alpha(1, 1) == 0);
    large.cancel();
    CHECK(small.tile_count() == 0);
    for (auto [w, h] : {std::pair{257, 129}, std::pair{1920, 1080}, std::pair{4096, 4096}}) {
        Canvas c(w, h);
        for (int x : {0, w - 1}) {
            for (int y : {0, h - 1}) {
                Stroke corner(c, {3});
                corner.append({x, y, 65535, true});
                CHECK(c.alpha(x, y) == 65535);
            }
        }
        CHECK(c.alpha(w, h - 1) == 0 && c.alpha(w - 1, h) == 0 && c.alpha(w / 2, h / 2) == 0);
    }
    Canvas diagonal(32768, 32768);
    Stroke fast(diagonal, {1});
    fast.append({32767, 32767, 65535, true});
    fast.append({0, 0, 1, true});
    for (int x = 0; x < 32768; ++x) CHECK(diagonal.alpha(x, x) > 0);
    CHECK(diagonal.alpha(INT_MIN, INT_MAX) == 0);
    CHECK(diagonal.tile_count() <= 3 * 512);
    fast.cancel();
    CHECK(diagonal.tile_count() == 0);
}
} // namespace

int main() {
    try {
        contact_and_release();
        interruptions();
        interpolation_and_phase();
        pressure_width();
        expressive_tips();
        ink_dynamics();
        buildup_flow();
        fractional_coverage();
        batching_and_translation();
        tiles_and_cancel();
        alpha_rounding();
        limits_and_edges();
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
    std::cout << "PASS contact, release, pressure, phase, batching, seams, cancellation, bounds\n";
}
