// SPDX-License-Identifier: Apache-2.0
#include "stroke.hpp"
#include <algorithm>
#include <cstdlib>
#include <stdexcept>

namespace slopigment {
namespace {
// Arc lengths carry 16 fractional bits. Stamp centres need only 8.
constexpr std::int64_t unit = 65536;
constexpr int pixel = 256;

// A fixed sheet of paper: no mutable random state, frame, tile or input index.
// Coordinates are nonnegative and fit in 15 bits. The unsigned mix wraps.
std::uint16_t tooth(int x, int y, unsigned grain, std::uint16_t alpha) {
    auto h = (std::uint32_t(y) << 16) | std::uint32_t(x);
    h = (h ^ 0x165667b1u) * 0x9e3779b1u;
    h = (h ^ (h >> 16)) * 0x85ebca77u;
    const unsigned loss = ((h >> 16) * grain + 50u) / 100u;
    // Keep a positive dab visible even at the lowest input pressure.
    return static_cast<std::uint16_t>(std::max(1u, (alpha * (65535u - loss) + 32767u) / 65535u));
}

std::int64_t length(Sample a, Sample b) {
    // Validated coordinates differ by at most 32767. The sum of squares fits
    // in int64_t. The trial roots below use an unsigned product of up to 64 bits.
    const std::int64_t dx = (a.x - b.x) * unit;
    const std::int64_t dy = (a.y - b.y) * unit;
    const auto square = static_cast<std::uint64_t>(dx * dx + dy * dy);
    std::uint64_t root = 0;
    for (std::uint64_t bit = 1ULL << 31; bit; bit >>= 1) {
        const auto trial = root | bit;
        if (trial * trial <= square) root = trial;
    }
    return static_cast<std::int64_t>(root + (square - root * root > root));
}

int interpolate(int a, int b, std::int64_t at, std::int64_t distance) {
    return static_cast<int>(((distance - at) * a + at * b + distance / 2) / distance);
}
} // namespace

void Bounds::include(Bounds other) {
    if (other.empty()) return;
    if (empty()) {
        *this = other;
        return;
    }
    left = std::min(left, other.left);
    top = std::min(top, other.top);
    right = std::max(right, other.right);
    bottom = std::max(bottom, other.bottom);
}

std::uint16_t WidthDynamics::opacity(std::uint16_t pressure, TipShape shape) const {
    if (!pressure) return 0;
    unsigned level = pressure_opacity ? pressure : 65535u;
    constexpr unsigned ink_full = 39321; // 60% of 65535
    if (pressure_opacity && shape == TipShape::Ink) {
        // smoothstep at the ends. A pen keeps dense ink at working
        // pressure instead of going pale along most of the line.
        const auto p = std::uint64_t(std::min<unsigned>(pressure, ink_full));
        constexpr auto div = std::uint64_t(ink_full) * ink_full * ink_full;
        level = static_cast<unsigned>(
            (p * p * (3 * ink_full - 2 * p) * 65535u + div / 2) / div);
    }
    return static_cast<std::uint16_t>(std::max(1u, level * density / 100u));
}

int WidthDynamics::spacing(Brush brush) const {
    // Even a large tip can shrink to radius one between sparse input points.
    if (enabled) return 1;
    return brush.spacing ? brush.spacing : std::max(1, brush.radius / 4);
}

Stroke::Stroke(Canvas& canvas, Brush brush, WidthDynamics width, std::uint16_t flow)
    : canvas_(canvas), erase_(brush.eraser), shape_(erase_ ? TipShape::Round : brush.shape),
      grain_(erase_ ? 0 : brush.grain), buildup_(brush.builds_up()), flow_(flow),
      width_(width), radius_(brush.radius) {
    if (!brush.valid_tip()) throw std::invalid_argument("invalid tip shape, grain or deposition");
    if (radius_ < 1 || radius_ > Canvas::max_radius)
        throw std::invalid_argument("radius must be in 1..1024");
    if (brush.spacing < 0 || brush.spacing > radius_)
        throw std::invalid_argument("spacing must be in 0..radius");
    if (!width.valid()) throw std::invalid_argument("density must be in 1..100");
    step_ = unit * width.spacing(brush);
    next_ = step_;
}

Bounds Stroke::append(Sample s) {
    if (!s.contact || !s.pressure || !canvas_.inside(s.x, s.y)) {
        finish();
        return {};
    }

    if (buildup_ && !flow_) return {};
    Bounds changed;
    const bool running = active();
    if (running) {
        const auto from = previous_;
        if (s.x == from.x && s.y == from.y && s.pressure == from.pressure) return {};
        const auto distance = length(from, s);
        // Buildup deposits only on the path grid: extra pointer events
        // and stationary pressure changes cannot darken the contact. In
        // Uniform mode each input position is still shown immediately.
        for (; next_ < distance || (buildup_ && next_ == distance); next_ += step_) {
            const int x = interpolate(from.x * pixel, s.x * pixel, next_, distance);
            const int y = interpolate(from.y * pixel, s.y * pixel, next_, distance);
            const int p = interpolate(from.pressure, s.pressure, next_, distance);
            changed.include(stamp(x, y, static_cast<std::uint16_t>(p)));
        }
        next_ -= distance;
        if (!next_) next_ = step_;
    }
    if (!running || !buildup_) changed.include(stamp(s.x * pixel, s.y * pixel, s.pressure));
    previous_ = s;
    damage_.include(changed);
    return changed;
}

Bounds Stroke::append(std::span<const Sample> samples) {
    Bounds changed;
    for (auto s : samples) changed.include(append(s));
    return changed;
}

void Stroke::finish() noexcept {
    if (edits_.empty()) return;
    edits_.clear();
    saved_ = 0;
    damage_ = {};
    previous_ = {};
    next_ = step_;
}

Bounds Stroke::cancel() noexcept {
    const auto changed = damage_;
    for (auto& [id, tile] : edits_) {
        if (tile.before) *tile.live = *tile.before;
        else if (tile.live) canvas_.tiles_.erase(id);
    }
    finish();
    return changed;
}

Stroke::Edit& Stroke::edit(int id) {
    auto& tile = edits_[id];
    if (!tile.live) {
        // unordered_map rehash preserves pointers to its elements.
        auto [it, fresh] = canvas_.tiles_.try_emplace(id);
        if (!fresh) {
            tile.before = std::make_unique<Canvas::Tile>(it->second);
            ++saved_;
        }
        tile.live = &it->second;
    }
    return tile;
}

void Stroke::Edit::paint(std::size_t offset, std::size_t count, std::uint16_t alpha, bool buildup) {
    auto* dst = live->data() + offset;
    if (alpha == 65535) {
        std::fill_n(dst, count, alpha);
    } else if (buildup) {
        for (std::size_t i = 0; i < count; ++i)
            dst[i] = Canvas::over(dst[i], alpha);
    } else if (before) {
        // Uniform is the strongest dab against the original alpha.
        const auto* base = before->data() + offset;
        for (std::size_t i = 0; i < count; ++i)
            dst[i] = std::max(dst[i], Canvas::over(base[i], alpha));
    } else {
        for (std::size_t i = 0; i < count; ++i)
            dst[i] = std::max(dst[i], alpha);
    }
}

Bounds Stroke::stamp(int cx, int cy, std::uint16_t pressure) {
    int radius = radius_;
    std::int64_t r = radius * pixel;
    if (width_.enabled) {
        if (shape_ == TipShape::Ink) {
            // Subpixel nib lets the ends get finer than one full pixel;
            // interpolation across the entire stroke uses the same units.
            constexpr int fine = 90; // about 0.35 document pixels
            r = fine + ((r - fine) * (pressure - 1) + 32767) / 65534;
            radius = static_cast<int>((r + pixel - 1) / pixel);
        } else {
            // Keep the existing integer radius and rounding for other tips.
            radius = 1 + ((radius_ - 1) * (pressure - 1) + 32767) / 65534;
            r = radius * pixel;
        }
        pressure = width_.opacity(pressure, shape_);
    }
    if (buildup_) {
        // Smaller intervals lay down less ink per dab, so a broad brush
        // or width-varying nib is not saturated in one ordinary pass.
        // Per-dab flow never exceeds 1/6, even at maximum spacing.
        const auto spacing = step_ / unit;
        const auto den = 65535 * std::max<std::int64_t>(6 * spacing, 4 * radius + 2);
        const auto num = std::int64_t(pressure) * flow_ * spacing;
        pressure = static_cast<std::uint16_t>(std::max<std::int64_t>(1, (num + den / 2) / den));
    }
    const int x0 = (cx + pixel / 2) / pixel;
    const int y0 = (cy + pixel / 2) / pixel;
    const Bounds box{std::max(0, x0 - radius), std::max(0, y0 - radius),
                     std::min(canvas_.width_, x0 + radius + 1),
                     std::min(canvas_.height_, y0 + radius + 1)};
    const auto outer = (r + pixel / 2) * (r + pixel / 2);
    const auto rim = std::max<std::int64_t>(0, r - pixel / 2);
    const auto inner = rim * rim;
    const auto band = outer - inner;

    // Reuse tile lookups across scanlines, without allocating empty corners.
    constexpr int side = Canvas::side;
    std::array<Edit*, 2 * Canvas::max_radius / side + 2> tiles;
    const int first = box.left / side;
    const int columns = (box.right - 1) / side - first + 1;
    int row = -1;

    // Approaching the centre from either pole, the fully covered interval
    // [left, right) can only grow. Its endpoints move O(radius) times in all.
    const auto square = [](std::int64_t n) { return n * n; };
    const auto half = [&](int start, int end, int direction) {
        int left = x0, right = x0;
        for (int y = start; y != end; y += direction) {
            if (row != y / side) {
                row = y / side;
                std::fill_n(tiles.begin(), columns, nullptr);
            }
            const auto paint = [&](int x, int count, std::uint16_t src) {
                auto& tile = tiles[static_cast<std::size_t>(x / side - first)];
                if (!tile) tile = &edit(canvas_.key(x, y));
                const auto offset=Canvas::offset(x,y);
                if (grain_) {
                    for (int j = 0; j < count; ++j)
                        tile->paint(offset + j, 1, tooth(x + j, y, grain_, src), buildup_);
                } else if (!erase_) tile->paint(offset, static_cast<std::size_t>(count), src, buildup_);
                else if (tile->before) {
                    for(int j=0;j<count;++j) {
                        auto& a=(*tile->live)[offset+j];
                        const auto original=(*tile->before)[offset+j];
                        a=std::min(a,std::uint16_t((original*(65535u-src)+32767u)/65535u));
                    }
                }
            };
            if (shape_ == TipShape::Flat) {
                // Fixed horizontal chisel: a third as tall as it is wide,
                // with area coverage at the edges of the rectangular nib.
                const auto axis = [](int delta, int extent) {
                    return std::clamp(extent + pixel / 2 - std::abs(delta), 0, pixel);
                };
                const int height = axis(y * pixel - cy, std::max(pixel / 2, radius * pixel / 3));
                if (!height) continue;
                for (int x = box.left; x < box.right; ++x) {
                    const int area = height * axis(x * pixel - cx, radius * pixel);
                    const auto src = (std::int64_t(area) * pressure + unit / 2) / unit;
                    if (src) paint(x, 1, static_cast<std::uint16_t>(src));
                }
                continue;
            }
            const auto dy2 = square(y * pixel - cy);
            if (shape_ == TipShape::Soft) {
                // Smooth radial falloff (1 - d²/R²)². Quantize the first
                // factor before squaring so even a radius of 1024 fits.
                for (int x = box.left; x < box.right; ++x) {
                    const auto weight = outer - dy2 - square(x * pixel - cx);
                    if (weight <= 0) continue;
                    const auto u = (weight * 65535 + outer / 2) / outer;
                    constexpr auto full2 = 65535LL * 65535;
                    const auto src = (u * u * pressure + full2 / 2) / full2;
                    if (src) paint(x, 1, static_cast<std::uint16_t>(src));
                }
                continue;
            }
            while (left > box.left && square((left - 1) * pixel - cx) <= inner - dy2) --left;
            while (right < box.right && square(right * pixel - cx) <= inner - dy2) ++right;

            const auto edge = [&](int x, int step) {
                for (; x >= box.left && x < box.right; x += step) {
                    const auto weight = outer - dy2 - square(x * pixel - cx);
                    if (weight <= 0) break;
                    const auto src = static_cast<std::uint16_t>((weight * pressure + band / 2) / band);
                    if (!src) break;
                    paint(x, 1, src);
                }
            };
            edge(left - 1, -1);
            for (int x = left; x < right;) {
                const int count = std::min(right - x, side - x % side);
                paint(x, count, pressure);
                x += count;
            }
            edge(right, 1);
        }
    };
    half(box.top, y0 + 1, 1);
    half(box.bottom - 1, y0, -1);
    return box;
}

Bounds draw_stroke(Canvas& canvas, Brush brush, std::span<const Sample> samples) {
    Stroke stroke(canvas, brush);
    return stroke.append(samples);
}
} // namespace slopigment
