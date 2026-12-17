// SPDX-License-Identifier: Apache-2.0
#include "product/generation/livepaint/display.hpp"
#include "product/generation/colorproject/view.hpp"
#include "product/workbench/detail.hpp"
#include "product/generation/livepaint/ink.hpp"

namespace slopigment::studio::livepaint {
namespace {
using color::Rgba16;
using surface::Rect;
using workbench::Paper;
using workbench::Pixel;

// Reduce by pixel area, enlarge between pixel centers. Coordinates are
// relative to the entire image so the same sample works for a dirty patch.
Rgba16 sample(int i, int extent, int size, bool thumbnail, auto read) {
    if (extent == size) return read(i);
    if (extent < size) {
        const auto n = std::int64_t(2 * i + 1) * extent - size;
        const int unit = size * 2;
        if (n <= 0) return read(0);
        const int lo = int(n / unit);
        if (lo == extent - 1 || n % unit == 0) return read(lo);
        const auto f = unsigned(((n % unit) * 65536 + size) / unit);
        const auto a = read(lo), b = read(lo + 1);
        const auto blend = [f](unsigned x, unsigned y) {
            return std::uint16_t((x * (65536 - f) + y * f + 32768) >> 16);
        };
        return {blend(a.r,b.r), blend(a.g,b.g), blend(a.b,b.b), blend(a.a,b.a)};
    }
    const int start = i * extent, end = start + extent;
    const int first = start / size, last = (end - 1) / size;
    // Keep the cost of a tiny layer thumbnail bounded on very large pages.
    const bool sparse = thumbnail && last - first >= 16;
    const int count = sparse ? 16 : last - first + 1;
    const unsigned divisor = sparse ? 16u : unsigned(extent);
    unsigned r{}, g{}, b{}, a{};
    for (int j = 0; j < count; ++j) {
        const int x = sparse ? (start + (2 * j + 1) * extent / 32) / size : first + j;
        const unsigned weight = sparse ? 1u : unsigned(std::min(end, (x + 1) * size) - std::max(start, x * size));
        const auto p = read(x);
        r += p.r * weight;
        g += p.g * weight;
        b += p.b * weight;
        a += p.a * weight;
    }
    const auto avg = [divisor](unsigned v) { return std::uint16_t((v + divisor / 2) / divisor); };
    return {avg(r), avg(g), avg(b), avg(a)};
}

void draw(Paper& paper, Rect page, Rect area, Pixel* output, int stride, bool small,
          LayerId layer = 0, int checker = 1) {
    const auto& doc = paper.session.document();
    const auto* overlay = paper.session.preview_ink(paper.preview);
    const auto plane = layer ? std::optional{doc.layer_pixels(layer)} : std::nullopt;
    for (int j = area.y; j < workbench::bottom(area); ++j) {
        for (int i = area.x; i < workbench::right(area); ++i) {
            bool ink = !plane;
            const auto pixel = sample(j - page.y, paper.all.bottom, page.height, small, [&](int y) {
                return sample(i - page.x, paper.all.right, page.width, small, [&](int x) {
                    ++paper.stats.source_pixels;
                    if (plane) return plane->pixel(x,y);
                    const auto p = colorproject::display(doc,x,y,overlay);
                    ink = ink && ink_only(doc,p,x,y);
                    return p;
                });
            });
            auto& dest = output[(j - area.y) * stride + (i - area.x)];
            if (plane) {
                const auto g = std::uint8_t((i/checker + j/checker) % 2 ? 214 : 241);
                dest = display_rgb(color::source_over(pixel, color::from_srgb8({g,g,g,255})),false);
            } else {
                dest = display_rgb(pixel,ink);
            }
        }
    }
}
} // namespace

void image(Paper& paper, gui::Frame& frame, const workbench::Layout& layout, Rect area) {
    // The gray backing is not a color cache. Keep its source invalidations
    // until the last color edit is undone or a provisional mark is cancelled.
    paper.cached = {};
    paper.patch.resize(workbench::pixels(area));
    draw(paper, layout.paper, area, paper.patch.data(), area.width, false);
    paper.stats.canvas_pixels += paper.patch.size();
    frame.images.push_back({area, paper.patch});
}

void thumbnail(Paper& paper, gui::Frame& frame, Rect box, LayerId layer, int checker) {
    if (!box.visible()) return;
    auto& cache = layer ? paper.thumbs[layer] : paper.map;
    const Rect size{0,0,box.width,box.height};
    if (size != cache.size) {
        cache.size = size;
        cache.rgb.resize(workbench::pixels(size));
        cache.dirty = paper.all;
    }
    const auto dirty = cache.dirty;
    if (!dirty.empty()) {
        const auto left = [](int i, int size, int extent) { return workbench::mul(std::max(0,i-1),size,extent); };
        const int x = left(dirty.left,box.width,paper.all.right);
        const int y = left(dirty.top,box.height,paper.all.bottom);
        const int w = box.width - x - left(paper.all.right-dirty.right,box.width,paper.all.right);
        const int h = box.height - y - left(paper.all.bottom-dirty.bottom,box.height,paper.all.bottom);
        draw(paper, size, {x,y,w,h}, cache.rgb.data()+y*box.width+x, box.width, layer!=0, layer, checker);
        cache.dirty = {};
        ++paper.stats.thumbnails;
    }
    frame.images.push_back({box, cache.rgb});
}

void layer_thumbnail(Paper& paper, std::vector<LayerId>& colors, gui::Frame& frame,
                     Rect box, LayerId layer, int checker) {
    // Ink thumbnails emphasize line coverage. RGBA thumbnails instead
    // composite over checkers. Invalidate the full thumbnail exactly when
    // switching samplers, including Undo and Redo of the first colored mark.
    const auto& doc = paper.session.document();
    const bool color = generation::has_color(doc) && doc.layer_pixels(layer).is_color();
    if (color || !colors.empty()) {
        std::erase_if(colors, [&](LayerId id) { return !paper.thumbs.contains(id); });
        const auto old = std::find(colors.begin(),colors.end(),layer);
        if (color != (old != colors.end())) {
            paper.thumbs[layer].dirty = paper.all;
            if (color) colors.push_back(layer);
            else colors.erase(old);
        }
    }
    if (color) thumbnail(paper,frame,box,layer,checker);
    else paper.thumbnail(frame,box,layer,checker);
}
} // namespace slopigment::studio::livepaint
