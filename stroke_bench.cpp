// SPDX-License-Identifier: Apache-2.0
#include "stroke.hpp"
#include <algorithm>
#include <chrono>
#include <iomanip>
#include <iostream>
#include <vector>

using namespace slopigment;

namespace {
using Clock = std::chrono::steady_clock;
constexpr int side = 4096, margin = 128;
constexpr int length = side - 2 * margin;

struct Timing {
    std::vector<double> us;

    void add(Clock::duration elapsed) {
        us.push_back(std::chrono::duration<double, std::micro>(elapsed).count());
    }
    void print() {
        std::sort(us.begin(), us.end());
        const auto rank = [&](std::size_t p) { return us[(us.size() * p + 99) / 100 - 1]; };
        std::cout << ',' << us.size() << ',' << rank(50) << ',' << rank(95) << ',' << us.back();
    }
};

// Alternate direction on each row. Each row straddles a tile seam.
bool run(int radius, int stride, int lines, bool continuous) {
    std::vector<Canvas> layers;
    layers.reserve(8);
    for (int i = 0; i < 8; ++i) layers.emplace_back(side, side);
    auto& canvas = layers.front();
    Stroke pen(canvas, {radius});
    const int pitch = side / lines;
    for (int pass = 0; pass < 2; ++pass) {
        Timing down, move, up;
        down.us.reserve(static_cast<std::size_t>(lines));
        up.us.reserve(static_cast<std::size_t>(lines));
        move.us.reserve(static_cast<std::size_t>(lines * length / stride));
        const auto initial = canvas.tile_count();
        std::size_t peak_saved = 0;
        int missing = 0;
        for (int row = 0; row < lines; ++row) {
            const int y = pitch / 2 + pitch * row;
            for (int i = 0; i <= length; i += stride) {
                const int x = margin + (row % 2 ? length - i : i);
                const Sample s{x, y, static_cast<std::uint16_t>(1 + 65534 * i / length), true};
                const auto start = Clock::now();
                if (continuous) pen.append(s);
                else canvas.dab(s, radius);
                const auto end = Clock::now();
                (i == 0 ? down : move).add(end - start);
                if (!canvas.alpha(x, y)) ++missing;
            }
            peak_saved = std::max(peak_saved, pen.saved_tile_count());
            const Sample release{0, 0, 0, false};
            const auto start = Clock::now();
            if (continuous) pen.append(release);
            else canvas.dab(release, radius);
            up.add(Clock::now() - start);
        }

        // Untimed correctness checks, including the entire band around each line.
        int gaps = 0;
        std::uint64_t checksum = 0;
        for (int row = 0; row < lines; ++row) {
            const int y = pitch / 2 + pitch * row;
            for (int x = margin; x <= margin + length; ++x)
                if (!canvas.alpha(x, y)) ++gaps;
            for (int j = y - radius; j <= y + radius; ++j)
                for (int x = 0; x < side; ++x)
                    checksum = checksum * 65537u + canvas.alpha(x, j);
        }
        const auto tiles = canvas.tile_count();
        std::cout << (continuous ? "stroke" : "dab") << ',' << radius << ',' << stride << ','
                  << (pass ? "repeat" : "new") << ',' << missing << ',' << gaps << ','
                  << tiles << ',' << tiles - initial << ',' << peak_saved << ','
                  << (tiles + peak_saved) * Canvas::tile_bytes() << ',' << checksum;
        down.print();
        move.print();
        up.print();
        std::cout << '\n';
        if (missing || (continuous && gaps)) return false;
    }
    return true;
}
} // namespace

int main() {
#ifndef NDEBUG
    std::cerr << "Use a Release build for timing.\n";
#endif
    std::cout << std::fixed << std::setprecision(3)
              << "path,radius_px,stride_px,pass,missing_contacts,gaps,tiles,new_tiles,saved_peak,"
                 "tile_payload_bytes,checksum";
    for (auto kind : {"down", "move", "up"})
        for (auto metric : {"n", "p50_us", "p95_us", "max_us"})
            std::cout << ',' << kind << '_' << metric;
    std::cout << '\n';
    for (int stride : {1, 12, 64})
        if (!run(16, stride, 32, false) || !run(16, stride, 32, true)) return 1;
    // Thin pen, broad brush, and a short stress case at the radius limit.
    if (!run(1, 12, 32, true) || !run(128, 12, 8, true) || !run(1024, 256, 1, true))
        return 1;
}
