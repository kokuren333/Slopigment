// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "modules/contract.hpp"
#include "modules/core/layer_pixels.hpp"
#include <cstddef>
#include <cstdint>
#include <list>
#include <memory>
#include <optional>
#include <span>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

namespace slopigment::studio::core {

class ColorStroke;
class SelectionEdit;

struct Result {
    Verdict verdict;
    Bounds damage{};   // Redraw for this call, including restoration.
    bool committed{};  // This operation advanced the revision.
    bool history_limit_exceeded{}; // Invalid. Redraw damage even on this rejection.
};

// Undo and Redo share a per-document budget. One provisional edit can use
// another max_bytes until it commits or rolls back. Either limit at zero
// prevents strokes and proposal acceptance.
struct HistoryLimits {
    std::size_t max_edits{64};
    std::size_t max_bytes{128u * 1024 * 1024};
};

// Opt-in storage profile; does not expand per-contact masks or Undo budgets.
enum class ColorCapacity { Standard, A4Dense };
inline constexpr std::size_t max_color_tiles(ColorCapacity capacity) noexcept {
    return capacity == ColorCapacity::A4Dense ? 9000 : color::Surface::max_tiles;
}

enum class LayerPosition { Top, AbovePaper };

// Explicit, revision-bound selection. Bounds are half-open document pixels.
// Empty coverage means the entire rectangle; otherwise exactly width*height
// linear 16-bit coverage values in row-major order. The mask is not persisted.
enum class SelectionAction { Move, Copy, Erase };
enum class SelectionTransform { Identity, FlipHorizontal, FlipVertical, Rotate90CW, Rotate180, Rotate270CW };
struct SelectionRequest {
    Target target;
    Bounds region;
    std::span<const std::uint16_t> coverage{};
    SelectionAction action{SelectionAction::Move};
    SelectionTransform transform{SelectionTransform::Identity};
    int dx{}, dy{}; // Translation of transformed rectangle's top-left.
};

// Detached rasters for file adapters. Input metadata and tiles are
// copied. No mutable canvas or active Stroke can follow the data into a writer.
class RasterSnapshot {
public:
    RasterSnapshot(int width, int height, std::span<const LayerModel::InitialLayer> ink,
                   LayerId selected, LayerId last_issued, std::uint32_t dpi = 0,
                   std::uint64_t revision = 0);
    // Initialization only. A snapshot taken from a document is sealed.
    void insert_tile(LayerId id, int column, int row, const Canvas::Tile& pixels);
    void lock_layer(LayerId id);
    [[nodiscard]] const LayerModel& layers() const noexcept { return layers_; }
    [[nodiscard]] bool locked(LayerId id) const { return locked_.contains(id); }
    [[nodiscard]] std::uint32_t dpi() const noexcept { return dpi_; }
    [[nodiscard]] Target source() const noexcept { return source_; } // document 0 on import
private:
    friend class Document;
    friend class RasterBuilder;
    explicit RasterSnapshot(const class Document&);
    LayerModel layers_;
    std::unordered_set<LayerId> locked_;
    std::uint32_t dpi_{};
    Target source_{};
};

struct Dab {
    int x{}, y{}, radius{}, alpha{}; // Document pixels, alpha in 1..65535.
};

// Normalized paint copied at contact start. The default keeps ink layers
// on the original black-ink path until their first color edit.
struct BrushPaint {
    color::Rgba16 foreground{0, 0, 0, 65535};
    std::uint16_t pickup{}, deposit{65535};
    bool wet{};
    WidthDynamics width{};
};

// An independently rendered candidate. Only Document can validate the inputs.
class Proposal {
public:
    static constexpr std::size_t max_dabs = 256;
    static constexpr int max_region_pixels = 1920 * 1080;
    static constexpr int max_pixels = 1024 * 1024;
    // Even an rvalue copies the handle. Both objects keep a valid review image.
    Proposal(const Proposal&) = default;
    Proposal& operator=(const Proposal&) = default;
    [[nodiscard]] Target target() const noexcept { return target_; }
    [[nodiscard]] const Canvas& ink() const noexcept { return *ink_; }
    [[nodiscard]] Bounds damage() const noexcept { return damage_; }

private:
    friend class Document;
    Proposal(Target target, int width, int height, std::shared_ptr<const Canvas> ink, Bounds damage)
        : target_(target), width_(width), height_(height), ink_(std::move(ink)), damage_(damage) {}
    Target target_;
    int width_, height_;
    std::shared_ptr<const Canvas> ink_;
    Bounds damage_;
};

// Serialize all access on one writer. The caller assigns a unique, nonzero
// document ID. Read-only views include the in-progress ink.
class Document {
public:
    Document(std::uint64_t id, int width, int height, HistoryLimits limits = {},
             ColorCapacity capacity = ColorCapacity::Standard);
    Document(std::uint64_t fresh_id, RasterSnapshot&&, HistoryLimits limits = {},
             ColorCapacity capacity = ColorCapacity::Standard);
    Document(const Document&) = delete;
    Document& operator=(const Document&) = delete;

    [[nodiscard]] const LayerModel& layers() const noexcept { return layers_; }
    [[nodiscard]] std::uint32_t dpi() const noexcept { return dpi_; }
    [[nodiscard]] LayerPixels layer_pixels(LayerId id) const { return {layers_, id}; }
    // Single writer, committed ink only. Throws invalid_argument for RGBA
    // layers (including hidden ones), length_error over budget.
    [[nodiscard]] std::optional<RasterSnapshot> snapshot(
        std::size_t tile_byte_limit = 256u * 1024 * 1024) const;
    [[nodiscard]] ColorCapacity color_capacity() const noexcept { return capacity_; }
    [[nodiscard]] Target target() const noexcept;
    [[nodiscard]] bool drawing() const noexcept { return contact_.has_value(); }
    [[nodiscard]] bool locked(LayerId layer) const { return locked_.contains(layer); }
    // Readiness of the selected layer for a new stroke or proposal.
    [[nodiscard]] Verdict check(Target expected) const;
    [[nodiscard]] std::size_t undo_depth() const noexcept;
    [[nodiscard]] std::size_t redo_depth() const noexcept { return undone_.size(); }
    [[nodiscard]] std::optional<LayerId> undo_layer() const noexcept;
    // Reserved bytes, including tile and replay allowances, not process memory.
    [[nodiscard]] HistoryLimits history_limits() const noexcept { return limits_; }
    [[nodiscard]] std::size_t history_bytes() const noexcept { return history_bytes_; }
    [[nodiscard]] std::size_t pending_bytes() const noexcept;
    // Existing tile backups across pending and committed strokes, for diagnostics.
    [[nodiscard]] std::size_t saved_tile_count() const noexcept;

    // Manual ink. Keep the Begin target and pointer through End or Cancel.
    // Only Begin chooses the brush. End can carry a final contact sample.
    [[nodiscard]] Result ink(Target expected, InkEvent event, Brush brush = {}, BrushPaint paint = {});

    // Supply the original target and authorized half-open region. Validation
    // never edits the document. Only an explicit accept can add the top layer.
    [[nodiscard]] std::optional<Proposal> validate_proposal(
        Target expected, Bounds region, std::span<const Dab> dabs) const;
    [[nodiscard]] Result accept(const Proposal& proposal);
    // A background uses the current selection as an identity guard only.
    // The existing layers, including protected ones, are never written.
    [[nodiscard]] Verdict check_layer_addition(Target, LayerPosition) const;
    // Packed straight sRGB and linear alpha. Validate again at the writer
    // boundary and record the insertion position in the single history edit.
    [[nodiscard]] Result accept_rgba8(Target expected, int x, int y, int width, int height,
                                      std::span<const std::uint8_t> bytes,
                                      LayerPosition position = LayerPosition::Top,
                                      bool protect_reference = false);

    // History covers strokes and accepted layers in commit order. Recreating
    // a removed layer gives it a fresh ID. Reacquire canvas views after Undo.
    // Atomic masked edit. Move cuts before compositing from immutable original
    // pixels, so overlapping selections cannot smear. Destination clips at
    // canvas edges; unselected layers remain untouched. One edit, one Undo.
    [[nodiscard]] Result apply_selection(const SelectionRequest& request);
    [[nodiscard]] Result undo(Target expected);
    [[nodiscard]] Result redo(Target expected);

    // Creation selects the new layer. Settings affect the selected ink layer.
    // A lock protects the ink from strokes, proposal targeting and removal.
    [[nodiscard]] Verdict create_layer(Target expected);
    [[nodiscard]] Verdict select_layer(Target expected, LayerId layer);
    [[nodiscard]] Verdict set_locked(Target expected, bool locked);
    [[nodiscard]] Verdict set_visible(Target expected, bool visible);
    [[nodiscard]] Verdict set_opacity(Target expected, int opacity);
    // Metadata edit; UTF-8, max 4096 bytes (SLCR limit), empty clears the name.
    // Lock protects pixels, not the editable name. Not a stroke history entry.
    [[nodiscard]] Verdict set_name(Target expected, std::string_view name);

private:
    struct Segment {
        std::vector<Sample> samples;
        std::optional<Stroke> live; // Released before a layer can be removed.
    };
    struct StrokeEdit {
        Brush brush;
        WidthDynamics width;
        std::uint16_t flow;
        std::list<Segment> segments;
        Bounds restore() noexcept;
        Bounds replay(Canvas& canvas);
    };
    struct AddedLayer {
        LayerId source;
        std::size_t index;
        Bounds damage;
        // Ink proposals keep the reviewed copy. A color layer reuses the
        // surface restored by undoing its subsequent tile edits in order.
        std::variant<std::shared_ptr<const Canvas>, std::shared_ptr<color::Surface>> pixels;
        std::uint16_t opacity{65535};
        bool reference{}; // initial hidden, locked reference layer
    };
    using ColorEdit = std::shared_ptr<ColorStroke>;
    using MaskEdit = std::shared_ptr<SelectionEdit>;
    struct Edit {
        LayerId layer;
        std::size_t bytes; // Keep the same reservation in both directions.
        std::variant<StrokeEdit, AddedLayer, ColorEdit, MaskEdit> action;
        std::size_t saved_tiles{};
    };
    struct Contact {
        std::uint32_t pointer;
        Canvas* canvas;
        std::size_t remaining;
        bool connected{};
        Bounds extent{}; // Current ink segment, or the contact's color mask.
        std::size_t touched{};
    };

    LayerModel layers_; // Outlives all strokes referencing its canvases.
    const std::uint64_t id_;
    const HistoryLimits limits_;
    const ColorCapacity capacity_;
    std::uint32_t dpi_{};
    std::uint64_t revision_{};
    std::unordered_set<LayerId> locked_;
    std::list<Edit> edits_; // The last entry is provisional while drawing.
    std::list<Edit> undone_; // Splice history entries without allocating.
    std::size_t history_bytes_{}; // Both lists, excluding the provisional edit.
    std::size_t saved_tiles_{};   // Live backups in committed strokes.
    std::optional<Contact> contact_;

    [[nodiscard]] Verdict check_idle(Target expected) const;
    [[nodiscard]] std::optional<LayerInfo> find_layer(LayerId id) const;
    [[nodiscard]] std::optional<LayerInfo> editable_layer(LayerId id) const;
    std::size_t tile_allowance(Sample from, Sample to, int radius, Bounds& extent,
                               std::size_t touched) const;
    Result append(Sample);
    Bounds cancel_contact() noexcept;
    [[nodiscard]] std::size_t free_color_tiles() const noexcept;
    Result color_ink(InkEvent, Brush, BrushPaint);
    Bounds exchange_color(Edit& edit, bool forward) noexcept;
    Bounds exchange_selection(Edit& edit);
    LayerId insert_layer(const AddedLayer& addition);
    Result add_layer(AddedLayer addition, std::size_t bytes);
    void commit_change() noexcept;
    void publish_edit() noexcept;
};

} // namespace slopigment::studio::core
