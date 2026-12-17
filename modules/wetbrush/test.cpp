// SPDX-License-Identifier: Apache-2.0
#include "modules/wetbrush/module.hpp"
#include "test_support.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <iostream>
#include <limits>
#include <vector>

namespace {
using namespace slopigment;
using namespace slopigment::studio;
using namespace slopigment::studio::wetbrush;
using color::PaintStatus;
using color::Phase;
using color::Pressure;
using color::Rgba16;

constexpr std::uint16_t full = 65535;
constexpr Rgba16 red{full, 0, 0, full}, blue{0, 0, full, full}, white{full, full, full, full};
constexpr Rgba16 gold{58000, 39000, 3300, full}, teal{3100, 24500, 27900, full};
constexpr Target target{31, 4, 7};
constexpr color::StrokeKey key{target, Origin::Human, 12, 1};
constexpr int width = 160, height = 96;

SampledDab point(int x, std::uint16_t pressure = full, Rgba16 backdrop = {}, int y = 40) {
    return {{{x, y, pressure, true}}, backdrop};
}

bool same(const Deposit& a, const Deposit& b) {
    const auto p = a.dab.sample, q = b.dab.sample;
    return a.index == b.index && a.brush == b.brush && a.dab.pressure == b.dab.pressure
        && p.x == q.x && p.y == q.y && p.pressure == q.pressure && p.contact == q.contact;
}

void check_equal(std::span<const Deposit> a, std::span<const Deposit> b) {
    CHECK(a.size() == b.size());
    CHECK(std::equal(a.begin(), a.end(), b.begin(), same));
}

int max_difference(Rgba16 a, Rgba16 b) {
    return std::max({std::abs(a.r - b.r), std::abs(a.g - b.g),
                     std::abs(a.b - b.b), std::abs(a.a - b.a)});
}

void check_close(Rgba16 a, Rgba16 b, int tolerance) {
    CHECK(max_difference(a, b) <= tolerance);
}

std::vector<Deposit> run(Mixer& mixer, const Command& request) {
    std::vector<Deposit> out(request.dabs.size());
    const auto result = mixer.apply(target, request, out);
    CHECK(result.status == PaintStatus::Ok && result.written <= out.size());
    out.resize(result.written);
    for (const auto& d : out) {
        const auto ink = d.brush.ink;
        CHECK(ink.r <= ink.a && ink.g <= ink.a && ink.b <= ink.a && ink.a > 0);
        CHECK(d.index >= request.first && d.index - request.first < request.dabs.size());
        const auto src = request.dabs[static_cast<std::size_t>(d.index - request.first)].dab.sample;
        CHECK(src.contact && src.pressure && d.dab.sample.contact && d.dab.sample.pressure == full);
        CHECK(d.dab.sample.x == src.x && d.dab.sample.y == src.y && d.dab.pressure == Pressure::Fixed);
        CHECK(d.brush.opacity == full && d.brush.flow == full && d.brush.overlap == color::Overlap::Build);
    }
    return out;
}

std::vector<Deposit> single(std::span<const SampledDab> inputs, Settings settings = {}) {
    Mixer mixer(width, height);
    return run(mixer, {key, inputs, Phase::Single, 0, settings});
}

Deposit tap(SampledDab input, Settings settings) {
    const auto out = single({&input, 1}, settings);
    CHECK(out.size() == 1);
    return out.front();
}

// A variable-colour sequence is staged on a disposable colour layer. The
// painter keeps the same RoundBrush within a request, so each one is Single.
struct Preview {
    color::Surface layer{width, height};
    Target scratch{target};
    color::DabPainter painter{layer, scratch};
    std::uint64_t next{1};
    Bounds damage{};

    void draw(std::span<const Deposit> deposits, Origin origin = Origin::Human) {
        for (const auto& d : deposits) {
            const auto reply = painter.paint({{scratch, origin, 0, next++}, d.brush, {&d.dab, 1}});
            CHECK(reply.status == PaintStatus::Ok);
            damage.include(reply.damage);
        }
    }
};

void contact_transfer() {
    Settings s{.paint = gold};
    const auto light = tap(point(30, 8192, teal), s);
    const auto firm = tap(point(30, full, teal), s);
    CHECK(light.brush.radius == 2 && firm.brush.radius == 9);
    CHECK(light.brush.ink.a == 6144 && firm.brush.ink.a == s.deposit);
    const auto blue_ratio = [](Rgba16 c) { return double(c.b) / c.a; };
    CHECK(blue_ratio(firm.brush.ink) > blue_ratio(light.brush.ink));
    CHECK(tap(point(30, 1), s).brush.ink.a == 1);

    Preview preview;
    const SampledDab in[]{point(15, 8192, teal), point(15, 0), point(60, full, teal)};
    const auto deposits = single(in, s);
    CHECK(deposits.size() == 2 && deposits[1].index == 2);
    preview.draw(deposits);
    CHECK(preview.layer.pixel(15, 40) == light.brush.ink);
    CHECK(preview.layer.pixel(60, 40) == firm.brush.ink);
    CHECK(!preview.layer.pixel(18, 40).a && preview.layer.pixel(68, 40) == firm.brush.ink);
    CHECK(!preview.layer.pixel(40, 40).a); // No invented in-between dabs.

    // Isolate pickup from the opacity/size response of the tip.
    s = {.paint = red, .tip = {4, 4, full, full}, .pickup = full, .deposit = full, .mode = MixMode::linear};
    for (const auto p : std::array<std::uint16_t, 5>{1, 8192, 32768, 49152, full}) {
        auto fixed = point(15, p, blue);
        fixed.dab.pressure = Pressure::Fixed;
        const auto d = tap(fixed, s);
        CHECK(d.brush.radius == 4 && d.brush.ink == color::mix_swatches(red, blue, p));
    }
}

void palette_endpoints() {
    constexpr Rgba16 yellow{60000, 54000, 2900, full}, cool{3600, 18500, 54000, full};
    constexpr Rgba16 orange{59000, 26000, 6500, full}, cyan{6535, 39535, 59035, full};
    constexpr std::pair<Rgba16, Rgba16> pairs[]{{yellow, cool}, {red, white}, {orange, cyan}, {gold, gold}};
    for (auto [a, b] : pairs) {
        const auto rgb = [](Rgba16 c) { return Rgba{double(c.r) / full, double(c.g) / full, double(c.b) / full}; };
        for (const int k : {0, 16384, 32768, 49152, 65535}) {
            Settings s{.paint = a, .pickup = k, .refill = 0, .deposit = full, .mode = MixMode::linear};
            CHECK(tap(point(20, full, b), s).brush.ink == color::mix_swatches(a, b, k));
            s.mode = MixMode::pigment;
            const auto expected = mix(rgb(a), rgb(b), double(k) / full, MixMode::pigment);
            const auto actual = tap(point(20, full, b), s).brush.ink;
            CHECK(actual.r == std::lround(expected.r * full) && actual.g == std::lround(expected.g * full)
                  && actual.b == std::lround(expected.b * full) && actual.a == full);
        }
    }
    const SampledDab input[]{point(4, full, blue)};
    CHECK(single(input, {.paint = red, .deposit = 0}).empty());
    CHECK(single(input, {.paint = red, .tip = {2, 3, 0, 0}}).empty());
    CHECK(single(input, {.paint = {}, .pickup = 0}).empty());
}

void carry_and_refill() {
    Settings s{.paint = red, .pickup = 32768, .refill = 0, .deposit = full, .mode = MixMode::linear};
    const SampledDab cross[]{point(4, full, blue), point(5, full, white), point(6), point(14)};
    const auto hold = single(cross, s);
    CHECK(hold.size() == 4);
    CHECK(hold[1].brush.ink.b > hold[1].brush.ink.g);
    CHECK(hold[1].brush.ink == hold[2].brush.ink && hold[2].brush.ink == hold[3].brush.ink);
    s.refill = 8192;
    const auto short_tail = single(cross, s);
    CHECK(short_tail.size() == 4);
    CHECK(short_tail[1].brush.ink.r > hold[1].brush.ink.r);
    CHECK(short_tail[2].brush.ink.b > short_tail[3].brush.ink.b);
    CHECK(short_tail[3].brush.ink.b < hold[3].brush.ink.b / 2);
    s.refill = full;
    const auto clean_tail = single(cross, s);
    CHECK(clean_tail.size() == 4 && clean_tail.back().brush.ink == red);
    s.pickup = 0;
    const auto detail = single(cross, s);
    CHECK(detail.size() == 4);
    for (const auto& d : detail) CHECK(d.brush.ink == red);
    s.pickup = full;
    s.refill = 0;
    auto clean = point(5);
    clean.reload = true;
    const SampledDab reload[]{point(5, full, blue), clean};
    const auto out = single(reload, s);
    CHECK(out.size() == 2 && out[0].brush.ink == blue && out[1].brush.ink == red);
}

void transparent_edges() {
    Settings s{.paint = red, .tip = {1, 1, full, full}, .pickup = full, .refill = 0,
               .deposit = full, .mode = MixMode::linear};
    for (const auto mode : {MixMode::linear, MixMode::pigment}) {
        s.mode = mode;
        s.paint = red;
        // At 100% pickup the covered part becomes blue. Even a trace of
        // blue with a zero red channel must not darken the uncovered red.
        Mixer mixer(width, height);
        for (int i = 0; i <= full; ++i) {
            const auto a = static_cast<std::uint16_t>(i);
            const auto input = point(3, full, {0, 0, a, a});
            auto next = key;
            next.id = static_cast<std::uint64_t>(i + 1);
            Deposit result;
            const auto reply = mixer.apply(target, {next, {&input, 1}, Phase::Single, 0, s}, {&result, 1});
            CHECK(reply.status == PaintStatus::Ok && reply.written == 1);
            CHECK(result.brush.ink == color::mix_swatches(red, blue, a));
        }
        const auto trace = tap(point(3, full, {0, 0, 1, 1}), {.paint = red, .deposit = full, .mode = mode});
        CHECK(trace.brush.ink.r >= full - 1);
        s.paint = {12000, 4100, 305, 15555};
        CHECK(tap(point(3), s).brush.ink == s.paint);
        s.paint = {}; // An unloaded brush can transport existing paint.
        constexpr Rgba16 edge{128, 704, 2048, 2048};
        const SampledDab band[]{point(1), point(2, full, edge), point(3)};
        const auto trail = single(band, s);
        CHECK(trail.size() == 2 && trail[0].index == 1 && trail[0].brush.ink == edge);
        CHECK(trail[1].brush.ink == edge);
        Preview preview;
        preview.draw({trail.data(), 1});
        CHECK(preview.layer.pixel(2, 40) == edge);
        CHECK(preview.layer.pixel(2, 41) == color::mix_swatches({}, edge, 5, 8));
        CHECK(preview.layer.pixel(3, 41) == color::mix_swatches({}, edge, 1, 8));
        CHECK(!preview.layer.pixel(4, 40).a);
    }
}

void boundary_radius() {
    color::Surface layer(32, 17);
    for (int y = 0; y < layer.height(); ++y)
        for (int x = 0; x < layer.width(); ++x)
            layer.set_pixel(x, y, x < 16 ? red : blue);
    const brush::Dynamics variable({1, 5}), fixed({1, 1});
    const Settings s{.paint = white, .tip = {1, 1, full, full}, .pickup = full,
                     .deposit = full, .mode = MixMode::linear};
    // Vary just the pickup footprint. Deposit pressure, radius and pigment
    // ratio stay fixed. Compare symmetric pixel pairs across the boundary.
    const auto contrast = [&](const brush::Dynamics& sampling, std::uint16_t p) {
        int sum = 0;
        const auto ink = [&](int x) {
            const auto backdrop = sample_backdrop(layer, sampling, {x, 8, p, true});
            return tap(point(x, full, backdrop, 8), s).brush.ink;
        };
        CHECK(ink(6) == red && ink(25) == blue);
        for (int i = 0; i < 5; ++i) {
            const auto a = ink(15 - i), b = ink(16 + i);
            CHECK(a.r == b.b && a.b == b.r && a.a == full && b.a == full);
            sum += std::abs(a.r - b.r);
        }
        return sum;
    };
    const int low = contrast(variable, 1), mid = contrast(variable, 32768), high = contrast(variable, full);
    CHECK(low > mid && mid > high);
    for (const auto p : std::array<std::uint16_t, 3>{1, 32768, full}) CHECK(contrast(fixed, p) == low);
    CHECK(contrast(variable, full) == high);
    CHECK(sample_backdrop(layer, fixed, {0, 0, full, true}) == Rgba16{49151, 0, 0, 49151});
    CHECK(sample_backdrop(layer, fixed, {0, 0, 0, true}) == Rgba16{});
    CHECK(sample_backdrop(layer, fixed, {0, 0, full, false}) == Rgba16{});
    CHECK(sample_backdrop(layer, fixed, {std::numeric_limits<int>::min(), 0, full, true}) == Rgba16{});
    std::cout << "boundary red contrast (5 pairs): " << low << ", " << mid << ", " << high << '\n';
}

void reset_and_cancel() {
    Mixer mixer(width, height);
    const Settings s{.paint = red, .pickup = full, .refill = 0, .deposit = full};
    const SampledDab start[]{point(64, full, blue), point(65)};
    const State initial{};
    CHECK(mixer.state() == initial);
    const auto picked = run(mixer, {key, start, Phase::Begin, 0, s});
    CHECK(picked.size() == 2 && picked.back().brush.ink == blue);
    CHECK(mixer.state() == State{key, 2, true, blue});

    auto hover = point(8, full, white);
    hover.dab.sample.contact = false;
    auto missing = point(9, 0, white);
    missing.dab.pressure = Pressure::Missing;
    const SampledDab breaks[]{hover, point(8, 0, white), missing, point(-1), point(width),
                              point(1, full, white, height), point(std::numeric_limits<int>::max()),
                              point(1, full, white, std::numeric_limits<int>::min())};
    for (const auto& gap : breaks) {
        const auto i = mixer.state().received;
        CHECK(run(mixer, {key, {&gap, 1}, Phase::Append, i}).empty());
        CHECK(mixer.state() == State{key, i + 1, true, red});
        const SampledDab next[]{point(14), point(15, full, blue)};
        const auto out = run(mixer, {key, next, Phase::Append, i + 1});
        CHECK(out.size() == 2 && out[0].brush.ink == red && out[1].brush.ink == blue);
    }

    color::Surface original(width, height);
    original.set_pixel(64, 40, gold);
    {
        Preview temporary;
        temporary.draw(picked);
        CHECK(temporary.layer.pixel(64, 40) == blue && !temporary.damage.empty());
        const auto i = mixer.state().received;
        CHECK(run(mixer, {key, {}, Phase::Cancel, i}).empty());
        CHECK(mixer.state() == State{key, i, false, {}});
    }
    CHECK(original.pixel(64, 40) == gold && original.tile_count() == 1);
    auto next = key;
    ++next.id;
    const SampledDab fresh[]{point(65)};
    auto after_cancel = run(mixer, {next, fresh, Phase::Begin, 0, s});
    CHECK(after_cancel.size() == 1 && after_cancel[0].brush.ink == red);
    CHECK(run(mixer, {next, {}, Phase::Append, 1}).empty());
    CHECK(run(mixer, {next, start, Phase::Finish, 1}).size() == 2);
    CHECK(mixer.state() == State{next, 3, false, {}});
    ++next.id;
    const auto after_finish = run(mixer, {next, fresh, Phase::Single, 0, s});
    check_equal(after_cancel, after_finish);
    CHECK(!mixer.state().active && mixer.state().carried == Rgba16{});
}

void stationary_pressure() {
    const Settings s{.paint = gold, .tip = {2, 7}, .pickup = 9732, .deposit = 44109};
    const auto strong = point(65, 51539, teal);
    const SampledDab ramp[]{point(65, 1, teal), point(65, 10000, teal), point(65, 10000, teal),
                            point(65, 5000, teal), strong, point(65, 17000, teal), strong};
    Mixer a(width, height), b(width, height);
    const auto raised = run(a, {key, ramp, Phase::Begin, 0, s});
    const auto direct = run(b, {key, {&strong, 1}, Phase::Begin, 0, s});
    CHECK(raised.size() == 3 && raised[2].index == 4 && direct.size() == 1);
    CHECK(a.state().carried == b.state().carried && raised.back().brush.radius == direct[0].brush.radius);
    Preview preview;
    preview.draw(raised);
    CHECK(preview.layer.pixel(65, 40).a == direct[0].brush.ink.a);
    const std::vector<SampledDab> stationary(6000, strong);
    CHECK(run(a, {key, stationary, Phase::Append, std::size(ramp)}).empty());
    CHECK(a.state().carried == b.state().carried);
    const SampledDab move[]{point(66, 34121)};
    const auto left = run(a, {key, move, Phase::Finish, a.state().received});
    const auto right = run(b, {key, move, Phase::Finish, b.state().received});
    CHECK(left.size() == 1 && right.size() == 1 && left[0].brush == right[0].brush);
}

void packet_replay() {
    const Settings s{.paint = gold, .tip = {1, 7, 0, 49222}};
    auto fixed = point(92, 59000, teal, 47);
    fixed.dab.pressure = Pressure::Fixed;
    auto missing = point(65, 0);
    missing.dab.pressure = Pressure::Missing;
    const SampledDab inputs[]{point(61, 2200, gold, 38), point(62, 4500, gold, 39), point(63, 12345, teal),
                              point(63, 12345, teal), point(64, 41000, {5000, 0, 5000, 6000}, 41),
                              fixed, missing, point(71, full, teal), point(72, 5211), point(72, 51000)};
    const auto all = std::span{inputs};
    const auto reference = single(inputs, s);
    for (auto origin : {Origin::Assistant, Origin::Automation}) {
        auto owner = key;
        owner.origin = origin;
        owner.pointer = 0;
        for (unsigned mask = 0; mask < (1u << (all.size() - 1)); ++mask) {
            Mixer divided(width, height);
            std::size_t first = 0;
            std::vector<Deposit> replay;
            CHECK(run(divided, {owner, {}, Phase::Begin, 0, s}).empty());
            for (std::size_t end = 1; end <= all.size(); ++end) {
                const bool last = end == all.size();
                if (!last && !(mask & (1u << (end - 1)))) continue;
                auto part = run(divided, {owner, all.subspan(first, end - first),
                                          last ? Phase::Finish : Phase::Append, first});
                replay.insert(replay.end(), part.begin(), part.end());
                first = end;
            }
            CHECK(divided.state() == State{owner, all.size(), false, {}});
            check_equal(replay, reference);
        }
    }
}

void fine_edges() {
    const Settings s{.paint = gold, .tip = {1, 1}, .deposit = 33811};
    std::vector<SampledDab> regular, dense;
    for (int x = 54; x <= 74; ++x) {
        const auto d = point(x, 31113, x < 64 ? teal : Rgba16{});
        regular.push_back(d);
        const std::size_t count = x < 58 || x > 70 || (x >= 63 && x <= 65) ? 11 : 1;
        dense.insert(dense.end(), count, d);
    }
    const auto a = single(regular, s), b = single(dense, s);
    CHECK(a.size() == regular.size() && b.size() == a.size());
    Preview left, right;
    left.draw(a);
    right.draw(b, Origin::Assistant);
    CHECK(left.damage.left == 53 && left.damage.right == 76);
    for (int x = 52; x <= 76; ++x) {
        for (int y = 38; y <= 42; ++y)
            CHECK(left.layer.pixel(x, y) == right.layer.pixel(x, y));
        const auto edge = left.layer.pixel(x, 39);
        CHECK(edge == left.layer.pixel(x, 41));
        if (x >= 54 && x <= 74) CHECK(edge.a > 0 && edge.a < left.layer.pixel(x, 40).a);
    }

    // A real extra centre near the end of a narrow mark. Compare just the
    // pixels fully covered by the final interval in both arrangements.
    auto narrow = s;
    narrow.tip = {2, 2};
    const SampledDab uniform[]{point(60, 40000, teal), point(62, 40000, teal), point(64, 40000, white)};
    const SampledDab closer[]{uniform[0], uniform[1], point(63, 40000, white), uniform[2]};
    Preview sparse_end, dense_end;
    sparse_end.draw(single(uniform, narrow));
    dense_end.draw(single(closer, narrow));
    int worst = 0;
    for (int x = 63; x <= 64; ++x)
        for (int y = 39; y <= 41; ++y)
            worst = std::max(worst, max_difference(sparse_end.layer.pixel(x, y), dense_end.layer.pixel(x, y)));
    std::cout << "fine end 2 px vs 1 px, maximum RGBA difference: " << worst << '\n';
    CHECK(worst <= 2);
}

void sample_rate() {
    // Same path length and aligned colour changes, at different densities.
    // Compare the carried colour and the painted centre alpha where every
    // supplied tip fully covers the same pixel. There is no resampling here.
    int worst_alpha = 0;
    for (const auto mode : {MixMode::linear, MixMode::pigment}) {
        const Settings s{.paint = gold, .tip = {30, 30}, .pickup = 11111, .refill = 3333,
                         .deposit = 5600, .mode = mode};
        Rgba16 expected{};
        int expected_alpha = 0;
        for (int spacing : {1, 2, 3, 4, 6, 8, 12}) {
            std::vector<SampledDab> path;
            for (int x = 40; x <= 88; x += spacing) {
                const auto backdrop = x <= 64 ? teal : Rgba16{12000, 8000, 27000, 32768};
                path.push_back(point(x, 17171, backdrop));
            }
            Mixer mixer(width, height);
            const auto out = run(mixer, {key, path, Phase::Begin, 0, s});
            CHECK(out.size() == path.size());
            Preview preview;
            preview.draw(out);
            const int alpha = preview.layer.pixel(64, 40).a;
            if (spacing == 1) {
                expected = mixer.state().carried;
                expected_alpha = alpha;
                CHECK(alpha > 30000 && alpha < 50000 && expected != s.paint);
            }
            check_close(mixer.state().carried, expected, 1);
            worst_alpha = std::max(worst_alpha, std::abs(alpha - expected_alpha));
            CHECK(std::abs(alpha - expected_alpha) <= 4);
        }
        // Equal Euclidean lengths in different directions. Both paths end
        // with the same pressure and a single tap followed by 25 px travel.
        Mixer straight(width, height), diagonal(width, height);
        const SampledDab axis[]{point(40, 23000, teal), point(15, 23000, teal)};
        std::vector<SampledDab> steps;
        for (int i = 0; i <= 5; ++i) steps.push_back(point(40 + 3 * i, 23000, teal, 40 - 4 * i));
        CHECK(run(straight, {key, axis, Phase::Begin, 0, s}).size() == 2);
        CHECK(run(diagonal, {key, steps, Phase::Begin, 0, s}).size() == 6);
        check_close(straight.state().carried, diagonal.state().carried, 1);
    }
    std::cout << "spacing 1..12 px, maximum centre alpha difference: " << worst_alpha << '\n';
}

void partial_load_spacing() {
    int worst = 0;
    for (auto mode : {MixMode::linear, MixMode::pigment}) {
        const Settings s{.paint = {4250, 1460, 230, 7500}, .tip = {14, 14}, .pickup = 22400,
                         .refill = 7150, .deposit = 17300, .mode = mode};
        Rgba16 reference{}, carried{};
        for (int spacing : {1, 2, 3, 4, 6, 12}) {
            std::vector<SampledDab> path;
            for (int x = 40; x <= 64; x += spacing)
                path.push_back(point(x, 27000, x > 40 && x <= 52 ? teal : Rgba16{}));
            Mixer mixer(width, height);
            Preview preview;
            const auto out = run(mixer, {key, path, Phase::Begin, 0, s});
            CHECK(out.size() == path.size());
            preview.draw(out);
            const auto current = preview.layer.pixel(52, 40);
            if (spacing == 1) {
                reference = current;
                carried = mixer.state().carried;
                CHECK(reference.a > s.paint.a && reference.a < full);
            }
            check_close(carried, mixer.state().carried, 1);
            worst = std::max(worst, max_difference(current, reference));
        }
    }
    std::cout << "partial load 1..12 px, maximum RGBA difference: " << worst << '\n';
    CHECK(worst <= 4);
}

void reject_and_retry() {
    using enum PaintStatus;
    CHECK(rejects([] { Mixer invalid(0, height); }));
    CHECK(rejects([] { Mixer invalid(width, color::Surface::max_side + 1); }));
    Mixer mixer(width, height);
    const SampledDab valid[]{point(35, full, teal), point(37, 18000)};
    const Settings s{.paint = gold};
    Command start{key, valid, Phase::Begin, 0, s};
    const auto reject = [&](Command command, PaintStatus expected, std::size_t capacity = 2) {
        const auto before = mixer.state();
        const Deposit untouched{993, {white, 4}, {{1, 2, 3, false}}};
        std::array output{untouched, untouched};
        const auto result = mixer.apply(target, command, std::span(output).first(capacity));
        CHECK(result.status == expected && result.written == 0);
        CHECK(mixer.state() == before && same(output[0], untouched) && same(output[1], untouched));
    };
    reject(start, Limit, 1);
    reject({key, valid, Phase::Append}, OutOfOrder);
    reject({key, valid, Phase::Begin, 1}, OutOfOrder);
    reject({key, valid, static_cast<Phase>(99)}, Unsupported);
    auto wrong = key;
    wrong.id = 0;
    reject({wrong, valid}, Invalid);
    wrong = key;
    wrong.origin = static_cast<Origin>(66);
    reject({wrong, valid}, Unsupported);
    for (auto bad : {Target{0, 1, 1}, Target{31, 4, LayerModel::paper_id}}) {
        wrong = key;
        wrong.target = bad;
        reject({wrong, valid}, Invalid);
    }
    for (auto bad : {Settings{.paint = {0, 0, 1, 0}}, Settings{.tip = {3, 1}},
                     Settings{.tip = {1, 2, 1, 65536}}, Settings{.pickup = -1},
                     Settings{.refill = 65536}, Settings{.deposit = -1}})
        reject({key, valid, Phase::Single, 0, bad}, Invalid);
    reject({key, valid, Phase::Single, 0, Settings{.mode = static_cast<MixMode>(99)}}, Unsupported);

    const auto first = run(mixer, start);
    CHECK(first.size() == 2);
    reject(start, Busy);
    reject({key, valid, Phase::Append, 1}, OutOfOrder);
    reject({key, valid, Phase::Append, 2, s}, Invalid);
    reject({key, valid, Phase::Cancel, 2}, Invalid);
    reject({key, {}, Phase::Cancel, 3}, OutOfOrder);
    for (const auto old : {Target{30, 4, 7}, Target{31, 3, 7}, Target{31, 4, 8}}) {
        wrong = key;
        wrong.target = old;
        reject({wrong, {}, Phase::Cancel, 2}, Stale);
    }
    wrong = key;
    ++wrong.pointer;
    reject({wrong, {}, Phase::Cancel, 2}, Busy);
    wrong = key;
    wrong.origin = Origin::Assistant;
    reject({wrong, valid, Phase::Finish, 2}, Busy);
    wrong = key;
    ++wrong.id;
    reject({wrong, valid, Phase::Append, 2}, Busy);

    SampledDab partly_bad[]{point(41, 15000, gold), point(42, full)};
    const Command finish{key, partly_bad, Phase::Finish, 2};
    partly_bad[1].backdrop = {0, 3, 0, 2};
    reject(finish, Invalid);
    partly_bad[1].backdrop = {};
    partly_bad[1].dab.pressure = Pressure::Missing;
    reject(finish, Invalid);
    partly_bad[1].dab.pressure = Pressure::Raw;
    reject(finish, Unsupported);
    partly_bad[1].dab.pressure = static_cast<Pressure>(1234);
    reject(finish, Unsupported);
    partly_bad[1].dab.pressure = Pressure::Calibrated;
    reject(finish, Limit, 1);
    const auto retried = run(mixer, finish);
    const SampledDab baseline[]{valid[0], valid[1], partly_bad[0], partly_bad[1]};
    const auto reference = single(baseline, s);
    check_equal(retried, std::span(reference).subspan(2));
    reject(start, OutOfOrder);

    ++start.key.id;
    CHECK(run(mixer, start).size() == 2);
    auto changed = target;
    ++changed.revision;
    CHECK(mixer.apply(changed, {start.key, {}, Phase::Finish, 2}, {}).status == Stale);
    CHECK(mixer.state() == State{start.key, 2, false, {}});
    reject(start, OutOfOrder);
}

void packet_limits() {
    Mixer mixer(width, height);
    std::vector<SampledDab> in(color::DabPainter::max_dabs + 1, point(30));
    std::vector<Deposit> output(in.size());
    const auto large = Settings{.tip = {Canvas::max_radius, Canvas::max_radius}};
    const auto small = Settings{.tip = {1, 1}};
    const auto send = [&](std::size_t n, Settings settings) {
        return mixer.apply(target, {key, std::span(in).first(n), Phase::Single, 0, settings}, output);
    };
    CHECK(send(in.size(), small).status == PaintStatus::Limit);
    CHECK(send(16, large).status == PaintStatus::Limit);
    CHECK(mixer.state() == State{});
    const auto accepted = send(in.size() - 1, small);
    CHECK(accepted.status == PaintStatus::Ok && accepted.written == 1);
    CHECK(mixer.state().received == color::DabPainter::max_dabs);
    const auto biggest = single(std::span(in).first(15), large);
    CHECK(biggest.size() == 1 && biggest[0].brush.radius == Canvas::max_radius);
}

void extent_and_pressure() {
    // Exercise every nonzero calibrated pressure at fresh contact, including
    // the smallest visible tap. No random seed or platform input is involved.
    const Settings s{.paint = gold, .pickup = full, .deposit = full, .mode = MixMode::linear};
    const brush::Dynamics dynamics(s.tip);
    Mixer mixer(color::Surface::max_side, color::Surface::max_side);
    auto owner = key;
    for (int i = 1; i <= full; ++i) {
        const auto p = static_cast<std::uint16_t>(i);
        const auto input = point(32767, p, teal, 32767);
        Deposit out;
        const auto reply = mixer.apply(target, {owner, {&input, 1}, Phase::Single, 0, s}, {&out, 1});
        CHECK(reply.status == PaintStatus::Ok && reply.written == 1);
        CHECK(out.brush.radius == dynamics.map(input.dab.sample).radius);
        CHECK(out.brush.ink.a == p);
        const auto swatch = color::mix_swatches(gold, teal, p);
        check_close(out.brush.ink, color::mix_swatches({}, swatch, p), 1);
        ++owner.id;
    }
    // Large jumps are still just two outputs, regardless of the area between.
    const SampledDab far[]{point(32767, 1, gold, 0), point(0, full, teal, 32767)};
    const auto out = run(mixer, {owner, far, Phase::Single, 0, s});
    CHECK(out.size() == 2 && out[1].brush.ink == teal);
    CHECK(out[0].dab.sample.x == 32767 && out[1].dab.sample.y == 32767);
}

void layer_and_preview_failure() {
    LayerModel layers(width, height);
    const auto active = layers.create_layer();
    layers.move_layer(active, 1);
    CHECK(layers.selected_id() == active && layers.layer_at(1).id == active && active != 1);
    Target live{57, 8, active};
    const color::StrokeKey owner{live, Origin::Assistant, 0, 1};
    color::Surface layer(width, height);
    layer.set_pixel(12, 8, blue);
    layer.set_pixel(80, 8, gold);
    const brush::Dynamics sampling({1, 1});
    const auto read = [&](int x) {
        auto input = point(x, full, {}, 8);
        input.backdrop = sample_backdrop(layer, sampling, input.dab.sample);
        return input;
    };
    const SampledDab in[]{read(12), read(80)};
    const Settings s{.paint = red, .tip = {1, 1}, .mode = MixMode::linear};
    Mixer mixer(width, height);
    Deposit out[2];
    const auto result = mixer.apply(live, {owner, in, Phase::Begin, 0, s}, out);
    CHECK(result.status == PaintStatus::Ok && result.written == 2);
    {
        // A painter limit on a later Single cannot roll back an earlier one.
        // The host abandons this scratch layer and cancels the entire mix.
        color::Surface scratch(width, height, 1);
        auto scratch_target = live;
        color::DabPainter pen(scratch, scratch_target);
        const auto paint = [&](const Deposit& d) {
            return pen.paint({{scratch_target, owner.origin, 0, d.index + 1}, d.brush, {&d.dab, 1}});
        };
        CHECK(paint(out[0]).committed);
        CHECK(paint(out[1]).status == PaintStatus::Limit);
        CHECK(scratch.pixel(12, 8) == out[0].brush.ink && scratch.pixel(80, 8) == Rgba16{});
        CHECK(mixer.apply(live, {owner, {}, Phase::Cancel, 2}, {}).status == PaintStatus::Ok);
    }
    CHECK(!mixer.state().active && live == owner.target);
    CHECK(layer.pixel(12, 8) == blue && layer.pixel(80, 8) == gold && layer.tile_count() == 2);
}

void catalogue_replay() {
    const auto entries = operations();
    const auto json = catalogue();
    CHECK(entries.size() == 3 && json.starts_with('{'));
    for (auto& entry : entries) {
        CHECK(entry.version == 1 && json.find(entry.id) != std::string_view::npos);
        CHECK(std::count_if(entries.begin(), entries.end(), [&](const auto& other) {
            return other.id == entry.id;
        }) == 1);
    }
    const auto find = [&](std::string_view id) {
        auto it = std::find_if(entries.begin(), entries.end(), [&](const auto& op) { return op.id == id; });
        CHECK(it != entries.end());
        return it->invoke;
    };
    const auto sample = std::get<decltype(&sample_backdrop)>(find("wetbrush.sample"));
    const auto apply = std::get<decltype(&Mixer::apply)>(find("wetbrush.dabs"));
    const auto state = std::get<decltype(&Mixer::state)>(find("wetbrush.state"));
    color::Surface layer(16, 8);
    layer.set_pixel(3, 3, blue);
    Mixer mixer(layer.width(), layer.height());
    const color::StrokeKey owner{target, Origin::Assistant, 0, 1};
    const Settings s{.paint = red, .tip = {1, 1}, .pickup = full, .refill = 0,
                     .deposit = full, .mode = MixMode::linear};
    const auto picked = sample(layer, brush::Dynamics(s.tip), {3, 3, full, true});
    CHECK(picked == Rgba16{0, 0, 32768, 32768});
    const SampledDab inputs[]{point(3, full, picked, 3)};
    const Command begin{owner, inputs, Phase::Begin, 0, s};
    Deposit output[1];
    const auto result = std::invoke(apply, mixer, target, begin, std::span(output));
    CHECK(result.status == PaintStatus::Ok && result.written == 1);
    constexpr Rgba16 mixed{32767, 0, 32768, full};
    CHECK(same(output[0], {0, {mixed, 1}, {{3, 3, full, true}, Pressure::Fixed}}));
    const auto loaded = std::invoke(state, mixer);
    CHECK(loaded == State{owner, 1, true, mixed});
    Command cancel{owner, {}, Phase::Cancel};
    CHECK(std::invoke(apply, mixer, target, cancel, std::span<Deposit>{}).status == PaintStatus::OutOfOrder);
    CHECK(std::invoke(state, mixer) == loaded);
    cancel.first = 1;
    CHECK(std::invoke(apply, mixer, target, cancel, std::span<Deposit>{}).status == PaintStatus::Ok);
    CHECK(!std::invoke(state, mixer).active && layer.pixel(3, 3) == blue);
}
} // namespace

int main() {
    try {
        contact_transfer();
        palette_endpoints();
        carry_and_refill();
        transparent_edges();
        boundary_radius();
        reset_and_cancel();
        stationary_pressure();
        packet_replay();
        sample_rate();
        partial_load_spacing();
        fine_edges();
        reject_and_retry();
        packet_limits();
        extent_and_pressure();
        layer_and_preview_failure();
        catalogue_replay();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
