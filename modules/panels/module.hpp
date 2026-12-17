// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "modules/contract.hpp"
#include "modules/color/module.hpp"
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <variant>
#include <vector>

namespace slopigment::studio::panels {

// Panel IDs are local to one layout on one stable layer. A split turns a
// leaf into a division with the same ID. Merging restores that leaf.
using PanelId = std::uint64_t;
inline constexpr PanelId root_id = 1;

// Continuous document pixel edges, x right, y down. Rings are clockwise
// on the page. The first point is not repeated at the end.
struct Point {
    double x{}, y{};
    bool operator==(const Point&) const = default;
};
struct Rect {
    double left{}, top{}, right{}, bottom{};
    bool operator==(const Rect&) const = default;
};
using Polygon = std::vector<Point>;

struct Insets {
    double left{}, top{}, right{}, bottom{};
    bool operator==(const Insets&) const = default;
};
struct Page {
    std::uint32_t dpi{}; // Square document pixels. Unknown (0) is an error.
    Insets safe_mm{};
    double min_panel_mm{}; // Minimum caliper width, with a floor of 1 px.
    bool operator==(const Page&) const = default;
};
struct Cut {
    Point a, b; // Two points on the infinite centre line.
    double gutter_mm{2}; // Full width, measured perpendicular to the line.
    bool operator==(const Cut&) const = default;
};
enum class Direction { RightToLeft, LeftToRight };

struct Panel {
    PanelId id{};
    Polygon polygon;
    bool operator==(const Panel&) const = default;
};
struct Division {
    PanelId id{}, low{}, high{}; // Top/bottom for rows, left/right for columns.
    Cut cut;
    color::Rgba16 fill{}; // Linear premultiplied, transparent by default.
    Polygon gutter; // Empty for a zero-width cut.
    bool operator==(const Division&) const = default;
};
struct Layout {
    int width_px{}, height_px{};
    Page page;
    Rect safe_px;
    Direction direction{Direction::RightToLeft};
    std::vector<PanelId> order; // Empty for automatic reading order.
    std::vector<Panel> panels; // Always in effective reading order.
    std::vector<Division> divisions; // Parents precede descendants.
    bool operator==(const Layout&) const = default;
};

// Changes accumulate in one preview. Nothing is published until Commit.
struct Split { PanelId panel{}; Cut cut; };
struct Adjust { PanelId division{}; Cut cut; }; // Re-clip all descendants.
struct Merge { PanelId division{}; }; // Only two sibling leaves.
struct SetGutterFill { PanelId division{}; color::Rgba16 fill; };
struct SetPage { Page page; };
struct SetReadingOrder {
    Direction direction{Direction::RightToLeft};
    std::vector<PanelId> order; // If supplied, a permutation of all leaves.
};
struct Commit {};
struct Cancel {};
struct Undo {};
struct Redo {};
struct Inspect {
    bool committed{};
    std::optional<Bounds> clip{}; // Half-open document px. Keeps IDs, clips rings only.
};
struct Display {
    int width_px{}, height_px{}; // Fit the page to this width, then slice vertically.
    int inset_px{}; // Clearance on all four edges of each display slice.
};
struct CheckArea {
    PanelId panel{};
    Rect box_px; // Artist-specified content, e.g. a lettering box.
    double clearance_mm{0.5};
    std::optional<Display> display{};
    bool committed{};
};
struct Pick {
    Point point;
    double reach_px{}; // Extra document px on each side of a division.
    bool committed{};
};
enum class Part { Panel, Division };
struct Hit {
    Part part{};
    PanelId id{};
    bool operator==(const Hit&) const = default;
};
using Command = std::variant<Split, Adjust, Merge, SetGutterFill, SetPage, SetReadingOrder,
                             Commit, Cancel, Undo, Redo, Inspect, CheckArea, Pick>;

enum class Status {
    Ok, Invalid, Stale, Busy, Locked, Unsupported, Limit, NoPreview, NoHistory,
    InvalidPage, InvalidCut, InvalidGutter, TooSmall, UnknownPanel, UnknownDivision,
    HasDescendants, InvalidColor, InvalidOrder, InvalidArea, OutsideSafeArea,
    OutsidePanel, OutsideSlice
};
struct Token {
    Target target;
    std::uint64_t sequence{}; // Includes preview changes and cancellation.
    bool operator==(const Token&) const = default;
};
struct Live {
    Target target; // Trusted host state, separate from the command's token.
    bool drawing{}, locked{};
};
enum class ExternalChange { NewEdit, HistoryTraversal };
struct State {
    Token token;
    std::optional<Origin> owner;
    std::size_t undo_depth{}, redo_depth{};
    bool operator==(const State&) const = default;
};
struct Reply {
    Status status{Status::Invalid};
    State state;
    // Detached lifetime. No pixel storage. Only supplied on success.
    std::shared_ptr<const Layout> layout;
    Bounds dirty{}; // Conservative document px for the preview/commit transition.
    std::optional<Hit> hit{}; // Pick only. Empty outside the safe rectangle.
};

// Offline, versioned command guide, including units, examples and recovery.
struct Operation {
    std::string_view id;
    std::uint32_t version;
    std::size_t example_step;
    Command (*example)(); // Typed form of the positional example in the guide.
};
[[nodiscard]] std::span<const Operation> operations() noexcept; // Command::index()
[[nodiscard]] std::string_view operation_guide() noexcept; // UTF-8 JSON
[[nodiscard]] std::string_view status_id(Status status) noexcept;

// One serialized writer. The host keeps the model alive and publishes each
// changed reply target as its next document revision. No layer or ink writes.
class Editor {
public:
    static constexpr std::size_t max_panels = 256;
    static constexpr std::size_t max_history = 64;
    // Throws invalid_argument on an invalid page or missing/incorrect binding.
    Editor(const LayerModel& layers, Target target, Page page);
    Editor(const LayerModel&&, Target, Page) = delete;
    Editor(const Editor&) = delete;
    Editor& operator=(const Editor&) = delete;

    [[nodiscard]] State state() const noexcept;
    [[nodiscard]] Reply execute(Token expected, Origin origin, const Command& command, Live live);
    [[nodiscard]] Reply execute_named(Token expected, Origin origin, std::string_view id,
                                      std::uint32_t version, const Command& command, Live live);
    // Host-only. Cancel any pending preview first. Moving the document
    // history cursor past another tool's edits must preserve panel redo.
    [[nodiscard]] Status synchronize(Target live, ExternalChange change = ExternalChange::NewEdit) noexcept;

private:
    const LayerModel& layers_;
    Token token_;
    PanelId next_id_{root_id + 1};
    std::optional<Origin> owner_;
    std::shared_ptr<const Layout> preview_;
    std::vector<std::shared_ptr<const Layout>> history_;
    std::size_t cursor_{};

    [[nodiscard]] Status binding(Target target) const noexcept;
    [[nodiscard]] Reply run(Origin origin, const Command& command);
    [[nodiscard]] Reply failure(Status status) const noexcept;
};

} // namespace slopigment::studio::panels
