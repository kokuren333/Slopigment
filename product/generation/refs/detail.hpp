// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "product/generation/refs/refs.hpp"
#include <stdexcept>

namespace slopigment::studio::creative::refs_detail {
using Data = std::span<const std::uint8_t>;

inline std::size_t pixels(std::uint32_t width, std::uint32_t height) {
    if (!width || !height || width > reference_max_side || height > reference_max_side ||
        width > gui::png_pixel_limit / height)
        throw std::invalid_argument("invalid reference dimensions");
    return std::size_t(width) * height;
}

inline void clear_hidden(gui::RgbaImage& image) {
    for (std::size_t i = 0; i < image.rgba.size(); i += 4)
        if (!image.rgba[i+3]) image.rgba[i] = image.rgba[i+1] = image.rgba[i+2] = 0;
}

struct JpegInfo {
    unsigned width{}, height{}, orientation{1};
};
JpegInfo inspect_jpeg(Data bytes);
gui::RgbaImage decode(Data bytes, std::size_t remaining_pixels);

#ifdef SLOPIGMENT_REFS_JPEG
gui::RgbaImage decode_jpeg(Data bytes, unsigned width, unsigned height);
#endif
} // namespace slopigment::studio::creative::refs_detail
