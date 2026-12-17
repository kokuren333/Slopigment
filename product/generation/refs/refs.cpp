// SPDX-License-Identifier: Apache-2.0
#include "product/generation/refs/detail.hpp"
#include "product/aiworkspace/protocol.hpp"
#include <algorithm>
#include <stdexcept>
#include <utility>

namespace slopigment::studio::creative {
namespace {
std::size_t image_pixels(const gui::RgbaImage& image) {
    const auto n = refs_detail::pixels(image.width, image.height);
    if (image.rgba.size() != 4 * n) throw std::invalid_argument("invalid reference buffer");
    return n;
}

void require_canonical(const gui::RgbaImage& image) {
    const auto& p = image.rgba;
    for (std::size_t i = 0; i < p.size(); i += 4)
        if (!p[i+3] && (p[i] || p[i+1] || p[i+2]))
            throw std::invalid_argument("hidden reference color");
}

std::size_t remaining_pixels(std::span<const gui::RgbaImage> images) {
    if (images.size() > reference_max_count) throw std::invalid_argument("too many references");
    std::size_t left = reference_total_pixels;
    for (const auto& image : images) {
        const auto n = image_pixels(image);
        if (n > left) throw std::invalid_argument("reference pixel budget exceeded");
        left -= n;
    }
    return left;
}

// Check all lengths before copying the draft or scanning the pixel buffers.
std::string check_draft(const Job& job, std::span<const gui::RgbaImage> images) {
    const auto& r = job.request;
    if (!r.target.document || !r.target.layer || job.width < 1 || job.height < 1 ||
        job.width > color::Surface::max_side || job.height > color::Surface::max_side)
        throw std::invalid_argument("invalid creative target");
    const auto [l, t, right, bottom] = r.region;
    if (l < 0 || t < 0 || l >= right || t >= bottom || right > job.width || bottom > job.height)
        throw std::invalid_argument("invalid creative region");
    if (job.independent_background && (job.mode != Mode::Background || job.context))
        throw std::invalid_argument("inconsistent background input");
    switch (job.mode) {
    case Mode::Background:
        if (job.independent_background) break;
        [[fallthrough]];
    case Mode::Canvas:
        if (l || t || right != job.width || bottom != job.height)
            throw std::invalid_argument("whole canvas required");
        break;
    case Mode::Retouch:
        if (!job.context) throw std::invalid_argument("retouch requires context");
        break;
    case Mode::Paint:
        break;
    default:
        throw std::invalid_argument("invalid creative mode");
    }
    const auto left = remaining_pixels(images);
    if (job.context) {
        if (job.context->width != right-l || job.context->height != bottom-t)
            throw std::invalid_argument("context does not match approved crop");
        if (image_pixels(*job.context) > left)
            throw std::invalid_argument("reference pixel budget exceeded");
    }
    if (!aiworkspace::identifier(r.model) || !aiworkspace::identifier(r.effort) ||
        r.model.size() + 1 + r.effort.size() > 128)
        throw std::invalid_argument("invalid creative model or effort");
    auto prompt = aiworkspace::checked_text(r.prompt, aiprompt::PromptEditor::max_text_bytes);
    if (!prompt) throw std::invalid_argument("invalid creative prompt");
    return std::move(*prompt);
}

void check_index(std::size_t index, std::size_t size) {
    if (index >= size) throw std::invalid_argument("invalid reference index");
}
} // namespace

void validate(const Job& job) {
    if (check_draft(job, job.references) != job.request.prompt)
        throw std::invalid_argument("noncanonical creative prompt");
    if (job.context) require_canonical(*job.context);
    for (const auto& image : job.references) require_canonical(image);
}

gui::RgbaImage thumbnail(const gui::RgbaImage& src, int max_side) {
    const auto area = image_pixels(src);
    if (max_side < 1 || max_side > reference_max_side)
        throw std::invalid_argument("invalid thumbnail side");
    const int longest = std::max(src.width, src.height);
    if (longest <= max_side) {
        auto copy = src;
        refs_detail::clear_hidden(copy);
        return copy;
    }

    // Integrate the exact area of each source pixel in premultiplied linear
    // light. Use integer overlap units so fractional edges share their weight.
    const auto scale = [&](int n) { return std::max(1, (n * max_side + longest/2) / longest); };
    const int w = scale(src.width), h = scale(src.height);
    gui::RgbaImage result{w, h, {}};
    result.rgba.reserve(std::size_t(w) * h * 4);
    const auto average = [area](std::uint64_t v) { return std::uint16_t((v + area/2) / area); };
    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
        const int top = y * src.height, bottom = top + src.height;
        const int left = x * src.width, right = left + src.width;
        std::uint64_t r{}, g{}, b{}, a{};
        for (int j = top/h; j*h < bottom; ++j) {
            const auto dy = std::min(bottom, (j+1)*h) - std::max(top, j*h);
            for (int i = left/w; i*w < right; ++i) {
                const auto dx = std::min(right, (i+1)*w) - std::max(left, i*w);
                const auto weight = std::uint64_t(dx) * dy;
                const auto* p = &src.rgba[(std::size_t(j)*src.width + i)*4];
                const auto c = color::from_srgb8({p[0], p[1], p[2], p[3]});
                r += weight*c.r;
                g += weight*c.g;
                b += weight*c.b;
                a += weight*c.a;
            }
        }
        const auto pixel = color::to_srgb8({average(r), average(g), average(b), average(a)});
        result.rgba.insert(result.rgba.end(), {pixel.r, pixel.g, pixel.b, pixel.a});
    }
    return result;
}

void ReferenceSet::add(std::span<const std::uint8_t> encoded) {
    if (size() >= reference_max_count) throw std::invalid_argument("too many references");
    images_.push_back(refs_detail::decode(encoded, remaining_pixels(images_)));
}

void ReferenceSet::add(const gui::RgbaImage& pixels) {
    if (size() >= reference_max_count) throw std::invalid_argument("too many references");
    if (image_pixels(pixels) > remaining_pixels(images_))
        throw std::invalid_argument("reference pixel budget exceeded");
    images_.push_back(pixels);
    refs_detail::clear_hidden(images_.back());
}

void ReferenceSet::remove(std::size_t index) {
    check_index(index, size());
    images_.erase(images_.begin() + index);
}

void ReferenceSet::reorder(std::size_t from, std::size_t to) {
    check_index(from, size());
    check_index(to, size());
    const auto start = images_.begin();
    if (from < to) std::rotate(start+from, start+from+1, start+to+1);
    if (from > to) std::rotate(start+to, start+from, start+from+1);
}

gui::RgbaImage ReferenceSet::thumbnail(std::size_t index, int max_side) const {
    check_index(index, size());
    return creative::thumbnail(images_[index], max_side);
}

std::shared_ptr<const Job> ReferenceSet::freeze(const Job& draft) const {
    if (!draft.references.empty()) throw std::invalid_argument("ambiguous reference sources");
    auto prompt = check_draft(draft, images_);
    Job snapshot = draft;
    snapshot.request.prompt = std::move(prompt);
    if (snapshot.context) refs_detail::clear_hidden(*snapshot.context);
    snapshot.references = images_;
    return std::make_shared<const Job>(std::move(snapshot));
}
} // namespace slopigment::studio::creative
