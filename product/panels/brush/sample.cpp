// SPDX-License-Identifier: Apache-2.0
#include "product/panels/brush/module.hpp"
#include "modules/wetbrush/module.hpp"
#include "product/workbench/detail.hpp"

namespace slopigment::studio::dockui::brush_panel {
namespace {
constexpr int width = StrokeSample::width, height = StrokeSample::height;
constexpr int half = 80;
using Path = std::array<Sample, 2 * half + 1>;
using color::Rgba16;

// One centre per column, identical travel for all three pressure comparisons.
// The ends retain a light positive contact. There is no extra distance taper.
Path path(Preview preview) {
    Path result{};
    constexpr std::int64_t scale = half * half * half;
    for (int i = -half; i <= half; ++i) {
        const int y = height / 2 + (20 * i * (half * half - i * i)) / int(scale);
        const int u = half - std::abs(i);
        const int smooth = u * u * (3 * half - 2 * u);
        const auto weight = preview.profile == Action::Constant ? 16 * scale : scale + 15 * smooth;
        const auto force = (preview.pressure * weight + 8 * scale) / (16 * scale);
        result[std::size_t(i + half)] = {width / 2 + i, y,
            static_cast<std::uint16_t>(preview.pressure ? std::max<std::int64_t>(1, force) : 0), true};
    }
    return result;
}

Rgba16 opaque(std::uint32_t rgb) {
    return color::from_srgb8({std::uint8_t(rgb >> 16), std::uint8_t(rgb >> 8),
                              std::uint8_t(rgb), 255});
}

// Mixer output is already pressure-modulated. Paint each deposit once, with
// its own radius and ink, against a scratch target unrelated to the Session.
bool mix_line(StrokeSample& out, const Tools& tools, brush::Settings tip,
              const Path& centres, const color::Surface& ground) {
    const brush::Dynamics dynamics(tip);
    std::array<wetbrush::SampledDab, Path{}.size()> inputs{};
    std::array<wetbrush::Deposit, Path{}.size()> deposits{};
    for (std::size_t i = 0; i < centres.size(); ++i) {
        const auto s = centres[i];
        inputs[i] = {{s}, wetbrush::sample_backdrop(ground, dynamics, s)};
    }
    wetbrush::Settings settings;
    settings.paint = tools.foreground;
    settings.tip = tip;
    settings.pickup = tools.pickup;
    settings.deposit = tools.deposit;
    Target scratch{1, 0, 1};
    wetbrush::Mixer mixer(width, height);
    const auto result = mixer.apply(scratch,
        {{scratch, Origin::Automation, 1, 1}, inputs, color::Phase::Single, 0, settings}, deposits);
    if (result.status != color::PaintStatus::Ok) return false;

    color::Surface ink(width, height);
    color::DabPainter painter(ink, scratch);
    for (std::size_t i = 0; i < result.written; ++i) {
        const auto& d = deposits[i];
        const color::StrokeKey key{scratch, Origin::Automation, 1, i + 1};
        if (painter.paint({key, d.brush, {&d.dab, 1}}).status != color::PaintStatus::Ok)
            return false;
    }
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) out.ink.push_back(ink.pixel(x, y));
    return true;
}
} // namespace

std::optional<StrokeSample> sample(const Tools& tools, Preview preview) {
    const auto paint = tools.foreground;
    const auto level = [](int v) { return v >= 0 && v <= 65535; };
    if (!level(preview.pressure) || !level(tools.pickup) || !level(tools.deposit) ||
        tools.radius_px < 1 || tools.radius_px > height / 2 ||
        paint.r > paint.a || paint.g > paint.a || paint.b > paint.a ||
        (preview.profile != Action::Vary && preview.profile != Action::Opacity &&
         preview.profile != Action::Constant)) return {};

    StrokeSample out;
    out.ink.reserve(width * height);
    out.rgb.reserve(width * height);
    const auto centres = path(preview);
    const brush::Settings tip{preview.profile == Action::Opacity ? tools.radius_px : 1,
                              tools.radius_px};
    const brush::Dynamics dynamics(tip);
    for (std::size_t i = 0; i < out.readings.size(); ++i) {
        const auto s = centres[i * half];
        out.readings[i] = {s.pressure, dynamics.map(s)};
    }

    // Choose the matte for legibility, but never feed it to the mixer.
    constexpr workbench::Palette colors;
    const bool light = 2 * paint.r + 7 * paint.g + paint.b > 3 * paint.a;
    const auto matte = opaque(light ? colors.rail : colors.soft);
    color::Surface ground(width, height);
    if (tools.wet) {
        const auto stripe = opaque(light ? colors.dim : colors.track);
        for (int y = 0; y < height; ++y)
            for (int x = 72; x < 100; ++x) ground.set_pixel(x, y, stripe);
        if (!mix_line(out, tools, tip, centres, ground)) return {};
    } else {
        auto dry = tip;
        dry.max_opacity = tools.deposit;
        dry.min_opacity = tools.deposit ? 1 : 0;
        brush::Replay replay(width, height, dry);
        replay.append(centres);
        const auto& mask = replay.finish();
        for (int y = 0; y < height; ++y)
            for (int x = 0; x < width; ++x)
                out.ink.push_back(color::mix_swatches({}, paint, mask.alpha(x, y)));
    }
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const auto base = color::source_over(ground.pixel(x, y), matte);
            const auto pixel = color::to_srgb8(color::source_over(out.ink[out.rgb.size()], base));
            out.rgb.push_back((unsigned(pixel.r) << 16) | (unsigned(pixel.g) << 8) | pixel.b);
        }
    }
    return out;
}
} // namespace slopigment::studio::dockui::brush_panel
