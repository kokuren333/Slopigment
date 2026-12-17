// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "modules/color/module.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <stdexcept>

namespace slopigment::studio::core {

// Borrow on the document thread, reacquiring after a mutation. Pixels are
// premultiplied linear RGBA16 before visibility, opacity and paper. A file
// adapter can detach sparse tiles without flattening or reading a whole page.
class LayerPixels {
public:
    static constexpr int side = color::Surface::tile_side;
    static_assert(side == Canvas::side);
    using Tile = std::array<color::Rgba16, side * side>;

    LayerPixels(const LayerModel& layers, LayerId id)
        : LayerPixels(layers.layers_[layers.ink_index(id)]) {}
    [[nodiscard]] static LayerPixels at(const LayerModel& layers, std::size_t index) {
        if (!index || index >= layers.layer_count())
            throw std::invalid_argument("invalid editable layer index");
        return LayerPixels(layers.layers_[index]);
    }

    [[nodiscard]] bool is_color() const noexcept { return color_ != nullptr; }
    [[nodiscard]] std::size_t color_tile_count() const noexcept {
        return color_ ? color_->tile_count() : 0;
    }
    // Native storage only. Preserve the two tile types, even for an empty
    // color override, without including the undo copy of overwritten ink.
    // The referenced arrays live until the next mutation of this layer.
    void visit_storage(auto&& visit) const {
        ink_->visit_tiles([&](int x, int y, const Canvas::Tile& ink) {
            if (!color_ || !color_->tiles_.contains({x * side, y * side})) visit(x, y, ink);
        });
        if (color_) {
            for (const auto& [origin, tile] : color_->tiles_)
                visit(origin.first / side, origin.second / side, static_cast<const Tile&>(tile->pixels));
        }
    }
    [[nodiscard]] color::Rgba16 pixel(int x, int y) const noexcept {
        if (color_ && x >= 0 && y >= 0 && x < color_->width() && y < color_->height()) {
            const auto it = color_->tiles_.find({x - x % side, y - y % side});
            if (it != color_->tiles_.end())
                return it->second->pixels[static_cast<std::size_t>((y % side) * side + x % side)];
        }
        return {0, 0, 0, ink_->alpha(x, y)};
    }

    // As in Canvas::visit_tiles, indices are tile columns and rows. Each
    // nonempty tile is visited once. The const array is valid during the call.
    void visit_tiles(auto&& visit) const {
        if (color_) {
            for (const auto& [origin, tile] : color_->tiles_) {
                if (tile->nonempty)
                    visit(origin.first / side, origin.second / side,
                          static_cast<const Tile&>(tile->pixels));
            }
        }
        ink_->visit_tiles([&](int column, int row, const Canvas::Tile& ink) {
            if (color_ && color_->tiles_.contains({column * side, row * side})) return;
            Tile rgba{};
            bool any = false;
            for (std::size_t i = 0; i < ink.size(); ++i) {
                rgba[i].a = ink[i];
                any |= ink[i] != 0;
            }
            if (any) visit(column, row, static_cast<const Tile&>(rgba));
        });
    }

private:
    explicit LayerPixels(const LayerModel::Layer& layer)
        : ink_(layer.ink.get()), color_(layer.color.get()) {}
    const Canvas* ink_;
    const color::Surface* color_;
};

} // namespace slopigment::studio::core
