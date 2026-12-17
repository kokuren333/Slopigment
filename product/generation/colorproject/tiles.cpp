// SPDX-License-Identifier: Apache-2.0
#include "product/generation/colorproject/tiles.hpp"
#include <algorithm>
#include <array>
#include <memory>
#include <utility>

namespace slopigment::studio::core {
// Private to the codec. This is the only place outside the paint engine
// that constructs color tile nodes. An unattached surface is filled alongside
// the ink canvas. No public mutable surface escapes into a live document.
class RasterBuilder {
    RasterSnapshot& raster_;
    LayerId id_;
    std::shared_ptr<color::Surface> surface_;
public:
    RasterBuilder(RasterSnapshot& raster, LayerId id, bool rgba)
        : raster_(raster), id_(id) {
        if (rgba) surface_ = std::make_shared<color::Surface>(raster.layers().width(),
                                                            raster.layers().height());
    }
    void add(int x, int y, const Canvas::Tile& ink) {
        raster_.insert_tile(id_, x, y, ink);
    }
    void add(int x, int y, const LayerPixels::Tile& pixels) {
        auto tile = std::make_unique<color::Surface::Tile>();
        tile->pixels = pixels;
        tile->nonempty = static_cast<std::size_t>(std::count_if(pixels.begin(), pixels.end(),
            [](color::Rgba16 p) { return p.a != 0; }));
        surface_->tiles_.emplace(color::Surface::Origin{x * Canvas::side, y * Canvas::side},
                                 std::move(tile));
    }
    void import_srgb8(project::wire::Bytes bytes) { surface_->import_srgb8(bytes); }
    void finish() {
        if (surface_) raster_.layers_.set_color(id_, std::move(surface_));
    }
    static void seal(RasterSnapshot& copy, Target target) { copy.source_ = target; }
};
} // namespace slopigment::studio::core

namespace slopigment::studio::slpj::detail {
using namespace project::wire;
static_assert(max_color_tiles == color::Surface::max_tiles);
static_assert(color_tile_bytes == sizeof(core::LayerPixels::Tile));

core::RasterSnapshot copy_mixed(const core::Document& doc) {
    const auto& model = doc.layers();
    std::array<LayerModel::InitialLayer, project::max_layers> metadata{};
    const auto count = model.layer_count() - 1;
    for (std::size_t i = 0; i < count; ++i) {
        const auto info = model.layer_at(i + 1);
        metadata[i] = {info, model.name(info.id)};
    }
    core::RasterSnapshot copy(model.width(), model.height(), std::span{metadata}.first(count),
                              model.selected_id(), model.last_layer_id(), doc.dpi());
    for (std::size_t i = 0; i < count; ++i) {
        const auto id = metadata[i].info.id;
        if (doc.locked(id)) copy.lock_layer(id);
        const auto source = core::LayerPixels::at(model, i + 1);
        core::RasterBuilder builder(copy, id, source.is_color());
        source.visit_storage([&](int x, int y, const auto& tile) { builder.add(x, y, tile); });
        builder.finish();
    }
    core::RasterBuilder::seal(copy, doc.target());
    return copy;
}

void import_color(core::RasterSnapshot& raster, LayerId id, Bytes plane) {
    core::RasterBuilder builder(raster,id,true);
    builder.import_srgb8(plane);
    builder.finish();
}

void restore_mixed(const Index& index, core::RasterSnapshot& output) {
    const auto& model = output.layers();
    for (std::size_t i = 0; i < index.count; ++i) {
        const auto id = index.layers[i].info.id;
        if (index.locked[i]) output.lock_layer(id);
        core::RasterBuilder builder(output, id, index.color[i]);
        auto bytes = index.data[i];
        // inspect_native has verified all lengths, order, checksums and RGB <= A.
        while (!bytes.empty()) {
            std::uint16_t x{}, y{};
            std::uint32_t size{};
            read(bytes, x);
            read(bytes, y);
            read(bytes, size);
            const auto shape = extent(model.width(), model.height(), x, y);
            if (size == shape.bytes()) {
                Canvas::Tile tile{};
                for (int v = 0; v < shape.h; ++v)
                    for (int u = 0; u < shape.w; ++u)
                        read(bytes, tile[static_cast<std::size_t>(v * side + u)]);
                builder.add(x, y, tile);
            } else {
                core::LayerPixels::Tile tile{};
                for (int v = 0; v < shape.h; ++v)
                    for (int u = 0; u < shape.w; ++u) {
                        auto& p = tile[static_cast<std::size_t>(v * side + u)];
                        read(bytes, p.r);
                        read(bytes, p.g);
                        read(bytes, p.b);
                        read(bytes, p.a);
                    }
                builder.add(x, y, tile);
            }
            bytes = bytes.subspan(checksum_bytes);
        }
        builder.finish();
    }
}
} // namespace slopigment::studio::slpj::detail
