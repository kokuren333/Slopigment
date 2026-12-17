// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "layer_model.hpp"
#include "stroke.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace slopigment::studio::rendering {

// Top-down gray, 0 black .. 65535 white. pixels[0] maps to (left, top)
// in document px for render, physical device px for ViewportRenderer.
// The last row needs no trailing padding.
struct Gray16View {
    Bounds bounds{};
    std::span<std::uint16_t> pixels;
    std::size_t stride_pixels{};
};

// Optional, separate black ink above the document, with the same origin.
struct Preview {
    const Canvas* ink{};
    std::uint16_t opacity{65535};
};

// Overwrite and return the half-open intersection of dirty, clip, the view
// and the document. An empty intersection is a no-op and returns {}.
// Otherwise an invalid stride or insufficient storage for the view throws
// std::invalid_argument before any write. Keep both inputs stable for the call.
[[nodiscard]] Bounds render(const LayerModel& document, Gray16View output,
                            Bounds dirty, Bounds clip, Preview preview = {});

struct Point {
    double x{}, y{};
    bool operator==(const Point&) const = default;
};

struct DocumentPixel {
    int x{}, y{};
    bool operator==(const DocumentPixel&) const = default;
};

// Integer coordinates are edges. The document origin, drag delta and zoom
// anchor are in physical device px. Zoom is relative to 96 DPI.
class Viewport {
public:
    Viewport() = default;
    // Zoom 1/32768..32768, DPI 48..768. Device origin and zoom anchor
    // must stay within +/-2^34 physical px per axis.
    // Invalid transforms and non-finite points throw std::invalid_argument.
    Viewport(double zoom, double dpi, Point origin_px = {}) : Viewport(zoom, dpi, {}, origin_px) {}
    [[nodiscard]] double zoom() const { return zoom_; }
    [[nodiscard]] double dpi() const { return dpi_; }
    [[nodiscard]] double scale() const { return zoom_ * (dpi_ / 96.0); }
    [[nodiscard]] Point origin_px() const { return to_device({}); }
    [[nodiscard]] Viewport panned(Point delta_px) const;
    [[nodiscard]] Viewport zoom_at(double new_zoom, Point anchor_px) const;
    [[nodiscard]] Point to_device(Point document) const;
    [[nodiscard]] Point to_document(Point device) const;
    bool operator==(const Viewport&) const = default;

    // Half-open cells. Outside the paper there is no hit. For a raster
    // pixel (i,j) use its centre (i+0.5,j+0.5), as the renderer does.
    [[nodiscard]] std::optional<DocumentPixel> pixel_at(Point device, const LayerModel& document) const;
    // Exact set of physical pixel centres sampling the given document bounds.
    [[nodiscard]] Bounds project(Bounds document, Bounds device_clip) const;

private:
    Viewport(double zoom, double dpi, Point document_anchor, Point device_anchor);
    double zoom_{1.0}, dpi_{96.0};
    Point document_anchor_{}, device_anchor_{};
};

// Disjoint device rectangles actually written. Unused entries are empty.
// At most four exposed strips, four strips of old paper and the new paper.
using Damage = std::array<Bounds, 9>;

// The smallest enclosing device rectangle may contain unwritten gaps.
// pixels counts only the union, including any newly exposed areas.
struct SparseDamage {
    Bounds extent{};
    std::size_t pixels{};
};

// Borrows a stable document and a dedicated, persistent output buffer.
// Construct a new renderer when either is replaced. No frame copy is held.
class ViewportRenderer {
public:
    // A nonempty view requires valid stride and storage at construction.
    // Visible pixels outside the document are painted with background.
    ViewportRenderer(const LayerModel& document, Gray16View output, std::uint16_t background = 65535);
    ViewportRenderer(const LayerModel&&, Gray16View, std::uint16_t = 65535) = delete;
    ViewportRenderer(const ViewportRenderer&) = delete;
    ViewportRenderer& operator=(const ViewportRenderer&) = delete;

    // Pass all document and preview changes since the last update in dirty
    // (document px). Clip is the current visible region in device px.
    // First exposure and view changes are handled even with empty dirty.
    [[nodiscard]] Damage update(const Viewport& view, Bounds dirty, Bounds clip, Preview preview = {});

    // As above, for multiple changes to an already updated document.
    // The document-space rectangles are consumed as scratch (contents
    // unspecified on return). Each affected device pixel is written once.
    [[nodiscard]] SparseDamage update_sparse(const Viewport& view, std::span<Bounds> changes,
                                             Bounds clip, Preview preview = {});

private:
    void draw(const Viewport& view, Bounds area, Preview preview);

    const LayerModel& document_;
    Gray16View output_;
    std::uint16_t background_;
    Viewport previous_{};
    Bounds visible_{};
};

} // namespace slopigment::studio::rendering
