// SPDX-License-Identifier: Apache-2.0
#include "modules/color/module.hpp"
#include "canvas.hpp"
#include "test_support.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <iostream>
#include <limits>
#include <vector>

namespace slopigment::studio::color {
namespace {
constexpr Rgba16 black{0, 0, 0, 65535}, white{65535, 65535, 65535, 65535};
constexpr Rgba16 red{65535, 0, 0, 65535}, blue{0, 0, 65535, 65535};
constexpr Rgba16 yellow{65535, 65535, 0, 65535};

template<class Exception, class F>
bool throws(F operation) {
    try { operation(); }
    catch (const Exception&) { return true; }
    return false;
}

// Reference calculations retain fractional values until the final rounding.
long double decode_byte(int b) {
    const auto x = b / 255.0L;
    if (b <= 10) return x / 12.92L;
    return std::pow((x + 0.055L) / 1.055L, 12.0L / 5);
}

int encode_byte(long double x) {
    const auto value = x <= 0.0031308L ? x * 12.92L : 1.055L * std::pow(x, 5.0L / 12) - 0.055L;
    return static_cast<int>(std::lround(value * 255));
}

Rgba16 weighted(Rgba16 a, long double wa, Rgba16 b, long double wb) {
    auto channel = [=](int x, int y) {
        return static_cast<std::uint16_t>(std::lround(wa * x + wb * y));
    };
    return {channel(a.r, b.r), channel(a.g, b.g), channel(a.b, b.b), channel(a.a, b.a)};
}

Rgba16 reference_over(Rgba16 src, Rgba16 dst) {
    return weighted(src, 1, dst, 1 - src.a / 65535.0L);
}

bool valid(Rgba16 p) {
    return p.r <= p.a && p.g <= p.a && p.b <= p.a;
}

void transfer() {
    CHECK(from_srgb8({128, 10, 11, 255}) == Rgba16{14146, 199, 219, 65535});
    CHECK(from_srgb8({128, 10, 11, 128}) == Rgba16{7101, 100, 110, 32896});
    CHECK(to_srgb8({5, 15, 25, 32946}) == Srgba8{1, 2, 3, 128});
    CHECK(to_srgb8({128, 40, 7, 128}) == Srgba8{});
    CHECK(to_srgb8({129, 0, 129, 129}) == Srgba8{255, 0, 255, 1});

    int max_rgb = 0, max_black = 0, max_white = 0;
    for (int c = 0; c <= 255; ++c) {
        const auto v = static_cast<std::uint8_t>(c);
        const auto light = decode_byte(c);
        for (int a = 0; a <= 255; ++a) {
            const auto alpha = static_cast<std::uint16_t>(a * 257);
            const auto value = static_cast<std::uint16_t>(std::lround(light * alpha));
            const auto p = from_srgb8({v, v, v, static_cast<std::uint8_t>(a)});
            CHECK(p == Rgba16{value, value, value, alpha});
            const auto out = to_srgb8(p);
            CHECK(out.a == a && out.r == out.g && out.g == out.b);
            if (a == 0) {
                CHECK(out == Srgba8{});
            } else {
                CHECK(out.r == encode_byte(static_cast<long double>(value) / alpha));
                const int error = std::abs(out.r - c);
                CHECK(error <= (a < 13 ? 6 : 0));
                max_rgb = std::max(max_rgb, error);
            }
            const auto on_black = to_srgb8(source_over(p, black));
            const auto on_white = to_srgb8(source_over(p, white));
            max_black = std::max(max_black, std::abs(on_black.r - encode_byte(light * a / 255)));
            max_white = std::max(max_white, std::abs(on_white.r - encode_byte(1 - (1-light) * a / 255)));
        }
    }
    CHECK(max_black <= 1 && max_white <= 1);
    std::cout << "max byte error, nonzero alpha / black / white = "
              << max_rgb << " / " << max_black << " / " << max_white << '\n';
    for (int i = 0; i <= 65535; ++i) {
        const auto v = static_cast<std::uint16_t>(i);
        CHECK(to_srgb8({0, v, 0, 65535}).g == encode_byte(i / 65535.0L));
        CHECK(to_srgb8({0, 0, v, v}).a == std::lround(i / 257.0L));
    }
}

void compositing() {
    const auto front = from_srgb8({255, 0, 0, 128});
    CHECK(source_over(front, {}) == front);
    CHECK(source_over({}, front) == front);
    CHECK(source_over(blue, front) == blue);
    CHECK(to_srgb8(source_over(front, blue)) == Srgba8{188, 0, 187, 255});
    CHECK(source_over({1, 1, 0, 1}, {0, 1, 1, 1}) == Rgba16{1, 2, 1, 2});
    for (unsigned i = 0; i <= 65535; ++i) {
        const auto a = static_cast<std::uint16_t>(i);
        const auto b = static_cast<std::uint16_t>(i * 40503u + 313u);
        const Rgba16 s{a, static_cast<std::uint16_t>(a / 3), 0, a};
        const Rgba16 d{0, static_cast<std::uint16_t>(b / 5), b, b};
        const auto p = source_over(s, d);
        CHECK(valid(p) && p == reference_over(s, d));
    }

    Canvas alpha(1, 1);
    Surface surface(1, 1);
    Rgba16 expected{};
    for (int i = 0; i < 4096; ++i) {
        const auto dab = i % 2 ? Rgba16{1, 0, 0, 1} : Rgba16{0, 2, 7, 7};
        alpha.dab({0, 0, dab.a, true}, 1);
        surface.blend_pixel(0, 0, dab);
        expected = reference_over(dab, expected);
        CHECK(surface.pixel(0, 0) == expected && expected.a == alpha.alpha(0, 0));
    }
}

void swatches() {
    const Rgba16 pale{16384, 16384, 0, 16384}, deep{0, 0, 49152, 49152};
    const auto clear = from_srgb8({255, 33, 44, 0});
    CHECK(mix_swatches(pale, deep, 1, 2) == Rgba16{8192, 8192, 24576, 32768});
    CHECK(mix_swatches(pale, deep, 1, 2) != source_over(pale, deep));
    CHECK(to_srgb8(mix_swatches(yellow, blue, 1, 2)) == Srgba8{188, 188, 188, 255});
    CHECK(to_srgb8(mix_swatches(blue, clear, 1, 2)) == Srgba8{0, 0, 255, 128});
    CHECK(mix_swatches(blue, {}, 50, 100) == mix_swatches(clear, blue, 1, 2));
    CHECK(rejects([&] { (void)mix_swatches(red, blue, -1); }));
    CHECK(rejects([&] { (void)mix_swatches(red, blue, 65536); }));
    CHECK(rejects([&] { (void)mix_swatches(red, blue, 0, 0); }));
    CHECK(rejects([&] { (void)mix_swatches(red, blue, 3, 2); }));
    CHECK(rejects([&] { (void)mix_swatches(red, blue, 1, 65536); }));

    const std::pair<Rgba16, Rgba16> pairs[]{
        {yellow, blue}, {red, white}, {red, {0, 65535, 65535, 65535}}, {pale, deep},
        {deep, deep}, {clear, pale}, {clear, {}}, {black, white}
    };
    for (auto [a, b] : pairs) {
        CHECK(mix_swatches(a, b, 0) == a && mix_swatches(a, b, 65535) == b);
        CHECK(mix_swatches(a, b, 1, 2) == weighted(a, 0.5L, b, 0.5L));
        for (int w = 0; w <= 65535; ++w) {
            const auto p = mix_swatches(a, b, w);
            const auto f = w / 65535.0L;
            CHECK(valid(p) && p == weighted(a, 1 - f, b, f));
            CHECK(p == mix_swatches(b, a, 65535 - w));
            CHECK(p == mix_swatches(a, b, w));
        }
    }
}

void bounds() {
    constexpr int low = std::numeric_limits<int>::min();
    constexpr int high = std::numeric_limits<int>::max();
    for (int bad : {low, -1, 0, 32769, high}) {
        CHECK(rejects([&] { Surface s(bad, 1); }));
        CHECK(rejects([&] { Surface s(1, bad); }));
    }
    CHECK(rejects([] { Surface s(1, 1, 0); }));
    CHECK(rejects([] { Surface s(1, 1, Surface::max_tiles + 1); }));
    const std::pair<int, int> sizes[]{{257, 129}, {1920, 1080}, {4096, 4096}, {32768, 32768}};
    for (auto [w, h] : sizes) {
        Surface s(w, h);
        CHECK(s.width() == w && s.height() == h && s.tile_limit() == 4096);
        CHECK(s.pixel(0, 0) == Rgba16{} && s.pixel(w - 1, h - 1) == Rgba16{});
        s.set_pixel(64, 64, {});
        s.blend_pixel(63, 63, {});
        CHECK(s.tile_count() == 0);
        s.set_pixel(0, 0, red);
        s.set_pixel(w - 1, 0, blue);
        s.set_pixel(0, h - 1, white);
        s.set_pixel(w - 1, h - 1, yellow);
        for (int x : {low, -1, w, high}) {
            CHECK(s.pixel(x, 0) == Rgba16{});
            CHECK(throws<std::out_of_range>([&] { s.set_pixel(x, 0, black); }));
        }
        for (int y : {low, -1, h, high}) {
            CHECK(s.pixel(0, y) == Rgba16{});
            CHECK(throws<std::out_of_range>([&] { s.blend_pixel(0, y, black); }));
        }
        CHECK(rejects([&] { s.import_srgb8({}); }));
        CHECK(rejects([&] { s.export_srgb8({}); }));
        CHECK(s.tile_count() == 4);
        CHECK(s.pixel(0, 0) == red && s.pixel(w - 1, 0) == blue);
        CHECK(s.pixel(0, h - 1) == white && s.pixel(w - 1, h - 1) == yellow);
    }
}

void capacity() {
    Surface s(129, 65, 2);
    s.set_pixel(0, 0, red);
    s.set_pixel(63, 63, white);
    s.set_pixel(64, 63, blue);
    CHECK(s.tile_count() == 2);
    s.blend_pixel(63, 63, black);
    s.set_pixel(0, 0, {});
    s.set_pixel(0, 0, {});
    s.set_pixel(128, 64, {});
    CHECK(throws<std::length_error>([&] { s.blend_pixel(63, 64, red); }));
    CHECK(s.pixel(63, 63) == black && s.pixel(64, 63) == blue && s.tile_count() == 2);
    s.set_pixel(63, 63, {});
    CHECK(s.tile_count() == 1);
    s.set_pixel(128, 64, yellow);
    CHECK(s.tile_count() == 2);
    for (auto p : {Rgba16{1, 0, 0, 0}, Rgba16{0, 2, 0, 1}, Rgba16{0, 0, 65535, 65534}}) {
        CHECK(rejects([&] { (void)to_srgb8(p); }));
        CHECK(rejects([&] { (void)source_over(p, blue); }));
        CHECK(rejects([&] { (void)source_over(red, p); }));
        CHECK(rejects([&] { (void)mix_swatches(red, p, 0); }));
        CHECK(rejects([&] { (void)mix_swatches(p, blue, 65535); }));
        CHECK(rejects([&] { s.set_pixel(128, 64, p); }));
        CHECK(rejects([&] { s.blend_pixel(64, 63, p); }));
    }

    constexpr std::size_t length = 129 * 65 * 4;
    std::vector<std::uint8_t> bytes(length + 1, 99);
    for (auto n : {length - 1, length + 1}) {
        const auto invalid = std::span(bytes).first(n);
        CHECK(rejects([&] { s.import_srgb8(invalid); }));
        CHECK(rejects([&] { s.export_srgb8(invalid); }));
        CHECK(std::all_of(bytes.begin(), bytes.end(), [](auto c) { return c == 99; }));
    }
    bytes.assign(length, 0);
    bytes[3] = bytes[4 * 64 + 3] = bytes.back() = 255;
    CHECK(throws<std::length_error>([&] { s.import_srgb8(bytes); }));
    CHECK(s.tile_count() == 2 && s.pixel(64, 63) == blue && s.pixel(128, 64) == yellow);
    CHECK(s.pixel(0, 0) == Rgba16{} && s.pixel(64, 0) == Rgba16{});
    bytes.back() = 0;
    s.import_srgb8(bytes);
    CHECK(s.tile_count() == 2 && s.pixel(0, 0) == black && s.pixel(64, 0) == black);
    CHECK(s.pixel(128, 64) == Rgba16{} && s.pixel(64, 63) == Rgba16{});
    s.set_pixel(0, 0, {});
    CHECK(s.tile_count() == 1);
    bytes.assign(length, 0);
    bytes[0] = 255;
    s.import_srgb8(bytes);
    CHECK(s.tile_count() == 0);
    s.export_srgb8(bytes);
    CHECK(std::all_of(bytes.begin(), bytes.end(), [](auto c) { return c == 0; }));
}

void transparent_edges() {
    constexpr int width = 257, height = 129;
    constexpr std::uint8_t levels[]{1, 128, 0, 255, 12, 13, 254, 0};
    std::vector<std::uint8_t> input;
    std::vector<Rgba16> flat;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            Srgba8 p{static_cast<std::uint8_t>(x), static_cast<std::uint8_t>(2 * y),
                     static_cast<std::uint8_t>(x + y * 7), levels[(x + 3 * y) % 8]};
            if (x >= 128 && x < 192 && y < 64) p.a = 0;
            input.insert(input.end(), {p.r, p.g, p.b, p.a});
            flat.push_back(from_srgb8(p));
        }
    }
    Surface face(width, height), other(width, height);
    face.import_srgb8(input);
    CHECK(face.tile_count() == 14);
    for (std::size_t i = 0; i < input.size(); i += 4) {
        if (input[i + 3]) continue;
        input[i] ^= 255;
        input[i + 1] ^= 255;
        input[i + 2] ^= 255;
    }
    other.import_srgb8(input);
    CHECK(other.tile_count() == 14);
    std::vector<std::uint8_t> guarded(input.size() + 2, 77);
    auto out = std::span(guarded).subspan(1, input.size());
    for (int pass = 0; pass < 3; ++pass) {
        face.export_srgb8(out);
        CHECK(guarded.front() == 77 && guarded.back() == 77);
        for (std::size_t i = 0; i < flat.size(); ++i) {
            const int x = static_cast<int>(i % width), y = static_cast<int>(i / width);
            const auto p = face.pixel(x, y), q = other.pixel(x, y);
            CHECK(p == flat[i] && p == q);
            CHECK(mix_swatches(p, blue, 21845) == mix_swatches(q, blue, 21845));
            const auto j = 4 * i;
            CHECK(Srgba8{out[j], out[j+1], out[j+2], out[j+3]} == to_srgb8(flat[i]));
            if (pass == 2) continue;
            const auto src = pass == 0 ? Rgba16{1, 0, 2, 3} : Rgba16{0, 17001, 4, 31000};
            face.blend_pixel(x, y, src);
            other.blend_pixel(x, y, src);
            flat[i] = reference_over(src, flat[i]);
        }
    }
}

constexpr Target initial{42, 7, 3};

bool same_bounds(Bounds a, Bounds b) {
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

Dab point(int x, int y, std::uint16_t pressure = 65535) {
    return {{x, y, pressure, true}};
}

PaintResult single(DabPainter& painter, RoundBrush brush, Dab dab) {
    const auto state = painter.state();
    return painter.paint({{state.target, Origin::Human, 1, state.last.id + 1},
                          brush, std::span(&dab, 1)});
}

void pressure_golden() {
    Target target = initial;
    Surface face(3, 3, 1);
    DabPainter pen(face, target);
    const auto lo = std::numeric_limits<int>::min(), hi = std::numeric_limits<int>::max();
    const Dab skipped[]{point(0, 0, 0), {{1, 1, 65535, false}}, {{1, 1, 0, true}, Pressure::Missing},
                        point(lo, hi), point(hi, lo), point(-1, 1), point(2, 3)};
    const auto no_ink = pen.paint({{target, Origin::Human, 1, 1}, {red}, skipped});
    CHECK(no_ink.status == PaintStatus::Ok && no_ink.damage.empty() && !no_ink.committed);
    for (const auto brush : {RoundBrush{{}}, RoundBrush{blue, 1, 0}, RoundBrush{blue, 1, 65535, 0}}) {
        const auto skip = single(pen, brush, point(1, 1));
        CHECK(skip.status == PaintStatus::Ok && skip.damage.empty() && !skip.committed);
    }
    CHECK(face.tile_count() == 0 && target == initial);
    const auto faint = single(pen, {red}, point(0, 0, 1));
    CHECK(faint.committed && same_bounds(faint.damage, {0, 0, 2, 2}));
    CHECK(face.pixel(0, 0) == Rgba16{1, 0, 0, 1} && face.pixel(1, 0).a == 1);
    CHECK(face.pixel(1, 1) == Rgba16{} && face.pixel(-1, 0) == Rgba16{});

    for (int y = 0; y < 3; ++y)
        for (int x = 0; x < 3; ++x) face.set_pixel(x, y, {0, 0, 32768, 32768});
    const auto result = single(pen, {{30000, 15000, 0, 40000}}, point(1, 1, 32768));
    CHECK(result.committed && same_bounds(result.damage, {0, 0, 3, 3}));
    constexpr Rgba16 corner{1875, 938, 31518, 34018}, edge{9375, 4688, 26518, 39018};
    constexpr Rgba16 center{15000, 7500, 22768, 42768};
    constexpr Rgba16 golden[]{corner, edge, corner, edge, center, edge, corner, edge, corner};
    for (int i = 0; i < 9; ++i) CHECK(face.pixel(i % 3, i / 3) == golden[i]);
    CHECK(target.revision == initial.revision + 2);

    // A fully identical repaint has no damage, even in a full tile budget.
    for (int y = 0; y < 3; ++y)
        for (int x = 0; x < 3; ++x) face.set_pixel(x, y, blue);
    const auto noop = single(pen, {blue, Canvas::max_radius}, point(2, 2));
    CHECK(noop.status == PaintStatus::Ok && noop.damage.empty() && !noop.committed);
    face.set_pixel(2, 0, red);
    CHECK(same_bounds(single(pen, {blue, Canvas::max_radius}, point(2, 2)).damage,
                      {2, 0, 3, 1}));
    CHECK(target.revision == initial.revision + 3);
}

void opacity_and_flow() {
    const Dab crossing[]{point(1, 3), point(4, 3), point(7, 3), point(4, 0), point(4, 3)};
    const RoundBrush cap{red, 1, 32768}, build{red, 1, 65535, 32768};
    for (const auto brush : {cap, build}) {
        Target target = initial;
        Surface face(9, 7);
        DabPainter pen(face, target);
        CHECK(pen.paint({{target, Origin::Assistant, 0, 1}, brush, crossing}).committed);
        CHECK(face.pixel(1, 3) == Rgba16{32768, 0, 0, 32768});
        CHECK(face.pixel(7, 3) == face.pixel(1, 3));
        CHECK(face.pixel(4, 3).a == (brush == cap ? 32768 : 49152));
        CHECK(single(pen, cap, point(1, 3)).committed);
        CHECK(face.pixel(1, 3).a == 49152);
    }
    Target target = initial;
    Surface face(1, 1);
    DabPainter pen(face, target);
    const Dab varying[]{point(0, 0, 1000), point(0, 0, 37000), point(0, 0, 30000)};
    const RoundBrush peak{blue, 1, 65535, 65535, Overlap::Peak};
    CHECK(pen.paint({{target, Origin::Human, 9, 1}, peak, varying}).committed);
    CHECK(face.pixel(0, 0) == Rgba16{0, 0, 37000, 37000});
}

void transparent_retrace() {
    const Dab dabs[]{point(64, 1), point(64, 1, 32768)};
    const RoundBrush brush{red, 1, 32768, 32768};
    Surface manual(67, 3), batch(67, 3);
    constexpr Rgba16 base{0, 0, 32768, 32768};
    manual.set_pixel(64, 1, base);
    batch.set_pixel(64, 1, base);
    Target a = initial, b = initial;
    DabPainter pen(manual, a), script(batch, b);
    const StrokeKey key{a, Origin::Human, 1, 1};
    const auto first = pen.paint({key, brush, std::span(dabs).first(1), Phase::Begin});
    CHECK(first.status == PaintStatus::Ok && manual.pixel(64, 1) == Rgba16{16384, 0, 24576, 40960});
    const auto next = pen.paint({key, brush, std::span(dabs).last(1), Phase::Append, 1});
    CHECK(next.status == PaintStatus::Ok && manual.pixel(64, 1) == Rgba16{20480, 0, 22528, 43008});
    const PaintRequest command{{b, Origin::Assistant, 0, 1}, brush, dabs};
    const auto result = script.paint(command);
    CHECK(result.committed && same_bounds(result.damage, first.damage));
    for (int y = 0; y < 3; ++y)
        for (int x = 0; x < 67; ++x) CHECK(manual.pixel(x, y) == batch.pixel(x, y));
    CHECK(same_bounds(pen.paint({key, brush, {}, Phase::Cancel, 2}).damage, result.damage));
    CHECK(manual.tile_count() == 1 && manual.pixel(64, 1) == base && a == initial);
    CHECK(single(pen, brush, dabs[0]).committed && single(pen, brush, dabs[1]).committed);
    CHECK(manual.pixel(64, 1) == Rgba16{22528, 0, 21504, 44032});
    CHECK(a.revision == initial.revision + 2 && b.revision == initial.revision + 1);
}

void layer_rounding() {
    // These destinations distinguish rounding the stroke before compositing
    // from rounding only the final pixel (one step in blue or alpha).
    struct Case { std::uint16_t alpha; Rgba16 first, last; };
    constexpr Case cases[]{
        {32769, {16384, 0, 24577, 40961}, {20480, 0, 22529, 43009}},
        {32766, {16384, 0, 24574, 40958}, {20480, 0, 22526, 43006}}
    };
    const Dab input[]{point(0, 0), point(0, 0, 32768)};
    for (const auto& c : cases) {
        Surface base(1, 1), direct(1, 1), overlay(1, 1), batch(1, 1);
        for (auto* s : {&base, &direct, &batch}) s->set_pixel(0, 0, {0, 0, c.alpha, c.alpha});
        const LayerView layers[]{{base, {1}}, {overlay, {2}}};
        Target a = initial, b = initial, t = initial;
        DabPainter pen(direct, a), layer(overlay, b), replay(batch, t);
        const StrokeKey key{initial, Origin::Human, 1, 1};
        const RoundBrush brush{red, 1, 32768, 32768};
        for (std::size_t i = 0; i < 3; ++i) {
            const auto phase = i == 0 ? Phase::Begin : (i == 1 ? Phase::Append : Phase::Finish);
            const PaintRequest packet{key, brush, std::span(input).subspan(i, i < 2 ? 1 : 0), phase, i};
            const auto p = pen.paint(packet), q = layer.paint(packet);
            CHECK(p.status == PaintStatus::Ok && q.status == PaintStatus::Ok);
            CHECK(same_bounds(p.damage, q.damage) && p.committed == (i == 2) && a == b);
            CHECK(direct.pixel(0, 0) == (i ? c.last : c.first));
            CHECK(direct.pixel(0, 0) == composite_pixel(layers, 0, 0));
        }
        CHECK(replay.paint({{t, Origin::Assistant, 0, 1}, brush, input}).committed);
        CHECK(batch.pixel(0, 0) == c.last && t == a);
    }
}

void faint_buildup() {
    // Each mark is too faint for RGBA16. Keeping sub-step coverage lets
    // the next dab cross the rounding boundary, even between requests.
    Surface face(1, 1);
    Target target = initial;
    DabPainter pen(face, target);
    const std::vector<Dab> touches(32768, point(0, 0, 1));
    const StrokeKey key{target, Origin::Automation, 0, 1};
    const RoundBrush brush{red, 1, 65535, 1};
    const auto a = pen.paint({key, brush, std::span(touches).first(32767), Phase::Begin});
    CHECK(a.status == PaintStatus::Ok && a.damage.empty() && face.tile_count() == 0);
    const auto b = pen.paint({key, brush, std::span(touches).last(1), Phase::Finish, 32767});
    CHECK(b.committed && same_bounds(b.damage, {0, 0, 1, 1}));
    CHECK(face.pixel(0, 0) == Rgba16{1, 0, 0, 1});
}

void transient_rounding() {
    // The first quantized source has a=1 and r=0. The next has a=1
    // and r=1, exactly restoring this opaque destination.
    Surface s(1, 1);
    constexpr Rgba16 base{32768, 0, 0, 65535};
    s.set_pixel(0, 0, base);
    Target target = initial;
    DabPainter pen(s, target);
    const RoundBrush brush{{16384, 0, 0, 32768}, 1, 65535, 65535, Overlap::Peak};
    const Dab first[]{point(0, 0, 1)}, second[]{point(0, 0, 2)};
    const StrokeKey key{target, Origin::Human, 0, 1};
    CHECK(!pen.paint({key, brush, first, Phase::Begin}).damage.empty());
    CHECK(s.pixel(0, 0).r == 32767);
    const auto end = pen.paint({key, brush, second, Phase::Finish, 1});
    CHECK(!end.damage.empty() && !end.committed && target == initial && s.pixel(0, 0) == base);
}

void seam_and_fringe() {
    for (const int radius : {1, 2, 5, 8, 15, 16, 23, 31}) {
        Canvas reference(65, 65);
        Stroke alpha(reference, {radius});
        (void)alpha.append({32, 32, 60247, true});
        for (const auto overlap : {Overlap::Peak, Overlap::Build}) {
            Surface local(65, 65), seam(129, 129);
            const RoundBrush brush{mix_swatches(red, blue, 3, 7), radius, 65535, 65535, overlap};
            auto draw = [&](Surface& s, int c) {
                const Dab input[]{point(c, c, 1), point(c, c, 60247), point(c, c, 32768)};
                Target live = initial;
                DabPainter pen(s, live);
                const auto out = pen.paint({{live, Origin::Automation, 0, 1}, brush, input});
                CHECK(out.committed && same_bounds(out.damage,
                      {c - radius, c - radius, c + radius + 1, c + radius + 1}));
            };
            draw(local, 32);
            draw(seam, 64);
            CHECK(local.tile_count() == 1 && seam.tile_count() == 4);
            int fringe = 0, outside = 0;
            for (int y = 0; y < 65; ++y) {
                for (int x = 0; x < 65; ++x) {
                    const auto p = local.pixel(x, y);
                    const auto expected = reference.alpha(x, y);
                    CHECK(p == seam.pixel(x + 32, y + 32) && valid(p));
                    if (!expected) {
                        CHECK(p == Rgba16{});
                        ++outside;
                    } else if (expected < 60247) {
                        CHECK(p.a > 0 && p.a < 65535);
                        ++fringe;
                    }
                    if (overlap == Overlap::Peak) CHECK(p.a == expected);
                }
            }
            CHECK(fringe > 0 && outside > 0);
        }
    }
}

void layer_composite_golden() {
    Target target = initial;
    Surface ground(65, 3), paint(65, 3), empty(65, 3);
    ground.set_pixel(64, 1, {0, 32768, 0, 32768});
    DabPainter pen(paint, target);
    const auto ink = mix_swatches(red, blue, 1, 4);
    CHECK(single(pen, {ink}, point(64, 1, 32768)).committed);
    const auto original = paint.pixel(64, 1);
    CHECK(original == Rgba16{24576, 0, 8192, 32768});
    LayerView stack[]{{ground, {1}}, {empty, {2}}, {paint, {3, true, 32768}}};
    CHECK(composite_pixel({}, 64, 1) == Rgba16{});
    CHECK(composite_pixel(stack, 64, 1) == Rgba16{12288, 24576, 4096, 40960});
    CHECK(composite_pixel(stack, 65, 1) == Rgba16{} && composite_pixel(stack, 0, 0) == Rgba16{});
    const LayerView reverse[]{stack[2], stack[0]};
    CHECK(composite_pixel(reverse, 64, 1) == Rgba16{6144, 32768, 2048, 40960});
    stack[2].info.opacity = 65535;
    CHECK(composite_pixel(stack, 64, 1) == Rgba16{24576, 16384, 8192, 49152});
    stack[2].info.visible = false;
    CHECK(composite_pixel(stack, 64, 1) == ground.pixel(64, 1));
    stack[0].info.opacity = 0;
    CHECK(composite_pixel(stack, 64, 1) == Rgba16{});
    CHECK(paint.pixel(64, 1) == original && ground.pixel(64, 1) == Rgba16{0, 32768, 0, 32768});
    CHECK(empty.tile_count() == 0 && paint.tile_count() == 2 && ground.tile_count() == 1);
    Surface other(65, 3);
    Target second = initial;
    DabPainter alternative(other, second);
    CHECK(single(alternative, {mix_swatches(red, blue, 3, 4)}, point(64, 1, 32768)).committed);
    const LayerView different[]{{ground, {1}}, {other, {3, true, 32768}}};
    CHECK(composite_pixel(different, 64, 1) == Rgba16{4096, 24576, 12288, 40960});
}

// Dense reference with fractional distances and independent rounding. Scan
// the whole sheet, including pixels outside the implementation's dab boxes.
Bounds reference_dab(const Surface& base, RoundBrush brush, Dab d,
                     std::vector<long double>& masks, std::vector<Rgba16>& pixels) {
    const auto s = d.sample;
    Bounds changed;
    if (d.pressure == Pressure::Missing || !s.contact || !s.pressure
        || s.x < 0 || s.x >= base.width() || s.y < 0 || s.y >= base.height()) return changed;
    const long double r = brush.radius;
    for (int y = 0; y < base.height(); ++y) {
        for (int x = 0; x < base.width(); ++x) {
            const auto i = static_cast<std::size_t>(y * base.width() + x);
            const long double dx = x - s.x, dy = y - s.y;
            const long double edge = (r + 0.5L) * (r + 0.5L) - dx * dx - dy * dy;
            constexpr auto scale = 65535.0L * 65535;
            const auto value = std::clamp(edge, 0.0L, 2 * r) * s.pressure * brush.flow / (2 * r);
            const auto fraction = std::round(value) / scale;
            const auto unpainted = (1 - fraction) * (1 - masks[i]);
            masks[i] = brush.overlap == Overlap::Peak ? std::max(masks[i], fraction)
                : 1 - std::round(unpainted * scale) / scale;
            const auto src = weighted(brush.ink, masks[i] * brush.opacity / 65535, {}, 0);
            const auto next = reference_over(src, base.pixel(x, y));
            if (next != pixels[i]) changed.include({x, y, x + 1, y + 1});
            pixels[i] = next;
        }
    }
    return changed;
}

void manual_batch_replay() {
    constexpr int w = 257, h = 129;
    constexpr RoundBrush brush{{12687, 37000, 7, 44001}, 5, 51329, 31111};
    const Dab dabs[]{
        point(43, 23, 1), point(63, 63), point(64, 64, 7777), point(63, 63),
        point(66, 60, 0), {{100, 12, 0, true}, Pressure::Missing},
        point(128, 64, 129), point(129, 61, 32100), point(129, 61, 32100),
        {{192, 124, 32768, true}, Pressure::Fixed}, point(255, 127, 60000),
        point(256, 128), point(256, 17, 129), point(-1, 128), {{9, 23, 65535, false}},
        point(25, 128), point(65, 64, 65000)
    };
    const std::span<const Dab> input{dabs};
    auto seed = [](Surface& s) {
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
                if (x < 128 && (x + 3*y) % 5)
                    s.set_pixel(x, y, {7, 700, 30001, 44000});
    };
    Surface base(w, h);
    seed(base);
    std::vector<Rgba16> expected;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) expected.push_back(base.pixel(x, y));
    std::vector<long double> masks(expected.size());
    std::vector<Bounds> changes;
    Bounds all;
    for (auto d : input) {
        changes.push_back(reference_dab(base, brush, d, masks, expected));
        all.include(changes.back());
    }
    CHECK(same_bounds(all, {20, 12, w, h}));
    Surface manual(w, h);
    seed(manual);
    Target target = initial;
    DabPainter pen(manual, target);
    const StrokeKey key{target, Origin::Human, 2, 1};
    Bounds damage;
    for (std::size_t i = 0; i < input.size(); ++i) {
        const auto phase = i ? Phase::Append : Phase::Begin;
        const auto step = pen.paint({key, brush, input.subspan(i, 1), phase, i});
        CHECK(step.status == PaintStatus::Ok && !step.committed && target == initial);
        CHECK(same_bounds(step.damage, changes[i]));
        CHECK(pen.state().active && pen.state().received == i + 1);
        damage.include(step.damage);
    }
    const auto end = pen.paint({key, brush, {}, Phase::Finish, input.size()});
    CHECK(end.committed && end.damage.empty() && !pen.state().active);
    CHECK(target.revision == initial.revision + 1 && same_bounds(damage, all));

    // Painting on an independent transparent layer and compositing it at
    // full layer opacity must agree with painting directly into the base.
    Surface overlay(w, h);
    Target top{initial.document, initial.revision, 4};
    DabPainter separate(overlay, top);
    CHECK(separate.paint({{top, Origin::Assistant, 0, 1}, brush, input}).committed);
    const LayerView stack[]{{base, {initial.layer}}, {overlay, {top.layer}}};
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            CHECK(composite_pixel(stack, x, y) == manual.pixel(x, y));

    // One assistant call, then replay every two-way split on a fresh surface.
    for (std::size_t split = 0; split <= input.size(); ++split) {
        Surface other(w, h);
        seed(other);
        Target live = initial;
        DabPainter replay(other, live);
        Bounds total;
        if (!split) {
            const auto batch = replay.paint({{live, Origin::Assistant, 0, 1}, brush, input});
            CHECK(batch.status == PaintStatus::Ok && batch.committed);
            total = batch.damage;
        } else {
            const StrokeKey playback{live, Origin::Automation, 0, 1};
            const auto a = replay.paint({playback, brush, input.first(split), Phase::Begin});
            const auto b = replay.paint({playback, brush, input.subspan(split), Phase::Finish, split});
            CHECK(a.status == PaintStatus::Ok && b.committed);
            total = a.damage;
            total.include(b.damage);
        }
        CHECK(same_bounds(total, damage) && live == target && replay.state().received == input.size());
        CHECK(other.tile_count() == manual.tile_count());
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                const auto p = manual.pixel(x, y);
                CHECK(p == other.pixel(x, y) && p == expected[static_cast<std::size_t>(y * w + x)]);
            }
        }
    }
    std::cout << "manual/batch: " << input.size() << " dabs, " << expected.size()
              << " RGBA16 pixels, damage [" << damage.left << ',' << damage.right
              << ") x [" << damage.top << ',' << damage.bottom << "), " << input.size()
              << " splits, pixel and damage mismatches 0\n";
}

void sparse_cancel() {
    constexpr int n = Surface::max_side;
    Target target = initial;
    Surface face(n, n, 2);
    face.set_pixel(0, 0, blue);
    const StrokeKey key{target, Origin::Human, 9, 1};
    const Dab tips[]{point(0, 0), point(111, 111, 0), point(n - 1, n - 1, 32768)};
    {
        DabPainter pen(face, target);
        const auto begin = pen.paint({key, {red}, tips, Phase::Begin});
        CHECK(begin.status == PaintStatus::Ok && same_bounds(begin.damage, {0, 0, n, n}));
        CHECK(face.tile_count() == 2 && face.pixel(0, 0) == red);
        CHECK(face.pixel(n - 1, n - 1).a == 32768 && face.pixel(n / 2, n / 2) == Rgba16{});
        const auto undo = pen.paint({key, {red}, {}, Phase::Cancel, 3});
        CHECK(undo.status == PaintStatus::Ok && same_bounds(undo.damage, begin.damage));
        CHECK(!undo.committed && target == initial && !pen.state().active);
        CHECK(face.tile_count() == 1 && face.pixel(0, 0) == blue && face.pixel(n - 1, n - 1) == Rgba16{});
        CHECK(pen.paint({key, {red}, tips}).status == PaintStatus::OutOfOrder);
        CHECK(pen.paint({{target, Origin::Human, 9, 2}, {red}, tips, Phase::Begin}).status
              == PaintStatus::Ok);
    }
    CHECK(face.tile_count() == 1 && face.pixel(0, 0) == blue && target == initial);
    face.set_pixel(0, 0, {});
    CHECK(face.tile_count() == 0);

    // Fail part-way through one tip after modifying both a previous tile
    // and new tiles. Verify every pixel, including the padding-side edges.
    Surface small(133, 67, 3);
    small.set_pixel(5, 5, blue);
    small.set_pixel(63, 63, yellow);
    DabPainter pen(small, target);
    const Dab start[]{point(5, 5)}, seam[]{point(64, 64)};
    CHECK(pen.paint({key, {red, 3}, start, Phase::Begin}).status == PaintStatus::Ok);
    const auto failed = pen.paint({key, {red, 3}, seam, Phase::Finish, 1});
    CHECK(failed.status == PaintStatus::Limit && !pen.state().active && !failed.committed);
    CHECK(same_bounds(failed.damage, {2, 2, 68, 67}));
    CHECK(small.tile_count() == 1 && target == initial);
    for (int y = 0; y < small.height(); ++y) {
        for (int x = 0; x < small.width(); ++x) {
            const auto expected = x == 5 && y == 5 ? blue : (x == 63 && y == 63 ? yellow : Rgba16{});
            CHECK(small.pixel(x, y) == expected);
        }
    }
    CHECK(single(pen, {red, 1}, point(64, 0)).committed && small.tile_count() == 2);
}

void reject_and_retry() {
    using enum PaintStatus;
    Surface face(9, 9);
    Target target = initial, invalid{42, 0, 0};
    CHECK(rejects([&] { DabPainter wrong(face, invalid); }));
    DabPainter pen(face, target);
    const StrokeKey key{target, Origin::Human, 7, 1};
    const Dab tap[]{point(4, 4, 32768)};
    const Dab raw[]{point(2, 2), {{4, 4, 123, true}, Pressure::Raw}};
    const Dab missing[]{point(2, 2), {{4, 4, 123, true}, Pressure::Missing}};
    CHECK(pen.paint({key, {red}, raw}).status == Unsupported);
    CHECK(pen.paint({key, {red}, missing}).status == Invalid);
    for (auto b : {RoundBrush{red, 0}, RoundBrush{blue, 1025}, RoundBrush{red, 1, -1},
                   RoundBrush{red, 1, 65536}, RoundBrush{red, 1, 1, -1},
                   RoundBrush{red, 1, 1, 65536}, RoundBrush{{1, 2, 0, 1}}})
        CHECK(pen.paint({key, b, tap}).status == Invalid);
    const std::vector<Dab> many(DabPainter::max_dabs + 1, point(4, 4, 0));
    CHECK(pen.paint({key, {red}, many}).status == Limit);
    CHECK(pen.paint({key, {red, 16}, std::span(many).first(65536)}).status == Limit);
    CHECK(face.tile_count() == 0 && target == initial && !pen.state().active);

    const auto first = pen.paint({key, {red}, tap, Phase::Begin});
    CHECK(first.status == Ok && pen.state().active && !first.committed);
    DabPainter competitor(face, target);
    CHECK(single(competitor, {blue}, tap[0]).status == Busy);
    std::array<std::uint8_t, 9 * 9 * 4> preview{};
    face.export_srgb8(preview);
    CHECK(preview[(9 * 4 + 4) * 4 + 3] == 128);
    CHECK(throws<std::logic_error>([&] { face.set_pixel(4, 4, {}); }));
    CHECK(throws<std::logic_error>([&] { face.blend_pixel(4, 4, blue); }));
    CHECK(throws<std::logic_error>([&] { face.import_srgb8(preview); }));
    const PaintRequest move{key, {red}, tap, Phase::Append, 1};
    auto foreign = move;
    foreign.key.origin = Origin::Assistant;
    foreign.phase = Phase::Cancel;
    foreign.dabs = {};
    CHECK(pen.paint(foreign).status == Busy);
    foreign.key = key;
    foreign.key.pointer++;
    CHECK(pen.paint(foreign).status == Busy);
    foreign.key.target.layer++;
    CHECK(pen.paint(foreign).status == Stale);
    CHECK(pen.paint({key, {blue}, tap, Phase::Append, 1}).status == Invalid);
    CHECK(pen.paint({key, {red}, raw, Phase::Append, 1}).status == Unsupported);
    CHECK(pen.state().received == 1 && face.pixel(2, 2) == Rgba16{});
    CHECK(pen.paint(move).status == Ok && pen.paint(move).status == OutOfOrder);
    CHECK(pen.state().received == 2 && face.pixel(4, 4).a == 49152);
    ++target.revision; // host invalidated this preview before finish
    const auto stale = pen.paint({key, {red}, {}, Phase::Finish, 2});
    CHECK(stale.status == Stale && same_bounds(stale.damage, first.damage));
    CHECK(!pen.state().active && face.tile_count() == 0 && target.revision == initial.revision + 1);
    const PaintRequest batch{{target, Origin::Assistant, 0, 2}, {red}, tap};
    CHECK(pen.paint(batch).committed);
    CHECK(pen.paint(batch).status == Stale && face.pixel(4, 4).a == 32768);
    target.revision = std::numeric_limits<std::uint64_t>::max();
    CHECK(single(pen, {blue}, tap[0]).status == Limit && face.pixel(4, 4).a == 32768);
}

void packet_limits() {
    using enum PaintStatus;
    Surface face(1, 1);
    Target live = initial;
    DabPainter pen(face, live);
    std::vector<Dab> values(DabPainter::max_dabs, point(0, 0, 0));
    const StrokeKey first{live, Origin::Automation, 0, 1};
    CHECK(pen.paint({first, {}, values, Phase::Begin}).status == Ok);
    CHECK(pen.state().active && pen.state().received == values.size() && face.tile_count() == 0);
    values.push_back(point(0, 0));
    CHECK(pen.paint({first, {}, values, Phase::Append, DabPainter::max_dabs}).status == Limit);
    CHECK(pen.state().active && pen.state().received == DabPainter::max_dabs);
    CHECK(pen.paint({first, {}, std::span(values).last(1), Phase::Finish, DabPainter::max_dabs}).committed);
    const StrokeKey next{live, Origin::Automation, 0, 2};
    const RoundBrush wide{red, Canvas::max_radius};
    CHECK(pen.paint({next, wide, std::span(values).last(16)}).status == Limit);
    CHECK(face.pixel(0, 0) == black && !pen.state().active);
    CHECK(pen.paint({next, wide, std::span(values).last(15)}).committed);
    CHECK(face.pixel(0, 0) == red);
}

void catalogue_examples() {
    const auto entries = operations();
    CHECK(entries.size() == 17 && !operation_types().empty());
    for (const auto& op : entries) {
        CHECK(op.version == 1 && !op.purpose_ja.empty() && op.id.starts_with("color."));
        CHECK(op.spec.find("\"example\"") != std::string_view::npos);
        CHECK(std::count_if(entries.begin(), entries.end(), [&](const Operation& other) {
            return op.id == other.id;
        }) == 1);
    }
    // A host resolves a stable id and invokes the function stored with
    // its description. No GUI events or alternate brush implementation.
    const auto lookup = [&](std::string_view id) -> const Operation::Binding& {
        for (const auto& op : entries) if (op.id == id) return op.invoke;
        throw std::runtime_error("missing color operation");
    };
    auto surface = std::get<Operation::Create>(lookup("color.surface.create"))(1, 1, 1);
    Target live = initial;
    DabPainter pen(surface, live);
    const auto paint = std::get<decltype(&DabPainter::paint)>(lookup("color.dabs"));
    const auto state = std::get<decltype(&DabPainter::state)>(lookup("color.state"));
    const Dab dabs[]{point(0, 0, 32768)};
    const PaintRequest example{{initial, Origin::Assistant, 0, 1}, {red}, dabs};
    const auto result = std::invoke(paint, pen, example);
    CHECK(result.committed && same_bounds(result.damage, {0, 0, 1, 1}));
    CHECK(std::invoke(state, pen).target.revision == 8);
    CHECK(std::invoke(paint, pen, example).status == PaintStatus::Stale);
    const LayerView layers[]{{surface, {3}}};
    CHECK(std::get<decltype(&composite_pixel)>(lookup("color.composite"))(std::span(layers), 0, 0)
          == Rgba16{32768, 0, 0, 32768});
    CHECK(std::get<decltype(&mix_swatches)>(lookup("color.mix"))(red, blue, 1, 4)
          == Rgba16{49151, 0, 16384, 65535});
    constexpr Rgba16 tiny{1, 0, 0, 1};
    CHECK(std::get<decltype(&source_over)>(lookup("color.over"))(tiny, {}) == tiny);
    constexpr Srgba8 byte_red{255, 0, 0, 255};
    CHECK(std::get<decltype(&from_srgb8)>(lookup("color.decode"))(byte_red) == red);
    CHECK(std::get<decltype(&to_srgb8)>(lookup("color.encode"))(red) == byte_red);
    const auto call = [&]<class Method, class... Args>(std::string_view id, Method expected, Args... args) {
        const auto method = std::get<Method>(lookup(id));
        CHECK(method == expected);
        return std::invoke(method, surface, args...);
    };
    CHECK(call("color.surface.width", &Surface::width) == 1);
    CHECK(call("color.surface.height", &Surface::height) == 1);
    CHECK(call("color.surface.tile_count", &Surface::tile_count) == 1);
    CHECK(call("color.surface.tile_limit", &Surface::tile_limit) == 1);
    call("color.surface.set", &Surface::set_pixel, 0, 0, Rgba16{});
    call("color.surface.blend", &Surface::blend_pixel, 0, 0, tiny);
    CHECK(call("color.surface.pixel", &Surface::pixel, 0, 0) == tiny);
    const std::array<std::uint8_t, 4> in{255, 0, 0, 255};
    std::array<std::uint8_t, 4> out{};
    call("color.surface.import", &Surface::import_srgb8, std::span(in));
    call("color.surface.export", &Surface::export_srgb8, std::span(out));
    CHECK(in == out);
}
} // namespace
} // namespace slopigment::studio::color

int main() {
    using namespace slopigment::studio::color;
    try {
        transfer();
        compositing();
        swatches();
        bounds();
        capacity();
        transparent_edges();
        pressure_golden();
        opacity_and_flow();
        transparent_retrace();
        layer_rounding();
        faint_buildup();
        transient_rounding();
        seam_and_fringe();
        layer_composite_golden();
        manual_batch_replay();
        sparse_cancel();
        reject_and_retry();
        packet_limits();
        catalogue_examples();
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
