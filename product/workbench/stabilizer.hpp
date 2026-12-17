// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "modules/contract.hpp"
#include <algorithm>
#include <cstdlib>
#include <optional>

namespace slopigment::studio::workbench {

// One captured contact, after mapping and pressure validation. Never queues
// input. The caller sends the optional previous tip BEFORE the current event.
class Stabilizer {
public:
    [[nodiscard]] std::optional<Sample> process(InkEvent& e, int amount) noexcept {
        if (!amount || e.event == Event::Cancel) {
            reset();
            return {};
        }
        if (e.event == Event::Begin) reset();
        auto& p = e.sample;
        if (e.event == Event::End || !p.contact || !p.pressure) {
            const auto tail = endpoint();
            reset();
            return tail;
        }
        if (!last_.contact) {
            start(p);
            return {};
        }

        const int dx = p.x - last_.x, dy = p.y - last_.y;
        const int step = std::max(std::abs(dx), std::abs(dy));
        if (step) {
            const auto dot = std::int64_t(dx)*dx_ + std::int64_t(dy)*dy_;
            const auto cross = std::abs(std::int64_t(dx)*dy_ - std::int64_t(dy)*dx_);
            // PointerInput has no timestamps. A two-step chord estimates
            // progress even if the tip swings across the line on every
            // packet (large steps are common in a reduced view).
            const int hx = dx + dx_, hy = dy + dy_;
            const int chord = std::max(std::abs(hx), std::abs(hy));
            const bool swing = cross && chord < step && step < 16;
            const bool fast = step >= 8 && !swing;

            // An abrupt turn after a sustained direction pins the vertex.
            // For a single short incoming edge look for a clear right
            // angle or a retrace across at least twice the lag limit.
            const int previous = std::max(std::abs(dx_), std::abs(dy_));
            const bool progress = dx*dx_ > 0 || dy*dy_ > 0;
            const bool corner = !progress && previous >= 4 && 4*std::abs(dot) <= cross;
            const bool retrace = !cross && std::min(step,previous) >= 2*max_lag;
            const bool incoming = straight_ >= 3 || (step >= 4 && (straight_ || corner));
            if (previous && (fast || incoming || retrace) && 2*dot <= cross) {
                const auto vertex = endpoint();
                start(p);
                dx_ = dx;
                dy_ = dy;
                return vertex;
            }

            const int history = fast ? 0 : amount * std::clamp(16 - chord, 0, 12);
            follow(p, hx, hy, history);
            straight_ = dot > 0 && 3*cross <= dot ? std::min(straight_+1, 3) : 0;
            dx_ = dx;
            dy_ = dy;
        }
        // Pressure-only packets refine this same tip, including in wet
        // paint. Repeating them must not move the pickup point.
        last_ = p;
        p.x = pixel(x_);
        p.y = pixel(y_);
        return {};
    }

    void reset() noexcept { *this = {}; }

private:
    static constexpr int unit = 256; // keep fractional motion between document pixels
    static constexpr int max_lag = 3;
    static int pixel(int value) noexcept { return (value + unit/2) / unit; }
    void follow(Sample p, int hx, int hy, int history) noexcept {
        const int tx = p.x * unit, ty = p.y * unit;
        if (!history) {
            x_ = tx;
            y_ = ty;
            vx_ = vy_ = 0;
            return;
        }
        // Estimate the direction from successive two-step chords. History
        // is nonzero only for chords < 16, so |vx|, |vy| <= 15 * unit.
        if (dx_ || dy_) {
            vx_ = (3*vx_ + hx*unit) / 4;
            vy_ = (3*vy_ + hy*unit) / 4;
        }
        // Remove one third of the lag along the line, keeping the full
        // smoothing across it. Never overshoot or drift past the 3px cap.
        const auto norm = std::int64_t(vx_)*vx_ + std::int64_t(vy_)*vy_;
        const auto dot = std::int64_t(x_-tx)*vx_ + std::int64_t(y_-ty)*vy_;
        const auto lag = [&](int offset, int axis) {
            const auto along = norm ? dot*axis/(3*norm) : 0;
            const int limit = std::clamp(offset, -max_lag*unit, max_lag*unit);
            return int(std::clamp<std::int64_t>((offset-along)*history/1600,
                                                std::min(0,limit), std::max(0,limit)));
        };
        x_ = tx + lag(x_-tx, vx_);
        y_ = ty + lag(y_-ty, vy_);
    }
    void start(Sample p) noexcept {
        last_ = p;
        x_ = p.x * unit;
        y_ = p.y * unit;
        dx_ = dy_ = vx_ = vy_ = 0;
        straight_ = 0;
    }
    [[nodiscard]] std::optional<Sample> endpoint() const noexcept {
        if (last_.contact && (last_.x != pixel(x_) || last_.y != pixel(y_))) return last_;
        return {};
    }
    Sample last_{};
    int x_{}, y_{}, dx_{}, dy_{}, vx_{}, vy_{}, straight_{};
};
} // namespace slopigment::studio::workbench
