// SPDX-License-Identifier: Apache-2.0
#include "product/slpj/module.hpp"
#include "modules/project/wire.hpp"
#ifdef SLOPIGMENT_COLORPROJECT
#include "product/generation/colorproject/tiles.hpp"
#endif
#include <type_traits>
#include <algorithm>
#include <limits>
#include <new>
#include <stdexcept>
#include <utility>

namespace slopigment::studio::slpj {
namespace {
using namespace project::wire;
using RgbaTile = core::LayerPixels::Tile;
struct TileRef {
    int x, y;
    const Canvas::Tile* ink{};
    const RgbaTile* color{};
};

void write_tile(Buffer& out, Shape shape, TileRef tile) {
    const auto start = out.size();
    write(out, static_cast<std::uint16_t>(tile.x));
    write(out, static_cast<std::uint16_t>(tile.y));
    write(out, shape.bytes() * (tile.color ? 4u : 1u));
    for (int y = 0; y < shape.h; ++y)
        for (int x = 0; x < shape.w; ++x) {
            const auto i = static_cast<std::size_t>(y * side + x);
            if (tile.ink) write(out, (*tile.ink)[i]);
            else {
                const auto p = (*tile.color)[i];
                write(out, p.r);
                write(out, p.g);
                write(out, p.b);
                write(out, p.a);
            }
        }
    write(out, checksum(Bytes{out}.subspan(start)));
}

bool fits(std::uint32_t width, std::uint32_t height, std::size_t count, Limits limits) {
    const auto padded = [](std::uint32_t n) { return std::uint64_t{(n + side - 1) / side} * side; };
    return width <= limits.side && height <= limits.side &&
           std::uint64_t{width} * height <= limits.pixels &&
           count <= std::min(project::max_layers, limits.layers) &&
           padded(width) * padded(height) * count <= limits.padded_pixels;
}

struct Layout {
    std::array<std::uint32_t, project::max_layers> tiles{};
    std::uint32_t count{}, largest{};
    std::uint64_t bytes{};
};

Error measure(const LayerModel& model, Limits limits, Layout& layout) {
    if (model.layer_count() < 2) return Error::InvalidLayer;
    const auto count = model.layer_count() - 1;
    const int width = model.width(), height = model.height();
    if (!fits(width, height, count, limits)) return Error::LimitExceeded;
    const auto budget = tile_limit(limits.tile_bytes);
    std::size_t units = 0, colors = 0;
    layout.bytes = header_size + layer_size * count + checksum_bytes;
    for (std::size_t i = 0; i < count; ++i) {
        const auto id = model.layer_at(i+1).id;
        const auto name = model.name(id);
        if (name.size() > project::max_name_bytes) return Error::LimitExceeded;
        layout.bytes += name.size();
        const auto pixels = core::LayerPixels::at(model, i+1);
        colors += pixels.color_tile_count();
        if (colors > max_color_tiles) return Error::LimitExceeded;
        pixels.visit_storage([&](int x, int y, const auto& tile) {
            constexpr auto cost = sizeof(tile) / Canvas::tile_bytes();
            units += cost;
            ++layout.tiles[i];
            layout.bytes += tile_overhead + cost * extent(width, height, x, y).bytes();
        });
        if (units > budget || layout.bytes > std::min(limits.file_bytes, project::max_bytes))
            return Error::LimitExceeded;
        layout.count += layout.tiles[i];
        layout.largest = std::max(layout.largest, layout.tiles[i]);
    }
    return Error::None;
}

Error serialize(const auto& source, Target target, std::uint64_t project_id, Buffer& destination,
                Limits limits, project::Structure features) noexcept try {
    if (features != project::Structure::Raster) return Error::Unsupported;
    if (!project_id || project_id == target.document) return Error::InvalidProjectId;
    const auto& model = source.layers();
    Layout layout;
    if (auto e = measure(model, limits, layout); e != Error::None) return e;
    const auto count = model.layer_count() - 1;
    const int width = model.width(), height = model.height();

    Buffer out;
    out.reserve(static_cast<std::size_t>(layout.bytes));
    out.insert(out.end(), magic.begin(), magic.end());
    write(out, model.has_color() ? color_version : format_version);
    write(out, model.has_color() ? mixed_rgba16 : black_alpha16);
    write(out, fixed_white);
    write(out, static_cast<std::uint32_t>(width));
    write(out, static_cast<std::uint32_t>(height));
    write(out, source.dpi());
    write(out, static_cast<std::uint32_t>(count));
    write(out, model.selected_id());
    write(out, model.last_layer_id());
    write(out, project_id);
    write(out, side);
    write(out, std::uint16_t{0});
    write(out, layout.count);

    std::vector<TileRef> order;
    order.reserve(layout.largest);
    for (std::size_t i = 1; i <= count; ++i) {
        const auto info = model.layer_at(i);
        const auto name = model.name(info.id);
        const auto pixels = core::LayerPixels::at(model, i);
        write(out, info.id);
        write(out, static_cast<std::uint16_t>(info.visible | (source.locked(info.id) ? 2 : 0) |
                                              (pixels.is_color() ? color_flag : 0)));
        write(out, info.opacity);
        write(out, static_cast<std::uint32_t>(name.size()));
        write(out, layout.tiles[i-1]);
        out.insert(out.end(), name.begin(), name.end());
        order.clear();
        pixels.visit_storage([&](int x, int y, const auto& tile) {
            if constexpr (std::is_same_v<decltype(tile), const Canvas::Tile&>)
                order.push_back({x, y, &tile});
            else order.push_back({x, y, nullptr, &tile});
        });
        std::sort(order.begin(), order.end(), [](TileRef a, TileRef b) {
            return a.y == b.y ? a.x < b.x : a.y < b.y;
        });
        for (auto t : order) write_tile(out, extent(width, height, t.x, t.y), t);
    }
    write(out, checksum(out));
    destination.swap(out);
    return Error::None;
} catch (const std::bad_alloc&) {
    return Error::OutOfMemory;
} catch (const std::length_error&) {
    return Error::LimitExceeded;
}

// V1 stores straight RGBA8. Test reversibility before allocating any layer,
// including hidden RGB at alpha 0 and very faint nonblack components.
Error inspect_legacy(Index& index, Limits limits) {
    auto remaining = tile_limit(limits.tile_bytes);
    std::size_t colors = 0;
    const int width = static_cast<int>(index.width), height = static_cast<int>(index.height);
    for (std::size_t i = 0; i < index.count; ++i) {
        const auto plane = index.data[i];
        std::size_t tiles = 0;
        bool colored = false;
        for (int y = 0; y < height; y += side) {
            for (int x = 0; x < width; x += side) {
                bool occupied = false;
                for (int v = y; v < std::min(height, y + side); ++v) {
                    auto offset = static_cast<std::size_t>(v * width + x) * 4;
                    for (int u = x; u < std::min(width, x + side); ++u, offset += 4) {
                        const auto a = plane[offset + 3];
                        occupied |= a != 0;
                        if (!plane[offset] && !plane[offset+1] && !plane[offset+2]) continue;
#ifdef SLOPIGMENT_COLORPROJECT
                        const color::Srgba8 p{plane[offset],plane[offset+1],plane[offset+2],a};
                        if (color::to_srgb8(color::from_srgb8(p)) != p) return Error::Unsupported;
                        colored = true;
#else
                        return Error::Unsupported;
#endif
                    }
                }
                if (occupied && ++tiles > remaining) return Error::LimitExceeded;
            }
        }
        index.color[i] = colored;
        if (colored && (colors += tiles) > max_color_tiles) return Error::LimitExceeded;
        const auto cost = (colored ? 4u : 1u) * tiles;
        if (cost > remaining) return Error::LimitExceeded;
        remaining -= cost;
    }
    return Error::None;
}

void restore_legacy(const Index& index, core::RasterSnapshot& output) {
    const int width = output.layers().width(), height = output.layers().height();
    for (std::size_t i = 0; i < index.count; ++i) {
        const auto id = index.layers[i].info.id;
        const auto plane = index.data[i];
#ifdef SLOPIGMENT_COLORPROJECT
        if (index.color[i]) {
            detail::import_color(output,id,plane);
            continue;
        }
#endif
        for (int y = 0; y < height; y += side) {
            for (int x = 0; x < width; x += side) {
                Canvas::Tile tile{};
                bool ink = false;
                for (int v = y; v < std::min(height, y + side); ++v) {
                    auto offset = static_cast<std::size_t>(v * width + x) * 4;
                    for (int u = x; u < std::min(width, x + side); ++u, offset += 4) {
                        const auto a = plane[offset + 3];
                        ink |= a != 0;
                        tile[static_cast<std::size_t>((v - y) * side + u - x)] =
                            static_cast<std::uint16_t>(a * 257u);
                    }
                }
                if (ink) output.insert_tile(id, x / side, y / side, tile);
            }
        }
    }
}

void restore_v2(const Index& index, core::RasterSnapshot& output) {
    const int width = static_cast<int>(index.width), height = static_cast<int>(index.height);
    for (std::size_t i = 0; i < index.count; ++i) {
        const auto id = index.layers[i].info.id;
        if (index.locked[i]) output.lock_layer(id);
        auto bytes = index.data[i];
        while (!bytes.empty()) {
            // inspect_native already checked the exact extent, length, order and CRC.
            std::uint16_t x{}, y{};
            read(bytes, x);
            read(bytes, y);
            bytes = bytes.subspan(4);
            const auto shape = extent(width, height, x, y);
            Canvas::Tile tile{};
            for (int v = 0; v < shape.h; ++v)
                for (int u = 0; u < shape.w; ++u)
                    read(bytes, tile[static_cast<std::size_t>(v * side + u)]);
            bytes = bytes.subspan(checksum_bytes);
            output.insert_tile(id, x, y, tile);
        }
    }
}
} // namespace

Error freeze(const core::Document& doc, std::optional<core::RasterSnapshot>& output,
             Limits limits) noexcept try {
    if (doc.drawing()) return Error::Busy;
    Layout layout;
    if (auto e = measure(doc.layers(), limits, layout); e != Error::None) return e;
    static_assert(std::is_nothrow_move_assignable_v<core::RasterSnapshot>);
    if (doc.layers().has_color()) {
#ifdef SLOPIGMENT_COLORPROJECT
        output = detail::copy_mixed(doc);
#else
        return Error::Unsupported;
#endif
    } else output = doc.snapshot(limits.tile_bytes);
    return Error::None;
} catch (const std::bad_alloc&) {
    return Error::OutOfMemory;
} catch (const std::length_error&) {
    return Error::LimitExceeded;
} catch (const std::invalid_argument&) {
    return Error::InvalidRequest;
}

Error encode(const core::Document& document, std::uint64_t project_id, Buffer& output,
             Limits limits, project::Structure features) noexcept {
    if (document.drawing()) return Error::Busy;
    return serialize(document, document.target(), project_id, output, limits, features);
}

Error encode(const core::RasterSnapshot& raster, std::uint64_t project_id, Buffer& output,
             Limits limits, project::Structure features) noexcept {
    return serialize(raster, raster.source(), project_id, output, limits, features);
}

namespace {
Error can_replace(const Opened& destination, std::uint64_t fresh_document) {
    if (destination.session) {
        const auto& active = destination.session->document();
        if (active.drawing()) return Error::Busy;
        if (fresh_document == active.target().document) return Error::Stale;
    }
    return fresh_document ? Error::None : Error::InvalidRequest;
}

Error restore(Bytes input, std::uint64_t fresh_document, std::uint64_t revision,
              Opened& destination, Limits limits, integration::SessionOptions options,
              bool skip_project_id = false) noexcept try {
    if (revision == std::numeric_limits<std::uint64_t>::max()) return Error::LimitExceeded;
    Index index;
    const auto limit = std::min(limits.file_bytes, project::max_bytes);
    if (auto e = inspect(input, index, limit, limits.tile_bytes); e != Error::None) return e;
    if (!fits(index.width, index.height, index.count, limits)) return Error::LimitExceeded;
    if (index.project_id == fresh_document) {
        if (!skip_project_id) return Error::InvalidProjectId;
        if (fresh_document == UINT64_MAX) return Error::LimitExceeded;
        ++fresh_document;
    }
    if (index.rgba) {
        if (auto e = inspect_legacy(index, limits); e != Error::None) return e;
    }
    core::RasterSnapshot raster(static_cast<int>(index.width), static_cast<int>(index.height),
        std::span{index.layers}.first(index.count), index.selected_id, index.last_layer_id, index.dpi, revision);
    if (index.rgba) {
        restore_legacy(index, raster);
    } else if (std::ranges::any_of(std::span{index.color}.first(index.count), [](bool color) { return color; })) {
#ifdef SLOPIGMENT_COLORPROJECT
        detail::restore_mixed(index, raster);
#else
        return Error::Unsupported;
#endif
    } else {
        restore_v2(index, raster);
    }
    auto session = std::make_unique<integration::Session>(fresh_document, std::move(raster), options);
    destination = {index.project_id, std::move(session)};
    return Error::None;
} catch (const std::bad_alloc&) {
    return Error::OutOfMemory;
} catch (const std::length_error&) {
    return Error::LimitExceeded;
} catch (const std::invalid_argument&) {
    return Error::InvalidRequest;
}
} // namespace

Error open(Bytes input, std::uint64_t fresh_document, Opened& destination,
           Limits limits, integration::SessionOptions options) noexcept {
    if (auto e = can_replace(destination, fresh_document); e != Error::None) return e;
    return restore(input, fresh_document, 0, destination, limits, options);
}

Error open_next(Bytes input, std::uint64_t last, Opened& destination,
                Limits limits, integration::SessionOptions options) noexcept {
    if (destination.session && destination.session->document().target().document > last)
        return Error::Stale;
    if (last == UINT64_MAX) return Error::LimitExceeded;
    if (auto e = can_replace(destination, last + 1); e != Error::None) return e;
    return restore(input, last + 1, 0, destination, limits, options, true);
}

Error open_file(const project::Binding& binding, project::Source from, Opened& destination,
                Limits limits, integration::SessionOptions options) noexcept try {
    if (auto e = can_replace(destination, binding.document); e != Error::None) return e;
    if (from == project::Source::Empty) return Error::InvalidRequest;
    auto storage = std::make_unique<project::Session>();
    auto bounded = binding;
    bounded.byte_limit = std::min(binding.byte_limit, limits.file_bytes);
    Buffer payload;
    if (auto e = storage->open_payload(bounded, from, payload); e != Error::None) return e;
    const auto state = storage->status();
    const auto revision = from == project::Source::Saved ? state.saved : state.recovery;
    if (!revision) return Error::Stale;
    if (auto e = restore(payload, binding.document, *revision, destination, limits, options);
        e != Error::None) return e;
    destination.storage = std::move(storage);
    return Error::None;
} catch (const std::bad_alloc&) {
    return Error::OutOfMemory;
} catch (const std::length_error&) {
    return Error::LimitExceeded;
}

Error capture(const project::Session& storage, const core::RasterSnapshot& raster,
              project::Snapshot& output, Limits limits, project::Structure features) noexcept {
    if (auto e = storage.check_capture(raster.source(), raster.layers().last_layer_id(), limits.file_bytes);
        e != Error::None) return e;
    Buffer payload;
    if (auto e = encode(raster, storage.status().project_id, payload, limits, features);
        e != Error::None) return e;
    return storage.capture_native(std::move(payload), raster.source(), output);
}

} // namespace slopigment::studio::slpj
