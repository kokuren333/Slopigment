// SPDX-License-Identifier: Apache-2.0
#include "modules/blend/module.hpp"
#include "blend_operation.hpp"
#include <algorithm>
#include <functional>

namespace slopigment::studio::blend {
namespace {
using color::Rgba16;
constexpr std::uint32_t full = 65535;
constexpr Rgba16 white{full, full, full, full};

template<class T>
bool overlaps(std::span<const T> input, std::span<Rgba16> output) noexcept {
    if (input.empty() || output.empty()) return false;
    const std::less<const void*> before;
    return before(input.data(), output.data() + output.size())
        && before(output.data(), input.data() + input.size());
}

Status validate(Target live, const Command& command, std::span<Rgba16> output) noexcept {
    // A stable read-only preview does not commit a proposal during a stroke.
    const auto verdict = check_proposal(live, command.target, false);
    if (verdict == Verdict::Invalid) return Status::InvalidTarget;
    if (verdict == Verdict::Stale) return Status::Stale;
    if (command.origin != Origin::Human && command.origin != Origin::Assistant
        && command.origin != Origin::Automation) return Status::InvalidOrigin;
    if (command.paper != Paper::Transparent && command.paper != Paper::FixedWhite)
        return Status::InvalidPaper;
    const auto layers = command.layers;
    if (output.size() > max_pixels || layers.size() > max_layers) return Status::Limit;

    LayerId base = LayerModel::paper_id;
    for (std::size_t i = 0; i < layers.size(); ++i) {
        const auto& layer = layers[i];
        if (layer.info.id == LayerModel::paper_id) return Status::InvalidLayer;
        for (const auto& prior : layers.first(i))
            if (prior.info.id == layer.info.id) return Status::InvalidLayer;
        if (layer.clip_base) {
            if (base == LayerModel::paper_id || *layer.clip_base != base)
                return Status::InvalidClip;
        } else {
            base = layer.info.id;
        }
        if (layer.mode != Mode::Normal && layer.mode != Mode::Multiply && layer.mode != Mode::Screen)
            return Status::InvalidMode;
        if (layer.pixels.size() != output.size()
            || (layer.mask && layer.mask->size() != output.size())) return Status::SizeMismatch;
        if (overlaps(layer.pixels, output) || (layer.mask && overlaps(*layer.mask, output)))
            return Status::Overlap;
    }
    for (const auto& layer : layers)
        for (const auto p : layer.pixels)
            if (p.r > p.a || p.g > p.a || p.b > p.a) return Status::InvalidPixel;
    return Status::Ok;
}

Rgba16 sample(const LayerSpan& layer, std::size_t x) noexcept {
    const auto p = layer.pixels[x];
    // One rounding for both factors. Even the largest numerator fits in 48 bits.
    constexpr std::uint64_t divisor = full * full;
    const auto weight = std::uint64_t{layer.info.opacity} * (layer.mask ? (*layer.mask)[x] : full);
    if (weight == divisor) return p;
    auto scale = [weight](std::uint16_t c) {
        return static_cast<std::uint16_t>((c * weight + divisor / 2) / divisor);
    };
    return {scale(p.r), scale(p.g), scale(p.b), scale(p.a)};
}

std::uint16_t normalized(std::uint32_t value) noexcept {
    return static_cast<std::uint16_t>((value + full / 2) / full);
}

// Source-over for the stack, source-atop for the interior of a clipping group.
// The latter drops only the source contribution outside destination alpha.
Rgba16 combine(Rgba16 src, Rgba16 dst, Mode mode, bool clipped) noexcept {
    if (!src.a) return dst;
    if (!clipped && mode == Mode::Normal) return color::source_over(src, dst);

    const auto extent = clipped ? dst.a : full;
    const auto remaining = full - src.a;
    auto channel = [=](std::uint32_t s, std::uint32_t d) {
        // Premultiplication bounds each sum by full^2, including at alpha 0.
        if (mode == Mode::Screen) return normalized(d * full + s * (extent - d));
        const auto factor = mode == Mode::Multiply ? extent - dst.a + d : extent;
        return normalized(d * remaining + s * factor);
    };
    const auto alpha = clipped ? dst.a : normalized(src.a * full + dst.a * remaining);
    return {channel(src.r, dst.r), channel(src.g, dst.g), channel(src.b, dst.b), alpha};
}
} // namespace

Status composite_span(Target live, const Command& command, std::span<Rgba16> output) noexcept {
    const auto status = validate(live, command, output);
    if (status != Status::Ok || output.empty()) return status;

    std::fill(output.begin(), output.end(), command.paper == Paper::FixedWhite ? white : Rgba16{});
    auto layers = command.layers;
    while (!layers.empty()) {
        const auto& base = layers.front();
        std::size_t count = 1;
        while (count < layers.size() && layers[count].clip_base) ++count;
        const auto clips = layers.subspan(1, count - 1);
        layers = layers.subspan(count);
        if (!base.info.visible || !base.info.opacity) continue;
        for (std::size_t x = 0; x < output.size(); ++x) {
            auto group = sample(base, x);
            if (!group.a) continue;
            for (const auto& layer : clips) {
                if (layer.info.visible && layer.info.opacity)
                    group = combine(sample(layer, x), group, layer.mode, true);
            }
            output[x] = combine(group, output[x], base.mode, false);
        }
    }
    return Status::Ok;
}

std::span<const Operation> operations() noexcept {
    return {&span_operation, 1};
}
} // namespace slopigment::studio::blend
