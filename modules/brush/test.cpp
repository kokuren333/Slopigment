// SPDX-License-Identifier: Apache-2.0
#include "modules/brush/module.hpp"
#include "test_support.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <initializer_list>
#include <iostream>
#include <new>
#include <string_view>
#include <utility>
#include <vector>

// Count ordinary scalar and array allocations in this test executable only.
namespace {
std::size_t allocations{};
}
void* operator new(std::size_t bytes) {
    ++allocations;
    if (void* p = std::malloc(bytes ? bytes : 1)) return p;
    throw std::bad_alloc{};
}
void* operator new[](std::size_t bytes) { return ::operator new(bytes); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

namespace slopigment::studio::brush {
namespace {

void check_channel(int pressure, int value, int low, int high) {
    CHECK(low <= value && value <= high);
    // Compare to the exact weighted sum, without rounding or dividing it.
    const auto target = std::int64_t{65535 - pressure} * low + std::int64_t{pressure - 1} * high;
    const auto error = 65534LL * value - target;
    CHECK(-32767 < error && error <= 32767);
}

void sweep(Settings settings) {
    const Dynamics brush(settings);
    static_assert(noexcept(brush.map(Sample{})));
    Dab last{};
    const auto before = allocations;
    for (int p = 0; p <= 65535; ++p) {
        Sample sample{INT_MIN, INT_MAX, static_cast<std::uint16_t>(p), false};
        const auto hover = brush.map(sample);
        CHECK(hover.diameter() == 0 && hover.opacity == 0);
        sample.contact = true;
        const auto point = brush.map(sample);
        if (p == 0) {
            CHECK(point.diameter() == 0 && point.opacity == 0);
            continue;
        }
        check_channel(p, point.radius, settings.min_radius, settings.max_radius);
        check_channel(p, point.opacity, settings.min_opacity, settings.max_opacity);
        CHECK(point.diameter() >= last.diameter() && point.opacity >= last.opacity);
        last = point;
    }
    CHECK(allocations == before);
}

void isolated_dabs() {
    Canvas paper(145, 25);
    const Dynamics brush;
    brush.dab(paper, {12, 12, 65535, false});
    brush.dab(paper, {12, 12, 0, true});
    CHECK(paper.tile_count() == 0);

    struct Tap { std::uint16_t pressure; int width; };
    constexpr Tap taps[]{{0, 0}, {1, 3}, {32768, 11}, {65535, 19}, {1, 3}, {0, 0}};
    int x = 12;
    for (auto [pressure, width] : taps) {
        const Sample sample{x, 12, pressure, true};
        CHECK(brush.map(sample).diameter() == width);
        brush.dab(paper, sample);
        for (int i = -11; i <= 11; ++i) {
            const auto expected = std::abs(i) <= width / 2 ? pressure : 0;
            CHECK(paper.alpha(x + i, 12) == expected);
            CHECK(paper.alpha(x, 12 + i) == expected);
        }
        x += 24;
    }
}

void individual_dabs() {
    constexpr int width = 137, height = 15, cy = 7;
    struct Level { std::uint16_t pressure; int radius, opacity; };
    const auto level_at = [](int x) -> Level {
        if (x < 64) return {1, 1, 1000};
        if (x < 128) return {32768, 3, 21000};
        return {65535, 5, 41000};
    };
    Canvas once(width, height), split(width, height);
    for (Canvas* paper : {&once, &split}) paper->dab({64, cy, 12000, true}, 2);
    const auto draw = [&](Canvas& paper, int begin, int end) {
        const Dynamics brush({1, 5, 1000, 41000});
        for (int x = begin; x < end; ++x)
            brush.dab(paper, {x, cy, level_at(x).pressure, true});
    };
    draw(once, 0, width);
    draw(split, 0, 64);
    draw(split, 64, 129);
    draw(split, 129, width);

    // A dense reference checks every pixel, including the seed and both seams.
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const auto inside = [&](int cx, int r) {
                return (x - cx) * (x - cx) + (y - cy) * (y - cy) <= r * r;
            };
            std::int64_t expected = inside(64, 2) ? 12000 : 0;
            for (int cx = 0; cx < width; ++cx) {
                const auto level = level_at(cx);
                if (inside(cx, level.radius))
                    expected += ((65535 - expected) * level.opacity + 32767) / 65535;
            }
            CHECK(once.alpha(x, y) == expected && split.alpha(x, y) == expected);
            if (y == cy) CHECK(once.alpha(x, y) > 0);
        }
    }
}

template<class Surface>
void check_pixels(const Surface& actual, const Canvas& expected, int width, int height) {
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x)
            CHECK(actual.alpha(x, y) == expected.alpha(x, y));
}

template<class Pen>
void check_live_and_finished(Pen& line, const Canvas& expected, int width, int height) {
    check_pixels(line, expected, width, height);
    check_pixels(line.finish(), expected, width, height);
    CHECK(line.finish().tile_count() == expected.tile_count());
}

void taps_and_tiny_moves() {
    for (Taper taper : {Taper{}, Taper{6, 5}}) {
        struct Tap { std::uint16_t pressure; int radius; };
        for (auto [pressure, radius] : {Tap{1, 1}, Tap{32768, 5}, Tap{65535, 9}}) {
            const Sample tap{10, 10, pressure, true};
            Replay line(21, 21, {}, taper);
            Canvas expected(21, 21);
            expected.dab(tap, radius);
            const auto area = line.append(tap);
            CHECK(area.left == 10 - radius && area.top == 10 - radius &&
                  area.right == 11 + radius && area.bottom == 11 + radius);
            check_pixels(line, expected, 21, 21);
            for (int i = 0; i < 20; ++i) CHECK(line.append(tap).empty());
            check_live_and_finished(line, expected, 21, 21);
        }

        for (int dy = -1; dy <= 1; ++dy) {
            for (int dx = -1; dx <= 1; ++dx) {
                if (!dx && !dy) continue;
                const Sample a{7, 7, 32768, true}, b{7 + dx, 7 + dy, 32768, true};
                Replay line(15, 15, {}, taper);
                line.append(a);
                CHECK(line.alpha(7, 2) == 32768);
                const auto damage = line.append(b);
                const int radius = taper.start ? 1 : 5;
                if (taper.start) CHECK(damage.top <= 2 && damage.bottom > 12);
                Canvas expected(15, 15);
                expected.dab(a, radius);
                expected.dab(b, radius);
                check_live_and_finished(line, expected, 15, 15);
            }
        }
    }

    // On the outer row of radius-one circles, only the aligned centre contributes.
    Replay held(10, 5, {1, 1});
    held.append({2, 2, 11000, true});
    held.append({2, 2, 41000, true});
    held.append({2, 2, 10000, true});
    CHECK(held.alpha(2, 2) == 41000);
    held.append({6, 2, 10002, true});
    const int pressures[]{41000, 10001, 10001, 10002, 10002};
    for (int x = 2; x <= 6; ++x) CHECK(held.alpha(x, 1) == pressures[x - 2]);
}

void pressure_and_taper() {
    constexpr Sample ramp[]{{12, 12, 1, true}, {44, 12, 65535, true}, {76, 12, 1, true}};
    constexpr Sample flat[]{{12, 12, 65535, true}, {76, 12, 65535, true}};
    Replay narrow(89, 25, {1, 1}), pressure(89, 25), uniform(89, 25);
    Replay tapered(89, 25, {}, {32, 32});
    narrow.append(ramp);
    pressure.append(ramp);
    uniform.append(flat);
    tapered.append(flat);
    const auto width_at = [](const Replay& line, int x) {
        int width = 0;
        for (int y = 0; y < 25; ++y) width += line.alpha(x, y) != 0;
        return width;
    };
    for (int x = 12; x <= 76; ++x) {
        const int distance = 32 - std::abs(x - 44);
        const int error = 32 * (narrow.alpha(x, 11) - 1) - 65534 * distance;
        CHECK(-16 < error && error <= 16);
        CHECK(width_at(uniform, x) == 19);
    }
    for (const Replay* line : {&pressure, &tapered}) {
        int previous = 0;
        for (int x = 12; x <= 44; ++x) {
            const int width = width_at(*line, x);
            CHECK(width >= previous && width == width_at(*line, 88 - x));
            previous = width;
        }
        CHECK(width_at(*line, 12) == 3 && previous == 19);
        CHECK(line->alpha(10, 12) == 0 && line->alpha(78, 12) == 0);
    }

    // Overlapping ramps and a tail that wraps around the ring repeatedly.
    for (int length : {3, 12}) {
        Replay line(25, 13, {1, 5, 12345, 12345}, {2, 4});
        line.append({6, 6, 65535, true});
        line.append({6 + length, 6, 65535, true});
        Canvas expected(25, 13);
        const int short_radii[]{1, 3, 2, 1};
        const int long_radii[]{1, 3, 5, 5, 5, 5, 5, 5, 5, 4, 3, 2, 1};
        for (int i = 0; i <= length; ++i)
            expected.dab({6 + i, 6, 12345, true}, length == 3 ? short_radii[i] : long_radii[i]);
        check_live_and_finished(line, expected, 25, 13);
    }
}

void moving_tip_damage() {
    // Rebuild each prefix independently, including the pixels a shrinking
    // tap exposes and the wider circles left behind a moving end taper.
    for (Taper taper : {Taper{16, 0}, Taper{0, 16}}) {
        Replay line(85, 11, {1, 5, 8000, 8000}, taper);
        Canvas previous(85, 11);
        for (int step = 0; step <= 24; ++step) {
            const auto area = line.append({55 + step, 5, 65535, true});
            Canvas expected(85, 11);
            for (int i = 0; i <= step; ++i) {
                const int distance = taper.start ? i : step - i;
                const int radius = !step || distance >= 16 ? 5 : 1 + (distance + 2) / 4;
                expected.dab({55 + i, 5, 8000, true}, radius);
            }
            for (int y = 0; y < 11; ++y) {
                for (int x = 0; x < 85; ++x) {
                    CHECK(line.alpha(x, y) == expected.alpha(x, y));
                    if (expected.alpha(x, y) != previous.alpha(x, y))
                        CHECK(x >= area.left && x < area.right && y >= area.top && y < area.bottom);
                }
            }
            previous = expected;
        }
        check_live_and_finished(line, previous, 85, 11);
    }
}

void sharp_turns() {
    // Two steep edges meet above the tile corner. Double back on the last edge.
    for (bool transpose : {false, true}) {
        const auto at = [=](int x, int y, int p) {
            return Sample{transpose ? y : x, transpose ? x : y, static_cast<std::uint16_t>(p), true};
        };
        Replay line(80, 80, {1, 1});
        const Sample path[]{at(61, 75, 9000), at(64, 63, 21000), at(67, 75, 33000),
                            at(67, 73, 31000), at(67, 75, 33000)};
        line.append(path);
        Canvas expected(80, 80);
        for (int i = 0; i <= 24; ++i)
            expected.dab(at(61 + (i + 2) / 4, 63 + std::abs(i - 12), 9000 + 1000 * i), 1);
        for (int y : {74, 73, 74, 75})
            expected.dab(at(67, y, 33000 - 1000 * (75 - y)), 1);
        const auto gap = at(64, 75, 0);
        CHECK(line.alpha(gap.x, gap.y) == 0);
        check_live_and_finished(line, expected, 80, 80);
    }
}

void chunk_boundaries() {
    constexpr int w = 257, h = 129;
    constexpr Settings settings{1, 5, 1, 42300};
    constexpr Taper taper{7, 11};
    constexpr std::array<Sample, 10> path{{
        {0, 0, 1, true}, {64, 64, 32123, true}, {64, 64, 32123, true},
        {65, 63, 65535, true}, {1, 97, 123, true}, {128, 98, 0, true},
        {192, 96, 65535, true}, {192, 96, 1, true}, {256, 128, 24576, true},
        {252, 30, 32000, true}}};
    const auto seed = [](Replay& line) {
        line.append({64, 64, 23000, true});
        line.finish();
    };
    Replay once(w, h, settings, taper);
    seed(once);
    const auto area = once.append(path);
    CHECK(area.left == 0 && area.top == 0 && area.right == w && area.bottom == h);
    const auto& expected = once.finish();
    CHECK(expected.alpha(128, 98) == 0 && expected.alpha(256, 128) > 0);

    Replay live(w, h, settings, taper);
    seed(live);
    Bounds live_area;
    for (const auto sample : path) live_area.include(live.append(sample));
    CHECK(live_area.left == area.left && live_area.top == area.top &&
          live_area.right == area.right && live_area.bottom == area.bottom);
    check_live_and_finished(live, expected, w, h);

    // Each bit independently places a batch boundary after a sample.
    const std::span<const Sample> samples(path);
    for (unsigned cuts = 0; cuts < (1u << (path.size() - 1)); ++cuts) {
        Replay split(w, h, settings, taper);
        seed(split);
        Bounds damage;
        std::size_t start = 0;
        for (std::size_t i = 0; i < path.size(); ++i) {
            if (i + 1 != path.size() && !(cuts & (1u << i))) continue;
            CHECK(split.append(std::span<const Sample>{}).empty());
            damage.include(split.append(samples.subspan(start, i + 1 - start)));
            start = i + 1;
        }
        CHECK(damage.left == area.left && damage.right == area.right &&
              damage.top == area.top && damage.bottom == area.bottom);
        const auto& actual = split.finish();
        CHECK(actual.tile_count() == expected.tile_count());
        check_pixels(actual, expected, w, h);
    }
}

void breaks_and_limits() {
    for (Sample stop : {Sample{36, 5, 0, true}, Sample{36, 5, 65535, false},
                        Sample{-1, 5, 20000, true}, Sample{73, 5, 20000, true},
                        Sample{36, -1, 20000, true}, Sample{36, 11, 20000, true},
                        Sample{INT_MIN, INT_MAX, 1, true}, Sample{INT_MAX, INT_MIN, 1, true}}) {
        Replay line(73, 11, {1, 2}, {3, 4});
        CHECK(line.append(stop).empty() && line.finish().tile_count() == 0);
        line.append({3, 5, 65535, true});
        CHECK(line.append(stop).empty());
        line.append({69, 5, 65535, true});
        Canvas expected(73, 11);
        for (int x : {3, 69}) expected.dab({x, 5, 65535, true}, 2);
        check_live_and_finished(line, expected, 73, 11);
    }

    for (Taper bad : {Taper{-1, 0}, Taper{0, -1}, Taper{Taper::max_length + 1, 0},
                      Taper{0, Taper::max_length + 1}, Taper{INT_MIN, INT_MAX}})
        CHECK(rejects([&] { Replay line(1, 1, {}, bad); }));
    Replay small(1, 1, {1, Canvas::max_radius}, {Taper::max_length, Taper::max_length});
    const auto bounds = small.append({0, 0, 65535, true});
    CHECK(bounds.left == 0 && bounds.top == 0 && bounds.right == 1 && bounds.bottom == 1);
    CHECK(small.alpha(INT_MAX, INT_MIN) == 0 && small.finish().alpha(0, 0) == 65535);
    Replay transparent(100, 1, {1, 2, 0, 0});
    CHECK(transparent.append({0, 0, 100, true}).empty());
    CHECK(transparent.append({99, 0, 65535, true}).empty());
    CHECK(transparent.finish().tile_count() == 0);

    Replay diagonal(32768, 32768, {1, 1});
    diagonal.append({32767, 32767, 65535, true});
    diagonal.append({0, 0, 1, true});
    const auto& paper = diagonal.finish();
    for (int x = 0; x < 32768; ++x) CHECK(paper.alpha(x, x) == 1 + 2 * x);
    CHECK(paper.tile_count() <= 3 * 512);

    Replay repeated(32, 32, {1, 2}, {3, 7});
    repeated.append({1, 1, 1, true});
    repeated.finish(); // allocate the only tile before counting
    const auto before = allocations;
    for (int i = 0; i < 4096; ++i) repeated.append({i % 32, 2, 1, true});
    repeated.finish();
    CHECK(allocations == before);
}

// Uniform time samples, including both ends. Round the original motion at
// each time, so the low-speed case really can produce different polylines.
std::vector<Sample> straight(int dx, int dy, int intervals, bool reverse = false, bool ramp = false) {
    std::vector<Sample> path;
    for (int i = 0; i <= intervals; ++i) {
        const int t = reverse ? intervals - i : i;
        const auto at = [=](int n) { return (n * t + intervals / 2) / intervals; };
        const int p = ramp ? 1000 + at(57600) : 32768;
        path.push_back({16 + at(dx), 16 + at(dy), static_cast<std::uint16_t>(p), true});
    }
    return path;
}

void event_rates() {
    constexpr int side = 273;
    for (const auto& [dx, dy] : {std::pair{240, 0}, {0, 240}, {240, 240}, {240, 180}}) {
        const auto axis = straight(dx, dy, 240);
        for (Brush brush : {Brush{1, 1}, Brush{4, 1}, Brush{4, 4}}) {
            for (bool reverse : {false, true}) {
                for (bool ramp : {false, true}) {
                    FixedPen sparse(side, side, brush);
                    sparse.append(straight(dx, dy, 1, reverse, ramp));
                    const auto& reference = sparse.finish();
                    for (int hz : {60, 120, 240}) {
                        FixedPen live(side, side, brush);
                        for (auto s : straight(dx, dy, hz / 4, reverse, ramp)) {
                            live.append(s);
                            CHECK(live.alpha(s.x, s.y) >= s.pressure);
                        }
                        for (auto s : axis) {
                            const auto a = live.alpha(s.x, s.y);
                            CHECK(a > 0);
                            if (!ramp && (!dx || !dy || dx == dy)) CHECK(a == 32768);
                        }
                        check_live_and_finished(live, reference, side, side);
                    }
                    if (!ramp)
                        for (int y = 0; y < side; ++y)
                            for (int x = 0; x < side; ++x) CHECK(reference.alpha(x, y) <= 32768);
                }
            }
        }
    }
}

void slow_diagonal() {
    constexpr int w = 64, h = 48;
    const auto axis = straight(30, 15, 30);
    for (int r : {1, 4}) {
        Replay old(w, h, {r, r});
        FixedPen reference(w, h, {r, 1});
        old.append(axis);
        reference.append(axis);
        for (int hz : {60, 120, 240}) {
            Replay buildup(w, h, {r, r});
            FixedPen pen(w, h, {r, 1});
            for (auto s : straight(30, 15, hz / 2)) {
                buildup.append(s);
                pen.append(s);
                CHECK(pen.alpha(s.x, s.y) == 32768);
            }
            for (auto s : axis) CHECK(pen.alpha(s.x, s.y) == 32768);
            int before = 0, after = 0;
            for (int y = 0; y < h; ++y) {
                for (int x = 0; x < w; ++x) {
                    CHECK(pen.alpha(x, y) <= 32768);
                    before = std::max(before, std::abs(buildup.alpha(x, y) - old.alpha(x, y)));
                    after = std::max(after, std::abs(pen.alpha(x, y) - reference.alpha(x, y)));
                }
            }
            if (hz == 60) CHECK(before == 0 && after == 0);
            else CHECK(after <= 16384 && after < before);
        }
    }
}

void edge_spacing(bool report = false) {
    // A 300 px straight line. The probes below are 4 px from the line
    // and project to distances 3, 8, 13, ... along it.
    if (report) std::cout << "hz,event_gap_px,spacing_px,edge_min,edge_max,edge_range\n";
    for (int hz : {60, 120, 240}) {
        const auto path = straight(240, 180, hz / 4);
        for (int step : {1, 2, 3, 4}) {
            FixedPen pen(273, 273, {4, step});
            pen.append(path);
            int low = 65535, high = 0;
            for (int i = 0; i < 60; ++i) {
                const int a = pen.alpha(16 + 4 * i, 21 + 3 * i);
                const int phase = (5 * i + 3) % step;
                const int offset = std::min(phase, step - phase);
                // Ideal circular rim at radius 4, allowing for 1/256 px centres.
                CHECK(std::abs(a - (17408 - 4096 * offset * offset)) <= 102);
                low = std::min(low, a);
                high = std::max(high, a);
            }
            if (step == 1) CHECK(low == high);
            if (report)
                std::cout << hz << ',' << 1200 / hz << ',' << step << ','
                          << low << ',' << high << ',' << high - low << '\n';
        }
    }
}

void spacing_at_turn() {
    // Two 15 px legs across a tile corner. With a 2 px grid the first
    // return tick is 1 px from the turn.
    constexpr int side = 80;
    const auto at = [](int i) { return Sample{59 + 3 * i, 57 + 4 * i, 32768, true}; };
    const Sample thirds[]{at(0), at(1), at(2), at(3), at(2), at(1), at(0)};
    for (int spacing : {1, 2}) {
        FixedPen sparse(side, side, {2, spacing});
        sparse.append(at(0));
        CHECK(sparse.alpha(59, 57) == 32768);
        sparse.append(at(3));
        CHECK(sparse.alpha(68, 69) == 32768);
        sparse.append(at(0));
        const auto& image = sparse.finish();

        FixedPen batch(side, side, {2, spacing}), held(side, side, {2, spacing});
        batch.append(thirds);
        for (Sample s : thirds) {
            held.append(s);
            CHECK(held.append(s).empty());
            CHECK(held.append(std::span<const Sample>{}).empty());
        }
        check_live_and_finished(batch, image, side, side);
        check_live_and_finished(held, image, side, side);

        // Independent geometric oracle. Test the fully covered interior
        // and the outside of the one-pixel antialiased rim separately.
        for (int y = 53; y <= 73; ++y) {
            for (int x = 55; x <= 72; ++x) {
                double nearest = 100;
                for (int t = 0; t <= 30; ++t) {
                    if (t % spacing && t % 5) continue; // grid plus exact lattice points
                    const int d = std::min(t, 30 - t);
                    nearest = std::min(nearest, std::hypot(x - 59 - 0.6 * d, y - 57 - 0.8 * d));
                }
                CHECK((image.alpha(x, y) == 32768) == (nearest < 1.5));
                CHECK((image.alpha(x, y) != 0) == (nearest < 2.5));
            }
        }
        sparse.append(at(0));
        CHECK(sparse.alpha(59, 57) == 49152);
    }

    // A diagonal leaves a fractional offset on the following horizontal.
    FixedPen corner(82, 9, {2, 1});
    Canvas expected(82, 9);
    Stroke unit(expected, {2, 1});
    corner.append({3, 3, 1000, true});
    unit.append({3, 3, 1000, true});
    for (int i = 0; i <= 72; ++i) {
        const Sample s{4 + i, 4, static_cast<std::uint16_t>(2000 + 750 * i), true};
        if (i == 0 || i == 72) corner.append(s);
        unit.append(s);
    }
    check_live_and_finished(corner, expected, 82, 9);
}

void pen_taps() {
    // Against the public rasterizer, including an existing translucent mark.
    for (int r : {1, 2, 3, 9, 16, 65, Canvas::max_radius}) {
        constexpr int w = 137, h = 131;
        FixedPen pen(w, h, {r});
        Canvas expected(w, h);
        Stroke stroke(expected, {r});
        for (Sample s : {Sample{64, 64, 1, true}, Sample{64, 64, 32768, true},
                         Sample{63, 62, 45679, true}, Sample{0, 130, 65535, true}}) {
            stroke.append(s);
            stroke.finish();
            const auto before = allocations;
            pen.append(s);
            CHECK(pen.alpha(INT_MIN, INT_MAX) == 0);
            CHECK(pen.alpha(INT_MAX, INT_MIN) == 0);
            check_pixels(pen, expected, w, h);
            CHECK(allocations == before);
            check_pixels(pen.finish(), expected, w, h);
        }
    }
}

void pen_runs() {
    const Sample tap{4, 5, 32768, true};
    for (int p : {32768, 16384}) {
        Sample again = tap;
        again.pressure = static_cast<std::uint16_t>(p);
        FixedPen together(80, 11, {2}), separate(80, 11, {2}), zero(80, 11, {2});
        for (auto* line : {&together, &separate, &zero}) line->append(tap);
        separate.finish();
        CHECK(zero.append({38, 5, 0, true}).empty());
        for (auto* line : {&together, &separate, &zero}) line->append(again);
        CHECK(together.alpha(4, 5) == 32768);
        CHECK(zero.alpha(4, 5) == 32768 + p / 2);
        check_live_and_finished(zero, separate.finish(), 80, 11);
    }

    for (Sample stop : {Sample{39, 5, 0, true}, Sample{39, 5, 65535, false},
                        Sample{80, 5, 1, true}, Sample{38, -1, 1, true},
                        Sample{INT_MIN, INT_MAX, 1, true}, Sample{INT_MAX, INT_MIN, 1, true}}) {
        FixedPen line(80, 11, {2});
        CHECK(line.append(stop).empty() && line.finish().tile_count() == 0);
        line.append({4, 5, 1, true});
        CHECK(line.alpha(4, 5) == 1);
        line.append(tap);
        line.append({4, 5, 1000, true});
        line.append({14, 5, 1000, true});
        CHECK(line.alpha(4, 5) == 32768 && line.alpha(10, 5) == 1000);
        CHECK(line.append(stop).empty());
        line.append({73, 5, 32768, true});
        CHECK(line.alpha(73, 5) == 32768);
        for (int x = 17; x <= 70; ++x) CHECK(line.alpha(x, 5) == 0);
    }

    FixedPen pen(64, 64, {4, 3});
    pen.append(tap);
    pen.append({5, 5, 32768, true}); // warm the only tile and its edit record
    const auto before = allocations;
    CHECK(!pen.append({5, 5, 41000, true}).empty());
    CHECK(pen.append({5, 5, 11000, true}).empty());
    CHECK(pen.append({5, 5, 40000, true}).empty());
    CHECK(pen.append({5, 5, 1000, true}).empty());
    pen.append({15, 5, 1000, true});
    CHECK(pen.alpha(5, 5) == 41000 && pen.alpha(10, 5) == 1000);
    for (int i = 0; i < 512; ++i) pen.append({i % 64, 5, 32768, true});
    pen.finish();
    CHECK(allocations == before);
    CHECK(rejects([] { FixedPen invalid(64, 64, {2, 3}); }));

    FixedPen diagonal(32768, 32768, {1});
    diagonal.append({32767, 32767, 65535, true});
    diagonal.append({0, 0, 1, true});
    const auto& image = diagonal.finish();
    for (int x = 0; x < 32768; ++x) CHECK(image.alpha(x, x) >= 1 + 2 * x);
    CHECK(image.tile_count() <= 3 * 512);
}

void pen_damage() {
    constexpr int w = 129, h = 73;
    const Sample path[]{{0, 0, 1, true}, {64, 64, 32768, true}, {64, 64, 65535, true},
                        {128, 0, 12000, true}, {64, 64, 1, true}, {0, 72, 30000, true},
                        {38, 5, 0, true}, {128, 72, 40000, true}, {65, 4, 5000, true},
                        {0, 4, 5000, true}, {0, 64, 4000, true}, {128, 64, 2000, true},
                        {128, 0, 2000, true}, {127, 0, 65535, true}};
    FixedPen pen(w, h, {4, 3});
    std::array<std::uint16_t, w * h> frame{};
    for (auto s : path) {
        const auto area = pen.append(s);
        CHECK(area.left >= 0 && area.top >= 0 && area.right <= w && area.bottom <= h);
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                auto& a = frame[static_cast<std::size_t>(y * w + x)];
                if (x >= area.left && x < area.right && y >= area.top && y < area.bottom)
                    a = pen.alpha(x, y);
                CHECK(a == pen.alpha(x, y));
            }
        }
    }
    const auto& image = pen.finish();
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            CHECK(image.alpha(x, y) == frame[static_cast<std::size_t>(y * w + x)]);

    FixedPen square(40, 40, {4});
    square.append({10, 10, 30000, true});
    CHECK(square.append({30, 10, 30000, true}).left == 11);
    CHECK(square.append({30, 30, 25000, true}).top == 11);
    CHECK(square.append({10, 30, 20000, true}).right == 30);
    CHECK(square.append({10, 10, 10000, true}).bottom == 30);
    CHECK(square.append({11, 10, 65535, true}).left < 10);
}

// Optional wall-clock measurements. Keep machine-dependent timings out of CTest.
struct Timings {
    std::array<std::vector<double>, 3> times;
    int missing = 0;

    template<class Pen>
    void line(Pen& pen, int row, int stride) {
        using Clock = std::chrono::steady_clock;
        const int y = 64 + row * 128;
        for (int i = 0; i <= 3840; i += stride) {
            const int x = 128 + (row % 2 ? 3840 - i : i);
            const auto start = Clock::now();
            pen.append({x, y, 32768, true});
            const auto elapsed = Clock::now() - start;
            times[i ? 1 : 0].push_back(std::chrono::duration<double, std::micro>(elapsed).count());
            missing += !pen.alpha(x, y);
        }
        const auto start = Clock::now();
        pen.finish();
        const auto elapsed = Clock::now() - start;
        times[2].push_back(std::chrono::duration<double, std::micro>(elapsed).count());
    }

    void report(int hz, std::string_view name) {
        std::cout << name << ',' << hz << ',' << 1440 / hz << ',' << missing;
        for (auto& t : times) {
            std::sort(t.begin(), t.end());
            const auto rank = [&](std::size_t p) { return t[(p * t.size() + 99) / 100 - 1]; };
            std::cout << ',' << t.size() << ',' << rank(50) << ',' << rank(95) << ',' << t.back();
        }
        std::cout << '\n';
        CHECK(missing == 0);
    }
};

void measurements() {
    edge_spacing(true);
    std::cout << "pen,hz,stride_px,missing";
    for (auto phase : {"first", "move", "finish"})
        for (auto field : {"n", "p50_us", "p95_us", "max_us"})
            std::cout << ',' << phase << '_' << field;
    std::cout << '\n';
    for (int hz : {60, 120, 240}) {
        Replay old(4096, 4096, {16, 16});
        FixedPen pen(4096, 4096, {16, 4});
        Timings buildup, fixed;
        const int stride = 1440 / hz;
        for (int row = 0; row < 32; ++row) {
            if (row % 2 == 0) buildup.line(old, row, stride);
            fixed.line(pen, row, stride);
            if (row % 2 != 0) buildup.line(old, row, stride);
        }
        buildup.report(hz, "Replay");
        fixed.report(hz, "FixedPen");
    }
}

void limits() {
    for (Settings bad : {Settings{0, 1}, Settings{2, 1}, Settings{1, Canvas::max_radius + 1},
                         Settings{INT_MIN, INT_MAX}, Settings{1, 2, -1, 1},
                         Settings{1, 2, 8, 7}, Settings{1, 2, 0, 65536}})
        CHECK(rejects([&] { (void)Dynamics(bad); }));

    Canvas paper(1, 1);
    const Dynamics large({1, Canvas::max_radius, 100, 51000});
    large.dab(paper, {-1, 0, 65535, true});
    large.dab(paper, {INT_MAX, INT_MIN, 65535, true});
    Dynamics({1, 1, 0, 0}).dab(paper, {0, 0, 65535, true});
    CHECK(paper.tile_count() == 0);
    large.dab(paper, {0, 0, 65535, true});
    CHECK(paper.alpha(0, 0) == 51000);
}

} // namespace
} // namespace slopigment::studio::brush

int main(int argc, char** argv) {
    using namespace slopigment::studio::brush;
    try {
        if (argc == 2 && std::string_view(argv[1]) == "--measure") {
            measurements();
            return 0;
        }
        sweep({});
        sweep({1, slopigment::Canvas::max_radius, 0, 65535});
        sweep({2, 5, 1000, 51001});
        sweep({3, 3, 1, 65535});
        sweep({1, 8, 11111, 11111});
        isolated_dabs();
        individual_dabs();
        taps_and_tiny_moves();
        pressure_and_taper();
        moving_tip_damage();
        sharp_turns();
        chunk_boundaries();
        breaks_and_limits();
        event_rates();
        slow_diagonal();
        edge_spacing();
        spacing_at_turn();
        pen_taps();
        pen_runs();
        pen_damage();
        limits();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    std::cout << "PASS pressure, taps, taper, turns, splits, breaks, allocation, bounds, "
                 "event rates, spacing and opacity\n";
}
