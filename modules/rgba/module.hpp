// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "modules/color/module.hpp"
#include "modules/contract.hpp"
#include <bit>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>
#include <variant>

namespace slopigment::studio::rgba {

struct Limits {
    std::size_t max_edits{64};
    std::size_t max_history_bytes{128u * 1024 * 1024}; // Undo + Redo, also per new edit
    std::size_t max_stroke_tiles{2048}; // clipped dab boxes, including partial tiles
};

// Bit i is document pixel (x+i, y). x is a multiple of Surface::tile_side.
struct DirtyRow {
    int x{}, y{};
    std::uint64_t mask{};
    bool operator==(const DirtyRow&) const = default;
};

enum class LimitKind { None, Paint, StrokeTiles, History };

struct Result {
    color::PaintStatus status{};
    Target target{}; // live target after the call
    bool committed{}; // one revision advanced, including Undo/Redo
    LimitKind limit{};
    Bounds damage{}; // tight envelope only, possibly containing large gaps
    std::size_t changed_pixels{};
    // Exact changes since entry, including a restored preview on failure.
    // Tiles top to bottom, left to right, then rows within a tile.
    // Borrowed until the next paint/undo/redo or destruction of the editor.
    std::span<const DirtyRow> dirty{};

    template<class Visitor>
    void for_each_run(Visitor&& visit) const {
        for (auto [x, y, bits] : dirty) {
            while (bits) {
                const int first = std::countr_zero(bits);
                const int end = first + std::countr_one(bits >> first);
                visit(Bounds{x + first, y, x + end, y + 1});
                if (end == 64) break;
                bits &= ~std::uint64_t{} << end;
            }
        }
    }
};

struct State {
    color::PaintState paint;
    Target history_target; // an external revision invalidates both directions
    Limits limits;
    std::size_t undo_depth{}, redo_depth{}, history_bytes{};
    std::size_t pending_tiles{}, pending_rows{}, pending_pixels{};
    std::size_t working_bytes{}; // adapter row/tile payload and retained scratch
};

// One serialized writer on a host-authorized editable layer. Keep both
// references stable. Never reuse the bound document or layer ID. The host
// advances live.revision on external edits. Destruction cancels any preview.
class StrokeEditor {
public:
    StrokeEditor(color::Surface& surface, Target& live, Limits limits = {});
    ~StrokeEditor();
    StrokeEditor(const StrokeEditor&) = delete;
    StrokeEditor& operator=(const StrokeEditor&) = delete;

    [[nodiscard]] Result paint(const color::PaintRequest& request) noexcept;
    [[nodiscard]] Result undo(Target expected) noexcept;
    [[nodiscard]] Result redo(Target expected) noexcept;
    [[nodiscard]] State state() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Offline host discovery. The member pointer is the executable binding.
// JSON descriptions refer to the existing color::operation_types() vocabulary.
struct Operation {
    using Binding = std::variant<decltype(&StrokeEditor::paint), decltype(&StrokeEditor::undo),
                                 decltype(&StrokeEditor::state)>;
    std::string_view id, purpose_ja;
    Binding invoke;
    std::string_view spec;
    unsigned version{1};
};

[[nodiscard]] std::span<const Operation> operations() noexcept;
[[nodiscard]] std::string_view operation_types() noexcept;

} // namespace slopigment::studio::rgba
