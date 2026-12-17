// SPDX-License-Identifier: Apache-2.0
#include "modules/lasso/module.hpp"
#include <algorithm>
#include <new>

namespace slopigment::studio::lasso {
namespace {

struct Edge {
    Point start; // Endpoint with the smaller y, before clipping.
    int dx, dy, first, end;

    // First x whose centre is at or right of the crossing. Subtract the
    // half-pixel before rounding up. Division truncates toward zero, so
    // only a positive remainder needs adjustment. |numerator| < 2^44.
    int transition(int y) const noexcept {
        const std::int64_t n = (2LL * (y - start.y) + 1) * dx - dy;
        const int d = 2 * dy;
        return start.x + static_cast<int>(n / d + (n % d > 0));
    }
};

void append(Raster& out, int y, int left, int right) {
    if (left == right) return;
    if (!out.runs.empty() && out.runs.back().y == y && out.runs.back().right == left)
        out.runs.back().right = right;
    else
        out.runs.push_back({y, left, right});
    out.selected += static_cast<std::size_t>(right - left);
    out.bounds.include({left, y, right, y + 1});
}

} // namespace

Raster rasterize(Bounds clip, std::span<const Contour> contours, std::stop_token stop) try {
    if (stop.stop_requested()) return {Status::Canceled};
    if (clip.empty() || clip.left < 0 || clip.top < 0 || clip.right > 32768 ||
        clip.bottom > 32768 || contours.empty()) return {Status::Invalid};
    if (contours.size() > max_contours) return {Status::Limit};
    std::size_t points = 0;
    for (Contour loop : contours) {
        if (loop.size() < 3) return {Status::Invalid};
        if (loop.size() > max_points - points) return {Status::Limit};
        points += loop.size();
    }

    std::vector<Edge> edges;
    edges.reserve(points);
    std::size_t work = 0;
    for (Contour loop : contours) {
        if (stop.stop_requested()) return {Status::Canceled};
        for (Point p : loop)
            if (p.x < -max_coordinate || p.x > max_coordinate ||
                p.y < -max_coordinate || p.y > max_coordinate) return {Status::Limit};

        Point previous = loop.back();
        for (Point p : loop) {
            Point a = previous, b = p;
            previous = p;
            if (a.y > b.y) std::swap(a, b);
            const int first = std::max(a.y, clip.top), end = std::min(b.y, clip.bottom);
            if (first >= end) continue; // Includes horizontal and repeated edges.
            work += static_cast<std::size_t>(end - first);
            if (work > max_crossings) return {Status::Limit};
            edges.push_back({a, b.x - a.x, b.y - a.y, first, end});
        }
    }
    std::sort(edges.begin(), edges.end(), [](const Edge& a, const Edge& b) {
        return a.first < b.first;
    });

    Raster out;
    std::vector<const Edge*> active;
    std::vector<int> xs;
    auto next = edges.begin();
    for (int y = clip.top; next != edges.end() || !active.empty(); ++y) {
        if (stop.stop_requested()) return {Status::Canceled};
        std::erase_if(active, [y](const Edge* e) { return e->end <= y; });
        if (active.empty()) {
            if (next == edges.end()) break;
            y = next->first;
        }
        while (next != edges.end() && next->first == y) {
            active.push_back(&*next);
            ++next;
        }

        // Rounding and clamping are monotone. Keep coincident transitions
        // (including both ends of a retrace) so even-odd parity survives.
        xs.clear();
        for (const Edge* e : active)
            xs.push_back(std::clamp(e->transition(y), clip.left, clip.right));
        std::sort(xs.begin(), xs.end());
        for (std::size_t i = 1; i < xs.size(); i += 2) append(out, y, xs[i - 1], xs[i]);
    }
    if (stop.stop_requested()) return {Status::Canceled};
    return out;
} catch (const std::bad_alloc&) {
    return {Status::Limit};
}

} // namespace slopigment::studio::lasso
