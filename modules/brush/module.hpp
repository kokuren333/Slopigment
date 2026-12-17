// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "canvas.hpp"
#include "stroke.hpp"
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace slopigment::studio::brush {

// Endpoints at calibrated contact pressures 1 and 65535. Equal limits
// disable pressure variation for that channel.
struct Settings {
    int min_radius = 1;  // 1..Canvas::max_radius in document pixels
    int max_radius = 9;
    int min_opacity = 1; // 0..65535, zero opacity skips the dab
    int max_opacity = 65535;
};

struct Dab {
    std::uint16_t radius{};
    std::uint16_t opacity{};

    // Geometric width before clipping. Canvas includes both ends of the row.
    [[nodiscard]] constexpr int diameter() const noexcept {
        return radius ? 2 * radius + 1 : 0;
    }
};

class Dynamics {
public:
    // Invalid or reversed ranges throw std::invalid_argument at construction.
    explicit Dynamics(Settings settings = {});

    // No contact or zero pressure yields an empty dab.
    [[nodiscard]] Dab map(Sample sample) const noexcept;

    // Apply one sample at its original position, with Canvas overlap rules.
    void dab(Canvas& canvas, Sample sample) const;

private:
    Settings settings_;
};

// Optional radius ramps in raster steps (one pixel on the dominant axis).
// Each enabled end narrows to min_radius. A tap keeps its pressure-mapped size.
struct Taper {
    static constexpr int max_length = 1024;
    int start = 0;
    int end = 0;
};

// One sparse working surface. Keep the same Replay across input batches.
// Read alpha() while drawing and discard the surface to cancel the whole line.
class Replay {
public:
    // Both ramp lengths must be in 0..Taper::max_length. Zero disables a ramp.
    Replay(int width, int height, Settings settings = {}, Taper taper = {});
    Replay(const Replay&) = delete;
    Replay& operator=(const Replay&) = delete;

    // Returns a conservative, clipped half-open redraw rectangle.
    // Zero pressure, hover and out-of-bounds centres break interpolation.
    // At a stationary centre the peak paints once, the latest pressure
    // starts the next move. Empty batches have no effect.
    Bounds append(Sample sample);
    Bounds append(std::span<const Sample> samples);
    [[nodiscard]] std::uint16_t alpha(int x, int y) const;

    // Seal the current run without changing its appearance. The returned
    // surface belongs to this Replay and is valid until the next edit.
    const Canvas& finish() &;

private:
    struct Point {
        Sample sample;
        int from_start;
        Dab visible;
    };

    Canvas ink_;
    int width_, height_;
    Dynamics dynamics_;
    int min_radius_, max_radius_;
    Taper taper_;
    Sample previous_{};
    std::vector<Point> tail_;
    std::size_t head_{}, count_{};
    Bounds preview_{};

    [[nodiscard]] std::size_t slot(std::size_t index) const;
    [[nodiscard]] Dab tip(const Point& point, std::size_t to_end) const;
    [[nodiscard]] Bounds footprint(const Point& point) const;
    void deposit();
    void push(Sample sample, Bounds& damage);
};

// Fixed-width alternative to Replay. Calibrated pressure is the opacity.
// Within a continuous run, overlapping tips use the strongest coverage
// against the original ink. Keep this object across batches, discard it
// to cancel the whole working surface, including any earlier runs.
class FixedPen {
public:
    // Brush spacing controls the arc-length grid. Exact integer points on
    // the path (including the current tip) are also painted immediately.
    FixedPen(int width, int height, Brush brush);

    // Hover, zero pressure and off-paper centres end the current run.
    Bounds append(Sample sample);
    Bounds append(std::span<const Sample> samples);
    [[nodiscard]] std::uint16_t alpha(int x, int y) const;
    const Canvas& finish() &;

private:
    Canvas ink_;
    Stroke stroke_;
    int width_, height_, radius_;
    Sample previous_{};
    std::uint16_t peak_{};
    bool unit_spacing_, axial_ = true;

    void deposit_tap();
};

} // namespace slopigment::studio::brush
