// SPDX-License-Identifier: Apache-2.0
#include "product/panels/selection/detail.hpp"
#include "product/workbench/detail.hpp"
#include <bit>

namespace slopigment::studio::dockui::selection {
namespace {
using workbench::Palette;
using workbench::Pixel;
constexpr Palette colors{};

void fill(surface::List& list, Rect r, Pixel rgb) {
    if (r.visible()) list.push_back({surface::Op::Fill, r, rgb});
}

// Surface lists have no image primitive. Bound the number of source samples
// and combine flat runs. Output edges use the same pixel centres as input.
struct Grid {
    int width, height;
    Rect dest;
    std::vector<std::uint8_t> cells;

    Grid(int w, int h, Rect r)
        : width(w), height(h), dest(r), cells(static_cast<std::size_t>(w * h)) {}

    static int edge(int i, int extent, int n) {
        return (2 * i * extent + n - 1) / (2 * n);
    }
    int left(int x) const { return dest.x + edge(x, dest.width, width); }
    int top(int y) const { return dest.y + edge(y, dest.height, height); }
    Rect box(int x, int end, int y) const {
        return {left(x), top(y), left(end) - left(x), top(y + 1) - top(y)};
    }
    std::uint8_t& at(int x, int y) { return cells[static_cast<std::size_t>(y * width + x)]; }
    bool inside(int x, int y) const {
        return x >= 0 && y >= 0 && x < width && y < height &&
               cells[static_cast<std::size_t>(y * width + x)] != 0;
    }
};

// Map cell centres in both directions. For every sampled layer pixel, this
// sends its selection back to the same display cell even under reduction.
int center(int i, int from, int to) {
    return (2 * i + 1) * to / (2 * from);
}

void project_mask(Grid& grid, const Mask& mask, Bounds source) {
    const int w = source.right - source.left, h = source.bottom - source.top;
    for (const auto& tile : mask.image) {
        const auto p = tile.at;
        if (p.x >= source.right || p.x + tile_side <= source.left) continue;
        for (int y = std::max(p.y, source.top); y < std::min(p.y + tile_side, source.bottom); ++y) {
            auto bits = tile.bits[static_cast<std::size_t>(y - p.y)];
            const int line = center(y - source.top, h, grid.height);
            while (bits) {
                const int first = std::countr_zero(bits);
                const int end = first + std::countr_one(bits >> first);
                bits = end == tile_side ? 0 : bits & (~std::uint64_t{0} << end);
                const int lo = std::max(p.x + first, source.left);
                const int hi = std::min(p.x + end, source.right);
                if (lo >= hi) continue;
                // A positive sample always remains visible when reduced.
                const int a = center(lo - source.left, w, grid.width);
                const int b = center(hi - 1 - source.left, w, grid.width);
                std::fill_n(&grid.at(a, line), b - a + 1, std::uint8_t{1});
            }
        }
    }
}

Pixel tint(Pixel light, Pixel dark, unsigned value) {
    const auto channel = [&](int shift) {
        const auto a = (light >> shift) & 255u, b = (dark >> shift) & 255u;
        return ((a * (15 - value) + b * value + 7) / 15) << shift;
    };
    return channel(16) | channel(8) | channel(0);
}

void paint_layer(surface::List& list, const Canvas& ink, const Grid& grid, Bounds source) {
    for (int y = 0; y < grid.height; ++y) {
        const int sy = source.top + center(y, grid.height, source.bottom - source.top);
        int start = 0;
        Pixel current{};
        for (int x = 0; x < grid.width; ++x) {
            const int sx = source.left + center(x, grid.width, source.right - source.left);
            const unsigned level = (ink.alpha(sx, sy) * 15u + 32767u) / 65535u;
            const auto color = grid.inside(x, y) ? tint(colors.accent, colors.chosen, level)
                                                 : tint(colors.dim, colors.surround, level);
            if (x && color != current) {
                fill(list, grid.box(start, x, y), current);
                start = x;
            }
            current = color;
        }
        fill(list, grid.box(start, grid.width, y), current);
    }
}

void paint_edges(surface::List& list, const Grid& grid, int stroke) {
    // Outline both islands and holes, independently of the ink underneath.
    for (int y = 0; y < grid.height; ++y) {
        for (int x = 0; x < grid.width; ++x) {
            if (!grid.inside(x, y)) continue;
            auto cell = grid.box(x, x + 1, y);
            const int w = std::min(stroke, cell.width);
            if (!grid.inside(x - 1, y)) fill(list, {cell.x, cell.y, w, cell.height}, colors.focus);
            if (!grid.inside(x + 1, y))
                fill(list, {cell.x + cell.width - w, cell.y, w, cell.height}, colors.focus);
        }
        for (const int dy : {-1, 1}) {
            const auto edge = [&](int x) { return grid.inside(x, y) && !grid.inside(x, y + dy); };
            for (int x = 0; x < grid.width;) {
                if (!edge(x)) { ++x; continue; }
                const int start = x;
                while (edge(x)) ++x;
                auto r = grid.box(start, x, y);
                const int h = std::min(stroke, r.height);
                if (dy > 0) r.y += r.height - h;
                r.height = h;
                fill(list, r, colors.focus);
            }
        }
    }
}

// Clip before walking the segment. A captured pointer may be well outside
// the paper. The dim closing edge is feedback only, never a submitted point.
void line(Grid& grid, Bounds source, Point from, Point to, std::uint8_t value) {
    const double sx = double(grid.width) / (source.right - source.left);
    const double sy = double(grid.height) / (source.bottom - source.top);
    const double x = (from.x - source.left) * sx, y = (from.y - source.top) * sy;
    const double dx = (to.x - from.x) * sx, dy = (to.y - from.y) * sy;
    double begin = 0, end = 1;
    const auto clip = [&](double p, double delta, int length) {
        if (delta == 0) return p >= 0 && p <= length;
        const double a = -p / delta, b = (length - p) / delta;
        begin = std::max(begin, std::min(a, b));
        end = std::min(end, std::max(a, b));
        return begin <= end;
    };
    if (!clip(x, dx, grid.width) || !clip(y, dy, grid.height)) return;
    const int n = std::max(1, int(std::ceil((end - begin) * std::max(std::abs(dx), std::abs(dy)))));
    for (int i = 0; i <= n; ++i) {
        const auto t = begin + (end - begin) * i / n;
        const int a = std::clamp(int(x + t * dx), 0, grid.width - 1);
        const int b = std::clamp(int(y + t * dy), 0, grid.height - 1);
        grid.at(a, b) = value;
    }
}

void paint_trace(surface::List& list, const Projection& view, std::span<const Point> trace, int stroke) {
    const auto paper = view.paper;
    Grid grid(std::min(paper.width, 320), std::min(paper.height, 240), paper);
    if (trace.size() >= 3) line(grid, view.source, trace.back(), trace.front(), 1);
    Point last = trace.front();
    for (auto p : trace) {
        if (last != p || trace.size() == 1) line(grid, view.source, last, p, 2);
        last = p;
    }
    for (bool border : {true, false}) {
        for (int y = 0; y < grid.height; ++y) {
            for (int x = 0; x < grid.width;) {
                const auto value = grid.at(x, y);
                if (!value) { ++x; continue; }
                const int start = x++;
                while (x < grid.width && grid.at(x, y) == value) ++x;
                auto r = grid.box(start, x, y);
                if (border) r = workbench::intersect(workbench::inset(r, -stroke), paper);
                fill(list, r, border ? colors.edge : value == 1 ? colors.soft : colors.focus);
            }
        }
    }
}
} // namespace

Bounds review_window(Bounds page, const State& state) {
    if (!state.detail || state.bounds.empty()) return page;
    const auto b = state.bounds;
    // Leave context around the shape. This margin affects only inspection.
    const int dx = (b.right - b.left + 7) / 8, dy = (b.bottom - b.top + 7) / 8;
    return {std::max(page.left, b.left - dx), std::max(page.top, b.top - dy),
            std::min(page.right, b.right + dx), std::min(page.bottom, b.bottom + dy)};
}

void paint_preview(surface::List& list, const Canvas& ink, const Mask* mask,
                   const Projection& view, std::span<const Point> trace, int stroke) {
    const auto r = view.source;
    Grid grid(std::min({view.paper.width, r.right - r.left, 192}),
              std::min({view.paper.height, r.bottom - r.top, 160}), view.paper);
    if (mask) project_mask(grid, *mask, r);
    paint_layer(list, ink, grid, r);
    if (mask) paint_edges(list, grid, stroke);
    if (!trace.empty()) paint_trace(list, view, trace, stroke);
}
} // namespace slopigment::studio::dockui::selection
