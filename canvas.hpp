// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <unordered_map>

namespace slopigment {
namespace studio::core { class SelectionEdit; }
struct Sample {
    int x{}, y{};
    std::uint16_t pressure{}; // normalized to 0..65535
    bool contact{};
};

class Canvas {
public:
    static constexpr int max_radius = 1024;
    static constexpr int side = 64;
    using Tile = std::array<std::uint16_t, side * side>;
    Canvas(int width, int height);
    void dab(Sample sample, int radius);
    [[nodiscard]] std::uint16_t alpha(int x, int y) const;
    [[nodiscard]] auto tile_count() const { return tiles_.size(); }
    [[nodiscard]] static constexpr std::size_t tile_bytes() { return sizeof(Tile); }

    // Borrow allocated tiles only, in unspecified order. Coordinates are tile
    // indices, not pixels. Do not modify the canvas during the visit.
    void visit_tiles(auto&& visit) const {
        const int columns = (width_ + side - 1) / side;
        for (const auto& [id, pixels] : tiles_)
            visit(id % columns, id / columns, pixels);
    }

private:
    friend class Stroke;
    friend class studio::core::SelectionEdit;
    friend class LayerModel;
    void insert_tile(int column, int row, const Tile& pixels);
    int width_, height_;
    std::unordered_map<int, Tile> tiles_;
    bool inside(int x, int y) const;
    int key(int x, int y) const;
    static std::size_t offset(int x, int y) {
        return static_cast<std::size_t>((y % side) * side + x % side);
    }
    static std::uint16_t over(std::uint16_t dst, std::uint16_t src) {
        // Exact round(product / 65535). With v = product + 32768,
        // floor((v - 1) / 65535) = (v + floor(v / 65536)) >> 16.
        // Even the largest sum (product = 65535^2) fits in 32 bits.
        const auto v = (65535u - dst) * src + 32768u;
        return static_cast<std::uint16_t>(dst + ((v + (v >> 16)) >> 16));
    }
};
} // namespace slopigment
