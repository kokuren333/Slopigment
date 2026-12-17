// SPDX-License-Identifier: Apache-2.0
#pragma once

namespace slopigment {
// Linear RGB with straight alpha. This experiment is independent of Canvas.
struct Rgba {
    double r{}, g{}, b{}, a = 1.0;
    bool operator==(const Rgba&) const = default;
};

enum class MixMode { linear, pigment };

// Interpolate two swatches, weighting their contributions by alpha.
// The second colour's proportion and all channels must be finite and in [0, 1].
// Invalid inputs throw std::invalid_argument. This is not layer compositing.
[[nodiscard]] Rgba mix(Rgba first, Rgba second, double proportion, MixMode mode);
} // namespace slopigment
