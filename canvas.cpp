// SPDX-License-Identifier: Apache-2.0
#include "canvas.hpp"
#include <algorithm>
#include <stdexcept>

namespace slopigment {
Canvas::Canvas(int width, int height) : width_(width), height_(height) {
    if (width < 1 || height < 1 || width > 32768 || height > 32768)
        throw std::invalid_argument("canvas side must be in 1..32768");
}
bool Canvas::inside(int x, int y) const {
    return x >= 0 && x < width_ && y >= 0 && y < height_;
}
int Canvas::key(int x, int y) const {
    return (y / side) * ((width_ + side - 1) / side) + x / side;
}
void Canvas::insert_tile(int column, int row, const Tile& pixels) {
    const int columns = (width_ + side - 1) / side;
    if (column < 0 || row < 0 || column >= columns || row > (height_ - 1) / side)
        throw std::invalid_argument("tile outside canvas");
    const int w = std::min(side, width_ - column * side);
    const int h = std::min(side, height_ - row * side);
    if (w != side || h != side) {
        for (int y = 0; y < side; ++y)
            for (int x = y < h ? w : 0; x < side; ++x)
                if (pixels[offset(x, y)]) throw std::invalid_argument("ink outside canvas");
    }
    if (!tiles_.try_emplace(row * columns + column, pixels).second)
        throw std::invalid_argument("duplicate tile");
}
std::uint16_t Canvas::alpha(int x, int y) const {
    if (!inside(x, y)) return 0;
    auto it = tiles_.find(key(x, y));
    return it == tiles_.end() ? 0 : it->second[offset(x, y)];
}
void Canvas::dab(Sample s, int radius) {
    if (!s.contact || !s.pressure || !inside(s.x, s.y)) return;
    if (radius < 1 || radius > max_radius) throw std::invalid_argument("invalid radius");
    const auto rr = radius * radius;
    for (int y = std::max(0, s.y-radius); y <= std::min(height_-1, s.y+radius); ++y) {
        const int dy = y-s.y;
        Tile* tile = nullptr;
        int last = -1;
        for (int x = std::max(0, s.x-radius); x <= std::min(width_-1, s.x+radius); ++x) {
            const int dx = x-s.x;
            if (dx*dx + dy*dy > rr) continue;
            const int id = key(x,y);
            if (id != last) {
                tile = &tiles_[id];
                last = id;
            }
            auto& a = (*tile)[offset(x,y)];
            a = over(a, s.pressure);
        }
    }
}
} // namespace slopigment
