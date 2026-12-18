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

// A single connected gesture with two diagonal passes and a turn off to
// the side. Both passes use the same pressure, isolating coverage buildup
// from input strength. This never draws on the user's document.
Path crossing(int pressure) {
    constexpr int l=24, r=184, top=16, bottom=48;
    Path result{};
    const auto line = [&](int begin, int count, int x0, int y0, int x1, int y1) {
        for (int i=0; i<=count; ++i) {
            const int x = (x0*(count-i)+x1*i+count/2)/count;
            const int y = (y0*(count-i)+y1*i+count/2)/count;
            result[static_cast<std::size_t>(begin+i)] = {x,y,static_cast<std::uint16_t>(pressure),true};
        }
    };
    line(0,70,l,top,r,bottom);
    line(70,20,r,bottom,r,top);
    line(90,70,r,top,l,bottom);
    return result;
}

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
// Studio preview follows the same fixed/pressure-width split as Workspace.
// Paint into a tiny, isolated Document, never into a live selection or history.
bool studio_line(StrokeSample& out, const Tools& tools, Preview preview, const Path& centres,
                 Rgba16 matte, Rgba16 stripe) {
    if (tools.grain < 0 || tools.grain > 100 || !valid_stabilization(tools.stabilization) ||
        preview.density < 1 || preview.density > 100) return false;
    if (tools.spacing_px < 0 || tools.spacing_px > tools.radius_px ||
        (tools.wet && tools.deposition == Deposition::Buildup)) return false;
    const Brush tip{tools.radius_px, tools.spacing_px, false, tools.shape,
                    std::uint8_t(tools.grain), tools.deposition};
    if (!tip.valid_tip()) return false;
    const WidthDynamics dynamics{tools.pressure_width && preview.profile != Action::Opacity,
                                 tools.pressure_opacity,
                                 std::uint8_t(preview.profile == Action::Crossing ? 70 : preview.density)};
    const core::BrushPaint paint{tools.foreground, std::uint16_t(tools.pickup),
                                 std::uint16_t(tools.deposit), tools.wet, dynamics};
    core::Document scratch(1, width, height);
    if (tools.wet) {
        const auto target = scratch.target();
        const auto band = [&](InkEvent e) {
            return scratch.ink(target, e, Brush{14}, core::BrushPaint{stripe}).verdict == Verdict::Ready;
        };
        if (!band({Event::Begin, 1, {86, 0, 65535, true}}) ||
            !band({Event::Move, 1, {86, height - 1, 65535, true}}) ||
            !band({Event::End, 1, {}})) return false;
    }
    if (preview.pressure) {
        workbench::Stabilizer stabilizer;
        const auto target = scratch.target();
        const auto emit = [&](InkEvent e) {
            return scratch.ink(target, e, tip, paint).verdict == Verdict::Ready;
        };
        const auto step = [&](InkEvent e) {
            if (const auto tail = stabilizer.process(e, tools.stabilization))
                if (!emit({Event::Move, 1, *tail})) return false;
            return emit(e);
        };
        for (std::size_t i = 0; i < centres.size(); ++i) {
            auto s = centres[i];
            if (!dynamics.enabled) s.pressure = dynamics.opacity(s.pressure, tip.shape);
            if (!step({i ? Event::Move : Event::Begin, 1, s})) return false;
        }
        if (!step({Event::End, 1, {}})) return false;
    }
    const auto pixels = scratch.layer_pixels(scratch.target().layer);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const auto ink = pixels.pixel(x, y);
            out.ink.push_back(ink);
            const auto pixel = color::to_srgb8(color::source_over(ink, matte));
            out.rgb.push_back((unsigned(pixel.r) << 16) | (unsigned(pixel.g) << 8) | pixel.b);
        }
    }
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
         preview.profile != Action::Constant && !(preview.live && preview.profile == Action::Crossing))) return {};

    StrokeSample out;
    out.ink.reserve(width * height);
    out.rgb.reserve(width * height);
    const auto centres = preview.profile == Action::Crossing ? crossing(preview.pressure) : path(preview);
    const bool fixed = preview.profile == Action::Opacity || (preview.live && !tools.pressure_width);
    const brush::Settings tip{fixed ? tools.radius_px : 1, tools.radius_px};
    const brush::Dynamics dynamics(tip);
    for (std::size_t i = 0; i < out.readings.size(); ++i) {
        const auto s = centres[i * half];
        out.readings[i] = {s.pressure, dynamics.map(s)};
    }

    // Choose the matte for legibility, but never feed it to the mixer.
    constexpr workbench::Palette colors;
    const bool light = 2 * paint.r + 7 * paint.g + paint.b > 3 * paint.a;
    const auto matte = opaque(light ? colors.rail : colors.soft);
    if (preview.live) {
        const auto stripe = opaque(light ? colors.dim : colors.track);
        if (!studio_line(out, tools, preview, centres, matte, stripe)) return {};
        return out;
    }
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
