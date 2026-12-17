// SPDX-License-Identifier: Apache-2.0
#include "product/panels/selection/detail.hpp"
#include "product/workbench/detail.hpp"
#include <bit>
#include <iterator>
#include <new>

namespace slopigment::studio::dockui::selection {
namespace {
using workbench::Pixel;
constexpr workbench::Palette colors{};

Rect clip_to(Rect clip, Rect visible) {
    const int x = std::max(clip.x, visible.x), y = std::max(clip.y, visible.y);
    const auto right = std::min<std::int64_t>(std::int64_t(clip.x) + clip.width, workbench::right(visible));
    const auto bottom = std::min<std::int64_t>(std::int64_t(clip.y) + clip.height, workbench::bottom(visible));
    if (right <= x || bottom <= y) return {};
    return {x, y, int(right - x), int(bottom - y)};
}

struct Axis {
    int start, length, source;
    // First destination cell whose centre reaches the given source edge.
    // Off-paper trace vertices can project beyond the range of int.
    std::int64_t edge(int i) const {
        const auto n = 2LL * i * length - source;
        const int d = 2 * source;
        return start + n / d + (n % d > 0);
    }
    // Mask spans stay on paper. If neither edge encloses a display centre,
    // show the span once at its midpoint, including at the page boundary.
    std::pair<int, int> cells(int lo, int hi) const {
        const int first = int(edge(lo)), end = int(edge(hi));
        if (first < end) return {first, end};
        const int at = start + int((std::int64_t(lo) + hi) * length / (2 * source));
        return {at, at + 1};
    }
};

struct Lines {
    Rect clip;
    int stroke;
    surface::List rims, marks;
    std::size_t budget{lasso::max_crossings};

    void add(Rect r, Pixel color) {
        const auto border = workbench::intersect(workbench::inset(r, -1), clip);
        if (!border.visible()) return;
        // Limit the display list, independently of the mask itself. The host
        // can repaint a smaller clip. Do not publish partial outlines.
        if (rims.size() >= lasso::max_points) throw Status::Limit;
        rims.push_back({surface::Op::Fill, border, colors.edge});
        r = workbench::intersect(r, clip);
        if (r.visible()) marks.push_back({surface::Op::Fill, r, color});
    }

    void spans(bool vertical, Axis along, Axis across, int row, int offset, bool high,
               std::uint64_t bits, Pixel color) {
        if (!bits) return;
        const auto [low, limit] = across.cells(row, row + 1);
        const int width = std::min(stroke, limit - low);
        const int at = high ? limit - width : low;
        while (bits) {
            const int first = std::countr_zero(bits);
            const int end = first + std::countr_one(bits >> first);
            bits = end == tile_side ? 0 : bits & (~std::uint64_t{0} << end);
            const auto [start, stop] = along.cells(offset + first, offset + end);
            const int n = stop - start;
            add(vertical ? Rect{at, start, width, n} : Rect{start, at, n, width}, color);
        }
    }

    void outline(const Mask& mask, Axis x, Axis y, Pixel color) {
        const Rows blank{};
        const auto neighbor = [&](int a, int b) -> const Rows& {
            if (const auto* tile = mask.find({a, b})) return tile->bits;
            return blank;
        };
        const int margin = stroke + 1;
        for (const auto& tile : mask.image) {
            const auto p = tile.at;
            if (x.edge(p.x + tile_side) < clip.x - margin || x.edge(p.x) > workbench::right(clip) + margin ||
                y.edge(p.y + tile_side) < clip.y - margin || y.edge(p.y) > workbench::bottom(clip) + margin)
                continue;
            const auto& rows = tile.bits;
            const auto& left = neighbor(p.x - tile_side, p.y);
            const auto& right = neighbor(p.x + tile_side, p.y);
            const auto above = neighbor(p.x, p.y - tile_side).back();
            const auto below = neighbor(p.x, p.y + tile_side).front();
            Rows starts{}, ends{};
            for (std::size_t k = 0; k < tile_side; ++k) {
                const auto row = rows[k];
                if (!row) continue;
                const auto up = k ? rows[k - 1] : above;
                const auto down = k + 1 < tile_side ? rows[k + 1] : below;
                spans(false, x, y, p.y + int(k), p.x, false, row & ~up, color);
                spans(false, x, y, p.y + int(k), p.x, true, row & ~down, color);
                // Transpose the exposed side bits for vertical runs. Reads
                // across tile seams prevent edges along the tile grid.
                auto transpose = [k](Rows& columns, std::uint64_t bits) {
                    for (; bits; bits &= bits - 1)
                        columns[static_cast<std::size_t>(std::countr_zero(bits))] |= std::uint64_t{1} << k;
                };
                transpose(starts, row & ~((row << 1) | (left[k] >> 63)));
                transpose(ends, row & ~((row >> 1) | (right[k] << 63)));
            }
            for (std::size_t k = 0; k < tile_side; ++k) {
                spans(true, y, x, p.x + int(k), p.y, false, starts[k], color);
                spans(true, y, x, p.x + int(k), p.y, true, ends[k], color);
            }
        }
    }

    // Walk the major axis in absolute client coordinates. Repainting a
    // subrectangle uses exactly the same line samples as a full repaint.
    void segment(Axis x, Axis y, Point a, Point b, Pixel color) {
        auto u = x.edge(a.x), v = y.edge(a.y), end = x.edge(b.x), last = y.edge(b.y);
        const bool vertical = std::abs(last - v) > std::abs(end - u);
        if (vertical) { std::swap(u, v); std::swap(end, last); }
        if (end < u) { std::swap(u, end); std::swap(v, last); }
        const auto low = vertical ? clip.y : clip.x;
        const auto high = low + (vertical ? clip.height : clip.width);
        const auto begin = std::max<std::int64_t>(u, low - stroke - 1);
        const auto stop = std::min<std::int64_t>(end, high + 1);
        if (begin > stop) return;
        const int near = (vertical ? clip.x : clip.y) - stroke - 1;
        const int far = (vertical ? workbench::right(clip) : workbench::bottom(clip)) + 1;
        if (std::min(v, last) > far || std::max(v, last) < near) return;
        const auto cost = v == last ? 1u : static_cast<std::size_t>(stop - begin + 1);
        if (budget < cost) throw Status::Limit;
        budget -= cost;
        const auto value = [&](std::int64_t at) {
            if (end == u) return v;
            return std::int64_t(std::llround(std::lerp(double(v), double(last), double(at - u) / double(end - u))));
        };
        for (auto first = begin; first <= stop;) {
            const auto cross = value(first);
            auto next = v == last ? stop + 1 : first + 1;
            while (next <= stop && value(next) == cross) ++next;
            if (cross >= near && cross <= far) {
                const int q = int(first), z = int(cross), length = int(next - first) + stroke - 1;
                add(vertical ? Rect{z, q, stroke, length} : Rect{q, z, length, stroke}, color);
            }
            first = next;
        }
    }
};
} // namespace

CanvasOverlay LassoPanel::overlay(const Context& ctx, const Tools& tools, Rect clip) try {
    if (!tools.lasso) return {};
    const auto status = check(ctx, ctx.target);
    if (status == Verdict::Stale || !matches(ctx)) return {Status::Stale};
    if (status == Verdict::Busy) return {Status::Busy};
    if (status != Verdict::Ready) return {Status::Invalid};
    const auto view = canvas_projection(ctx);
    if (press_ && press_->canvas && !press_->projection.same_as(view)) return {Status::Stale};
    clip = clip_to(clip, view.visible);
    if (!clip.visible()) return {};
    if (mask_) {
        const auto result = mask_->cache();
        if (result != Status::Ok) return {result};
    }
    Lines lines{clip, std::max(1, ctx.workspace.layout().px(1)), {}, {}};
    const Axis x{view.paper.x, view.paper.width, view.source.right};
    const Axis y{view.paper.y, view.paper.height, view.source.bottom};
    if (mask_) lines.outline(*mask_, x, y, pending() ? colors.accent : colors.ink);
    if (!points_.empty()) {
        if (points_.size() >= 3) lines.segment(x, y, points_.back(), points_.front(), colors.soft);
        Point last = points_.front();
        for (auto p : points_) {
            if (last != p || points_.size() == 1) lines.segment(x, y, last, p, colors.focus);
            last = p;
        }
    }
    lines.rims.insert(lines.rims.end(), std::make_move_iterator(lines.marks.begin()),
                      std::make_move_iterator(lines.marks.end()));
    return {Status::Ok, std::move(lines.rims)};
} catch (Status status) {
    return {status};
} catch (const std::bad_alloc&) {
    return {Status::Limit};
}
} // namespace slopigment::studio::dockui::selection
