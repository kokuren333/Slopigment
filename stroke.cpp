// SPDX-License-Identifier: Apache-2.0
#include "stroke.hpp"
#include <algorithm>
#include <stdexcept>

namespace slopigment {
namespace {
// Arc lengths carry 16 fractional bits. Stamp centres need only 8.
constexpr std::int64_t unit = 65536;
constexpr int pixel = 256;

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

std::uint16_t WidthDynamics::opacity(std::uint16_t pressure) const {
    if (!pressure) return 0;
    const unsigned level = pressure_opacity ? pressure : 65535u;
    return static_cast<std::uint16_t>(std::max(1u, level * density / 100u));
}

int WidthDynamics::spacing(Brush brush) const {
    // Even a large tip can shrink to radius one between sparse input points.
    if (enabled) return 1;
    return brush.spacing ? brush.spacing : std::max(1, brush.radius / 4);
}

Stroke::Stroke(Canvas& canvas, Brush brush, WidthDynamics width)
    : canvas_(canvas), erase_(brush.eraser), width_(width), radius_(brush.radius) {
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

    Bounds changed;
    if (active()) {
        const auto from = previous_;
        if (s.x == from.x && s.y == from.y && s.pressure == from.pressure) return {};
        const auto distance = length(from, s);
        // A grid point exactly on the sample is drawn once, as the tip below.
        for (; next_ < distance; next_ += step_) {
            const int x = interpolate(from.x * pixel, s.x * pixel, next_, distance);
            const int y = interpolate(from.y * pixel, s.y * pixel, next_, distance);
            const int p = interpolate(from.pressure, s.pressure, next_, distance);
            changed.include(stamp(x, y, static_cast<std::uint16_t>(p)));
        }
        next_ -= distance;
        if (!next_) next_ = step_;
    }
    // Show every real contact immediately, including short moves and turns.
    changed.include(stamp(s.x * pixel, s.y * pixel, s.pressure));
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

void Stroke::Edit::paint(std::size_t offset, std::size_t count, std::uint16_t alpha) {
    // Source-over is monotone. Taking the max against the original alpha
    // avoids accumulating opacity on slow or repeated samples.
    auto* dst = live->data() + offset;
    if (alpha == 65535) {
        std::fill_n(dst, count, alpha);
    } else if (before) {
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
    if (width_.enabled) {
        // Same positive pressure endpoints and round-half-up as brush::Dynamics.
        // The calibrated range 1..65535 maps to 1..radius_, never to zero.
        radius = 1 + ((radius_ - 1) * (pressure - 1) + 32767) / 65534;
        pressure = width_.opacity(pressure);
    }
    const int x0 = (cx + pixel / 2) / pixel;
    const int y0 = (cy + pixel / 2) / pixel;
    const Bounds box{std::max(0, x0 - radius), std::max(0, y0 - radius),
                     std::min(canvas_.width_, x0 + radius + 1),
                     std::min(canvas_.height_, y0 + radius + 1)};
    const std::int64_t r = radius * pixel;
    const auto outer = (r + pixel / 2) * (r + pixel / 2);
    const auto inner = (r - pixel / 2) * (r - pixel / 2);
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
                if (!erase_) tile->paint(offset,static_cast<std::size_t>(count),src);
                else if (tile->before) {
                    for(int j=0;j<count;++j) {
                        auto& a=(*tile->live)[offset+j];
                        const auto original=(*tile->before)[offset+j];
                        a=std::min(a,std::uint16_t((original*(65535u-src)+32767u)/65535u));
                    }
                }
            };
            const auto dy2 = square(y * pixel - cy);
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
