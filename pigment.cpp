// SPDX-License-Identifier: Apache-2.0
#include "pigment.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace slopigment {
namespace {
bool valid(double value) {
    return std::isfinite(value) && value >= 0 && value <= 1;
}

bool valid(Rgba color) {
    return valid(color.r) && valid(color.g) && valid(color.b) && valid(color.a);
}

// A small, reversible offset keeps black finite. This is a numerical choice,
// not a measured reflectance. Each RGB channel is an independent proxy.
constexpr double floor_r = 1.0 / 65536.0;

double absorption_over_scattering(double channel) {
    const double r = floor_r + (1 - floor_r) * channel;
    return (1 - r) * (1 - r) / (2 * r);
}

double channel_mix(double a, double b, double t, MixMode mode) {
    if (t == 0 || a == b) return a;
    if (t == 1) return b;
    if (mode == MixMode::linear) return std::lerp(a, b, t);

    // Equal scattering and optically thick layers. Rationalizing the inverse
    // avoids subtracting two large, nearly equal numbers for dark mixtures.
    const double q = std::lerp(absorption_over_scattering(a), absorption_over_scattering(b), t);
    const double r = 1 / (1 + q + std::sqrt(q * (q + 2)));
    return std::clamp((r - floor_r) / (1 - floor_r), std::min(a, b), std::max(a, b));
}
} // namespace

Rgba mix(Rgba first, Rgba second, double proportion, MixMode mode) {
    if (!valid(first) || !valid(second) || !valid(proportion) ||
        (mode != MixMode::linear && mode != MixMode::pigment))
        throw std::invalid_argument("invalid colour, proportion or mixing mode");
    if (proportion == 0 || first == second) return first;
    if (proportion == 1) return second;

    const double scale = std::max(first.a, second.a);
    if (scale == 0) return {0, 0, 0, 0};
    // Scale before weighting so even two tiny nonzero alphas have a denominator.
    const double left = (first.a / scale) * (1 - proportion);
    const double right = (second.a / scale) * proportion;
    const double t = right / (left + right);
    return {channel_mix(first.r, second.r, t, mode),
            channel_mix(first.g, second.g, t, mode),
            channel_mix(first.b, second.b, t, mode),
            std::lerp(first.a, second.a, proportion)};
}
} // namespace slopigment
