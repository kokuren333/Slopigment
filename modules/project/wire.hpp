// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "modules/project/module.hpp"
#include <algorithm>
#include <concepts>

// Shared primitives for the project payloads and recovery envelope.
namespace slopigment::studio::project::wire {
using Bytes = std::span<const std::uint8_t>;
inline constexpr std::array<std::uint8_t, 4> magic{'S', 'L', 'P', 'J'};
inline constexpr std::uint8_t fixed_white = 1;
inline constexpr std::size_t checksum_bytes = 4;
std::uint32_t checksum(Bytes bytes) noexcept;

// Little-endian integers only. The cursor always denotes the unread suffix.
template<std::unsigned_integral T>
bool read(Bytes& bytes, T& value) {
    if (bytes.size() < sizeof(T)) return false;
    std::uint64_t bits = 0;
    for (std::size_t i = 0; i < sizeof(T); ++i)
        bits |= std::uint64_t{bytes[i]} << (8 * i);
    value = static_cast<T>(bits);
    bytes = bytes.subspan(sizeof(T));
    return true;
}

template<std::unsigned_integral T>
void write(std::vector<std::uint8_t>& bytes, T value) {
    for (std::size_t i = 0; i < sizeof(T); ++i)
        bytes.push_back(static_cast<std::uint8_t>(value >> (8 * i)));
}

constexpr std::uint8_t black_alpha16 = 2;
constexpr std::uint8_t mixed_rgba16 = 3;
constexpr std::uint16_t color_flag = 4;
constexpr std::size_t max_color_tiles = 4096;
constexpr std::size_t color_tile_bytes = 4 * Canvas::tile_bytes();
constexpr std::uint16_t side = 64;
static_assert(Canvas::side == side && Canvas::tile_bytes() == 8192);
constexpr std::size_t header_size = 56, layer_size = 20, tile_overhead = 12;

inline std::size_t tile_limit(std::size_t tile_bytes) {
    return std::min(tile_bytes, std::size_t{512} * 1024 * 1024) / Canvas::tile_bytes();
}

// Only the in-bounds samples of right and bottom tiles are on the wire.
struct Shape {
    int w, h;
    std::uint32_t bytes() const { return static_cast<std::uint32_t>(w * h * 2); }
};

inline Shape extent(int width, int height, int column, int row) {
    return {std::min<int>(side, width - column * side),
            std::min<int>(side, height - row * side)};
}

// Fixed-capacity borrowed views. No names, tile maps or Sessions allocated
// until the complete record and both kinds of checksums have been validated.
struct Index {
    std::uint32_t width{}, height{}, dpi{}, count{};
    LayerId selected_id{}, last_layer_id{};
    std::uint64_t project_id{};
    std::array<LayerModel::InitialLayer, project::max_layers> layers{};
    std::array<Bytes, project::max_layers> data{};
    std::array<bool, project::max_layers> locked{};
    std::array<bool, project::max_layers> color{};
    bool rgba{}; // v1 straight RGBA8 planes only
};

Error inspect(Bytes bytes, Index& index, std::size_t limit, std::size_t tile_bytes) noexcept;
Error inspect_native(Bytes bytes, Index& index, std::size_t limit, std::size_t tile_bytes) noexcept;

// The file service requests a checked summary for records it does not open.
Error parse(Bytes bytes, Project& project, std::size_t limit, bool materialize = true);
bool storage_available() noexcept;
} // namespace slopigment::studio::project::wire
