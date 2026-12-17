// SPDX-License-Identifier: Apache-2.0
#include "pigment.hpp"
#include "test_support.hpp"
#include <algorithm>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <limits>

using namespace slopigment;

namespace {
struct Pair {
    const char* name;
    Rgba first, second;
};

// Synthetic linear RGB values chosen here for contrast, not measurements.
constexpr Pair swatches[]{
    {"yellow_blue", {0.93, 0.81, 0.05}, {0.04, 0.28, 0.88}},
    {"red_white", {0.87, 0.05, 0.08}, {1, 1, 1}},
    {"complements", {0.9, 0.4, 0.1}, {0.1, 0.6, 0.9}},
    {"black_white", {0, 0, 0}, {1, 1, 1}},
    {"identical", {0.27, 0.52, 0.15, 0.7}, {0.27, 0.52, 0.15, 0.7}},
    {"partial", {1, 0, 0, 0.25}, {0, 0, 1, 0.75}},
    {"transparent", {0, 1, 0, 0}, {0.8, 0.4, 0.2, 0.5}}
};

bool close(double a, double b) {
    return std::abs(a - b) < 1e-12;
}

bool close(Rgba a, Rgba b) {
    return close(a.r, b.r) && close(a.g, b.g) && close(a.b, b.b) && close(a.a, b.a);
}

void check_range(Rgba c) {
    for (double v : {c.r, c.g, c.b, c.a})
        CHECK(std::isfinite(v) && v >= 0 && v <= 1);
}

void properties(MixMode mode) {
    for (auto [name, a, b] : swatches) {
        CHECK(mix(a, b, 0, mode) == a && mix(a, b, 1, mode) == b);
        for (int i = 0; i <= 256; ++i) {
            const double t = i / 256.0;
            const auto c = mix(a, b, t, mode);
            check_range(c);
            CHECK(mix(a, a, t, mode) == a);
            CHECK(close(c.a, a.a * (1 - t) + b.a * t));
            CHECK(close(c, mix(b, a, 1 - t, mode)));
        }
    }
    const Rgba clear{0.4, 0.1, 0.7, 0}, paint{0.6, 0.45, 0.37, 0.5};
    CHECK(mix(clear, paint, 0.5, mode) == Rgba{0.6, 0.45, 0.37, 0.25});
    CHECK(mix(clear, {1, 1, 1, 0}, 0.2, mode) == Rgba{0, 0, 0, 0});
    const double tiny = std::numeric_limits<double>::denorm_min();
    check_range(mix({1, 0, 0, tiny}, {0, 0, 1, tiny}, 0.5, mode));
    check_range(mix(clear, paint, tiny, mode));

    for (double bad : {-0.001, 1.001, std::numeric_limits<double>::infinity(),
                       -std::numeric_limits<double>::infinity(),
                       std::numeric_limits<double>::quiet_NaN()}) {
        CHECK(rejects([&] { (void)mix(paint, clear, bad, mode); }));
        CHECK(rejects([&] { (void)mix({bad, 0, 0}, paint, 1, mode); }));
        CHECK(rejects([&] { (void)mix(clear, {0, 0, 0, bad}, 0, mode); }));
    }
}

void values() {
    const Rgba red{1, 0, 0}, blue{0, 0, 1};
    CHECK(mix(red, blue, 0.25, MixMode::linear) == Rgba{0.75, 0, 0.25});
    const auto& partial = swatches[5];
    CHECK(mix(partial.first, partial.second, 0.5, MixMode::linear) == Rgba{0.25, 0, 0.75, 0.5});
    auto weighted = mix(red, blue, 0.75, MixMode::pigment);
    weighted.a = 0.5;
    CHECK(close(mix(partial.first, partial.second, 0.5, MixMode::pigment), weighted));
    CHECK(rejects([&] { (void)mix(red, blue, 0.5, static_cast<MixMode>(42)); }));

    // Reflectances 1/2 and 1 give K/S values 1/4 and 0. At equal weights
    // the smaller root of 4R^2 - 9R + 4 = 0 must be recovered.
    const double mid = 32767.0 / 65535.0;
    const auto result = mix({mid, 1, 0}, {1, 1, 0}, 0.5, MixMode::pigment);
    CHECK(close((1 + 65535 * result.r) / 65536, (9 - std::sqrt(17.0)) / 8));
    CHECK(result.g == 1 && result.b == 0);
    double previous = 0;
    for (int i = 0; i <= 1024; ++i) {
        const auto c = mix({0, 0, 0}, {1, 1, 1}, i / 1024.0, MixMode::pigment);
        CHECK(c.r >= previous && c.r <= i / 1024.0 && c.g == c.r && c.b == c.r);
        previous = c.r;
    }
}

void print_swatches() {
    std::cout << std::fixed << std::setprecision(6)
              << "pair,proportion,linear_r,linear_g,linear_b,pigment_r,pigment_g,pigment_b,alpha\n";
    for (auto [name, a, b] : swatches) {
        for (double t : {0.0, 0.25, 0.5, 0.75, 1.0}) {
            const auto l = mix(a, b, t, MixMode::linear);
            const auto p = mix(a, b, t, MixMode::pigment);
            std::cout << name << ',' << t << ',' << l.r << ',' << l.g << ',' << l.b << ','
                      << p.r << ',' << p.g << ',' << p.b << ',' << p.a << '\n';
        }
    }
}
} // namespace

int main() {
    try {
        properties(MixMode::linear);
        properties(MixMode::pigment);
        values();
        print_swatches();
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
