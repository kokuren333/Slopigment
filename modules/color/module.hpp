// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "modules/contract.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <span>
#include <string_view>
#include <utility>
#include <variant>

namespace slopigment::studio::core { class ColorStroke; class LayerPixels; class RasterBuilder; class SelectionEdit; }

namespace slopigment::studio::color {

// Straight sRGB, linear alpha. No profile conversion.
struct Srgba8 {
    std::uint8_t r{}, g{}, b{}, a{};
    bool operator==(const Srgba8&) const = default;
};

// Linear sRGB, premultiplied. Each colour component must be <= a.
// Invalid pixels throw std::invalid_argument in the pixel/surface API.
// The non-throwing paint command returns PaintStatus::Invalid.
struct Rgba16 {
    std::uint16_t r{}, g{}, b{}, a{};
    bool operator==(const Rgba16&) const = default;
};

[[nodiscard]] Rgba16 from_srgb8(Srgba8 pixel) noexcept;
[[nodiscard]] Srgba8 to_srgb8(Rgba16 pixel);
[[nodiscard]] Rgba16 source_over(Rgba16 source, Rgba16 destination);

// Linear interpolation in premultiplied space. The second colour contributes
// second_parts / total_parts. Use 1, 2 for equal portions. Total is 1..65535.
[[nodiscard]] Rgba16 mix_swatches(Rgba16 first, Rgba16 second,
                                  int second_parts, int total_parts = 65535);

class Surface {
public:
    static constexpr int max_side = 32768;
    static constexpr int tile_side = 64;
    static constexpr std::size_t max_tiles = 4096;

    // Both dimensions and the tile limit must be positive and within the caps.
    Surface(int width, int height, std::size_t tile_limit = max_tiles);
    Surface(const Surface&) = delete;
    Surface& operator=(const Surface&) = delete;
    Surface(Surface&&) = default;
    Surface& operator=(Surface&&) = default;
    [[nodiscard]] int width() const noexcept { return width_; }
    [[nodiscard]] int height() const noexcept { return height_; }
    [[nodiscard]] std::size_t tile_limit() const noexcept { return limit_; }
    [[nodiscard]] std::size_t tile_count() const noexcept { return tiles_.size(); }

    // Outside reads are transparent. Writes outside throw std::out_of_range.
    // During a paint transaction direct writes/import throw std::logic_error.
    // A write needing more tiles than allowed throws std::length_error.
    [[nodiscard]] Rgba16 pixel(int x, int y) const noexcept;
    void set_pixel(int x, int y, Rgba16 value);
    void blend_pixel(int x, int y, Rgba16 source);

    // Exactly width * height * 4 bytes, top to bottom, packed straight RGBA.
    // Length errors in the buffer throw std::invalid_argument. Import replaces
    // all pixels. Failure leaves the surface and the output buffer unchanged.
    void import_srgb8(std::span<const std::uint8_t> bytes);
    void export_srgb8(std::span<std::uint8_t> bytes) const;

private:
    friend class DabPainter;
    // The document journals tile nodes, including erased ink overrides.
    friend class core::ColorStroke;
    friend class core::LayerPixels;
    friend class core::RasterBuilder;
    friend class core::SelectionEdit;
    enum class DocumentOnly { Extended };
    static constexpr std::size_t max_document_tiles = 9000;
    Surface(int width, int height, std::size_t tile_limit, DocumentOnly);
    struct Tile {
        std::array<Rgba16, tile_side * tile_side> pixels{};
        std::size_t nonempty{};
    };
    using Origin = std::pair<int, int>;
    int width_, height_;
    std::size_t limit_;
    std::map<Origin, std::unique_ptr<Tile>> tiles_;
    bool painting_{};

    [[nodiscard]] bool inside(int x, int y) const noexcept;
    void check_size(std::size_t bytes) const;
};

// All layers share the document origin. No implicit paper or matte.
struct LayerView {
    const Surface& surface;
    LayerInfo info;
};
[[nodiscard]] Rgba16 composite_pixel(std::span<const LayerView> bottom_to_top, int x, int y);

enum class Overlap { Build, Peak };
struct RoundBrush {
    Rgba16 ink{0, 0, 0, 65535};
    int radius{1};       // document pixels, 1..Canvas::max_radius
    int opacity{65535};  // applies once to the stroke
    int flow{65535};     // applies to each dab
    Overlap overlap{Overlap::Build}; // accumulate, or keep the strongest dab
    bool operator==(const RoundBrush&) const = default;
};

// Already spaced dab centres, never interpolated. Missing uses a zero
// placeholder. Fixed requires an explicit host-selected pressure. Raw is
// unsupported and rejected before any dab in the request is applied.
enum class Pressure { Calibrated, Fixed, Missing, Raw };
struct Dab {
    Sample sample;
    Pressure pressure{Pressure::Calibrated};
};

enum class Phase { Single, Begin, Append, Finish, Cancel };
struct StrokeKey {
    Target target;
    Origin origin{};
    std::uint32_t pointer{};
    std::uint64_t id{}; // host-issued, strictly increasing per painter
    bool operator==(const StrokeKey&) const = default;
};
struct PaintRequest {
    StrokeKey key;
    RoundBrush brush;
    std::span<const Dab> dabs;
    Phase phase{Phase::Single};
    std::uint64_t first{}; // index of first dab in this packet, including skipped dabs
};

enum class PaintStatus { Ok, Invalid, Unsupported, Stale, Busy, OutOfOrder, Limit, NoMemory };
struct PaintResult {
    PaintStatus status{};
    Bounds damage{}; // clipped half-open pixels changed or restored in this call
    bool committed{};
};
struct PaintState {
    Target target;
    StrokeKey last; // last accepted start, id 0 before first use
    std::uint64_t received{};
    bool active{};
};

// One serialized writer. The host supplies a stable editable surface and
// its live target, and keeps both in place for this object's lifetime.
// No other pixel writes while active. Reads include provisional ink.
class DabPainter {
public:
    static constexpr std::size_t max_dabs = 65536; // per request
    static constexpr std::uint64_t max_area = 64ULL * 1024 * 1024; // sum of dab boxes
    DabPainter(Surface& surface, Target& live);
    DabPainter(const DabPainter&) = delete;
    DabPainter& operator=(const DabPainter&) = delete;
    ~DabPainter(); // abandon unfinished ink

    [[nodiscard]] PaintState state() const noexcept { return {live_, key_, received_, active_}; }
    [[nodiscard]] PaintResult paint(const PaintRequest& request) noexcept;

private:
    struct Edit {
        std::array<std::uint32_t, Surface::tile_side * Surface::tile_side> coverage{};
        std::unique_ptr<Surface::Tile> before;
        Surface::Tile* live{};
    };
    Surface& surface_;
    Target& live_;
    const Target binding_;
    StrokeKey key_{};
    RoundBrush brush_{};
    std::uint64_t received_{};
    std::size_t differences_{}; // pixels currently different from the start
    bool active_{};
    Bounds damage_{};
    std::map<Surface::Origin, Edit> edits_;

    [[nodiscard]] PaintStatus validate(const PaintRequest& request) const noexcept;
    [[nodiscard]] bool attach(Surface::Origin key, Edit& edit);
    [[nodiscard]] bool stamp(Sample sample, Bounds& changed);
    [[nodiscard]] Bounds cancel() noexcept;
};

// Offline host catalogue. The binding is the actual typed entry point
// (std::invoke with the receiver first for member functions). Both spec
// and operation_types() are UTF-8 JSON. The host resolves surface handles.
struct Operation {
    using Create = Surface (*)(int, int, std::size_t);
    using Binding = std::variant<
        decltype(&DabPainter::paint), decltype(&DabPainter::state),
        decltype(&composite_pixel), decltype(&mix_swatches), decltype(&source_over),
        decltype(&from_srgb8), decltype(&to_srgb8), Create,
        decltype(&Surface::width), decltype(&Surface::tile_count), decltype(&Surface::pixel),
        decltype(&Surface::set_pixel), decltype(&Surface::import_srgb8), decltype(&Surface::export_srgb8)>;
    std::string_view id, purpose_ja;
    Binding invoke;
    std::string_view spec;
    unsigned version{1};
};

[[nodiscard]] std::span<const Operation> operations() noexcept;
[[nodiscard]] std::string_view operation_types() noexcept;
} // namespace slopigment::studio::color
