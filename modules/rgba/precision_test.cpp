// SPDX-License-Identifier: Apache-2.0
#include "modules/rgba/test.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>

namespace slopigment::studio::rgba::test {
namespace {
constexpr long double full = 65535;

// Independent reference with no calls to the painter's compositing helpers.
std::uint16_t nearest(long double value) {
    return static_cast<std::uint16_t>(std::round(value));
}

Rgba16 over(Rgba16 fg, Rgba16 bg) {
    const auto weight = (full - fg.a) / full;
    const auto channel = [weight](int a, int b) { return nearest(a + b * weight); };
    return {channel(fg.r, bg.r), channel(fg.g, bg.g), channel(fg.b, bg.b), channel(fg.a, bg.a)};
}

std::array<int, 3> rgb(Rgba16 value) { return {value.r, value.g, value.b}; }

struct Error {
    long double peak{}, squares{};
    std::size_t count{};
    void record(long double delta) {
        peak = std::max(peak, std::abs(delta));
        squares += delta * delta;
        ++count;
    }
    long double rms() const { return std::sqrt(squares / count); }
};

void repeated_glaze() {
    Target live = initial;
    Surface s(3, 3);
    StrokeEditor e(s, live);
    const RoundBrush wash{red, 1, 13107};
    constexpr std::array<std::uint16_t, 3> strength{13107, 8192, 1638};
    std::array<Rgba16, 3> expected{};
    std::vector<std::vector<Rgba16>> steps{read(s)};
    Error error;
    for (int n = 1; n <= 8; ++n) {
        const auto hit = tap(e, wash, point(1, 1));
        CHECK(hit.committed && hit.changed_pixels == 9);
        check_dirty(s, steps.back(), hit);
        for (std::size_t i = 0; i < strength.size(); ++i) {
            const auto a = strength[i];
            expected[i] = over({a, 0, 0, a}, expected[i]);
            const auto p = s.pixel(i == 0 ? 1 : 0, i == 2 ? 0 : 1);
            CHECK(p == expected[i]);
            const auto unrounded = full * (1 - std::pow(1 - a / full, n));
            error.record(p.a - unrounded);
        }
        steps.push_back(read(s));
    }
    CHECK(error.peak <= 2 && e.state().undo_depth == 8);
    for (std::size_t i = 8; i; --i)
        CHECK(e.undo(live).committed && read(s) == steps[i - 1]);
    for (std::size_t i = 1; i <= 8; ++i)
        CHECK(e.redo(live).committed && read(s) == steps[i]);
    std::cout << "8 glazes: peak alpha error " << error.peak << ", rms " << error.rms() << " / 65535\n";

    // One stroke's opacity cap is separate from per-dab flow.
    const Dab twice[]{point(0, 0), point(0, 0)};
    for (const auto brush : {RoundBrush{blue, 1, 32768}, RoundBrush{blue, 1, 65535, 32768},
                             RoundBrush{blue, 1, 65535, 32768, Overlap::Peak}}) {
        Surface face(1, 1);
        Target t = initial;
        StrokeEditor pen(face, t);
        CHECK(stroke(pen, brush, twice).committed);
        const auto builds = brush.flow == 32768 && brush.overlap == Overlap::Build;
        CHECK(face.pixel(0, 0).a == (builds ? 49152 : 32768));
        CHECK(pen.undo(t).committed && !face.tile_count());
    }
}

// Full-pressure, full-flow tip, with a one-pixel transition in squared distance.
Rgba16 tip_at(Rgba16 ink, int x, int y, int cx, int cy, int radius) {
    const int dx = x - cx, dy = y - cy;
    const auto outer = radius + 0.5L;
    const auto coverage = std::clamp((outer * outer - dx * dx - dy * dy) / (2 * radius), 0.L, 1.L);
    const auto amount = std::round(coverage * full * full) / (full * full);
    return {nearest(ink.r * amount), nearest(ink.g * amount),
            nearest(ink.b * amount), nearest(ink.a * amount)};
}

void transparent_order() {
    constexpr Rgba16 hot{28119, 0, 0, 28119}, cold{0, 0, 43781, 43781};
    constexpr int width = 69, height = 67, radius = 4;
    auto draw = [&](bool reverse) {
        Surface s(width, height);
        Target live = initial;
        StrokeEditor e(s, live);
        const auto dab = [&](bool hot_first) {
            const auto before = read(s);
            const auto r = tap(e, {hot_first ? hot : cold, radius}, point(hot_first ? 62 : 65, 63));
            CHECK(r.committed);
            check_dirty(s, before, r);
        };
        dab(!reverse);
        const auto middle = read(s);
        dab(reverse);
        const auto pixels = read(s);
        const auto undo = e.undo(live);
        CHECK(undo.committed && read(s) == middle);
        check_dirty(s, pixels, undo);
        const auto redo = e.redo(live);
        CHECK(redo.committed && read(s) == pixels);
        check_dirty(s, middle, redo);
        return pixels;
    };
    const auto a = draw(false), b = draw(true);
    CHECK(draw(false) == a);
    Error difference;
    int fringe = 0, solo = 0, outside = 0;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const auto i = static_cast<std::size_t>(y * width + x);
            const auto left = tip_at(hot, x, y, 62, 63, radius);
            const auto right = tip_at(cold, x, y, 65, 63, radius);
            CHECK(a[i] == over(right, left) && b[i] == over(left, right));
            CHECK(a[i].a == b[i].a && a[i].r <= a[i].a && a[i].b <= a[i].a);
            if (!left.a && !right.a) {
                CHECK(a[i] == Rgba16{} && b[i] == Rgba16{});
                ++outside;
            } else if (!left.a || !right.a) {
                CHECK(a[i] == b[i]);
                ++solo;
            } else if (left.a < hot.a || right.a < cold.a) {
                CHECK(a[i] != b[i]);
                ++fringe;
            }
            for (auto matte : {Rgba16{0, 0, 0, 65535}, Rgba16{65535, 65535, 65535, 65535}}) {
                const auto p = color::source_over(a[i], matte);
                CHECK(p == over(a[i], matte) && p.a == 65535);
            }
            if (left.a || right.a)
                for (std::size_t k = 0; k < 3; ++k)
                    difference.record(rgb(a[i])[k] - rgb(b[i])[k]);
        }
    }
    CHECK(outside && solo && fringe && difference.peak > 0);
    std::cout << "reversed tips: " << fringe << " overlapping fringe pixels, RGB peak "
              << difference.peak << ", rms " << difference.rms() << " / 65535\n";
}

void precision_orders() {
    constexpr Rgba16 base{1031, 125, 3990, 4097};
    constexpr std::array<Rgba16, 3> colors{{{5502, 2, 1577, 7109}, {19, 31702, 1965, 33191},
                                          {25437, 179, 42939, 52777}}};
    std::array<int, 3> order{0, 1, 2};
    std::vector<std::array<long double, 3>> references;
    Error quantization;
    long double spread = 0;
    do {
        Target live = initial;
        Surface s(1, 1);
        s.set_pixel(0, 0, base);
        StrokeEditor e(s, live);
        std::array<long double, 3> unrounded{base.r, base.g, base.b};
        auto rounded = base;
        for (int index : order) {
            const auto ink = colors[static_cast<std::size_t>(index)];
            CHECK(tap(e, {ink}, point(0, 0)).committed);
            rounded = over(ink, rounded);
            CHECK(s.pixel(0, 0) == rounded);
            for (std::size_t k = 0; k < 3; ++k)
                unrounded[k] = rgb(ink)[k] + (1 - ink.a / full) * unrounded[k];
        }
        for (std::size_t k = 0; k < 3; ++k) {
            quantization.record(rgb(rounded)[k] - unrounded[k]);
            for (const auto& other : references)
                spread = std::max(spread, std::abs(unrounded[k] - other[k]));
        }
        references.push_back(unrounded);
        for (int i = 0; i < 3; ++i) CHECK(e.undo(live).committed);
        CHECK(s.pixel(0, 0) == base);
        for (int i = 0; i < 3; ++i) CHECK(e.redo(live).committed);
        CHECK(s.pixel(0, 0) == rounded);
    } while (std::next_permutation(order.begin(), order.end()));
    CHECK(references.size() == 6 && quantization.peak <= 1.5L && spread > 10000);
    std::cout << "6 orders: RGB rounding peak " << quantization.peak << ", rms " << quantization.rms()
              << ", reference spread " << spread << " / 65535\n";
}

long double decode_gray(long double byte) {
    const auto v = byte / 255;
    return v <= 0.04045L ? v / 12.92L : std::pow((v + 0.055L) / 1.055L, 2.4L);
}

int encode_gray(std::uint16_t value) {
    const auto v = value / full;
    return nearest(255 * (v <= 0.0031308L ? v * 12.92L : 1.055L * std::pow(v, 1.L / 2.4L) - 0.055L));
}

// On the neutral axis CIEDE2000 reduces to its lightness term. These
// fixtures are opaque output grays with a common white point.
long double neutral_distance(int a, int b) {
    const auto lightness = [](int byte) {
        const auto y = decode_gray(byte);
        return y > 216.L / 24389 ? 116 * std::cbrt(y) - 16 : y * 24389 / 27;
    };
    const auto u = lightness(a), v = lightness(b);
    const auto offset = (u + v) / 2 - 50;
    return std::abs(u - v) / (1 + 0.015L * offset * offset / std::sqrt(20 + offset * offset));
}

void linear_boundary() {
    CHECK(color::from_srgb8({250, 120, 91, 0}) == Rgba16{});
    const auto white = color::from_srgb8({255, 255, 255, 255});
    const auto black = color::from_srgb8({0, 0, 0, 255});
    for (std::uint16_t alpha : std::array<std::uint16_t, 3>{1, 11111, 32768}) {
        Surface s(1, 1);
        Target live = initial;
        s.set_pixel(0, 0, black);
        StrokeEditor e(s, live);
        auto reference = black;
        long double encoded = 0;
        for (int n = 1; n <= 5; ++n) {
            const auto before = reference;
            CHECK(tap(e, {white, 1, alpha}, point(0, 0)).committed);
            reference = over({alpha, alpha, alpha, alpha}, reference);
            CHECK(s.pixel(0, 0) == reference);
            const auto out = color::to_srgb8(reference);
            CHECK(out.a == 255 && out.r == out.g && out.g == out.b && out.r == encode_gray(reference.r));
            encoded += (1 - encoded) * (alpha / full);
            if (n == 1 && alpha == 32768) CHECK(out.r == 188 && nearest(255 * encoded) == 128);
            if (alpha == 1) CHECK(out.r == 0 && reference.r == n);
            CHECK(e.undo(live).committed && s.pixel(0, 0) == before);
            CHECK(e.redo(live).committed && s.pixel(0, 0) == reference);
        }
    }

    long double sum = 0, peak = 0;
    int samples = 0;
    for (const auto opacity : std::array<std::uint8_t, 3>{21, 73, 131}) {
        Surface s(1, 1);
        Target live = initial;
        s.set_pixel(0, 0, color::from_srgb8({29, 29, 29, 255}));
        const auto ink = color::from_srgb8({218, 218, 218, opacity});
        StrokeEditor e(s, live);
        auto linear = nearest(decode_gray(29) * full);
        const auto source = nearest(decode_gray(218) * 257 * opacity);
        long double encoded = 29;
        for (int i = 0; i < 8; ++i) {
            CHECK(tap(e, {ink}, point(0, 0)).committed);
            linear = nearest(source + linear * (255 - opacity) / 255.L);
            encoded += (218 - encoded) * opacity / 255.L;
            CHECK(s.pixel(0, 0) == Rgba16{linear, linear, linear, 65535});
            const auto out = color::to_srgb8(s.pixel(0, 0));
            CHECK(out.r == encode_gray(linear));
            const auto delta = neutral_distance(out.r, nearest(encoded));
            sum += delta;
            peak = std::max(peak, delta);
            ++samples;
            CHECK(e.undo(live).committed && e.redo(live).committed);
            CHECK(color::to_srgb8(s.pixel(0, 0)) == out && s.pixel(0, 0).r == linear);
        }
    }
    CHECK(peak > 10 && samples == 24);
    std::cout << "neutral grays, linear vs encoded: mean dE00 " << sum / samples
              << ", peak " << peak << '\n';
}

void faint_and_transient() {
    Surface s(1, 1);
    Target live = initial;
    StrokeEditor e(s, live, {.max_stroke_tiles = 1});
    const std::vector<Dab> dabs(32768, point(0, 0, 1));
    const StrokeKey key{live, Origin::Automation, 0, 1};
    const RoundBrush faint{red, 1, 65535, 1};
    const auto begin = e.paint({key, faint, std::span(dabs).first(32767), Phase::Begin});
    CHECK(begin.status == Status::Ok && begin.dirty.empty() && !s.tile_count());
    CHECK(e.state().pending_rows == 1 && e.state().pending_pixels == 0);
    CHECK(e.paint({key, faint, std::span(dabs).last(1), Phase::Finish, 32767}).committed);
    CHECK(s.pixel(0, 0) == Rgba16{1, 0, 0, 1} && color::to_srgb8(s.pixel(0, 0)) == color::Srgba8{});
    CHECK(e.undo(live).committed && !s.tile_count());
    CHECK(e.redo(live).committed && s.pixel(0, 0) == Rgba16{1, 0, 0, 1});

    // A channel can return to its exact starting value as source alpha and
    // color cross different rounding thresholds. Keep the redraw, skip history.
    Surface face(1, 1);
    const Rgba16 base{40000, 0, 0, 65535};
    face.set_pixel(0, 0, base);
    Target t = initial;
    StrokeEditor pen(face, t);
    const RoundBrush glaze{{18000, 0, 0, 36000}, 1, 65535, 65535, Overlap::Peak};
    const Dab marks[]{point(0, 0, 1), point(0, 0, 2)};
    const StrokeKey stream{t, Origin::Human, 1, 1};
    CHECK(pen.paint({stream, glaze, std::span(marks).first(1), Phase::Begin}).changed_pixels == 1);
    CHECK(face.pixel(0, 0).r == 39999);
    const auto finish = pen.paint({stream, glaze, std::span(marks).last(1), Phase::Finish, 1});
    CHECK(finish.changed_pixels == 1 && !finish.committed && t == initial && !pen.state().undo_depth);
    CHECK(face.pixel(0, 0) == base && stroke(pen, glaze, marks).dirty.empty());
}
} // namespace

void precision() {
    repeated_glaze();
    transparent_order();
    precision_orders();
    linear_boundary();
    faint_and_transient();
}
} // namespace slopigment::studio::rgba::test
