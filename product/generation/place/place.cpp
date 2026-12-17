// SPDX-License-Identifier: Apache-2.0
#include "product/generation/creative.hpp"
#include "product/generation/chroma/composition.hpp"
#include <algorithm>
#include <cstdint>
#include <stdexcept>
#include <utility>

namespace slopigment::studio::creative {
namespace {
using color::Rgba16;
using gui::RgbaImage;

bool valid_size(int w, int h) {
    return w > 0 && h > 0 && w <= color::Surface::max_side && h <= color::Surface::max_side &&
           std::size_t(w) * h <= gui::png_pixel_limit;
}

bool valid_image(const RgbaImage& image) {
    return valid_size(image.width, image.height) &&
           image.rgba.size() == std::size_t(image.width) * image.height * 4;
}

bool approved_size(Mode mode, Bounds r, int width, int height) {
    if (width <= 0 || height <= 0 || width > color::Surface::max_side || height > color::Surface::max_side ||
        r.empty() || r.left < 0 || r.top < 0 || r.right > width || r.bottom > height ||
        !valid_size(r.right - r.left, r.bottom - r.top)) return false;
    switch (mode) {
    case Mode::Paint:
    case Mode::Retouch:
    case Mode::Background:
        return true;
    case Mode::Canvas:
        return !r.left && !r.top && r.right == width && r.bottom == height;
    }
    return false;
}

bool matches(const RgbaImage& image, Bounds r) {
    return image.width == r.right - r.left && image.height == r.bottom - r.top;
}

bool valid_geometry(const core::Document& doc, const Proposal& p) {
    const auto& layer = p.layer;
    return approved_size(p.mode, p.region, doc.layers().width(), doc.layers().height()) &&
           layer.x == p.region.left && layer.y == p.region.top &&
           matches(layer.image, p.region) && valid_image(layer.image);
}

core::LayerPosition position(Mode mode) {
    return mode == Mode::Background ? core::LayerPosition::AbovePaper : core::LayerPosition::Top;
}

Rgba16 read(const RgbaImage& image, int x, int y) {
    const auto* p = image.rgba.data() + (std::size_t(y) * image.width + x) * 4;
    return color::from_srgb8({p[0], p[1], p[2], p[3]});
}

// A shrinking pixel covers an interval of length 'source' in units of
// 1/dest source pixels. For enlargement a one-pixel interval centered on
// the mapped pixel center gives linear interpolation with clamped edges.
Rgba16 sample(int index, int source, int dest, auto pixel) {
    if (source == dest) return pixel(index);
    if (source == 1) return pixel(0);
    int step = dest, length = source, start = index * source;
    if (source < dest) {
        step = length = 2 * dest;
        start = std::clamp((2 * index + 1) * source - dest, 0, (source - 1) * step);
    }
    // Sides are at most 32768, so every endpoint fits in int. The largest
    // rounded component sum is 65535 * 65536 + 32768, which fits in uint32.
    const int end = start + length;
    std::uint32_t r{}, g{}, b{}, a{};
    for (int i = start / step; i * step < end; ++i) {
        const auto weight = unsigned(std::min(end, (i + 1) * step) - std::max(start, i * step));
        const auto c = pixel(i);
        r += c.r * weight;
        g += c.g * weight;
        b += c.b * weight;
        a += c.a * weight;
    }
    auto average = [length](std::uint32_t sum) {
        return std::uint16_t((sum + unsigned(length) / 2) / unsigned(length));
    };
    return {average(r), average(g), average(b), average(a)};
}

RgbaImage resample(const RgbaImage& src, int w, int h) {
    RgbaImage dst{w, h, std::vector<std::uint8_t>(std::size_t(w) * h * 4)};
    // Filter the more reduced axis first. Even for a wide strip mapped to
    // a tall one the intermediate work is bounded by the larger pixel count.
    // Keep just one row (or column) in premultiplied linear light.
    const bool column = w * src.height < h * src.width;
    const int across = column ? src.height : src.width;
    const int along = column ? src.width : src.height;
    const int out_across = column ? h : w;
    const int out_along = column ? w : h;
    std::vector<Rgba16> line(across);
    for (int j = 0; j < out_along; ++j) {
        for (int i = 0; i < across; ++i) {
            line[i] = sample(j, along, out_along, [&](int v) {
                return column ? read(src, v, i) : read(src, i, v);
            });
        }
        for (int i = 0; i < out_across; ++i) {
            const auto p = color::to_srgb8(sample(i, across, out_across, [&](int u) { return line[u]; }));
            auto* out = dst.rgba.data() + (column ? i * w + j : j * w + i) * 4;
            out[0] = p.r;
            out[1] = p.g;
            out[2] = p.b;
            out[3] = p.a;
        }
    }
    return dst;
}
} // namespace

Proposal place(const Job& job, RgbaImage image) {
    const auto& request = job.request;
    const auto region = request.region;
    if (!request.target.document || !request.target.layer ||
        !approved_size(job.mode, region, job.width, job.height) || !valid_image(image) ||
        (job.context && (!matches(*job.context, region) || !valid_image(*job.context))))
        throw std::invalid_argument("invalid creative placement");

    if (!matches(image, region)) {
        if (job.mode == Mode::Paint) throw std::invalid_argument("paint crop size mismatch");
        image = resample(image, region.right - region.left, region.bottom - region.top);
    }
    return {{request.target, region.left, region.top, std::move(image)}, job.mode, region};
}

Rgba16 preview_pixel(const core::Document& doc, const Proposal& proposal, int x, int y) {
    const auto& layer = proposal.layer;
    const auto r = proposal.region;
    if (x < r.left || y < r.top || x >= r.right || y >= r.bottom ||
        !valid_geometry(doc, proposal) ||
        doc.check_layer_addition(layer.target, position(proposal.mode)) != Verdict::Ready)
        return generation::composite(doc, x, y);

    const auto pixel = read(layer.image, x - layer.x, y - layer.y);
    if (proposal.mode == Mode::Background)
        return generation::chroma::composite_with_background(doc, x, y, pixel);
    return color::source_over(pixel, generation::composite(doc, x, y));
}

core::Result accept(integration::Session& session, const Proposal& proposal) {
    if (!valid_geometry(session.document(), proposal)) return {Verdict::Invalid};
    return session.accept_layer(proposal.layer, position(proposal.mode));
}

} // namespace slopigment::studio::creative
