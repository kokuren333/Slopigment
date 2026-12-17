// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "product/gui/export.hpp"
#include <stdexcept>

namespace slopigment::studio::gui::layerio {
// Only messages produced by this adapter may be shown by the file dialog.
struct ExportError final : std::invalid_argument {
    explicit ExportError(std::u8string_view message)
        : std::invalid_argument(std::string(message.begin(),message.end())) {}
};

struct Tile {
    int x, y, width, height;
    std::vector<color::Rgba16> pixels;
};
struct Plane {
    LayerInfo info;
    std::u8string name;
    std::optional<Canvas> ink;
    std::vector<Tile> tiles;
};

struct PsdLayers {
    int width, height;
    psd::MergedImage merged;
    std::vector<psd::DecodedLayer> layers;
    [[nodiscard]] std::vector<std::uint8_t> encode() const;
    [[nodiscard]] bool matches(const psd::ImportedPsd&) const;
};

enum class Output { Png, Psd };
// No borrowed views, mutable canvases, duplicate sessions or history.
// Capture on the document thread. Expand and encode on the file worker.
struct Frozen {
    int width, height;
    bool has_color;
    Output output;
    std::vector<Plane> layers;
    [[nodiscard]] LinearRgbaImage flatten() &&;
    [[nodiscard]] PsdLayers expand() &&;
};
[[nodiscard]] Frozen capture(const core::Document&, Output);
} // namespace slopigment::studio::gui::layerio
