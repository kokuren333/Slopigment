// SPDX-License-Identifier: Apache-2.0
#include "modules/lasso/module.hpp"
#include "test_support.hpp"
#include <algorithm>
#include <array>
#include <limits>
#include <random>

namespace slopigment::studio::lasso {
namespace {
using Path = std::vector<Point>;

bool same(Bounds a, Bounds b) {
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

// Independent oracle: cast a ray to the right at each pixel centre, with
// doubled coordinates and a strict cross-product test. No scan conversion.
bool inside(std::span<const Contour> loops, int x, int y) {
    bool hit = false;
    for (const auto loop : loops) {
        Point a = loop.back();
        for (Point b : loop) {
            if ((a.y > y) != (b.y > y)) {
                const auto side = (2LL * a.x - 2LL * x - 1) * (b.y - a.y) +
                                  (2LL * y + 1 - 2LL * a.y) * (b.x - a.x);
                if (b.y > a.y ? side > 0 : side < 0) hit = !hit;
            }
            a = b;
        }
    }
    return hit;
}

Raster verify(Bounds clip, std::span<const Contour> loops) {
    const Raster result = rasterize(clip, loops);
    CHECK(result.status == Status::Ok);
    std::size_t count = 0, i = 0;
    Bounds tight;
    for (int y = clip.top; y < clip.bottom; ++y) {
        bool active = false;
        for (int x = clip.left; x < clip.right; ++x) {
            const bool selected = inside(loops, x, y);
            if (selected) {
                ++count;
                tight.include({x, y, x + 1, y + 1});
                if (!active) {
                    CHECK(i < result.runs.size());
                    CHECK(result.runs[i].y == y && result.runs[i].left == x);
                }
            } else if (active) {
                CHECK(result.runs[i].right == x);
                ++i;
            }
            active = selected;
        }
        if (active) {
            CHECK(result.runs[i].right == clip.right);
            ++i;
        }
    }
    CHECK(i == result.runs.size() && result.selected == count && same(tight, result.bounds));
    return result;
}

void clipping_and_ties() {
    constexpr int m = max_coordinate;
    const Path covering{{-m,-m},{m,-m},{m,m},{-m,m}};
    const Path sloping{{-m,-m},{m,m},{m,-m}};
    const Bounds clip{3, 4, 10, 12};
    const auto all = verify(clip, std::array<Contour, 1>{covering});
    CHECK(all.selected == 56 && same(all.bounds, clip));
    const auto diagonal = verify(clip, std::array<Contour, 1>{sloping});
    CHECK(diagonal.runs.front() == Run{4,4,10});
    CHECK(diagonal.runs.back() == Run{9,9,10});
    const Path off{{-12,-9},{2,30},{-7,9}};
    CHECK(verify(clip, std::array<Contour, 1>{off}).runs.empty());
    const Path path{{3,7},{14,0},{7,13},{-6,7},{7,6},{3,7},{3,7}};
    const auto cropped = verify(clip, std::array<Contour, 1>{path});
    CHECK(cropped.selected > 0 && cropped.selected < all.selected);

    // Signed area is zero, but both lobes are selected. Diagonal ties
    // belong to the interval on their right.
    const Path bow{{0,0},{6,6},{0,6},{6,0}};
    const auto r = verify({0,0,6,6}, std::array<Contour, 1>{bow});
    CHECK(r.selected == 18);
    CHECK(r.runs == std::vector<Run>{{0,0,5},{1,1,4},{2,2,3},{3,2,3},{4,1,4},{5,0,5}});
    const Path cross{{0,0},{5,5},{0,5},{5,0}};
    CHECK(verify({0,0,5,5}, std::array<Contour, 1>{cross}).selected == 12);
}

void holes_and_zero_area() {
    const Bounds clip{0,0,10,10};
    const Path outer{{1,1},{9,1},{9,9},{1,9}};
    Path inner{{3,3},{7,3},{7,7},{3,7}};
    const Path island{{4,4},{6,4},{6,6},{4,6}};
    const auto ring = verify(clip, std::array<Contour, 2>{outer, inner});
    CHECK(ring.selected == 48);
    CHECK(verify(clip, std::array<Contour, 3>{inner, island, outer}).selected == 52);
    std::reverse(inner.begin(), inner.end());
    CHECK(verify(clip, std::array<Contour, 2>{inner, outer}).runs == ring.runs);
    const Path retraced{{1,1},{9,1},{9,9},{1,9},{1,1},{3,3},{7,3},{7,7},{3,7},{3,3},{1,1}};
    CHECK(verify(clip, std::array<Contour, 1>{retraced}).runs == ring.runs);
    CHECK(verify(clip, std::array<Contour, 2>{outer, outer}).runs.empty());
    for (const Path& loop : {Path{{0,1},{4,1},{6,1}}, Path{{2,2},{2,2},{2,2}},
                             Path{{0,0},{8,4},{2,1},{6,3}}, Path{{0,0},{1,0},{0,1}}}) {
        const auto r = verify(clip, std::array<Contour, 1>{loop});
        CHECK(r.selected == 0 && r.bounds.empty() && r.runs.empty());
    }
}

void budgets() {
    constexpr Bounds full{0,0,32768,32768};
    const Path big{{0,0},{32768,0},{32768,32768},{0,32768}};
    const std::array<Contour, 1> path{big};
    const auto all = rasterize(full, path);
    CHECK(all.status == Status::Ok && all.selected == 32768u * 32768u);
    CHECK(all.runs.size() == 32768);
    const auto reject = [](Raster r, Status why) {
        CHECK(r.status == why && r.runs.empty() && r.bounds.empty() && r.selected == 0);
    };
    reject(rasterize({}, path), Status::Invalid);
    reject(rasterize({-1,0,1,2}, path), Status::Invalid);
    reject(rasterize({0,0,1,32769}, path), Status::Invalid);
    reject(rasterize(full, {}), Status::Invalid);
    for (std::size_t n = 0; n < 3; ++n)
        reject(rasterize(full, std::array{Contour{big}.first(n)}), Status::Invalid);
    std::stop_source source;
    source.request_stop();
    reject(rasterize(full, path, source.get_token()), Status::Canceled);
    for (const int extreme : {std::numeric_limits<int>::min(), -max_coordinate - 1,
                              max_coordinate + 1, std::numeric_limits<int>::max()}) {
        const Path bad{{0,0},{extreme,0},{1,1}};
        reject(rasterize(full, std::array<Contour, 1>{bad}), Status::Limit);
    }
    Path trace = big;
    trace.resize(max_points, big.front());
    CHECK(rasterize(full, std::array<Contour, 1>{trace}).runs == all.runs);
    trace.push_back({1,1});
    reject(rasterize(full, std::array<Contour, 1>{trace}), Status::Limit);
    reject(rasterize(full, std::array<Contour, 2>{Contour{trace}.first(max_points), big}),
           Status::Limit);
    std::vector<Contour> many(max_contours, big);
    CHECK(rasterize({0,0,2,2}, many).status == Status::Ok);
    many.push_back(big);
    reject(rasterize(full, many), Status::Limit);
    many.assign(max_crossings / (2 * 32768), big);
    CHECK(rasterize(full, many).status == Status::Ok);
    many.push_back(big);
    reject(rasterize(full, many), Status::Limit);
    CHECK(rasterize({0,0,2,2}, many).selected == 4); // Only clipped rows count.
}

void parity_corpus() {
    std::mt19937 rng(31299);
    for (int trial = 0; trial < 1000; ++trial) {
        std::vector<Path> paths(1 + rng() % 4);
        std::vector<Contour> contours;
        for (Path& path : paths) {
            path.resize(3 + rng() % 17);
            for (auto& p : path)
                p = {static_cast<int>(rng() % 37) - 11, static_cast<int>(rng() % 39) - 12};
            contours.emplace_back(path);
        }
        const Bounds clip{static_cast<int>(rng() % 8), static_cast<int>(rng() % 8), 16, 17};
        const auto expected = verify(clip, contours);
        for (Path& path : paths) {
            std::reverse(path.begin(), path.end());
            std::rotate(path.begin(), path.begin() + 1, path.end());
        }
        std::reverse(contours.begin(), contours.end());
        const auto reversed = rasterize(clip, contours);
        CHECK(reversed.status == Status::Ok && expected.runs == reversed.runs);
    }
}
} // namespace

void raster_tests() {
    clipping_and_ties();
    holes_and_zero_area();
    budgets();
    parity_corpus();
}
} // namespace slopigment::studio::lasso
