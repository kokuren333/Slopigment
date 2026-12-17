// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "modules/color/module.hpp"
#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <vector>

namespace slopigment::studio::gui {
// Both encoded length and the inflated scanlines must fit the byte budget.
inline constexpr std::size_t png_byte_limit = 64u*1024u*1024u;
inline constexpr std::size_t png_pixel_limit = 4096u*4096u;

// Straight sRGB + linear alpha, row major. No implicit white matte.
struct RgbaImage {
    int width{}, height{};
    std::vector<std::uint8_t> rgba;
};
// Preserve all four input bytes, including RGB underneath zero alpha.
[[nodiscard]] std::vector<std::uint8_t> encode_rgba_png(
    std::span<const std::uint8_t> rgba, int width, int height);
[[nodiscard]] inline std::vector<std::uint8_t> encode_rgba_png(const RgbaImage& image) {
    return encode_rgba_png(image.rgba,image.width,image.height);
}
// 8-bit view. Use read_linear_rgba_png for lossless Studio readback.
RgbaImage read_rgba_png(std::span<const std::uint8_t> bytes);

// Studio working pixels, premultiplied linear sRGB. The file always has
// straight channels. Use sRGB8 only when it recovers every working sample,
// otherwise linear RGB16 with explicit primaries, transfer and 16-bit alpha.
struct LinearRgbaImage {
    int width{}, height{};
    std::vector<color::Rgba16> pixels;
};
[[nodiscard]] std::vector<std::uint8_t> encode_linear_rgba_png(const LinearRgbaImage&);
// Only the two explicitly tagged formats emitted by encode_linear_rgba_png.
[[nodiscard]] LinearRgbaImage read_linear_rgba_png(std::span<const std::uint8_t> bytes);

struct GrayImage {
    int width{}, height{};
    std::vector<std::uint16_t> gray; // white paper = 65535
};
// The grayscale inspector must never silently discard color or transparency.
struct RequiresRgba final : std::invalid_argument {
    RequiresRgba() : std::invalid_argument("PNG color or alpha requires an RGBA reader") {}
};
// The on-disk Studio profile preserves all 16 bits of the visible composite.
// Also accept 8-bit gray and losslessly representable opaque neutral RGB.
std::vector<std::uint8_t> encode_png(std::span<const std::uint16_t> gray, int width, int height);
GrayImage read_png(std::span<const std::uint8_t> bytes);
} // namespace slopigment::studio::gui
