// SPDX-License-Identifier: Apache-2.0
#include "product/panels/brush/module.hpp"
#include "test_support.hpp"
#include <algorithm>
#include <climits>

namespace slopigment::studio::dockui::brush_panel::tests {
namespace {
constexpr int w = StrokeSample::width, h = StrokeSample::height;
constexpr int left = w / 2 - 80, middle = w / 2, right = w / 2 + 80;

color::Rgba16 pixel(const StrokeSample& sample, int x, int y = h / 2) {
    return sample.ink.at(std::size_t(y * w + x));
}
int thickness(const StrokeSample& s, int x) {
    int count = 0;
    for (int y = 0; y < h; ++y) count += pixel(s, x, y).a != 0;
    return count;
}
bool clear(const StrokeSample& s) {
    return std::all_of(s.ink.begin(), s.ink.end(), [](auto p) { return p == color::Rgba16{}; });
}

void pressure_shape() {
    Tools t;
    for (int r : {1, 2, 4, 6, 10, 18}) {
        t.radius_px = r;
        const auto s = sample(t).value();
        const auto flat = sample(t, {Action::Constant}).value();
        CHECK(s.ink.size() == w * h && s.rgb.size() == s.ink.size());
        CHECK(thickness(s, middle) == 2 * r + 1);
        CHECK(thickness(flat, middle) == 2 * r + 1);
        CHECK(thickness(flat, left) >= thickness(flat, middle));
        CHECK(thickness(flat, right) >= thickness(flat, middle));
        CHECK(thickness(s, left) == thickness(s, right));
        if (r > 1) CHECK(thickness(s, left) < thickness(s, middle));
        CHECK(s.readings[0].pressure == 4096 && s.readings[1].pressure == 65535);
        CHECK(s.readings[2].pressure == s.readings[0].pressure);
        CHECK(s.readings[1].tip.radius == r);
        CHECK(pixel(s, left).a > 0 && pixel(s, left).a < pixel(flat, left).a);
        CHECK(pixel(s, middle).a == 65535);
        for (int x = left; x <= right; ++x) {
            CHECK(thickness(s, x) > 0);
            CHECK(thickness(s, x) == thickness(s, w - 1 - x));
        }
    }
}

void fixed_width_coverage() {
    Tools t;
    t.radius_px = 6;
    unsigned previous = 0;
    for (int pressure : {4096, 32768, 65535}) {
        const auto s = sample(t, {Action::Opacity, pressure}).value();
        const auto rerun = sample(t, {Action::Opacity, pressure}).value();
        CHECK(s.ink == rerun.ink && s.rgb == rerun.rgb);
        CHECK(thickness(s, middle) == 13);
        for (auto reading : s.readings) {
            CHECK(reading.tip.radius == 6 && reading.tip.opacity == reading.pressure);
        }
        // Identical footprint and blank ground. Test accumulated coverage,
        // without inferring any paper texture from the uncovered portion.
        unsigned coverage = 0;
        for (int x = middle - 10; x <= middle + 10; ++x)
            for (int y = 0; y < h; ++y) coverage += pixel(s, x, y).a;
        CHECK(coverage > previous);
        previous = coverage;
    }
}

void input_and_response() {
    Tools t;
    const brush::Dynamics reference({1, t.radius_px});
    for (bool wet : {false, true}) {
        t.wet = wet;
        for (auto profile : {Action::Vary, Action::Constant, Action::Opacity})
            CHECK(clear(sample(t, {profile, 0}).value()));
        for (int pressure : {1, 8192, 32768, 65535}) {
            const auto s = sample(t, {Action::Vary, pressure}).value();
            const auto fixed = sample(t, {Action::Opacity, pressure}).value();
            CHECK(!clear(s) && s.readings[1].pressure == pressure);
            for (std::size_t i = 0; i < 3; ++i) {
                const auto r = s.readings[i];
                const auto dab = reference.map({0, 0, r.pressure, true});
                CHECK(r.tip.radius == dab.radius && r.tip.opacity == dab.opacity);
                CHECK(fixed.readings[i].pressure == r.pressure);
                CHECK(fixed.readings[i].tip.radius == t.radius_px);
            }
        }
    }
}

void wet_transfer() {
    Tools t;
    t.foreground = {65535, 0, 0, 65535};
    t.wet = true;
    const Preview flat{Action::Constant};
    const auto fresh = sample(t, flat).value();
    CHECK(pixel(fresh, left) == t.foreground && pixel(fresh, middle) == t.foreground);
    t.pickup = 65535;
    const auto mixed = sample(t, flat).value();
    CHECK(pixel(mixed, left) == t.foreground);
    CHECK(pixel(mixed, middle).g > 0 && pixel(mixed, middle).b > 0);
    CHECK(pixel(mixed, middle).r < pixel(fresh, middle).r);
    CHECK(pixel(mixed, right).r > pixel(mixed, middle).r);
    t.deposit = 8192;
    const auto thin = sample(t, flat).value();
    CHECK(pixel(thin, left).a < pixel(mixed, left).a);
    CHECK(pixel(thin, left).a > 0);
    t.deposit = 0;
    CHECK(clear(sample(t, flat).value()));
    t.wet = false;
    CHECK(clear(sample(t, flat).value()));
    t.deposit = 65535;
    const auto dry = sample(t, flat).value();
    CHECK(pixel(dry, middle) == t.foreground);
    t.pickup = 0;
    CHECK(sample(t, flat)->rgb == dry.rgb);
    t.foreground = {};
    t.wet = true;
    CHECK(clear(sample(t, flat).value()));
    t.pickup = 65535;
    const auto carried = sample(t, flat).value();
    CHECK(!pixel(carried, left).a && pixel(carried, middle + 6).a);
}
} // namespace

void studio_samples() {
    Tools t;
    const Preview live{Action::Vary,65535,true};
    // The Studio sample is a separate miniature document, not the legacy
    // stand-alone replay. Test actual alpha and variation, not just flags.
    std::vector<std::vector<color::Rgba16>> seen;
    for (const auto& pen : stock) {
        t.apply(pen);
        const auto s = sample(t,live).value();
        CHECK(!clear(s) && s.ink.size() == w*h && s.rgb.size() == w*h);
        CHECK(s.ink == sample(t,live)->ink);
        CHECK(std::ranges::find(seen,s.ink) == seen.end());
        seen.push_back(s.ink);
        if (pen.shape == TipShape::Ink) {
            CHECK(thickness(s,left) < thickness(s,middle));
            CHECK(pixel(s,left).a < pixel(s,middle).a);
            CHECK(pixel(s,middle).a == 65535);
        }
    }
    t.apply(stock[3]);
    t.grain = 0;
    CHECK(sample(t,live)->ink != seen[3]);
    t.apply(stock[1]);
    CHECK(sample(t,{Action::Opacity,65535,true})->ink != seen[1]);
    CHECK(sample(t,{Action::Constant,65535,true})->ink != seen[1]);
    CHECK(sample(t,{Action::Vary,65535,true,55})->ink != seen[1]);
    CHECK(clear(sample(t,{Action::Vary,0,true}).value()));
    t.wet = true;
    t.pickup = 65535;
    CHECK(sample(t,live)->ink != seen[1]);
    t.grain = 101;
    CHECK(!sample(t,live));
}

void deposition_sample() {
    Tools t;
    t.apply(stock[0]);
    const Preview cross{Action::Crossing,65535,true};
    const auto uniform = sample(t,cross).value();
    t.deposition = Deposition::Buildup;
    const auto layered = sample(t,cross).value();
    const auto peak = [&](const StrokeSample& s,int x) {
        std::uint16_t a{};
        for (int y=0; y<h; ++y) a=std::max(a,pixel(s,x,y).a);
        return a;
    };
    CHECK(peak(uniform,60) == pixel(uniform,middle).a);
    CHECK(pixel(layered,middle).a > peak(layered,60) && peak(layered,60) > 0);
    CHECK(sample(t,cross)->rgb == layered.rgb);
    CHECK(!sample(t,{Action::Crossing,65535}));
    CHECK(clear(sample(t,{Action::Crossing,0,true}).value()));
    t.wet = true;
    CHECK(!sample(t,cross));
}

void sample_tests() {
    studio_samples();
    deposition_sample();
    pressure_shape();
    fixed_width_coverage();
    input_and_response();
    wet_transfer();
    CHECK(!sample({}, {Action::Wet}));
    CHECK(!sample({}, {Action::Vary, -1}) && !sample({}, {Action::Vary, 65536}));
    CHECK(!sample(Tools{.foreground = {1, 2, 3, 0}}));
    CHECK(!sample(Tools{.radius_px = 0}) && !sample(Tools{.radius_px = INT_MAX}));
    CHECK(!sample(Tools{.pickup = -1}) && !sample(Tools{.deposit = 65536}));
}
} // namespace slopigment::studio::dockui::brush_panel::tests
