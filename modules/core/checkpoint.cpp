// SPDX-License-Identifier: Apache-2.0
#include "modules/core/checkpoint.hpp"
#include <algorithm>
#include <array>
#include <fstream>
#include <limits>
#include <random>
#include <set>
#include <string_view>
#include <type_traits>

namespace slopigment::studio::core {

// Adapted from Studio colorproject's detached RasterBuilder. It is private to
// this codec; only validated tile records are attached to the imported stack.
class RasterBuilder {
public:
    RasterBuilder(RasterSnapshot& raster, LayerId id, bool rgba, ColorCapacity capacity) : raster_(raster), id_(id) {
        if (rgba)
            surface_.reset(new color::Surface(raster.layers().width(), raster.layers().height(),
                max_color_tiles(capacity), color::Surface::DocumentOnly::Extended));
    }
    void add(int x, int y, const Canvas::Tile& ink) { raster_.insert_tile(id_, x, y, ink); }
    void add(int x, int y, const LayerPixels::Tile& pixels) {
        auto tile = std::make_unique<color::Surface::Tile>();
        tile->pixels = pixels;
        tile->nonempty = static_cast<std::size_t>(std::count_if(pixels.begin(), pixels.end(),
            [](color::Rgba16 p) { return p.a != 0; }));
        surface_->tiles_.emplace(color::Surface::Origin{x * Canvas::side, y * Canvas::side},
                                 std::move(tile));
    }
    void finish() {
        if (surface_) raster_.layers_.set_color(id_, std::move(surface_));
    }
private:
    RasterSnapshot& raster_;
    LayerId id_;
    std::shared_ptr<color::Surface> surface_;
};

namespace checkpoint {
namespace {
constexpr std::array<std::uint8_t, 8> magic{'S','L','C','R',1,0,0,0};
constexpr std::size_t max_layers = 1024, max_name = 4096;
constexpr std::size_t byte_limit(ColorCapacity capacity) noexcept {
    return capacity == ColorCapacity::A4Dense ? 288u * 1024 * 1024 : max_bytes;
}
constexpr std::size_t tile_limit(ColorCapacity capacity) noexcept {
    return (capacity == ColorCapacity::A4Dense ? 288u : 256u) * 1024 * 1024;
}
constexpr int side = LayerPixels::side;
constexpr std::uint8_t visible = 1, locked = 2, rgba = 4;

[[noreturn]] void invalid(const char* message) { throw std::invalid_argument(message); }
template<class Sink> struct Writer {
    Sink sink;
    std::size_t remaining;
    std::array<std::uint8_t, 64u * 1024> block;
    std::size_t used{};
    void flush() {
        if (used) {
            sink(std::span{block}.first(used));
            used = 0;
        }
    }
    void reserve_bytes(std::size_t n) {
        if (n > remaining) throw std::length_error("SLCR byte limit");
        if (n > block.size() - used) flush();
        remaining -= n;
    }
    void put(std::uint64_t x, unsigned n) {
        reserve_bytes(n);
        for (unsigned i = 0; i < n; ++i) block[used++] = static_cast<std::uint8_t>(x >> (8*i));
    }
    void bytes(std::span<const std::uint8_t> data) {
        // Names and the magic word are individually much smaller than one block.
        if (data.size() > block.size()) throw std::logic_error("oversized SLCR wire field");
        reserve_bytes(data.size());
        std::copy(data.begin(), data.end(), block.begin() + used);
        used += data.size();
    }
    void pixel(std::uint16_t a) { put(a, 2); }
    void pixel(color::Rgba16 p) {
        reserve_bytes(8);
        for (const auto word : {p.r, p.g, p.b, p.a}) {
            block[used++] = static_cast<std::uint8_t>(word);
            block[used++] = static_cast<std::uint8_t>(word >> 8);
        }
    }
};
struct Reader {
    std::span<const std::uint8_t> data;
    auto take(std::size_t n) {
        if (n > data.size()) invalid("truncated SLCR");
        const auto result = data.first(n);
        data = data.subspan(n);
        return result;
    }
    std::uint64_t get(unsigned n) {
        const auto part = take(n);
        std::uint64_t value{};
        for (unsigned i = 0; i < n; ++i) value |= std::uint64_t{part[i]} << (8*i);
        return value;
    }
    std::uint16_t word() { return static_cast<std::uint16_t>(get(2)); }
};
struct Shape { int w, h; };
Shape extent(int width, int height, int column, int row) {
    if (column >= (width + side - 1)/side || row >= (height + side - 1)/side)
        invalid("SLCR tile out of bounds");
    return {std::min(side, width - column*side), std::min(side, height - row*side)};
}

void reserve_tile(std::size_t& storage, bool color, ColorCapacity capacity) {
    const auto added = color ? sizeof(LayerPixels::Tile) : sizeof(Canvas::Tile);
    if (added > tile_limit(capacity) - storage) throw std::length_error("SLCR tile storage limit");
    storage += added;
}

void validate_path(const std::filesystem::path& path) {
    if (path.extension() != ".slcr") invalid("expected .slcr path");
}

struct Stage {
    std::filesystem::path dir;
    explicit Stage(const std::filesystem::path& parent) {
        std::random_device random;
        for (unsigned i = 0; i < 16; ++i) {
            auto candidate = parent / (".slcr-stage-" + std::to_string(random()) + "-" +
                                        std::to_string(random()));
            if (std::filesystem::create_directory(candidate)) {
                dir = std::move(candidate);
                return;
            }
        }
        throw std::runtime_error("could not reserve SLCR staging directory");
    }
    ~Stage() {
        std::error_code ec;
        std::filesystem::remove(dir / "pending", ec);
        std::filesystem::remove(dir, ec);
    }
};
std::size_t packed_size(const Document& doc, ColorCapacity capacity) {
    if (doc.drawing()) throw std::logic_error("cannot checkpoint an in-progress stroke");
    const auto& model = doc.layers();
    const auto count = model.layer_count() - 1;
    if (!count || count > max_layers) throw std::length_error("SLCR layer limit");
    if (doc.target().revision == std::numeric_limits<std::uint64_t>::max())
        invalid("SLCR revision exhausted");
    // Preflight both budgets and obtain the exact wire size. The file sink
    // does not allocate that size, and validation precedes opening staging.
    const auto limit = byte_limit(capacity);
    std::size_t packed = 42, tile_storage = 0, color_tiles = 0;
    const auto add_packed = [&](std::size_t amount) {
        if (amount > limit - packed) throw std::length_error("SLCR byte limit");
        packed += amount;
    };
    for (std::size_t i = 1; i <= count; ++i) {
        const auto id = model.layer_at(i).id;
        const auto name_size = model.name(id).size();
        if (name_size > max_name) throw std::length_error("SLCR name limit");
        add_packed(17 + name_size);
        doc.layer_pixels(id).visit_storage([&](int column, int row, const auto& tile) {
            constexpr bool color = std::is_same_v<std::remove_cvref_t<decltype(tile)>, LayerPixels::Tile>;
            if (color && ++color_tiles > max_color_tiles(capacity))
                throw std::length_error("SLCR color tile limit");
            reserve_tile(tile_storage, color, capacity);
            const auto [w, h] = extent(model.width(), model.height(), column, row);
            add_packed(5 + static_cast<std::size_t>(w*h)*(color ? 8 : 2));
        });
    }
    return packed;
}

void emit(const Document& doc, std::size_t packed, auto sink) {
    const auto& model = doc.layers();
    const auto count = model.layer_count() - 1;
    Writer<decltype(sink)> out{std::move(sink), packed};
    out.bytes(magic);
    out.put(model.width(), 2); out.put(model.height(), 2);
    out.put(doc.dpi(), 4); out.put(doc.target().revision, 8);
    out.put(model.selected_id(), 8); out.put(model.last_layer_id(), 8); out.put(count, 2);
    for (std::size_t i = 1; i <= count; ++i) {
        const auto info = model.layer_at(i);
        const auto name = model.name(info.id);
        const auto pixels = doc.layer_pixels(info.id);
        out.put(info.id, 8);
        out.put((info.visible ? visible : 0) | (doc.locked(info.id) ? locked : 0) |
                (pixels.is_color() ? rgba : 0), 1);
        out.put(info.opacity, 2); out.put(name.size(), 2);
        out.bytes({reinterpret_cast<const std::uint8_t*>(name.data()), name.size()});
        struct TileRef {
            int column, row;
            std::variant<const Canvas::Tile*, const LayerPixels::Tile*> pixels;
        };
        std::vector<TileRef> tiles;
        pixels.visit_storage([&](int column, int row, const auto& tile) {
            tiles.push_back({column, row, &tile});
        });
        // Canvas uses hash iteration internally. Serialize in stable row-major order.
        std::ranges::sort(tiles, {}, [](const TileRef& t) { return std::pair{t.row, t.column}; });
        out.put(tiles.size(), 4);
        for (const auto& [column, row, tile] : tiles) {
            const auto [w, h] = extent(model.width(), model.height(), column, row);
            out.put(column, 2); out.put(row, 2); out.put(tile.index(), 1);
            std::visit([&](auto ptr) {
                for (int y = 0; y < h; ++y)
                    for (int x = 0; x < w; ++x)
                        out.pixel((*ptr)[static_cast<std::size_t>(y*side + x)]);
            }, tile);
        }
    }
    if (out.remaining) throw std::logic_error("inconsistent SLCR wire length");
    out.flush();
}
} // namespace

std::vector<std::uint8_t> encode(const Document& doc, ColorCapacity capacity) {
    const auto packed = packed_size(doc, capacity);
    std::vector<std::uint8_t> bytes;
    bytes.reserve(packed);
    emit(doc, packed, [&](auto block) { bytes.insert(bytes.end(), block.begin(), block.end()); });
    return bytes;
}

std::unique_ptr<Document> decode(std::span<const std::uint8_t> bytes, std::uint64_t fresh_id,
                                 HistoryLimits limits, ColorCapacity capacity) {
    if (bytes.size() > byte_limit(capacity)) throw std::length_error("SLCR byte limit");
    Reader in{bytes};
    if (!std::ranges::equal(in.take(magic.size()), magic)) invalid("not SLCR v1");
    const int width = in.word(), height = in.word();
    if (!width || !height || width > color::Surface::max_side || height > color::Surface::max_side)
        invalid("SLCR canvas dimensions");
    const auto dpi = static_cast<std::uint32_t>(in.get(4));
    const auto revision = in.get(8), selected = in.get(8), last = in.get(8);
    const auto count = in.word();
    if (!count || count > max_layers || revision == std::numeric_limits<std::uint64_t>::max() || !fresh_id)
        invalid("SLCR document metadata");

    struct LayerRecord { std::uint8_t flags; std::span<const std::uint8_t> tiles; };
    std::vector<LayerModel::InitialLayer> metadata;
    std::vector<LayerRecord> records;
    metadata.reserve(count); records.reserve(count);
    std::size_t color_tiles = 0, tile_storage = 0;
    for (unsigned i = 0; i < count; ++i) {
        const auto id = in.get(8);
        const auto flags = static_cast<std::uint8_t>(in.get(1));
        if (flags & ~(visible | locked | rgba)) invalid("SLCR layer flags");
        const auto opacity = in.word(), name_len = in.word();
        if (name_len > max_name) invalid("SLCR name limit");
        const auto name = in.take(name_len);
        metadata.push_back({{id, bool(flags & visible), opacity},
                            {reinterpret_cast<const char*>(name.data()), name.size()}});
        const auto n = in.get(4);
        const auto max_tiles = ((width + side - 1)/side) * ((height + side - 1)/side);
        if (n > static_cast<unsigned>(max_tiles) || n > in.data.size()/7)
            invalid("SLCR tile count");
        const auto first = in.data;
        std::set<std::pair<int, int>> used;
        for (std::uint64_t j = 0; j < n; ++j) {
            const int column = in.word(), row = in.word();
            const auto kind = in.get(1);
            const auto [w, h] = extent(width, height, column, row);
            if (!used.emplace(column, row).second) invalid("SLCR duplicate tile");
            if (kind == 0) {
                reserve_tile(tile_storage, false, capacity);
                in.take(static_cast<std::size_t>(w*h*2));
            } else if (kind == 1 && (flags & rgba)) {
                reserve_tile(tile_storage, true, capacity);
                if (++color_tiles > max_color_tiles(capacity)) invalid("SLCR color tile limit");
                for (int p = 0; p < w*h; ++p) {
                    const auto r = in.word(), g = in.word(), b = in.word(), a = in.word();
                    if (r > a || g > a || b > a) invalid("SLCR non-premultiplied pixel");
                }
            } else {
                invalid("SLCR tile type");
            }
        }
        records.push_back({flags, first.first(first.size() - in.data.size())});
    }
    if (!in.data.empty()) invalid("trailing SLCR data");

    RasterSnapshot raster(width, height, metadata, selected, last, dpi, revision);
    for (std::size_t i = 0; i < metadata.size(); ++i) {
        const auto id = metadata[i].info.id;
        const auto& rec = records[i];
        if (rec.flags & locked) raster.lock_layer(id);
        RasterBuilder builder(raster, id, rec.flags & rgba, capacity);
        Reader tiles{rec.tiles};
        while (!tiles.data.empty()) {
            const int column = tiles.word(), row = tiles.word();
            const auto kind = tiles.get(1);
            const auto [w, h] = extent(width, height, column, row);
            auto load = [&](auto& tile, auto read) {
                for (int y = 0; y < h; ++y)
                    for (int x = 0; x < w; ++x)
                        tile[static_cast<std::size_t>(y*side + x)] = read();
                builder.add(column, row, tile);
            };
            if (kind == 0) {
                Canvas::Tile tile{};
                load(tile, [&] { return tiles.word(); });
            } else {
                LayerPixels::Tile tile{};
                load(tile, [&] { return color::Rgba16{tiles.word(), tiles.word(),
                                                       tiles.word(), tiles.word()}; });
            }
        }
        builder.finish();
    }
    return std::make_unique<Document>(fresh_id, std::move(raster), limits, capacity);
}

void save(const Document& doc, const std::filesystem::path& path, ColorCapacity capacity) {
    validate_path(path);
    const auto packed = packed_size(doc, capacity);
    Stage stage(path.parent_path());
    const auto pending = stage.dir / "pending";
    std::ofstream file;
    file.exceptions(std::ios::badbit | std::ios::failbit);
    file.open(pending, std::ios::binary | std::ios::trunc);
    emit(doc, packed, [&](auto block) {
        file.write(reinterpret_cast<const char*>(block.data()), static_cast<std::streamsize>(block.size()));
    });
    file.close(); // check write/close before replacing the prior file
    std::filesystem::rename(pending, path);
}

std::unique_ptr<Document> open(const std::filesystem::path& path, std::uint64_t fresh_id,
                               HistoryLimits limits, ColorCapacity capacity) {
    validate_path(path);
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) throw std::ios::failure("cannot open SLCR");
    const auto n = file.tellg();
    if (n < 0) throw std::ios::failure("cannot read SLCR length");
    if (static_cast<std::uint64_t>(n) > byte_limit(capacity)) throw std::length_error("SLCR byte limit");
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(n));
    file.seekg(0);
    if ((!bytes.empty() && !file.read(reinterpret_cast<char*>(bytes.data()), n)) ||
        file.peek() != std::char_traits<char>::eof() || file.bad())
        throw std::ios::failure("cannot read complete SLCR");
    return decode(bytes, fresh_id, limits, capacity);
}
} // namespace checkpoint
} // namespace slopigment::studio::core
