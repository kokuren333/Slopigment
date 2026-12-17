// SPDX-License-Identifier: Apache-2.0
#include "modules/brush/module.hpp"
#include <algorithm>
#include <cstdlib>
#include <numeric>
#include <stdexcept>

namespace slopigment::studio::brush {
namespace {
constexpr int full = 65535;
static_assert(Canvas::max_radius <= full);

bool drawable(Sample s, int width, int height) noexcept {
    return s.contact && s.pressure && s.x >= 0 && s.x < width && s.y >= 0 && s.y < height;
}

Bounds circle(Sample s, int r, int width, int height) noexcept {
    return {std::max(0, s.x - r), std::max(0, s.y - r),
            std::min(width, s.x + r + 1), std::min(height, s.y + r + 1)};
}

std::uint16_t over(std::uint16_t base, int opacity) noexcept {
    const auto product = std::int64_t{full - base} * opacity;
    return static_cast<std::uint16_t>(base + (product + full / 2) / full);
}

std::uint16_t interpolate(int low, int high, std::uint16_t pressure) noexcept {
    // Zero is reserved for no ink. Round half up over the positive range.
    constexpr int span = full - 1;
    const auto scaled = std::int64_t{high - low} * (pressure - 1);
    return static_cast<std::uint16_t>(low + (scaled + span / 2) / span);
}

// Nonnegative endpoints, including decreasing coordinates and pressures.
int between(int a, int b, int step, int length) noexcept {
    const auto sum = std::int64_t{a} * (length - step) + std::int64_t{b} * step;
    return static_cast<int>((sum + length / 2) / length);
}
} // namespace

Dynamics::Dynamics(Settings settings) : settings_(settings) {
    if (settings.min_radius < 1 || settings.min_radius > settings.max_radius ||
        settings.max_radius > Canvas::max_radius)
        throw std::invalid_argument("invalid brush radius range");
    if (settings.min_opacity < 0 || settings.min_opacity > settings.max_opacity ||
        settings.max_opacity > full)
        throw std::invalid_argument("invalid brush opacity range");
}

Dab Dynamics::map(Sample sample) const noexcept {
    if (!sample.contact || !sample.pressure) return {};
    return {interpolate(settings_.min_radius, settings_.max_radius, sample.pressure),
            interpolate(settings_.min_opacity, settings_.max_opacity, sample.pressure)};
}

void Dynamics::dab(Canvas& canvas, Sample sample) const {
    const auto mapped = map(sample);
    if (!mapped.opacity) return;
    sample.pressure = mapped.opacity;
    canvas.dab(sample, mapped.radius);
}

Replay::Replay(int width, int height, Settings settings, Taper taper)
    : ink_(width, height), width_(width), height_(height), dynamics_(settings),
      min_radius_(settings.min_radius), max_radius_(settings.max_radius), taper_(taper) {
    if (taper.start < 0 || taper.start > Taper::max_length ||
        taper.end < 0 || taper.end > Taper::max_length)
        throw std::invalid_argument("invalid brush taper length");
    // Keep at least the current centre for stationary pressure changes.
    tail_.resize(static_cast<std::size_t>(std::max(1, taper.end)));
}

std::size_t Replay::slot(std::size_t index) const {
    const auto offset = head_ + index;
    return offset < tail_.size() ? offset : offset - tail_.size();
}

Dab Replay::tip(const Point& p, std::size_t to_end) const {
    Dab result = dynamics_.map(p.sample);
    if (!p.from_start && !to_end) return result; // isolated tap
    const auto ramp = [&](int distance, int length) {
        return distance >= length ? int{result.radius}
                                  : between(min_radius_, result.radius, distance, length);
    };
    result.radius = static_cast<std::uint16_t>(
        std::min(ramp(p.from_start, taper_.start), ramp(static_cast<int>(to_end), taper_.end)));
    return result;
}

Bounds Replay::footprint(const Point& p) const {
    if (!p.visible.opacity) return {};
    return circle(p.sample, p.visible.radius, width_, height_);
}

void Replay::deposit() {
    const auto& p = tail_[head_];
    ink_.dab({p.sample.x, p.sample.y, p.visible.opacity, true}, p.visible.radius);
    head_ = slot(1);
    --count_;
}

void Replay::push(Sample sample, Bounds& damage) {
    // Saturate once the start ramp is past, keeping zero unique to the tap.
    const int distance = count_ ? std::min(tail_[slot(count_ - 1)].from_start + 1,
                                           std::max(1, taper_.start)) : 0;
    if (count_ == tail_.size()) {
        // The incoming centre puts the oldest point beyond the end ramp.
        auto& first = tail_[head_];
        first.visible = tip(first, count_);
        damage.include(footprint(first));
        deposit();
    }
    tail_[slot(count_)] = {sample, distance, {}};
    ++count_;
}

Bounds Replay::append(Sample sample) {
    if (!drawable(sample, width_, height_)) {
        finish();
        return {};
    }
    const Sample from = previous_;
    previous_ = sample;
    Bounds damage = preview_;
    if (!count_) {
        push(sample, damage);
    } else if (sample.x == from.x && sample.y == from.y) {
        // A stationary contact paints once at peak pressure. The next move
        // still starts at the latest pressure, even when it was lower.
        auto& last = tail_[slot(count_ - 1)].sample;
        if (last.pressure >= sample.pressure) return {};
        last = sample;
    } else {
        const int steps = std::max(std::abs(sample.x - from.x), std::abs(sample.y - from.y));
        for (int i = 1; i <= steps; ++i) {
            const auto pressure = between(from.pressure, sample.pressure, i, steps);
            push({between(from.x, sample.x, i, steps), between(from.y, sample.y, i, steps),
                  static_cast<std::uint16_t>(pressure), true}, damage);
        }
    }

    // A moving tap can shrink while the old tail widens. Cache the new tips
    // once per input, and redraw both the old and the new footprints.
    preview_ = {};
    for (std::size_t i = 0; i < count_; ++i) {
        auto& p = tail_[slot(i)];
        p.visible = tip(p, count_ - 1 - i);
        preview_.include(footprint(p));
    }
    damage.include(preview_);
    return damage;
}

Bounds Replay::append(std::span<const Sample> samples) {
    Bounds damage;
    for (const auto sample : samples) damage.include(append(sample));
    return damage;
}

std::uint16_t Replay::alpha(int x, int y) const {
    if (x < 0 || x >= width_ || y < 0 || y >= height_) return 0;
    auto value = ink_.alpha(x, y);
    if (x < preview_.left || x >= preview_.right || y < preview_.top || y >= preview_.bottom)
        return value;
    // Preview pending circles in exactly the order in which finish deposits
    // them, rounding source-over separately after each dab.
    for (std::size_t i = 0; i < count_ && value < full;) {
        const auto& p = tail_[slot(i)];
        const int dx = x - p.sample.x, dy = y - p.sample.y;
        // Each axis advances by at most one pixel per step. Skip centres
        // that cannot reach this pixel even with the largest allowed tip.
        const int gap = std::max(std::abs(dx), std::abs(dy)) - max_radius_;
        if (gap > 0) {
            i += static_cast<std::size_t>(gap);
            continue;
        }
        if (dx * dx + dy * dy <= p.visible.radius * p.visible.radius)
            value = over(value, p.visible.opacity);
        ++i;
    }
    return value;
}

const Canvas& Replay::finish() & {
    while (count_) deposit();
    preview_ = {};
    previous_ = {};
    return ink_;
}

FixedPen::FixedPen(int width, int height, Brush brush)
    : ink_(width, height), stroke_(ink_, brush), width_(width), height_(height),
      radius_(brush.radius),
      unit_spacing_(brush.spacing == 1 || (!brush.spacing && brush.radius / 4 <= 1)) {}

void FixedPen::deposit_tap() {
    if (peak_ && !stroke_.active())
        stroke_.append({previous_.x, previous_.y, peak_, true});
}

Bounds FixedPen::append(Sample sample) {
    if (!drawable(sample, width_, height_)) {
        finish();
        return {};
    }

    // Only a new peak can change the ink at a stationary centre. The first
    // circle stays visible through alpha() without allocating any tile.
    if (!previous_.contact || (sample.x == previous_.x && sample.y == previous_.y)) {
        previous_ = sample;
        if (sample.pressure <= peak_) return {};
        peak_ = sample.pressure;
        if (stroke_.active()) return stroke_.append(sample);
        return circle(sample, radius_, width_, height_);
    }
    deposit_tap();
    // Start interpolation at the latest pressure, even after easing off.
    if (previous_.pressure != peak_) stroke_.append(previous_);

    // Stroke also paints every real endpoint, even between grid ticks.
    // Supply every possible integer endpoint on this exact segment so
    // inserting collinear events cannot add extra marks along the edge.
    Bounds damage;
    const int dx = sample.x - previous_.x, dy = sample.y - previous_.y;
    // A unit grid already visits all these points on an axial path. After
    // a diagonal it may have a fractional phase even on an axial segment.
    if (dx && dy) axial_ = false;
    const int parts = unit_spacing_ && axial_ ? 1 : std::gcd(dx, dy);
    if (parts > 1) {
        const int sx = dx / parts, sy = dy / parts;
        for (int i = 1; i < parts; ++i) {
            const int pressure = between(previous_.pressure, sample.pressure, i, parts);
            damage.include(stroke_.append({previous_.x + i * sx, previous_.y + i * sy,
                                           static_cast<std::uint16_t>(pressure), true}));
        }
    }
    damage.include(stroke_.append(sample));
    // On an axial move the old centre is at least as close to every
    // pixel behind it. No new tip can strengthen those pixels if its
    // pressure is bounded by the peak already painted there.
    if (sample.pressure <= peak_) {
        if (!dy) {
            if (dx > 0) damage.left = std::max(damage.left, previous_.x + 1);
            else damage.right = std::min(damage.right, previous_.x);
        } else if (!dx) {
            if (dy > 0) damage.top = std::max(damage.top, previous_.y + 1);
            else damage.bottom = std::min(damage.bottom, previous_.y);
        }
    }
    previous_ = sample;
    peak_ = sample.pressure;
    return damage;
}

Bounds FixedPen::append(std::span<const Sample> samples) {
    Bounds damage;
    for (const auto sample : samples) damage.include(append(sample));
    return damage;
}

std::uint16_t FixedPen::alpha(int x, int y) const {
    const auto base = ink_.alpha(x, y);
    if (!peak_ || stroke_.active() || x < 0 || y < 0 || x >= width_ || y >= height_) return base;
    const int dx = x - previous_.x, dy = y - previous_.y;
    if (std::abs(dx) > radius_ || std::abs(dy) > radius_) return base;

    // Interpolate coverage across the one-pixel rim in squared distance.
    // Half-pixel units keep both radii integral. Round coverage before over.
    const int outer = 2 * radius_ + 1;
    const int band = 8 * radius_;
    const int weight = outer * outer - 4 * (dx * dx + dy * dy);
    if (weight <= 0) return base;
    if (weight >= band) return over(base, peak_);
    return over(base, (weight * peak_ + band / 2) / band);
}

const Canvas& FixedPen::finish() & {
    deposit_tap();
    stroke_.finish();
    previous_ = {};
    peak_ = 0;
    axial_ = true;
    return ink_;
}

} // namespace slopigment::studio::brush
