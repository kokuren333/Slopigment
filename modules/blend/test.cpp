// SPDX-License-Identifier: Apache-2.0
#include "modules/blend/module.hpp"
#include "test_support.hpp" // CHECK stays active in Release.
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <vector>

namespace slopigment::studio::blend {
namespace {
using color::Rgba16;
using Level = std::uint16_t;
constexpr Target live{19, 4, 9};
constexpr Rgba16 white{65535, 65535, 65535, 65535}, black{0, 0, 0, 65535};
constexpr Rgba16 green{0, 65535, 0, 65535}, blue{0, 0, 65535, 65535};
constexpr Rgba16 dark{2048, 4096, 8192, 65535};

template<std::size_t N>
std::array<Rgba16, N> render(std::span<const LayerSpan> layers, Paper paper = Paper::Transparent) {
    std::array<Rgba16, N> pixels{};
    CHECK(composite_span(live, {live, layers, paper}, pixels) == Status::Ok);
    return pixels;
}

void normal_parity() {
    constexpr int width = 131;
    color::Surface lower(width, 1), upper(width, 1), paper(width, 1);
    std::array<Rgba16, width> back{}, front{};
    for (int x = 0; x < width; ++x) {
        const auto i = static_cast<std::size_t>(x);
        const auto a = static_cast<Level>(i * 2113u);
        const auto b = static_cast<Level>(65535u - i * 107u);
        back[i] = {0, a, static_cast<Level>(a / 7), a};
        front[i] = {b, static_cast<Level>(b / 3), 0, b};
        lower.set_pixel(x, 0, back[i]);
        upper.set_pixel(x, 0, front[i]);
        paper.set_pixel(x, 0, white);
    }
    constexpr Level opacity[]{0, 1, 32767, 32768, 53007, 65534, 65535};
    for (auto a : opacity) for (auto b : opacity) for (bool visible : {true, false}) {
        const LayerSpan spans[]{{{9, true, a}, back}, {{4, visible, b}, front}};
        const color::LayerView views[]{{paper, {1}}, {lower, spans[0].info}, {upper, spans[1].info}};
        const auto transparent = render<width>(spans);
        const auto fixed = render<width>(spans, Paper::FixedWhite);
        for (int x = 0; x < width; ++x) {
            const auto i = static_cast<std::size_t>(x);
            CHECK(transparent[i] == color::composite_pixel(std::span{views}.subspan(1), x, 0));
            CHECK(fixed[i] == color::composite_pixel(views, x, 0));
        }
    }
}

void paper_policy() {
    CHECK(render<1>({})[0] == Rgba16{});
    CHECK(render<1>({}, Paper::FixedWhite)[0] == white);
    const Rgba16 ink[]{{}, {500, 2200, 3900, 5400}};
    for (auto mode : {Mode::Normal, Mode::Multiply, Mode::Screen}) {
        LayerSpan layers[]{{{9}, ink, mode}};
        const auto clear = render<2>(layers);
        CHECK(clear[0] == Rgba16{} && clear[1] == ink[1]);
        const auto fixed = render<2>(layers, Paper::FixedWhite);
        CHECK(fixed[0] == white);
        CHECK(fixed[1] == (mode == Mode::Screen ? white : color::source_over(ink[1], white)));
        layers[0].info.visible = false;
        CHECK(render<2>(layers, Paper::FixedWhite)[1] == white);
    }

    // Check the existing black ink renderer, including per-layer rounding.
    LayerModel model(7, 1);
    model.selected_canvas().dab({2, 0, 16415, true}, 2);
    model.set_opacity(model.selected_id(), 57000);
    const auto top = model.create_layer();
    model.selected_canvas().dab({4, 0, 49339, true}, 2);
    model.set_opacity(top, 30001);
    std::array<Rgba16, 7> back{}, front{};
    const LayerSpan spans[]{{model.layer_at(1), back}, {model.layer_at(2), front}};
    for (int x = 0; x < model.width(); ++x) {
        const auto i = static_cast<std::size_t>(x);
        back[i].a = model.canvas(spans[0].info.id).alpha(x, 0);
        front[i].a = model.canvas(top).alpha(x, 0);
    }
    const Target target{1, 0, model.selected_id()};
    std::array<Rgba16, 7> result{};
    CHECK(composite_span(target, {target, spans, Paper::FixedWhite}, result) == Status::Ok);
    for (int x = 0; x < model.width(); ++x) {
        const auto g = model.sample_gray(x, 0);
        CHECK(result[static_cast<std::size_t>(x)] == Rgba16{g, g, g, 65535});
    }
}

void mask_independence() {
    std::array<Rgba16, 4> ink{green, Rgba16{24000, 6000, 0, 30000}, Rgba16{1, 1, 0, 1}, {}};
    std::array<Level, 4> mask{0, 32768, 32768, 65535};
    const auto original = ink;
    const auto saved = mask;
    LayerSpan layers[]{{{9}, ink, Mode::Normal, mask}};
    const auto masked = render<4>(layers);
    CHECK(masked == std::array<Rgba16, 4>{{{}, {12000, 3000, 0, 15000}, ink[2], {}}});
    CHECK(ink == original && mask == saved);
    for (auto& m : mask) m = static_cast<Level>(65535 - m);
    const auto inverted = render<4>(layers);
    CHECK(inverted[0] == green && inverted[2] == Rgba16{} && ink == original);
    mask = saved;
    CHECK(render<4>(layers) == masked);
    layers[0].info.opacity = 32768;
    const auto dimmed = render<4>(layers);
    CHECK(dimmed[1] == Rgba16{6000, 1500, 0, 7500});
    CHECK(dimmed[2] == Rgba16{}); // 1 * half * half rounds once, to zero.
    layers[0].info.opacity = 65535;
    layers[0].mask.reset();
    CHECK(render<4>(layers) == original);
    ink[1] = {};
    layers[0].mask = mask;
    CHECK(render<4>(layers)[1] == Rgba16{} && mask == saved);
}

void mask_levels() {
    constexpr Rgba16 swatch{65534, 34419, 1, 65535};
    std::vector<Rgba16> source(max_pixels, swatch), output(max_pixels);
    std::vector<Level> mask(max_pixels);
    LayerSpan layer[]{{{9}, source, Mode::Normal, mask}};
    for (std::size_t offset : {std::size_t{0}, max_pixels}) {
        for (std::size_t i = 0; i < mask.size(); ++i) mask[i] = static_cast<Level>(offset + i);
        for (Level opacity : std::array<Level, 4>{1, 23221, 65534, 65535}) {
            layer[0].info.opacity = opacity;
            CHECK(composite_span(live, {live, layer}, output) == Status::Ok);
            for (std::size_t i = 0; i < mask.size(); ++i) {
                const auto weight = (opacity / 65535.0L) * (mask[i] / 65535.0L);
                auto scaled = [weight](Level c) { return static_cast<Level>(std::lround(c * weight)); };
                CHECK(output[i] == Rgba16{scaled(swatch.r), scaled(swatch.g),
                                         scaled(swatch.b), scaled(swatch.a)});
            }
        }
    }
}

void shadow_contrast() {
    constexpr Rgba16 shadow{16384, 16384, 16384, 32768};
    const Rgba16 ground[]{white, dark, dark, {3000, 6000, 12000, 22000}};
    const Rgba16 shade[]{shadow, shadow, shadow, shadow};
    const Level shape[]{65535, 65535, 0, 65535};
    LayerSpan layers[]{{{9}, ground}, {{5}, shade, Mode::Normal, shape}};
    const auto normal = render<4>(layers);
    layers[1].mode = Mode::Multiply;
    const auto multiply = render<4>(layers);
    CHECK(normal[0] == multiply[0] && normal[0] == Rgba16{49151, 49151, 49151, 65535});
    CHECK(normal[1] == Rgba16{17408, 18432, 20480, 65535});
    CHECK(multiply[1] == Rgba16{1536, 3072, 6144, 65535});
    CHECK(multiply[1].b < dark.b && normal[1].b > dark.b);
    CHECK(normal[2] == dark && multiply[2] == dark);
    CHECK(multiply[3] == Rgba16{13134, 15384, 19884, 43768});
}

void backdrop_scope() {
    // Compare direct blending to compositing a separately rendered transparent run.
    const Rgba16 back[]{white, dark, dark, {}};
    const Rgba16 fill[]{{}, {}, green, {}};
    constexpr Rgba16 tint{8500, 4000, 11000, 22000};
    const Rgba16 shade[]{tint, tint, tint, tint};
    const LayerSpan layers[]{{{1}, back}, {{9}, fill}, {{8}, shade, Mode::Multiply}};
    const auto direct = render<4>(layers);
    const auto isolated = render<4>(std::span{layers}.subspan(1));
    const LayerSpan replay[]{layers[0], {{9}, isolated}};
    const auto flattened = render<4>(replay);
    CHECK(direct[0] == flattened[0] && direct[0] == color::source_over(tint, white));
    CHECK(direct[1].r < flattened[1].r && direct[1].b < flattened[1].b);
    CHECK(direct[2] == flattened[2] && direct[2].a == 65535);
    CHECK(direct[3] == flattened[3] && direct[3] == tint);
}

void screen_ramp() {
    constexpr Rgba16 glow{49152, 49152, 49152, 65535};
    const Rgba16 ground[]{{4000, 4000, 4000, 65535}, {52000, 52000, 52000, 65535}, dark};
    const Rgba16 light[]{glow, glow, glow};
    const Level mask[]{65535, 65535, 0};
    LayerSpan layers[]{{{9}, ground}, {{3}, light, Mode::Screen, mask}};
    int gap = 48001;
    for (int step = 0; step <= 15; ++step) {
        layers[1].info.opacity = static_cast<Level>(step * 4369);
        const auto result = render<3>(layers);
        CHECK(result[0].r >= ground[0].r && result[1].r >= ground[1].r);
        CHECK(result[1].r - result[0].r < gap && result[2] == dark);
        gap = result[1].r - result[0].r;
        if (step == 0) CHECK(result[0] == ground[0] && result[1] == ground[1]);
        if (step == 15) CHECK(result[0].r == 50152 && result[1].r == 62151);
    }
}

void clipped_ramp() {
    constexpr std::size_t count = 257;
    constexpr LayerId base_id = (LayerId{1} << 48) + 9;
    std::array<Rgba16, count> base{}, paint{}, light{};
    std::array<Level, count> coverage{}, fade{};
    for (std::size_t i = 0; i < count; ++i) {
        coverage[i] = static_cast<Level>(i * 65535 / (count - 1));
        fade[i] = static_cast<Level>(65535 - coverage[i]);
    }
    base.fill(black);
    paint.fill(blue);
    light.fill(green);
    LayerSpan layers[]{
        {{base_id, true, 40001}, base, Mode::Normal, coverage},
        {{9}, paint, Mode::Normal, {}, base_id},
        {{3, true, 32768}, light, Mode::Screen, fade, base_id}
    };
    const LayerSpan masked[]{{{9, true, 40001}, paint, Mode::Normal, coverage}};
    const auto equivalent = render<count>(masked);
    const auto clipped = render<count>(std::span{layers}.first(2));
    CHECK(clipped == equivalent && clipped.front() == Rgba16{} && clipped.back().a == 40001);
    const auto stacked = render<count>(layers);
    for (std::size_t i = 0; i < count; ++i) {
        CHECK(stacked[i].a == equivalent[i].a && stacked[i].b == stacked[i].a);
        CHECK(stacked[i].r == 0 && stacked[i].g <= stacked[i].a);
    }
    CHECK(stacked[128] == Rgba16{0, 5000, 20000, 20000});
    const LayerSpan flattened[]{{{9}, stacked}};
    CHECK(render<count>(layers, Paper::FixedWhite) == render<count>(flattened, Paper::FixedWhite));
    layers[1].info.visible = false;
    const auto hidden = render<count>(layers);
    CHECK(hidden[128] == Rgba16{0, 5000, 0, 20000});
    layers[0].info.visible = false;
    CHECK(render<count>(layers) == std::array<Rgba16, count>{});
    layers[0].info.visible = true;
    layers[0].info.opacity = 0;
    const auto blank = render<count>(layers, Paper::FixedWhite);
    CHECK(std::ranges::all_of(blank, [](Rgba16 p) { return p == white; }));
}

void clip_boundary() {
    const Rgba16 backdrop[]{dark, dark, dark};
    const Rgba16 edge[]{{}, {0, 10000, 0, 20000}, green};
    const Rgba16 paint[]{blue, blue, blue};
    const Level mask[]{65535, 32768, 0};
    LayerSpan layers[]{
        {{1}, backdrop}, {{9}, edge}, {{2}, paint, Mode::Normal, mask, 9}
    };
    const auto result = render<3>(layers);
    CHECK(result[0] == dark && result[2] == green);
    CHECK(result[1] == color::source_over({0, 5000, 10000, 20000}, dark));
    layers[1].info.visible = false;
    CHECK(render<3>(layers) == std::array{dark, dark, dark});
    layers[1].info.visible = true;
    layers[2].info.opacity = 0;
    CHECK(render<3>(layers) == render<3>(std::span{layers}.first(2)));
}

// Independent straight-colour reference. Evaluate the source-only, overlap
// and destination-only areas separately, then premultiply and round.
Rgba16 reference(Rgba16 src, Rgba16 dst, Mode mode, bool clipped) {
    const auto as = src.a / 65535.0L, ad = dst.a / 65535.0L;
    auto channel = [=](Level s, Level d) {
        const long double x = src.a ? static_cast<long double>(s) / src.a : 0;
        const long double y = dst.a ? static_cast<long double>(d) / dst.a : 0;
        long double blend = x;
        if (mode == Mode::Multiply) blend = x * y;
        if (mode == Mode::Screen) blend = 1 - (1 - x) * (1 - y);
        const auto outside = clipped ? 0 : x * as * (1 - ad);
        const auto value = outside + blend * as * ad + y * ad * (1 - as);
        return static_cast<Level>(std::lround(value * 65535));
    };
    return {channel(src.r, dst.r), channel(src.g, dst.g), channel(src.b, dst.b),
            channel(src.a, dst.a)};
}

void all_alpha_levels() {
    std::vector<Rgba16> src(max_pixels), dst(max_pixels), result(max_pixels);
    LayerSpan layers[]{{{9}, dst}, {{6}, src}};
    for (std::size_t offset : {std::size_t{0}, max_pixels}) {
        for (std::size_t i = 0; i < max_pixels; ++i) {
            const auto a = static_cast<Level>(offset + i);
            const auto b = static_cast<Level>((offset + i) * 37991 + 1597);
            src[i] = {a, static_cast<Level>(a / 3), static_cast<Level>(a / 17), a};
            dst[i] = {static_cast<Level>(b / 11), static_cast<Level>(b / 2), b, b};
        }
        for (auto mode : {Mode::Normal, Mode::Multiply, Mode::Screen}) {
            layers[1].mode = mode;
            for (bool clipped : {false, true}) {
                layers[1].clip_base = clipped ? std::optional<LayerId>{9} : std::nullopt;
                CHECK(composite_span(live, {live, layers}, result) == Status::Ok);
                for (std::size_t i = 0; i < max_pixels; ++i) {
                    const auto p = result[i];
                    CHECK(p == reference(src[i], dst[i], mode, clipped));
                    CHECK(p.r <= p.a && p.g <= p.a && p.b <= p.a);
                    if (clipped) CHECK(p.a == dst[i].a);
                    else CHECK(p.a == color::source_over(src[i], dst[i]).a);
                }
            }
        }
    }
}

void split_replay() {
    constexpr std::size_t width = 197;
    std::array<Rgba16, width> backdrop{}, ink{}, highlight{}, shadow{};
    std::array<Level, width> mask{};
    for (std::size_t i = 0; i < width; ++i) {
        const auto a = static_cast<Level>(i * 5689u);
        const auto b = static_cast<Level>(65535u - a);
        backdrop[i] = {b, 0, static_cast<Level>(b / 9), b};
        ink[i] = {0, static_cast<Level>(a / 7), a, a};
        highlight[i] = {a, static_cast<Level>(a / 2), 0, a};
        shadow[i] = {0, 0, static_cast<Level>(b / 3), b};
        mask[i] = static_cast<Level>(i * 2067u);
    }
    const std::array layers{
        LayerSpan{{2}, backdrop},
        LayerSpan{{9, true, 39477}, ink, Mode::Multiply, mask},
        LayerSpan{{3, true, 59189}, highlight, Mode::Screen, mask, 9},
        LayerSpan{{4, true, 61853}, shadow, Mode::Multiply, {}, 9},
        LayerSpan{{5}, highlight, Mode::Screen, mask}
    };
    for (auto paper : {Paper::Transparent, Paper::FixedWhite}) {
        const auto full = render<width>(layers, paper);
        std::array<Rgba16, width + 2> dirty{};
        dirty.fill(blue);
        const auto part = [&](std::size_t first, std::size_t length) {
            auto window = layers;
            for (auto& layer : window) {
                layer.pixels = layer.pixels.subspan(first, length);
                if (layer.mask) layer.mask = layer.mask->subspan(first, length);
            }
            const Command job{live, window, paper, Origin::Assistant};
            CHECK(composite_span(live, job, std::span{dirty}.subspan(1 + first, length)) == Status::Ok);
        };
        part(63, 66);
        CHECK(std::equal(full.begin() + 63, full.begin() + 129, dirty.begin() + 64));
        CHECK(dirty[63] == blue && dirty[130] == blue);
        part(129, width - 129);
        part(0, 63);
        part(128, 1); // replay overlapping damage
        CHECK(std::equal(full.begin(), full.end(), dirty.begin() + 1));
        CHECK(dirty.front() == blue && dirty.back() == blue);
    }
}

void reject_atomically() {
    const std::array<Rgba16, 2> sentinel{white, dark};
    auto out = sentinel;
    const Rgba16 back[]{green, blue};
    Rgba16 front[]{white, blue};
    const Level mask[]{65535};
    LayerSpan layers[]{{{9}, back}, {{5}, front}, {{8, false, 0}, front}};
    auto reject = [&](Status status, Command command) {
        CHECK(composite_span(live, command, out) == status);
        CHECK(out == sentinel);
    };
    reject(Status::InvalidTarget, {{}, layers});
    reject(Status::InvalidTarget, {{19, 4, LayerModel::paper_id}, layers});
    reject(Status::Stale, {{20, 4, 9}, layers});
    reject(Status::Stale, {{19, 3, 9}, layers});
    reject(Status::Stale, {{19, 4, 5}, layers});
    reject(Status::InvalidOrigin, {live, layers, Paper::Transparent, static_cast<Origin>(42)});
    reject(Status::InvalidPaper, {live, layers, static_cast<Paper>(-1)});
    layers[2].info.id = LayerModel::paper_id;
    reject(Status::InvalidLayer, {live, layers, Paper::FixedWhite});
    layers[2].info.id = 9;
    reject(Status::InvalidLayer, {live, layers});
    layers[2].info.id = 8;
    layers[0].clip_base = 5;
    reject(Status::InvalidClip, {live, layers});
    layers[0].clip_base.reset();
    for (LayerId bad : {0u, 8u, 9u, 100u}) {
        layers[2].clip_base = bad;
        reject(Status::InvalidClip, {live, layers, Paper::FixedWhite});
    }
    layers[1].clip_base = 9;
    layers[2].clip_base = 5; // A clipped member cannot replace the base.
    reject(Status::InvalidClip, {live, layers});
    layers[2].clip_base = 9;
    layers[2].mode = static_cast<Mode>(7);
    reject(Status::InvalidMode, {live, layers});
    layers[2].mode = Mode::Normal;
    layers[2].mask = mask;
    reject(Status::SizeMismatch, {live, layers});
    layers[2].mask = std::span<const Level>{};
    reject(Status::SizeMismatch, {live, layers});
    layers[2].mask.reset();
    layers[2].pixels = std::span{front}.first(1);
    reject(Status::SizeMismatch, {live, layers});
    layers[2].pixels = front;
    layers[1].pixels = back;
    for (auto invalid : {Rgba16{1, 0, 0, 0}, Rgba16{0, 22, 0, 21}, Rgba16{0, 0, 65535, 65534}}) {
        front[1] = invalid;
        reject(Status::InvalidPixel, {live, layers});
    }
    CHECK(composite_span({}, {live, layers}, out) == Status::InvalidTarget && out == sentinel);
}

void span_bounds() {
    static_assert(max_pixels == 32768 && max_layers == 256);
    const std::array<Rgba16, 4> saved{blue, dark, white, green};
    auto storage = saved;
    std::span run{storage};
    LayerSpan layers[]{{{9}, run.first(2)}};
    CHECK(composite_span(live, {live, layers}, run.first(2)) == Status::Overlap);
    CHECK(composite_span(live, {live, layers}, run.subspan(1, 2)) == Status::Overlap);
    layers[0].pixels = run.subspan(1, 2);
    CHECK(composite_span(live, {live, layers}, run.first(2)) == Status::Overlap);
    layers[0].pixels = run.first(1);
    layers[0].mask = std::span<const Level>{&storage[2].a, 1};
    CHECK(composite_span(live, {live, layers}, run.subspan(2, 1)) == Status::Overlap);
    CHECK(storage == saved);
    layers[0].mask.reset();
    CHECK(composite_span(live, {live, layers}, run.subspan(1, 1)) == Status::Ok);
    CHECK(storage == std::array{blue, blue, white, green});
    layers[0].pixels = {};
    CHECK(composite_span(live, {live, layers}, {}) == Status::Ok);
    CHECK(composite_span(live, {live, layers}, run) == Status::SizeMismatch);
    std::vector<Rgba16> large(max_pixels + 1, green);
    CHECK(composite_span(live, {live, {}}, large) == Status::Limit);
    CHECK(std::ranges::all_of(large, [](Rgba16 p) { return p == green; }));

    std::vector<LayerSpan> stack(max_layers + 1);
    for (std::size_t i = 0; i < stack.size(); ++i)
        stack[i] = {{std::numeric_limits<LayerId>::max() - i}, saved};
    const Target target{live.document, live.revision, stack[0].info.id};
    CHECK(composite_span(target, {target, stack}, run) == Status::Limit);
    CHECK(storage == std::array{blue, blue, white, green});
    stack.pop_back();
    CHECK(composite_span(target, {target, stack}, run) == Status::Ok && storage == saved);

    // Simultaneous width and depth limits. Repeated clipped paint with the
    // base colour must preserve even the faintest nonzero edge.
    const std::vector<Rgba16> ink(max_pixels, green);
    std::vector<Level> mask(max_pixels);
    for (std::size_t i = 0; i < mask.size(); ++i) mask[i] = static_cast<Level>(2 * i + 1);
    for (auto& layer : stack) {
        layer.pixels = ink;
        layer.mask = mask;
        if (layer.info.id != target.layer) {
            layer.clip_base = target.layer;
            layer.mode = (layer.info.id % 2) ? Mode::Multiply : Mode::Screen;
        }
    }
    CHECK(composite_span(target, {target, stack}, std::span{large}.first(max_pixels)) == Status::Ok);
    for (std::size_t i = 0; i < mask.size(); ++i)
        CHECK(large[i] == Rgba16{0, mask[i], 0, mask[i]});
    CHECK(large.back() == green);
}

void operation_examples() {
    const auto catalog = operations();
    CHECK(catalog.size() == 1);
    const auto& op = catalog.front();
    CHECK(op.id == "blend.composite_span" && op.version == 1 && !op.purpose_ja.empty());
    CHECK(op.invoke == &composite_span);
    for (auto key : {"\"examples\"", "\"errors\"", "\"undo\"", "\"unit\"", "\"expect\""})
        CHECK(op.spec.find(key) != std::string_view::npos);

    const Rgba16 input[]{{9000, 6000, 12000, 24000}, {20000, 0, 20000, 40000}, {0, 0, 16384, 32768}};
    const Level mask[]{0, 32768, 65535};
    const LayerSpan masked[]{{{9, true, 32768}, input, Mode::Normal, mask}};
    std::array<Rgba16, 3> result{};
    CHECK(op.invoke(live, {live, masked}, result) == Status::Ok);
    CHECK(result == std::array<Rgba16, 3>{{{}, {5000, 0, 5000, 10000}, {0, 0, 8192, 16384}}});

    const Rgba16 lower[]{{16384, 32768, 49152, 65535}};
    const Rgba16 base[]{{32768, 16384, 0, 32768}};
    const Rgba16 light[]{{0, 16384, 32768, 32768}};
    const LayerSpan layers[]{{{22}, lower}, {{9}, base, Mode::Multiply},
                             {{16, true, 32768}, light, Mode::Screen, {}, 9}};
    for (auto origin : {Origin::Human, Origin::Assistant, Origin::Automation}) {
        CHECK(op.invoke(live, {live, layers, Paper::Transparent, origin},
                        std::span{result}.first(1)) == Status::Ok);
        CHECK(result[0] == Rgba16{16384, 25600, 30720, 65535});
    }
    const Rgba16 ink[]{{32768, 8192, 0, 32768}};
    const LayerSpan single[]{{{9}, ink}};
    auto pixel = std::span{result}.first(1);
    CHECK(op.invoke(live, {live, single, Paper::FixedWhite}, pixel) == Status::Ok);
    CHECK(pixel[0] == Rgba16{65535, 40959, 32767, 65535});
    const auto before = result;
    CHECK(op.invoke({19, 5, 9}, {live, single}, pixel) == Status::Stale && result == before);
}
} // namespace
} // namespace slopigment::studio::blend

int main() {
    using namespace slopigment::studio::blend;
    normal_parity();
    paper_policy();
    mask_independence();
    mask_levels();
    shadow_contrast();
    backdrop_scope();
    screen_ramp();
    clipped_ramp();
    clip_boundary();
    all_alpha_levels();
    split_replay();
    reject_atomically();
    span_bounds();
    operation_examples();
}
