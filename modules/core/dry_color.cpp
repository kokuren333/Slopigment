// SPDX-License-Identifier: Apache-2.0
#include "modules/core/module.hpp"
#include <algorithm>

// Dry color subset of upstream d83e7f5 product/generation/chroma/paint.cpp.
// Selected wet hue pickup is from that source; UI/CLI wiring is excluded.
#include <cstdlib>
#include <map>
#include <memory>
#include <utility>

namespace slopigment::studio::core {
namespace {
using color::Rgba16;
using color::Surface;
constexpr int side = Surface::tile_side;
constexpr std::uint64_t full = 65535;

Rgba16 deposit(Rgba16 paint, std::uint16_t amount, std::uint16_t coverage) {
    // One rounding for foreground alpha, flow and the pressure/edge mask.
    const auto weight = std::uint64_t{amount} * coverage;
    const auto scale = [weight](std::uint16_t component) {
        return static_cast<std::uint16_t>((component * weight + full * full / 2) / (full * full));
    };
    return {scale(paint.r), scale(paint.g), scale(paint.b), scale(paint.a)};
}

// Pick up only the selected layer's original pigment. Transparent pixels
// carry the previous load without sampling paper. Preserve foreground alpha.
Rgba16 pickup(Rgba16 load, Rgba16 base, std::uint16_t rate, std::uint16_t pressure) {
    if (!base.a) return load;
    const auto channel = [=](std::uint16_t c) {
        return static_cast<std::uint16_t>((std::uint32_t{c} * load.a + base.a / 2u) / base.a);
    };
    return color::mix_swatches(load, {channel(base.r), channel(base.g), channel(base.b), load.a},
                               deposit(base, rate, pressure).a);
}

std::size_t offset(int x, int y) {
    return static_cast<std::size_t>(y % side * side + x % side);
}
} // namespace

// The regular Stroke engine stamps coverage, including subpixel spacing,
// pressure peaks and gaps. Color tiles are never round-tripped through ink.
// A change owns exactly the map node currently absent from the layer. Node
// exchange cannot allocate, including for a new tile or a complete erasure.
class ColorStroke {
    using Key = Surface::Origin;
    using Tile = Surface::Tile;
    using Tiles = decltype(Surface::tiles_);
    struct Change {
        Tiles::node_type other;
        std::size_t differences{};
    };
    struct Working {
        Brush brush;
        BrushPaint paint;
        Rgba16 load;
        Rgba16 before_tap{};
        std::uint16_t peak_pressure{};
        Sample previous{};
        Canvas mask;
        Stroke path;
        std::map<Key, Canvas::Tile> seen; // only wet strokes track applied coverage

        Working(int w, int h, Brush tip, BrushPaint value)
            : brush(tip), paint(value), load(value.foreground), mask(w, h),
              // Erasing needs a solid, positive mask; tint and shape are
              // applied only to painting, never to the eraser.
              path(mask, tip.eraser ? Brush{tip.radius, tip.spacing} : tip, value.width, value.deposit) {}
        bool wet() const noexcept { return paint.wet; }
    };
    // Includes room for both maps and a possible coverage backup after a gap.
    static constexpr auto change_cost = sizeof(Tile) + sizeof(Change) + 320;
    static constexpr auto mask_cost = 2 * Canvas::tile_bytes() + 320;
    std::map<Key, Change> changes_;
    std::unique_ptr<Working> work_;
    const std::size_t tile_limit_;

    const Tile* original(Key key) const {
        if (const auto it = changes_.find(key); it != changes_.end()) {
            const auto& node = it->second.other;
            return node.empty() ? nullptr : node.mapped().get();
        }
        const auto it = surface->tiles_.find(key);
        return it == surface->tiles_.end() ? nullptr : it->second.get();
    }

    static Rgba16 read(const Tile* tile, const Canvas& ink, int x, int y) {
        return tile ? tile->pixels[offset(x, y)] : Rgba16{0, 0, 0, ink.alpha(x, y)};
    }

    void exchange(Key key, Change& change) noexcept {
        auto current = surface->tiles_.extract(key);
        if (!change.other.empty()) surface->tiles_.insert(std::move(change.other));
        change.other = std::move(current);
    }

    // Prepare the complete replacement before extracting any live node.
    Change& attach(Key key, const Tile* before, const Canvas& ink) {
        auto tile = std::make_unique<Tile>();
        if (before) {
            *tile = *before;
        } else if (ink.tile_count()) {
            for (int y = key.second; y < key.second + side; ++y)
                for (int x = key.first; x < key.first + side; ++x) {
                    const auto a = ink.alpha(x, y);
                    tile->pixels[offset(x, y)].a = a;
                    if (a) ++tile->nonempty;
                }
        }
        Tiles ready;
        ready.emplace(key, std::move(tile));
        auto& change = changes_.try_emplace(key).first->second;
        change.other = ready.extract(ready.begin());
        exchange(key, change);
        if (before) ++backups;
        return change;
    }

    Result apply_tile(Key key, const Canvas::Tile& mask, Bounds box, const Canvas& ink,
                      std::size_t capacity) {
        auto& w = *work_;
        auto& tiles = surface->tiles_;
        const auto prior = changes_.find(key);
        auto* change = prior == changes_.end() ? nullptr : &prior->second;
        const auto* before = original(key);
        auto* live = change ? tiles.find(key)->second.get() : nullptr;
        auto* seen = w.wet() ? &w.seen[key] : nullptr;
        Bounds changed;
        for (int y = box.top; y < box.bottom; ++y) {
            for (int x = box.left; x < box.right; ++x) {
                const auto i = offset(x, y);
                const auto coverage = mask[i];
                if (!coverage) continue;
                if (seen && std::exchange((*seen)[i], coverage) == coverage) continue;
                const auto base = read(before, ink, x, y);
                const auto current = live ? live->pixels[i] : base;
                const auto next = w.brush.eraser ? color::mix_swatches(base, {}, coverage)
                    // For buildup the mask already includes flow per dab.
                    : color::source_over(deposit(w.load, w.brush.builds_up() ? 65535 : w.paint.deposit,
                                                 coverage), base);
                if (current == next) continue;
                if (!change) {
                    if (changes_.size() >= capacity) return {Verdict::Invalid, {}, false, true};
                    if (!before && tiles.size() >= tile_limit_) return {Verdict::Invalid};
                    change = &attach(key, before, ink);
                    live = tiles.find(key)->second.get();
                }
                if (base == current) ++change->differences;
                if (base == next) --change->differences;
                if (!current.a && next.a) ++live->nonempty;
                if (current.a && !next.a) --live->nonempty;
                live->pixels[i] = next;
                changed.include({x, y, x + 1, y + 1});
            }
        }
        return {Verdict::Ready, changed};
    }

public:
    const bool promoted;
    const std::shared_ptr<Surface> surface;
    Bounds damage{};
    std::size_t backups{};

    ColorStroke(int width, int height, const std::shared_ptr<Surface>& existing, std::size_t free,
                Brush brush, BrushPaint paint, ColorCapacity capacity)
        : work_(std::make_unique<Working>(width, height, brush, paint)),
          tile_limit_(free + (existing ? existing->tile_count() : 0)),
          promoted(!existing),
          surface(existing ? existing : std::shared_ptr<Surface>(new Surface(
              width, height, max_color_tiles(capacity), Surface::DocumentOnly::Extended))) {}

    static constexpr std::size_t overhead() {
        return sizeof(ColorStroke) + sizeof(Working) + sizeof(Surface) + 4 * sizeof(void*);
    }
    bool empty() const { return changes_.empty(); }
    std::size_t bytes() const { return changes_.size() * change_cost; }

    void reverse() noexcept {
        for (auto& [key, change] : changes_) exchange(key, change);
    }

    Result append(const Canvas& ink, Sample sample, std::size_t budget, std::size_t& peak,
                  auto allowance) {
        auto& w = *work_;
        if (!sample.contact || !sample.pressure || sample.x < 0 || sample.y < 0 ||
            sample.x >= surface->width() || sample.y >= surface->height()) {
            w.path.finish();
            w.previous = {};
            w.load = w.paint.foreground;
            w.before_tap = {};
            w.peak_pressure = 0;
            return {Verdict::Ready};
        }
        if (!w.brush.eraser && (!w.paint.deposit || !w.paint.foreground.a)) return {Verdict::Ready};
        const auto from = w.previous.contact ? w.previous : sample;
        if (w.previous.contact && from.x == sample.x && from.y == sample.y &&
            from.pressure == sample.pressure) return {Verdict::Ready};

        // Check the cost of the swept corridor before the ink engine allocates.
        const int radius = w.brush.radius;
        const int step = w.paint.width.spacing(w.brush);
        const auto length = std::abs(from.x - sample.x) + std::abs(from.y - sample.y);
        const auto stamps = std::uint64_t(1 + (length + step - 1) / step);
        const auto diameter = 2 * radius + 1;
        const auto area = stamps * std::min(diameter, surface->width()) * std::min(diameter, surface->height());
        if (area > color::DabPainter::max_area) return {Verdict::Invalid};
        const auto count = w.mask.tile_count();
        const auto bound = count + allowance(from, radius, count);
        const auto per_mask = mask_cost + (w.wet() ? Canvas::tile_bytes() + 160 : 0);
        if (bound > Surface::max_tiles || bound > (budget - bytes()) / per_mask)
            return {Verdict::Invalid, {}, false, true};
        peak = std::max(peak, bytes() + bound * per_mask);

        if (w.wet()) {
            // Sample-driven pickup: each supplied center samples original ink,
            // then uses this carried hue for newly covered pixels in this
            // segment. The host must supply sufficiently dense samples.
            if (!w.previous.contact || from.x != sample.x || from.y != sample.y) {
                w.before_tap = w.load;
                w.peak_pressure = 0;
            }
            // Repeated or lower pressure at the same center cannot stir the
            // load again. Higher pressure refines the original pickup.
            const auto opacity = w.paint.width.enabled ?
                w.paint.width.opacity(sample.pressure, w.brush.shape) : sample.pressure;
            if (opacity > w.peak_pressure) {
                const auto* tile = original({sample.x - sample.x % side, sample.y - sample.y % side});
                w.load = pickup(w.before_tap, read(tile, ink, sample.x, sample.y),
                                w.paint.pickup, opacity);
                w.peak_pressure = opacity;
            }
        }
        const auto dirty = w.path.append(sample);
        w.previous = sample;
        if (w.mask.tile_count() > bound) return {Verdict::Invalid, {}, false, true};
        const auto masks = w.mask.tile_count() * per_mask;
        const auto capacity = (budget - masks) / change_cost;
        Result result{Verdict::Ready};
        w.mask.visit_tiles([&](int column, int row, const Canvas::Tile& mask) {
            if (result.verdict != Verdict::Ready) return;
            const Key key{column * side, row * side};
            const Bounds box{std::max(dirty.left, key.first), std::max(dirty.top, key.second),
                             std::min(dirty.right, key.first + side), std::min(dirty.bottom, key.second + side)};
            if (box.empty()) return;
            // If a later tile fails, Cancel must invalidate all provisional
            // regions, including pixels changed by this packet.
            if (w.wet()) damage.include(box);
            const auto part = apply_tile(key, mask, box, ink, capacity);
            if (part.verdict != Verdict::Ready) result = part;
            else result.damage.include(part.damage);
        });
        peak = std::max(peak, masks + bytes());
        if (result.verdict == Verdict::Ready) damage.include(result.damage);
        return result;
    }

    void finish(const Canvas& ink) noexcept {
        work_.reset();
        for (auto it = changes_.begin(); it != changes_.end();) {
            auto& [key, change] = *it;
            if (!change.differences) {
                if (!change.other.empty()) --backups;
                exchange(key, change);
                it = changes_.erase(it);
                continue;
            }
            // An empty replacement must still hide any underlying black ink.
            if (!surface->tiles_.find(key)->second->nonempty) {
                bool covers_ink = false;
                if (ink.tile_count())
                    for (int y = key.second; y < key.second + side && !covers_ink; ++y)
                        for (int x = key.first; x < key.first + side; ++x)
                            if (ink.alpha(x, y)) { covers_ink = true; break; }
                if (!covers_ink) surface->tiles_.erase(key);
            }
            ++it;
        }
    }
};

std::size_t Document::free_color_tiles() const noexcept {
    auto free = max_color_tiles(capacity_);
    for (const auto& layer : layers_.layers_)
        if (layer.color) free -= layer.color->tile_count();
    return free;
}

Bounds Document::exchange_color(Edit& edit, bool forward) noexcept {
    auto& stroke = *std::get<ColorEdit>(edit.action);
    stroke.reverse();
    if (stroke.promoted) layers_.set_color(edit.layer, forward ? stroke.surface : nullptr);
    return stroke.damage;
}

Result Document::color_ink(InkEvent event, Brush brush, BrushPaint paint) {
    constexpr auto base = sizeof(Edit) + 2 * sizeof(void*) + ColorStroke::overhead();
    if (event.event == Event::Begin) {
        // Drawing reuses Stroke's document-space grain in the coverage mask.
        // The existing solid eraser contract is unchanged.
        if (brush.eraser && (brush.shape != TipShape::Round || brush.grain))
            return {Verdict::Invalid};
        if (!limits_.max_edits || base > limits_.max_bytes) return {Verdict::Invalid, {}, false, true};
        const auto id = layers_.selected_id();
        const auto& layer = layers_.layers_[layers_.ink_index(id)];
        auto stroke = std::make_shared<ColorStroke>(layers_.width(), layers_.height(), layer.color,
                                                    free_color_tiles(), brush, paint, capacity_);
        edits_.emplace_back(id, base, std::move(stroke));
        contact_ = Contact{event.pointer, layer.ink.get(), limits_.max_bytes - base};
    }
    auto& edit = edits_.back();
    auto& stroke = *std::get<ColorEdit>(edit.action);
    const auto abandon = [&]() noexcept {
        const auto restored = exchange_color(edit, false);
        edits_.pop_back();
        contact_.reset();
        return restored;
    };
    if (event.event == Event::Cancel) return {Verdict::Ready, abandon()};

    auto& pen = *contact_;
    Result result{Verdict::Ready};
    try {
        auto peak = edit.bytes - base;
        const bool first = stroke.empty();
        result = stroke.append(*pen.canvas, event.sample, pen.remaining, peak,
            [&](Sample from, int radius, std::size_t count) {
                return tile_allowance(from, event.sample, radius, pen.extent, count);
            });
        if (result.verdict != Verdict::Ready) {
            result.damage = abandon();
            return result;
        }
        edit.bytes = base + peak;
        edit.saved_tiles = stroke.backups;
        if (first && stroke.promoted && !stroke.empty()) layers_.set_color(edit.layer, stroke.surface);
    } catch (...) {
        abandon();
        throw;
    }
    if (event.event != Event::End) return result;

    stroke.finish(*pen.canvas);
    if (stroke.empty()) {
        abandon();
        return result;
    }
    // No mask, borrowed canvas or input packets are retained for replay.
    edit.bytes = base + stroke.bytes();
    edit.saved_tiles = stroke.backups;
    contact_.reset();
    publish_edit();
    result.committed = true;
    return result;
}

} // namespace slopigment::studio::core
