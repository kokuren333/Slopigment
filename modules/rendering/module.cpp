// SPDX-License-Identifier: Apache-2.0
#include "modules/rendering/module.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace slopigment::studio::rendering {
namespace {

// A view can start off the page, including at INT_MIN.
std::size_t distance_from(int origin, int position) {
    return static_cast<std::size_t>(static_cast<std::int64_t>(position) - origin);
}

void validate_nonempty(Gray16View view) {
    const auto width = distance_from(view.bounds.left, view.bounds.right);
    const auto height = distance_from(view.bounds.top, view.bounds.bottom);
    // Check the last row without forming a potentially overflowing product.
    if (view.stride_pixels < width || view.pixels.size() < width ||
        height - 1 > (view.pixels.size() - width) / view.stride_pixels) {
        throw std::invalid_argument("invalid gray16 stride or storage");
    }
}

// Round each product separately. Even 65535 squared plus 32767 fits in uint32_t.
std::uint16_t scale(std::uint16_t value, std::uint16_t factor) {
    return static_cast<std::uint16_t>((std::uint32_t{value} * factor + 32767u) / 65535u);
}

std::uint16_t composite(const LayerModel& document, int x, int y, Preview preview) {
    auto gray = document.sample_gray(x, y);
    if (preview.ink && preview.opacity != 0) {
        const auto alpha = scale(preview.ink->alpha(x, y), preview.opacity);
        gray = scale(gray, static_cast<std::uint16_t>(65535u - alpha));
    }
    return gray;
}

Bounds intersection(Bounds a, Bounds b) {
    const Bounds result{std::max(a.left, b.left), std::max(a.top, b.top),
                        std::min(a.right, b.right), std::min(a.bottom, b.bottom)};
    return result.empty() ? Bounds{} : result;
}

// Clipping or a long vertical stroke can leave thousands of overlapping
// boxes with the same horizontal span. Remove their internal edges first.
std::span<Bounds> vertical_runs(std::span<Bounds> boxes) {
    std::ranges::sort(boxes, {}, [](Bounds b) { return std::array{b.left, b.right, b.top}; });
    std::size_t count = 0;
    for (auto box : boxes) {
        if (count) {
            auto& last = boxes[count - 1];
            if (box.left == last.left && box.right == last.right && box.top <= last.bottom) {
                last.bottom = std::max(last.bottom, box.bottom);
                continue;
            }
        }
        boxes[count++] = box;
    }
    return boxes.first(count);
}

// Sweep only between rectangle edges. The active set occupies a prefix
// of the consumed input, so neither long gaps nor overlaps need a bitmap.
void paint_union(std::span<Bounds> boxes, auto emit) {
    boxes = vertical_runs(boxes);
    std::ranges::sort(boxes, {}, &Bounds::top);
    auto pending = boxes;
    std::size_t count = 0;
    int y = 0;
    while (count || !pending.empty()) {
        if (!count) y = pending.front().top;
        const auto previous_count = count;
        while (!pending.empty() && pending.front().top == y) {
            boxes[count++] = pending.front();
            pending = pending.subspan(1);
        }
        const auto active = boxes.first(count);
        if (count != previous_count) std::ranges::sort(active, {}, &Bounds::left);
        int bottom = pending.empty() ? std::numeric_limits<int>::max() : pending.front().top;
        for (auto box : active) bottom = std::min(bottom, box.bottom);

        Bounds run{};
        for (auto box : active) {
            if (!run.empty() && box.left > run.right) {
                emit(run);
                run = {};
            }
            run.include({box.left, y, box.right, bottom});
        }
        emit(run);
        // Removal preserves the left-to-right order of surviving boxes.
        count -= std::ranges::remove(active, bottom, &Bounds::bottom).size();
        y = bottom;
    }
}

void paint(Gray16View output, Bounds area, auto sample, const Viewport& view = {}) {
    const auto column = distance_from(output.bounds.left, area.left);
    const auto width = distance_from(area.left, area.right);
    std::span<const std::uint16_t> previous_row;
    double previous_y{};
    for (int y = area.top; y < area.bottom; ++y) {
        auto index = distance_from(output.bounds.top, y) * output.stride_pixels + column;
        if (view.scale() > 1) {
            // Only reuse a row already painted in this rectangle, never
            // pixels from a previous frame or from outside the clip.
            const auto source_y = std::floor(view.to_document({0, y + 0.5}).y);
            const auto row = output.pixels.subspan(index, width);
            if (!previous_row.empty() && source_y == previous_y) {
                std::copy(previous_row.begin(), previous_row.end(), row.begin());
                continue;
            }
            previous_row = row;
            previous_y = source_y;
        }
        for (int x = area.left; x < area.right; ++x) {
            output.pixels[index++] = sample(x, y);
        }
    }
}

Point checked(Point point) {
    if (!std::isfinite(point.x) || !std::isfinite(point.y))
        throw std::invalid_argument("non-finite viewport coordinate");
    return point;
}

double inverse(double device, double device_anchor, double document_anchor, double scale_px) {
    const double value = (device - device_anchor) / scale_px + document_anchor;
    // Division can put an exact edge just below its integer, or round a
    // point immediately to its left up to it. Use the same edge as project.
    const double nearest = std::round(value);
    const double edge = std::fma(nearest - document_anchor, scale_px, device_anchor);
    if (device == edge || (device > edge && value < nearest)) return nearest;
    if (device < edge && value >= nearest)
        return std::nextafter(nearest, -std::numeric_limits<double>::infinity());
    return value;
}

// First integer i for which i + 0.5 >= edge. Compare before rounding away
// a fraction near a half-pixel tie, and clip before converting to int.
int first_center(double edge, int low, int high) {
    const double cell = std::floor(edge);
    const double first = edge > cell + 0.5 ? cell + 1.0 : cell;
    return static_cast<int>(std::clamp(first, double(low), double(high)));
}

} // namespace

Bounds render(const LayerModel& document, Gray16View output,
              Bounds dirty, Bounds clip, Preview preview) {
    const Bounds page{0, 0, document.width(), document.height()};
    const auto area = intersection(intersection(dirty, page), intersection(clip, output.bounds));
    if (area.empty()) return {};
    validate_nonempty(output);
    paint(output, area, [&](int x, int y) { return composite(document, x, y, preview); });
    return area;
}

Viewport::Viewport(double zoom, double dpi, Point document_anchor, Point device_anchor)
    : zoom_(zoom), dpi_(dpi), document_anchor_(document_anchor), device_anchor_(device_anchor) {
    // Enough travel for the largest page at maximum magnification, while
    // keeping consecutive edges distinguishable even at minimum scale.
    const auto fits = [](Point p) { return std::abs(p.x) <= 0x1p34 && std::abs(p.y) <= 0x1p34; };
    if (!(zoom >= 1.0 / 32768 && zoom <= 32768 && dpi >= 48 && dpi <= 768 &&
          fits(device_anchor) && fits(origin_px())))
        throw std::invalid_argument("invalid viewport transform");
}

Viewport Viewport::panned(Point delta_px) const {
    return {zoom_, dpi_, document_anchor_,
            {device_anchor_.x + delta_px.x, device_anchor_.y + delta_px.y}};
}

Viewport Viewport::zoom_at(double new_zoom, Point anchor_px) const {
    // Keep the pivot itself. Rounding a new translation could move an
    // anchor on a document edge into its neighbouring cell.
    const Viewport next(new_zoom, dpi_, to_document(anchor_px), anchor_px);
    return new_zoom == zoom_ ? *this : next;
}

Point Viewport::to_device(Point document) const {
    return checked({std::fma(document.x - document_anchor_.x, scale(), device_anchor_.x),
                    std::fma(document.y - document_anchor_.y, scale(), device_anchor_.y)});
}

Point Viewport::to_document(Point device) const {
    return checked({inverse(device.x, device_anchor_.x, document_anchor_.x, scale()),
                    inverse(device.y, device_anchor_.y, document_anchor_.y, scale())});
}

std::optional<DocumentPixel> Viewport::pixel_at(Point device, const LayerModel& document) const {
    const auto point = to_document(device);
    if (point.x < 0 || point.y < 0 || point.x >= document.width() || point.y >= document.height())
        return std::nullopt;
    return DocumentPixel{static_cast<int>(point.x), static_cast<int>(point.y)};
}

Bounds Viewport::project(Bounds document, Bounds device_clip) const {
    if (document.empty() || device_clip.empty()) return {};
    const auto start = to_device({double(document.left), double(document.top)});
    const auto end = to_device({double(document.right), double(document.bottom)});
    const Bounds result{first_center(start.x, device_clip.left, device_clip.right),
                        first_center(start.y, device_clip.top, device_clip.bottom),
                        first_center(end.x, device_clip.left, device_clip.right),
                        first_center(end.y, device_clip.top, device_clip.bottom)};
    return result.empty() ? Bounds{} : result;
}

ViewportRenderer::ViewportRenderer(const LayerModel& document, Gray16View output,
                                   std::uint16_t background)
    : document_(document), output_(output), background_(background) {
    if (!output.bounds.empty()) validate_nonempty(output);
}

void ViewportRenderer::draw(const Viewport& view, Bounds area, Preview preview) {
    // Adjacent centres can sample the same source cell when zoomed in.
    std::optional<DocumentPixel> last;
    auto gray = background_;
    paint(output_, area, [&](int x, int y) {
        const auto pixel = view.pixel_at({x + 0.5, y + 0.5}, document_);
        if (pixel != last) {
            gray = pixel ? composite(document_, pixel->x, pixel->y, preview) : background_;
            last = pixel;
        }
        return gray;
    }, view);
}

Damage ViewportRenderer::update(const Viewport& view, Bounds dirty, Bounds clip, Preview preview) {
    const Bounds page{0, 0, document_.width(), document_.height()};
    const auto current = intersection(output_.bounds, clip);
    const auto common = intersection(current, visible_);
    Damage damage{};
    std::size_t count = 0;
    auto add = [&](Bounds area) {
        if (!area.empty()) damage[count++] = area;
    };
    auto difference = [&](Bounds area, Bounds covered) {
        const auto hole = intersection(area, covered);
        if (hole.empty()) return add(area);
        add({area.left, area.top, area.right, hole.top});
        add({area.left, hole.bottom, area.right, area.bottom});
        add({area.left, hole.top, hole.left, hole.bottom});
        add({hole.right, hole.top, area.right, hole.bottom});
    };

    // Off-clip edits need no queue: always refresh newly visible strips.
    difference(current, common);
    if (view == previous_) {
        add(view.project(intersection(page, dirty), common));
    } else {
        const auto paper = view.project(page, common);
        difference(previous_.project(page, common), paper);
        add(paper);
    }

    for (std::size_t i = 0; i < count; ++i) draw(view, damage[i], preview);
    visible_ = current;
    previous_ = view;
    return damage;
}

SparseDamage ViewportRenderer::update_sparse(const Viewport& view, std::span<Bounds> changes,
                                              Bounds clip, Preview preview) {
    SparseDamage result;
    auto record = [&](Bounds area) {
        result.extent.include(area);
        result.pixels += distance_from(area.left, area.right) * distance_from(area.top, area.bottom);
    };

    // update handles all exposures and transform changes. Only the part
    // visible in both frames under the same transform still needs edits.
    const auto common = view == previous_ ? intersection(visible_, clip) : Bounds{};
    const auto single = changes.size() == 1 ? changes.front() : Bounds{};
    for (auto area : update(view, single, clip, preview)) {
        if (!area.empty()) record(area);
    }
    if (common.empty() || changes.size() < 2) return result;

    const Bounds page{0, 0, document_.width(), document_.height()};
    std::size_t count = 0;
    for (auto change : changes) {
        const auto box = view.project(intersection(change, page), common);
        if (!box.empty()) changes[count++] = box;
    }
    paint_union(changes.first(count), [&](Bounds area) {
        draw(view, area, preview);
        record(area);
    });
    return result;
}

} // namespace slopigment::studio::rendering
