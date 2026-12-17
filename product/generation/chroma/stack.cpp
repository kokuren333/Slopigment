// SPDX-License-Identifier: Apache-2.0
#include "product/generation/api.hpp"
#include "modules/core/composite.hpp"
#include "product/generation/chroma/composition.hpp"
#include <algorithm>
#include <limits>
#include <memory>
#include <utility>

namespace slopigment::studio::core {

std::size_t Document::free_color_tiles() const noexcept {
    // The live cap is shared by all layers. Evicting history does not make
    // space available on the canvas. Undone layers count against history.
    auto free = color::Surface::max_tiles;
    for (const auto& layer : layers_.layers_)
        if (layer.color) free -= layer.color->tile_count();
    return free;
}

Verdict Document::check_layer_addition(Target expected, LayerPosition position) const {
    if (position != LayerPosition::Top && position != LayerPosition::AbovePaper)
        return Verdict::Invalid;
    const auto status = position == LayerPosition::AbovePaper ? check_idle(expected) : check(expected);
    if (status != Verdict::Ready) return status;
    return layers_.last_layer_id() == std::numeric_limits<LayerId>::max()
        ? Verdict::Invalid : Verdict::Ready;
}

Result Document::accept_rgba8(Target expected, int x, int y, int width, int height,
                              std::span<const std::uint8_t> bytes, LayerPosition position) {
    if (const auto status = check_layer_addition(expected, position); status != Verdict::Ready)
        return {status};
    const int dw = layers_.width(), dh = layers_.height();
    // Subtract only positive, bounded dimensions. Neither a hostile origin
    // nor a length supplied independently of fit() can wrap the checks.
    if (width <= 0 || height <= 0 || width > dw || height > dh ||
        x < 0 || y < 0 || x > dw - width || y > dh - height ||
        width > 16777216 / height || bytes.size() != std::size_t(width) * height * 4)
        return {Verdict::Invalid};

    constexpr auto base = sizeof(Edit) + sizeof(color::Surface) + 4 * sizeof(void*);
    constexpr auto tile_bytes = sizeof(LayerPixels::Tile) + 160; // payload, count and map node
    const auto available = free_color_tiles();
    const auto affordable = !limits_.max_edits || limits_.max_bytes < base ? 0 :
                            (limits_.max_bytes - base) / tile_bytes;
    constexpr int side = LayerPixels::side;
    Bounds damage;
    std::size_t tiles = 0;
    // Only the endpoints of each occupied row contribute to the envelope.
    // Check both budgets before allocating any tiles or issuing an ID.
    for (int ty = y - y % side; ty < y + height; ty += side) {
        for (int tx = x - x % side; tx < x + width; tx += side) {
            bool occupied = false;
            const int left = std::max(tx, x), right = std::min(tx + side, x + width);
            for (int v = std::max(ty, y); v < std::min(ty + side, y + height); ++v) {
                const auto row = bytes.subspan(std::size_t(v - y) * width * 4, std::size_t(width) * 4);
                const auto alpha = [&](int u) { return row[std::size_t(u - x) * 4 + 3]; };
                int first = left, last = right;
                while (first < right && !alpha(first)) ++first;
                if (first == right) continue;
                while (!alpha(last - 1)) --last;
                occupied = true;
                damage.include({first, v, last, v + 1});
            }
            if (!occupied) continue;
            if (++tiles > affordable) return {Verdict::Invalid, {}, false, true};
            if (tiles > available) return {Verdict::Invalid};
        }
    }
    if (!tiles) return {Verdict::Invalid};

    auto surface = std::make_shared<color::Surface>(dw, dh);
    if (width == dw && height == dh) {
        surface->import_srgb8(bytes);
    } else {
        for (int v = damage.top; v < damage.bottom; ++v) {
            auto i = (std::size_t(v - y) * width + (damage.left - x)) * 4;
            for (int u = damage.left; u < damage.right; ++u, i += 4) {
                if (!bytes[i + 3]) continue;
                surface->set_pixel(u, v, color::from_srgb8({bytes[i], bytes[i+1], bytes[i+2], bytes[i+3]}));
            }
        }
    }
    // Only the completed surface crosses into the normal adoption history.
    const auto index = position == LayerPosition::AbovePaper ? 1u : layers_.layer_count();
    return add_layer({expected.layer, index, damage, std::move(surface)},
                     base + tiles * tile_bytes);
}

} // namespace slopigment::studio::core

namespace slopigment::studio::generation {
namespace {
constexpr color::Rgba16 white{65535, 65535, 65535, 65535};

bool inside(const LayerModel& layers, int x, int y) {
    return x >= 0 && y >= 0 && x < layers.width() && y < layers.height();
}
} // namespace

bool has_color(const core::Document& doc) noexcept {
    return doc.layers().has_color();
}

color::Rgba16 layer_pixel(const core::Document& doc, LayerId id, int x, int y) {
    if (id == LayerModel::paper_id)
        return inside(doc.layers(), x, y) ? white : color::Rgba16{};
    return doc.layer_pixels(id).pixel(x, y);
}

color::Rgba16 composite(const core::Document& doc, int x, int y) {
    return core::paper_pixel(doc.layers(), x, y);
}

color::Rgba16 chroma::composite_with_background(const core::Document& doc, int x, int y,
                                                color::Rgba16 background) {
    return core::paper_pixel(doc.layers(), x, y, background);
}

} // namespace slopigment::studio::generation
