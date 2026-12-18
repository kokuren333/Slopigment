// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "canvas.hpp"
#include <memory>
#include <span>

namespace slopigment {
enum class TipShape : std::uint8_t { Round, Soft, Flat, Ink };
enum class Deposition : std::uint8_t { Uniform, Buildup };

struct Brush {
    int radius = 1;   // pixels, 1..Canvas::max_radius
    int spacing = 0;  // pixels, 1..radius, or zero for max(1, radius / 4)
    bool eraser=false;
    TipShape shape{TipShape::Round};
    std::uint8_t grain{}; // 0..100, fixed to document pixels; erasers stay solid
    Deposition deposition{Deposition::Uniform};

    [[nodiscard]] constexpr bool builds_up() const {
        return !eraser && deposition == Deposition::Buildup;
    }

    [[nodiscard]] constexpr bool valid_tip() const {
        return shape <= TipShape::Ink && grain <= 100 && deposition <= Deposition::Buildup;
    }
};

// Opt-in on a live, calibrated contact. Off keeps Sample::pressure as
// coverage, including the caller's existing density mapping. On uses the
// calibrated pressure for radius and maps opacity independently at each dab.
struct WidthDynamics {
    bool enabled{};
    bool pressure_opacity{true};
    std::uint8_t density{100}; // 1..100 percent

    [[nodiscard]] bool valid() const { return density >= 1 && density <= 100; }
    // Ink gently fades at the ends but reaches full opacity at 60% pressure;
    // other shapes keep the linear law. Off means constant density for both.
    [[nodiscard]] std::uint16_t opacity(std::uint16_t pressure,
                                        TipShape shape = TipShape::Round) const;
    [[nodiscard]] int spacing(Brush brush) const;
};

// Conservative, half-open redraw rectangle in canvas coordinates.
struct Bounds {
    int left{}, top{}, right{}, bottom{};
    [[nodiscard]] bool empty() const { return left >= right || top >= bottom; }
    void include(Bounds other);
};

// Keep the canvas in place and use a single writer while a contact is active.
// Changes are immediately visible via Canvas::alpha. Ending the object keeps them.
class Stroke {
public:
    // In Buildup only, flow controls each distance-based dab. The first
    // sample paints immediately; there is no extra final or stationary dab.
    Stroke(Canvas& canvas, Brush brush, WidthDynamics width = {}, std::uint16_t flow = 65535);
    Stroke(const Stroke&) = delete;
    Stroke& operator=(const Stroke&) = delete;

    Bounds append(Sample sample);
    Bounds append(std::span<const Sample> samples); // batch boundaries have no meaning
    void finish() noexcept; // also done on hover, zero pressure or leaving the canvas
    Bounds cancel() noexcept; // restore just the active contact
    [[nodiscard]] bool active() const { return previous_.contact; }
    [[nodiscard]] std::size_t saved_tile_count() const { return saved_; }

private:
    struct Edit {
        Canvas::Tile* live{};
        std::unique_ptr<Canvas::Tile> before; // null for newly allocated tiles
        void paint(std::size_t offset, std::size_t count, std::uint16_t alpha, bool buildup);
    };
    Canvas& canvas_;
    bool erase_=false;
    TipShape shape_;
    std::uint8_t grain_;
    bool buildup_;
    std::uint16_t flow_;
    WidthDynamics width_;
    int radius_;
    std::int64_t step_{}, next_{};
    Sample previous_{};
    Bounds damage_{};
    std::unordered_map<int, Edit> edits_;
    std::size_t saved_{};

    Edit& edit(int id);
    Bounds stamp(int cx, int cy, std::uint16_t pressure);
};

// One completed command. Use Stroke::append for streaming the same sequence.
Bounds draw_stroke(Canvas& canvas, Brush brush, std::span<const Sample> samples);
} // namespace slopigment
