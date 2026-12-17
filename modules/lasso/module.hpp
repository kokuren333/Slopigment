// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "modules/contract.hpp"
#include "modules/transform/module.hpp"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <stop_token>
#include <string_view>
#include <variant>
#include <vector>

namespace slopigment::studio::lasso {

// Integer pixel edges in the untransformed source. Each loop closes implicitly.
using Point = transform::Pixel;
using Contour = std::span<const Point>;
using Status = transform::Status;
inline constexpr int max_coordinate = 1 << 20;
inline constexpr std::size_t max_contours = 1024;
inline constexpr std::size_t max_points = 65536; // Total, including repeated points.
inline constexpr std::size_t max_crossings = 1 << 19; // Edge/scanline pairs after Y clipping.
inline constexpr std::size_t max_review_pixels = 1 << 20;

struct Run {
    int y, left, right; // [left, right)
    bool operator==(const Run&) const = default;
};

struct Raster {
    Status status{};
    Bounds bounds{};             // Tight, empty when no centre is covered.
    std::size_t selected{};
    std::vector<Run> runs{};     // Maximal, non-overlapping, in (y, left) order.
};

// Even-odd over all contours, sampling (x + 1/2, y + 1/2). A valid clip is
// a nonempty rectangle inside [0,32768)^2. Errors never return partial runs.
[[nodiscard]] Raster rasterize(Bounds clip, std::span<const Contour> contours,
                               std::stop_token stop = {});

enum class Mode { Replace, Add, Subtract, Intersect };
struct Stage {
    std::span<const Contour> contours;
    Mode mode{Mode::Replace};
};

struct Reference {
    Bounds source;
    std::span<const std::uint16_t> mask; // Row-major. Positive samples are selected.
};

struct Review {
    Bounds region; // Source window. Edges are evaluated with neighbouring samples.
    int opacity{}; // Display only, 0..65535.
    int tolerance{}; // Boundary match distance, 0 or 1 source pixel (Chebyshev).
    std::optional<Reference> reference{}; // Must cover region plus the clipped halo.
};

struct ReviewPixel {
    std::uint16_t mask{}, outline{}; // Original coverage and independent display alpha.
    bool edge{}; // Positive, with a zero four-neighbour.
    bool edge_changed{}; // Exact geometric difference, only with a reference.
    bool operator==(const ReviewPixel&) const = default;
};

struct Comparison {
    std::size_t extra{}, missing{}; // Positive here only, positive in the reference only.
    std::size_t edges{}, reference_edges{};
    std::size_t matched{}, reference_matched{}; // Directional hits within tolerance.
    // Derived diagnostic. Undefined if either boundary is absent.
    [[nodiscard]] std::optional<double> boundary_f1() const noexcept;
    bool operator==(const Comparison&) const = default;
};

using Command = std::variant<Stage, Review>;
struct Reply {
    Status status{};
    std::optional<transform::State> state{}; // Also returned after an internal rollback.
    Bounds dirty{}; // Document pixels, clipped to live.viewport by transform.
    Bounds region{}; // Stage footprint or review window, source pixels.
    std::size_t selected{}; // Stage operand size or positive samples in review window.
    std::vector<ReviewPixel> pixels{}; // Review only, row-major.
    std::optional<Comparison> comparison{};
};

// Single writer. All spans are borrowed only for the call. Stage opens one
// transform edit. Use the returned token for transform::Commit or Cancel.
// An empty raster is rejected before Begin, even in replace/intersect mode.
[[nodiscard]] Reply execute(transform::Selection& selection, transform::Token expected,
                            Origin origin, const Command& command, transform::Live live,
                            std::stop_token stop = {});
[[nodiscard]] Reply execute_named(transform::Selection& selection, transform::Token expected,
                                  Origin origin, std::string_view id, std::uint32_t version,
                                  const Command& command, transform::Live live,
                                  std::stop_token stop = {});
[[nodiscard]] std::string_view operations_json() noexcept;

} // namespace slopigment::studio::lasso
