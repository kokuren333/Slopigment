// SPDX-License-Identifier: Apache-2.0
#include "product/panels/layers/detail.hpp"
#include <algorithm>

namespace slopigment::studio::dockui::layers {
namespace {
using color::Rgba16;
constexpr auto width = Image::width, height = Image::height;
constexpr std::size_t index(int x, int y) { return static_cast<std::size_t>(y * width + x); }

// Integrate exact pixel overlap on small images, including non-integer
// reductions and magnifications. Bound larger images to six taps per axis.
struct Tap { int source, cell, weight; };
template<int cells>
struct Axis {
    static constexpr int limit = 6;
    static constexpr std::size_t capacity = (limit+1)*cells;
    std::array<Tap,capacity> values{};
    std::size_t count{};
    int divisor;

    explicit Axis(int size) : divisor(size <= limit*cells ? size : limit) {
        for (int dst = 0; dst < cells; ++dst) {
            if (size > limit*cells) {
                for (int k = 0; k < limit; ++k) {
                    const int center = 2*(dst*limit+k)+1;
                    values[count++] = {center*size/(2*limit*cells),dst,1};
                }
                continue;
            }
            const int begin = dst*size, end = begin+size;
            for (int src = begin/cells; src*cells < end; ++src) {
                const int overlap = std::min(end,(src+1)*cells) - std::max(begin,src*cells);
                values[count++] = {src,dst,overlap};
            }
        }
    }
    std::span<const Tap> taps() const { return {values.data(),count}; }
};
struct Reduction {
    Axis<width> columns;
    Axis<height> rows;
    std::array<int,Image::count> sums{};
    explicit Reduction(const LayerModel& stack) : columns(stack.width()),rows(stack.height()) {}
    void add(Tap x, Tap y, std::uint16_t level) {
        // At most (6*32)*(6*20)*65535, including the full cell.
        sums[index(x.cell,y.cell)] += x.weight*y.weight*level;
    }
    std::uint16_t value(std::size_t i) const {
        const int weight = columns.divisor*rows.divisor;
        return static_cast<std::uint16_t>((sums[i]+weight/2)/weight);
    }
};

// Two isolated colour swatches make the blend modes distinguishable even
// on new, empty manuscripts. The base has a soft edge and a stepped ramp.
struct Swatches { Image bottom, top; };
Swatches swatches() {
    Swatches result;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const int u = 2*x + 1 - width, v = 2*y + 1 - height;
            const auto a = static_cast<std::uint8_t>(std::clamp((1400 - 2*u*u - 4*v*v)*2, 0, 255));
            const auto tone = static_cast<std::uint8_t>(56 + (x/2)*9);
            result.bottom.pixels[index(x,y)] = color::from_srgb8({tone, 138, 162, a});
            if (y >= 3 && y < height-3 && 2*x + y >= 12 && 2*x + y < 70)
                result.top.pixels[index(x,y)] = color::from_srgb8({221, 146, 81, 235});
        }
    }
    return result;
}
} // namespace

Levels mask_levels(Mask mask) {
    Levels out{};
    out.fill(mask == Mask::Black ? 0 : mask == Mask::Gray ? 32768 : 65535);
    auto open = [&](int x, int y, int side) {
        for (int j = y; j < y + side; ++j)
            std::fill_n(out.data() + index(x,j), side, std::uint16_t{});
    };
    if (mask == Mask::Opening) open(12, 6, 8);
    if (mask == Mask::FourOpenings)
        for (int x : {10,18}) for (int y : {4,12}) open(x, y, 4);
    return out;
}

Levels thumbnail(const LayerModel& stack, LayerId id) {
    Levels levels{};
    const auto& ink = stack.canvas(id);
    if (!ink.tile_count()) return levels;
    Reduction area(stack);
    for (auto y : area.rows.taps()) for (auto x : area.columns.taps())
        area.add(x,y,ink.alpha(x.source,y.source));
    for (std::size_t i = 0; i < levels.size(); ++i) levels[i] = area.value(i);
    return levels;
}

std::optional<Image> compose(const core::Document& doc, std::size_t selected, Preview preview) {
    const auto& stack = doc.layers();
    const auto target = doc.target();
    if (doc.drawing() || !selected || selected >= stack.layer_count() ||
        stack.layer_at(selected).id != target.layer) return {};

    Image output;
    const auto mask = mask_levels(preview.mask);
    if (preview.source == Source::Swatches) {
        static const auto sample = swatches();
        // These two identifiers are local to the swatches.
        blend::LayerSpan layers[]{{{1},sample.bottom.pixels},{{2},sample.top.pixels,preview.mode,mask}};
        if (preview.clip) layers[1].clip_base = layers[0].info.id;
        if (blend::composite_span(target,{target,layers},output.pixels) != blend::Status::Ok) return {};
        return output;
    }

    // Blend aligned samples before reducing. Averaging the two layers first
    // introduces false overlap at silhouettes and changes edge coverage.
    const bool has_base = selected > 1;
    if (!has_base && preview.clip) return {};
    const auto front = stack.layer_at(selected);
    const auto back = has_base ? stack.layer_at(selected-1) : LayerInfo{};
    const auto& upper = stack.canvas(front.id);
    const auto* lower = has_base ? &stack.canvas(back.id) : nullptr;
    Reduction area(stack);
    constexpr auto capacity = Axis<width>::capacity;
    std::array<Rgba16,capacity> base{}, ink{}, row{};
    std::array<std::uint16_t,capacity> levels{};
    const auto n = area.columns.count;
    blend::LayerSpan layers[]{{back,{base.data(),n}},
                              {front,{ink.data(),n},preview.mode,std::span{levels}.first(n)}};
    if (preview.clip) layers[1].clip_base = back.id;
    const auto spans = std::span{layers}.subspan(has_base ? 0 : 1);
    for (auto y : area.rows.taps()) {
        for (std::size_t i = 0; i < n; ++i) {
            const auto x = area.columns.values[i];
            if (lower) base[i].a = lower->alpha(x.source,y.source);
            ink[i].a = upper.alpha(x.source,y.source);
            levels[i] = mask[index(x.cell,y.cell)];
        }
        const blend::Command cmd{target,spans,blend::Paper::FixedWhite};
        if (blend::composite_span(target,cmd,std::span{row}.first(n)) != blend::Status::Ok) return {};
        for (std::size_t i = 0; i < n; ++i) area.add(area.columns.values[i],y,row[i].r);
    }
    for (std::size_t i = 0; i < Image::count; ++i) {
        const auto v = area.value(i);
        output.pixels[i] = {v,v,v,65535};
    }
    return output;
}
} // namespace slopigment::studio::dockui::layers
