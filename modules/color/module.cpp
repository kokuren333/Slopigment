// SPDX-License-Identifier: Apache-2.0
#include "modules/color/module.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace slopigment::studio::color {
namespace {
constexpr std::uint32_t full = 65535;
constexpr int side = Surface::tile_side;
static_assert(sizeof(Rgba16) == 8);

bool premultiplied(Rgba16 p) noexcept {
    return p.r <= p.a && p.g <= p.a && p.b <= p.a;
}

void check_pixel(Rgba16 p) {
    if (!premultiplied(p))
        throw std::invalid_argument("colour exceeds premultiplied alpha");
}

// Products and weighted sums are at most 65535^2 before rounding.
std::uint16_t normalized(std::uint32_t sum, std::uint32_t scale = full) noexcept {
    return static_cast<std::uint16_t>((sum + scale / 2) / scale);
}

Rgba16 scale_pixel(Rgba16 p, std::uint32_t factor) noexcept {
    return {normalized(p.r * factor), normalized(p.g * factor),
            normalized(p.b * factor), normalized(p.a * factor)};
}

// Keep the full product of pressure and flow between dabs. Even the
// largest product plus the rounding term (65535^4 + 65535^3/2) fits u64.
constexpr std::uint64_t mask_max = full * full;

std::uint32_t coverage_after(std::uint32_t prior, std::uint32_t dab, Overlap overlap) noexcept {
    if (!prior || dab == mask_max) return dab;
    if (overlap == Overlap::Peak) return std::max(prior, dab);
    const auto gain = ((mask_max - prior) * dab + mask_max / 2) / mask_max;
    return prior + static_cast<std::uint32_t>(gain);
}

Rgba16 stroke_pixel(Rgba16 ink, std::uint32_t mask, std::uint32_t opacity) noexcept {
    const auto amount = static_cast<std::uint64_t>(mask) * opacity;
    auto apply = [amount](std::uint16_t c) {
        constexpr auto divisor = mask_max * full;
        return static_cast<std::uint16_t>((c * amount + divisor / 2) / divisor);
    };
    return {apply(ink.r), apply(ink.g), apply(ink.b), apply(ink.a)};
}

double decode(double x) noexcept {
    return x <= 0.04045 ? x / 12.92 : std::pow((x + 0.055) / 1.055, 2.4);
}

struct Transfer {
    static constexpr std::size_t bins = 4096;
    std::array<double, 256> light{}, threshold{};
    std::array<std::uint8_t, bins + 1> lower{};

    Transfer() noexcept {
        for (std::size_t i = 0; i < light.size(); ++i) {
            const auto byte = static_cast<double>(i);
            light[i] = decode(byte / 255);
            threshold[i] = i == 255 ? 2.0 : decode((byte + 0.5) / 255);
        }
        // A bin spans at most 255 * 12.92 / 4096 < 1 encoded step.
        // Select its lower byte, then compare the original ratio to the cut.
        std::uint8_t byte = 0;
        for (std::size_t i = 0; i <= bins; ++i) {
            if (static_cast<double>(i) / bins >= threshold[byte]) ++byte;
            lower[i] = byte;
        }
    }

    std::uint8_t encode(std::uint32_t component, std::uint32_t alpha) const noexcept {
        const double x = static_cast<double>(component) / alpha;
        if (x <= 0.0031308) {
            // 255 * 12.92 = 16473/5. Keep exact half steps on the linear branch.
            return static_cast<std::uint8_t>((32946 * component + 5 * alpha) / (10 * alpha));
        }
        const auto byte = lower[static_cast<std::size_t>(x * bins)];
        return static_cast<std::uint8_t>(byte + (x >= threshold[byte]));
    }
};

const Transfer& transfer() noexcept {
    static const Transfer table;
    return table;
}

std::pair<int, int> origin(int x, int y) noexcept {
    return {x - x % side, y - y % side};
}

std::size_t offset(int x, int y) noexcept {
    return static_cast<std::size_t>((y % side) * side + x % side);
}

// Intersect a tile with the image. Padding in edge tiles is never addressed.
struct Region {
    int left, top, right, bottom, width;

    Region(int x, int y, int w, int h) noexcept
        : left(x), top(y), right(std::min(x + side, w)), bottom(std::min(y + side, h)),
          width(w) {}

    std::size_t row(int y) const noexcept {
        return static_cast<std::size_t>(y * width + left) * 4;
    }

    bool visible(std::span<const std::uint8_t> bytes) const noexcept {
        for (int y = top; y < bottom; ++y) {
            auto i = row(y);
            for (int x = left; x < right; ++x, i += 4)
                if (bytes[i + 3]) return true;
        }
        return false;
    }

    template<class Operation>
    void visit(Operation op) const {
        for (int y = top; y < bottom; ++y) {
            auto i = row(y);
            for (int x = left; x < right; ++x, i += 4)
                op(offset(x, y), i);
        }
    }
};
} // namespace

Rgba16 from_srgb8(Srgba8 p) noexcept {
    const auto a = static_cast<std::uint16_t>(257u * p.a);
    const auto& table = transfer();
    auto premultiply = [&](std::uint8_t c) {
        return static_cast<std::uint16_t>(table.light[c] * a + 0.5);
    };
    return {premultiply(p.r), premultiply(p.g), premultiply(p.b), a};
}

Srgba8 to_srgb8(Rgba16 p) {
    check_pixel(p);
    const auto a = static_cast<std::uint8_t>((p.a + 128u) / 257u);
    if (!a) return {};
    const auto& table = transfer();
    return {table.encode(p.r, p.a), table.encode(p.g, p.a), table.encode(p.b, p.a), a};
}

Rgba16 source_over(Rgba16 src, Rgba16 dst) {
    check_pixel(src);
    check_pixel(dst);
    auto over = [remaining = full - src.a](std::uint16_t s, std::uint16_t d) {
        return static_cast<std::uint16_t>(s + normalized(d * remaining));
    };
    return {over(src.r, dst.r), over(src.g, dst.g), over(src.b, dst.b), over(src.a, dst.a)};
}

Rgba16 mix_swatches(Rgba16 first, Rgba16 second, int second_parts, int total_parts) {
    check_pixel(first);
    check_pixel(second);
    if (total_parts < 1 || total_parts > static_cast<int>(full)
        || second_parts < 0 || second_parts > total_parts)
        throw std::invalid_argument("invalid swatch proportion");
    const auto total = static_cast<std::uint32_t>(total_parts);
    const auto w = static_cast<std::uint32_t>(second_parts);
    auto mix = [=](std::uint16_t a, std::uint16_t b) {
        return normalized(a * (total - w) + b * w, total);
    };
    return {mix(first.r, second.r), mix(first.g, second.g), mix(first.b, second.b),
            mix(first.a, second.a)};
}

Surface::Surface(int width, int height, std::size_t tile_limit)
    : Surface(width, height, tile_limit, DocumentOnly::Extended) {
    if (limit_ > max_tiles) throw std::invalid_argument("standalone tile limit outside 1..4096");
}

Surface::Surface(int width, int height, std::size_t tile_limit, DocumentOnly)
    : width_(width), height_(height), limit_(tile_limit) {
    if (width < 1 || width > max_side || height < 1 || height > max_side)
        throw std::invalid_argument("surface side outside 1..32768");
    if (!limit_ || limit_ > max_document_tiles)
        throw std::invalid_argument("document tile limit outside 1..9000");
}

bool Surface::inside(int x, int y) const noexcept {
    return x >= 0 && x < width_ && y >= 0 && y < height_;
}

Rgba16 Surface::pixel(int x, int y) const noexcept {
    if (!inside(x, y)) return {};
    const auto it = tiles_.find(origin(x, y));
    return it == tiles_.end() ? Rgba16{} : it->second->pixels[offset(x, y)];
}

void Surface::set_pixel(int x, int y, Rgba16 value) {
    if (painting_) throw std::logic_error("surface has an active stroke");
    if (!inside(x, y)) throw std::out_of_range("pixel outside surface");
    check_pixel(value);
    const auto key = origin(x, y);
    auto it = tiles_.find(key);
    if (it == tiles_.end()) {
        if (!value.a) return;
        if (tiles_.size() == limit_) throw std::length_error("tile limit exceeded");
        it = tiles_.emplace(key, std::make_unique<Tile>()).first;
    }
    auto& tile = *it->second;
    auto& previous = tile.pixels[offset(x, y)];
    if (!previous.a && value.a) ++tile.nonempty;
    if (previous.a && !value.a) --tile.nonempty;
    previous = value;
    if (!tile.nonempty) tiles_.erase(it);
}

void Surface::blend_pixel(int x, int y, Rgba16 source) {
    set_pixel(x, y, source_over(source, pixel(x, y)));
}

void Surface::check_size(std::size_t bytes) const {
    // The maximum image requires 2^32 bytes, which cannot fit a 32-bit span.
    if (bytes != static_cast<std::uint64_t>(width_ * height_) * 4)
        throw std::invalid_argument("wrong packed RGBA buffer size");
}

void Surface::import_srgb8(std::span<const std::uint8_t> bytes) {
    if (painting_) throw std::logic_error("surface has an active stroke");
    check_size(bytes.size());
    decltype(tiles_) next;
    for (int y = 0; y < height_; y += side) {
        for (int x = 0; x < width_; x += side) {
            if (!Region(x, y, width_, height_).visible(bytes)) continue;
            if (next.size() == limit_) throw std::length_error("tile limit exceeded");
            next.try_emplace(Origin{x, y});
        }
    }

    // Only allocate pixel storage after checking the entire tile budget.
    auto slot = next.begin();
    for (auto n = tiles_.size(); n < next.size(); ++n)
        (slot++)->second = std::make_unique<Tile>();

    // All potentially failing work is complete. Reuse old storage for the
    // unfilled slots, even when the new tiles have completely different keys.
    auto old = tiles_.begin();
    for (auto& [key, tile] : next) {
        if (!tile) tile = std::move((old++)->second);
        tile->nonempty = 0;
        Region(key.first, key.second, width_, height_).visit([&](std::size_t pos, std::size_t i) {
            const Srgba8 p{bytes[i], bytes[i + 1], bytes[i + 2], bytes[i + 3]};
            tile->pixels[pos] = from_srgb8(p);
            if (p.a) ++tile->nonempty;
        });
    }
    tiles_.swap(next);
}

void Surface::export_srgb8(std::span<std::uint8_t> bytes) const {
    check_size(bytes.size());
    std::fill(bytes.begin(), bytes.end(), 0);
    for (const auto& [key, tile] : tiles_) {
        Region(key.first, key.second, width_, height_).visit([&](std::size_t pos, std::size_t i) {
            const auto p = to_srgb8(tile->pixels[pos]);
            bytes[i] = p.r;
            bytes[i + 1] = p.g;
            bytes[i + 2] = p.b;
            bytes[i + 3] = p.a;
        });
    }
}

Rgba16 composite_pixel(std::span<const LayerView> layers, int x, int y) {
    Rgba16 result{};
    for (const auto& [surface, info] : layers) {
        if (!info.visible || !info.opacity) continue;
        const auto p = surface.pixel(x, y);
        if (p.a) result = source_over(scale_pixel(p, info.opacity), result);
    }
    return result;
}

DabPainter::DabPainter(Surface& surface, Target& live)
    : surface_(surface), live_(live), binding_(live) {
    if (!live.document || !live.layer) throw std::invalid_argument("invalid paint target");
}

DabPainter::~DabPainter() {
    if (active_) (void)cancel();
}

PaintStatus DabPainter::validate(const PaintRequest& r) const noexcept {
    using enum PaintStatus;
    if (!r.key.id || !r.key.target.document || !r.key.target.layer) return Invalid;
    if (r.key.origin != Origin::Human && r.key.origin != Origin::Assistant
        && r.key.origin != Origin::Automation) return Unsupported;
    if (r.key.target != live_ || live_.document != binding_.document
        || live_.layer != binding_.layer) return Stale;
    if (!active_ && surface_.painting_) return Busy;
    if (live_.revision == std::numeric_limits<std::uint64_t>::max()) return Limit;
    const auto& b = r.brush;
    switch (r.phase) {
    case Phase::Begin:
    case Phase::Single:
        if (active_) return Busy;
        if (r.key.id <= key_.id || r.first) return OutOfOrder;
        if (!premultiplied(b.ink) || b.radius < 1 || b.radius > Canvas::max_radius
            || b.opacity < 0 || b.opacity > 65535 || b.flow < 0 || b.flow > 65535)
            return Invalid;
        if (b.overlap != Overlap::Build && b.overlap != Overlap::Peak) return Unsupported;
        break;
    case Phase::Append:
    case Phase::Finish:
    case Phase::Cancel:
        if (!active_) return OutOfOrder;
        if (r.key != key_) return Busy;
        if (r.first != received_) return OutOfOrder;
        if (b != brush_ || (r.phase == Phase::Cancel && !r.dabs.empty())) return Invalid;
        break;
    default: return Unsupported;
    }
    const auto diameter = static_cast<std::uint64_t>(2 * b.radius + 1);
    if (r.dabs.size() > max_dabs || r.dabs.size() * diameter * diameter > max_area
        || r.dabs.size() > std::numeric_limits<std::uint64_t>::max() - r.first) return Limit;
    for (const auto& d : r.dabs) {
        switch (d.pressure) {
        case Pressure::Calibrated:
        case Pressure::Fixed: break;
        case Pressure::Missing:
            if (d.sample.pressure) return Invalid;
            break;
        default: return Unsupported;
        }
    }
    return Ok;
}

Bounds DabPainter::cancel() noexcept {
    for (auto& [key, edit] : edits_) {
        if (edit.before) surface_.tiles_.find(key)->second = std::move(edit.before);
        else if (edit.live) surface_.tiles_.erase(key);
    }
    edits_.clear();
    active_ = surface_.painting_ = false;
    return damage_;
}

PaintResult DabPainter::paint(const PaintRequest& r) noexcept {
    using enum PaintStatus;
    // Invalidation by the document writer abandons the old preview. A stale
    // request by itself never cancels somebody else's current stroke.
    if (active_ && live_ != key_.target) return {Stale, cancel()};
    const auto status = validate(r);
    if (status != Ok) return {status};
    if (r.phase == Phase::Cancel) return {Ok, cancel()};
    if (!active_) {
        key_ = r.key;
        brush_ = r.brush;
        damage_ = {};
        received_ = 0;
        differences_ = 0;
        active_ = surface_.painting_ = true;
    }
    Bounds changed;
    try {
        for (const auto& d : r.dabs) {
            if (d.pressure != Pressure::Missing && !stamp(d.sample, changed)) {
                damage_.include(changed);
                return {Limit, cancel()};
            }
            ++received_;
        }
    } catch (const std::bad_alloc&) {
        damage_.include(changed);
        return {NoMemory, cancel()};
    }
    damage_.include(changed);
    if (r.phase == Phase::Finish || r.phase == Phase::Single) {
        edits_.clear();
        active_ = surface_.painting_ = false;
        if (differences_) {
            ++live_.revision;
            return {Ok, changed, true};
        }
    }
    return {Ok, changed};
}

bool DabPainter::attach(Surface::Origin key, Edit& edit) {
    auto& tiles = surface_.tiles_;
    auto it = tiles.find(key);
    if (it == tiles.end()) {
        if (tiles.size() == surface_.limit_) return false;
        it = tiles.emplace(key, std::make_unique<Surface::Tile>()).first;
    } else {
        edit.before = std::make_unique<Surface::Tile>(*it->second);
    }
    // No writes before this point. Null live means nothing to restore, even
    // if an allocation failed halfway through preparing this tile.
    edit.live = it->second.get();
    return true;
}

bool DabPainter::stamp(Sample s, Bounds& changed) {
    if (!s.contact || !s.pressure || !surface_.inside(s.x, s.y) || !brush_.flow) return true;
    const auto opacity = static_cast<std::uint32_t>(brush_.opacity);
    if (!normalized(opacity * brush_.ink.a)) return true;
    const auto strength = static_cast<std::uint32_t>(brush_.flow) * s.pressure;
    const auto solid = stroke_pixel(brush_.ink, strength, opacity);
    if (!solid.a && brush_.overlap == Overlap::Peak) return true;
    const int r = brush_.radius;
    const Bounds box{std::max(0, s.x - r), std::max(0, s.y - r),
                     std::min(surface_.width_, s.x + r + 1),
                     std::min(surface_.height_, s.y + r + 1)};
    // Squared radii in half pixels. The transition from r-0.5 to r+0.5
    // spans 8*r units.
    const int outer = (2 * r + 1) * (2 * r + 1);
    const int band = 8 * r;
    const auto [left, top] = origin(box.left, box.top);
    for (int ty = top; ty < box.bottom; ty += side) {
        for (int tx = left; tx < box.right; tx += side) {
            const Surface::Origin key{tx, ty};
            Edit* edit = nullptr;
            const int right = std::min(tx + side, box.right);
            const int bottom = std::min(ty + side, box.bottom);
            for (int y = std::max(box.top, ty); y < bottom; ++y) {
                const int dy = y - s.y;
                int first = right, last = 0;
                for (int x = std::max(box.left, tx); x < right; ++x) {
                    const int dx = x - s.x;
                    const int w = std::min(band, outer - 4 * (dx * dx + dy * dy));
                    if (w <= 0) continue;
                    const auto span = static_cast<std::uint32_t>(band);
                    const auto dab = w == band ? strength : static_cast<std::uint32_t>(
                        (static_cast<std::uint64_t>(w) * strength + span / 2) / span);
                    if (!dab) continue;
                    if (!edit) {
                        auto it = edits_.find(key);
                        if (it == edits_.end()) {
                            if (edits_.size() == Surface::max_tiles) return false;
                            it = edits_.try_emplace(key).first;
                        }
                        edit = &it->second;
                    }
                    // Only the mask accumulates. Always composite the ink
                    // once against the original pixel, even after a split.
                    const auto pos = offset(x, y);
                    auto& mask = edit->coverage[pos];
                    const auto combined = coverage_after(mask, dab, brush_.overlap);
                    if (combined == mask) continue;
                    mask = combined;
                    const auto src = mask == strength ? solid : stroke_pixel(brush_.ink, mask, opacity);
                    if (!src.a) continue;
                    if (!edit->live && !attach(key, *edit)) return false;
                    const auto base = edit->before ? edit->before->pixels[pos] : Rgba16{};
                    const auto next = source_over(src, base);
                    auto& pixel = edit->live->pixels[pos];
                    if (pixel == next) continue;
                    // Quantizing the premultiplied source can bring a channel
                    // back to its original value later in the same stroke.
                    if (pixel == base) ++differences_;
                    else if (next == base) --differences_;
                    if (!pixel.a) ++edit->live->nonempty;
                    pixel = next;
                    first = std::min(first, x);
                    last = x + 1;
                }
                if (last) changed.include({first, y, last, y + 1});
            }
        }
    }
    return true;
}

std::string_view operation_types() noexcept {
    static_assert(Canvas::max_radius == 1024 && Surface::max_side == 32768
                  && Surface::max_tiles == 4096 && Surface::tile_side == 64
                  && DabPainter::max_dabs == 65536 && DabPainter::max_area == 67108864);
    return R"json({
  "format":1, "bindings":{"cpp":true,"gui":false,"cli":false,"mcpList":false,"mcpCall":false},
  "unknownFields":"reject", "requiredUnlessDefault":true,
  "coordinates":{"space":"document","unit":"px","origin":"top-left","x":"right","y":"down"},
  "types":{
    "Surface":{"handle":"host","tileSide":64,"fields":{"width":"side","height":"side","tileLimit":"tileLimit"}},
    "DabPainter":{"handle":"host","bind":["Surface","Target"],"writers":1,"maxStrokeTiles":4096},
    "px":{"type":"int32"}, "side":{"type":"int","min":1,"max":32768},
    "tileLimit":{"type":"size","min":1,"max":4096,"default":4096},
    "radius":{"type":"int","min":1,"max":1024,"unit":"px"},
    "level":{"type":"uint16","min":0,"max":65535}, "id":{"type":"uint64","min":1},
    "Srgba8":{"tuple":["uint8","uint8","uint8","uint8"],"order":"RGBA","space":"sRGB","alpha":"straight"},
    "Rgba16":{"tuple":["level","level","level","level"],"order":"RGBA","space":"linear-sRGB","alpha":"premultiplied","maxRGB":"A"},
    "bytes":{"items":"uint8","length":"width*height*4","layout":"Srgba8 row-major"},
    "Target":{"fields":{"document":"id","revision":"uint64","layer":"id"}},
    "StrokeKey":{"fields":{"target":"Target","origin":["Human","Assistant","Automation"],"pointer":"uint32","id":"id"},"idOrder":"increasing per painter"},
    "RoundBrush":{"fields":{"ink":"Rgba16","radius":"radius","opacity":"level","flow":"level","overlap":["Build","Peak"]},
      "meaning":{"opacity":"一筆の上限","flow":"描点ごとの量","Build":"重なりを蓄積","Peak":"最大の被覆量を維持"},
      "defaults":{"ink":[0,0,0,65535],"radius":1,"opacity":65535,"flow":65535,"overlap":"Build"}},
    "Sample":{"fields":{"x":"px","y":"px","pressure":"level","contact":"bool"}},
    "Dab":{"fields":{"sample":"Sample","pressure":["Calibrated","Fixed","Missing"]},"defaults":{"pressure":"Calibrated"},"missingValue":0},
    "PaintRequest":{"fields":{"key":"StrokeKey","brush":"RoundBrush","dabs":{"items":"Dab","maxItems":65536},"phase":["Single","Begin","Append","Finish","Cancel"],"first":"uint64"},
      "defaults":{"phase":"Single","first":0},"firstUnit":"dab index","maxBoxPixels":67108864,
      "boxPixels":"len(dabs)*(2*radius+1)^2","skip":["no contact","zero","Missing","centre outside"],
      "start":{"phase":["Single","Begin"],"first":0,"newId":true},
      "continue":{"phase":["Append","Finish","Cancel"],"first":"received","match":["key","brush"],"cancelDabs":0},
      "devices":["normalized pen","explicit fixed pressure","synthetic"],"interpolate":false,
      "unsupported":["Raw","tilt","rotation","eraser","buttons","time","gesture"]},
    "Bounds":{"fields":{"left":"px","top":"px","right":"px","bottom":"px"},"interval":"half-open"},
    "PaintResult":{"fields":{"status":"PaintStatus","damage":"Bounds","committed":"bool"}},
    "PaintStatus":{"Ok":"成功","Invalid":"値または設定を修正","Unsupported":"非対応入力を解決","Busy":"所有者の終了を待つ","Stale":"対象を再取得","OutOfOrder":"受理済みの位置を確認","Limit":"版・点数・面積・タイル上限を確認","NoMemory":"空き容量を確保し新しい番号で再開"},
    "PaintState":{"fields":{"target":"Target","last":"StrokeKey|null","received":"uint64","active":"bool"},"nullWhen":"last.id=0"},
    "LayerView":{"fields":{"surface":"Surface","info":{"fields":{"id":"uint64","visible":"bool","opacity":"level"},"defaults":{"visible":true,"opacity":65535}}}},
    "layers":{"items":"LayerView","order":"bottom-to-top","background":"transparent"}
  },
  "policy":{
    "pure":{"permission":"none","writes":false},
    "read":{"permission":"read","writes":false,"preview":"live"},
    "surface":{"permission":"exclusive scratch","history":false,"duringStroke":false,"failure":"unchanged"},
    "paint":{"permission":"host-authorized editable layer","receiver":"DabPainter","conflict":"match live Target and owner",
      "history":"host","revision":"increment once on changed Single or Finish","cancel":"Cancel restores all packets",
      "retry":"check state, continue active stroke at received or restart with a new id","rollback":["NoMemory","tile limit","live target changed"]}
  },
  "errors":{"invalid_argument":"値・比率・長さを修正","out_of_range":"面内の座標を指定","length_error":"タイル数を減らす","bad_alloc":"空き容量を確保し再試行","logic_error":"描画中の面への直接書込を保留"},
  "exampleContext":{"surface":{"width":1,"height":1,"tileLimit":1},"target":{"document":42,"revision":7,"layer":3}}
})json";
}

std::span<const Operation> operations() noexcept {
    static constexpr Operation entries[]{
        {"color.dabs", "筆圧付きの描点を順に重ねる。取消は一筆全体に適用", &DabPainter::paint,
         R"({"policy":"paint","on":"DabPainter","args":{"request":"PaintRequest"},"result":"PaintResult","example":{"request":{"key":{"target":{"document":42,"revision":7,"layer":3},"origin":"Assistant","pointer":0,"id":1},"brush":{"ink":[65535,0,0,65535]},"dabs":[{"sample":{"x":0,"y":0,"pressure":32768,"contact":true}}]}}})"},
        {"color.state", "対象版と描画の進捗を読む", &DabPainter::state,
         R"({"policy":"read","on":"DabPainter","args":{},"result":"PaintState","example":{}})"},
        {"color.composite", "透明地に下層から重ねて一点を読む", &composite_pixel,
         R"({"policy":"read","args":{"layers":"layers","x":"px","y":"px"},"result":"Rgba16","example":{"layers":[{"surface":"surface","info":{"id":3}}],"x":0,"y":0}})"},
        {"color.mix", "二色の分量を指定して色票を作る", &mix_swatches,
         R"({"policy":"pure","args":{"first":"Rgba16","second":"Rgba16","second_parts":{"type":"int","min":0,"max":"total_parts"},"total_parts":{"type":"int","min":1,"max":65535,"default":65535}},"result":"Rgba16","errors":["invalid_argument"],"example":{"first":[65535,0,0,65535],"second":[0,0,65535,65535],"second_parts":1,"total_parts":4}})"},
        {"color.over", "前景を背景に通常合成する", &source_over,
         R"({"policy":"pure","args":{"source":"Rgba16","destination":"Rgba16"},"result":"Rgba16","errors":["invalid_argument"],"example":{"source":[1,0,0,1],"destination":[0,0,0,0]}})"},
        {"color.decode", "一色を線形に変換する", &from_srgb8,
         R"({"policy":"pure","args":{"pixel":"Srgba8"},"result":"Rgba16","example":{"pixel":[255,0,0,255]}})"},
        {"color.encode", "一色を表示用に変換する", &to_srgb8,
         R"({"policy":"pure","args":{"pixel":"Rgba16"},"result":"Srgba8","errors":["invalid_argument"],"example":{"pixel":[65535,0,0,65535]}})"},
        {"color.surface.create", "透明な作業面を用意する",
         +[](int w, int h, std::size_t limit) { return Surface(w, h, limit); },
         R"({"policy":"surface","args":{"width":"side","height":"side","tileLimit":"tileLimit"},"result":"Surface","errors":["invalid_argument","bad_alloc"],"example":{"width":1,"height":1,"tileLimit":1}})"},
        {"color.surface.width", "幅を読む", &Surface::width,
         R"({"policy":"read","on":"Surface","args":{},"result":"side","example":{}})"},
        {"color.surface.height", "高さを読む", &Surface::height,
         R"({"policy":"read","on":"Surface","args":{},"result":"side","example":{}})"},
        {"color.surface.tile_limit", "タイル枚数の上限を読む", &Surface::tile_limit,
         R"({"policy":"read","on":"Surface","args":{},"result":"tileLimit","example":{}})"},
        {"color.surface.tile_count", "使用中のタイル枚数を読む", &Surface::tile_count,
         R"({"policy":"read","on":"Surface","args":{},"result":"size","example":{}})"},
        {"color.surface.pixel", "作業面の一点を読む。面外は透明", &Surface::pixel,
         R"({"policy":"read","on":"Surface","args":{"x":"px","y":"px"},"result":"Rgba16","example":{"x":0,"y":0}})"},
        {"color.surface.set", "作業面の一点を置き換える", &Surface::set_pixel,
         R"({"policy":"surface","on":"Surface","args":{"x":"px","y":"px","value":"Rgba16"},"result":"void","errors":["invalid_argument","out_of_range","length_error","bad_alloc","logic_error"],"example":{"x":0,"y":0,"value":[0,0,0,0]}})"},
        {"color.surface.blend", "作業面の一点に色を重ねる", &Surface::blend_pixel,
         R"({"policy":"surface","on":"Surface","args":{"x":"px","y":"px","source":"Rgba16"},"result":"void","errors":["invalid_argument","out_of_range","length_error","bad_alloc","logic_error"],"example":{"x":0,"y":0,"source":[1,0,0,1]}})"},
        {"color.surface.import", "作業面に全画素を取り込む", &Surface::import_srgb8,
         R"({"policy":"surface","on":"Surface","args":{"data":"bytes"},"result":"void","errors":["invalid_argument","length_error","bad_alloc","logic_error"],"example":{"data":[255,0,0,255]}})"},
        {"color.surface.export", "作業面の全画素を出力バッファへ書く", &Surface::export_srgb8,
         R"({"policy":"read","on":"Surface","args":{"out":"bytes"},"result":"void","out":["out"],"errors":["invalid_argument"],"example":{"out":[0,0,0,0]}})"}
    };
    return entries;
}
} // namespace slopigment::studio::color
