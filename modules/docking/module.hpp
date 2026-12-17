// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "modules/contract.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <variant>

namespace slopigment::studio::docking {

// Stable persistence order. Count is also the sentinel for non-panel hits.
enum class Panel : std::uint8_t { Tools, Color, Layers, Assistant, Count };
enum class Side : std::uint8_t { Left, Right };
inline constexpr std::size_t panel_count = static_cast<std::size_t>(Panel::Count);
inline constexpr int max_width_dip = 2048;
// Compact mode can lower the normal paper reserve to one target. Each
// visible column needs at least one target each for the header and body.
inline constexpr int canvas_min_dip = 192;
inline constexpr int target_dip = 48;
inline constexpr int splitter_dip = 8;
inline constexpr int drag_threshold_dip = 6;
[[nodiscard]] int min_width_dip(Panel panel) noexcept;

// Side before mirroring. Rank counts from the outer edge, including closed panels.
// Width is the requested body width in 96-DPI units, excluding the splitter.
struct Placement {
    Side side;
    int rank, width_dip;
    bool open;
    bool operator==(const Placement&) const = default;
};

struct Preferences {
    std::array<Placement, panel_count> panels{{
        {Side::Left, 0, 80, true}, {Side::Right, 1, 112, true},
        {Side::Right, 0, 144, true}, {Side::Right, 2, 224, false}
    }};
    bool left_handed{}, assistant_detached{};
    bool operator==(const Preferences&) const = default;
};

struct Viewport {
    int width = 1280, height = 800, dpi = 96;
    bool operator==(const Viewport&) const = default;
};

// Client pixels. Right and bottom edges are exclusive.
struct Rect {
    int x{}, y{}, width{}, height{};
    [[nodiscard]] bool visible() const noexcept { return width > 0 && height > 0; }
    [[nodiscard]] bool contains(int px, int py) const noexcept;
    bool operator==(const Rect&) const = default;
};

enum class Part { Outside, Canvas, Header, Body, Splitter, Tab, Restore };
struct Hit {
    Part part = Part::Outside;
    Panel panel = Panel::Count;
    bool operator==(const Hit&) const = default;
};

struct Area {
    Rect header, body, splitter, tab;
    bool operator==(const Area&) const = default;
};

struct Layout {
    Viewport viewport;
    Rect canvas, restore;
    std::array<Area, panel_count> panels{};
    bool compact{}, detached_assistant{};
    [[nodiscard]] Hit hit_test(int x, int y) const noexcept;
    [[nodiscard]] Rect bounds(Hit hit) const noexcept;
    bool operator==(const Layout&) const = default;
};

// Hit is also a stable control ID. Position counts closed slots on one
// physical side. Announce rank + 1 of count, even when only tabs fit.
struct Position {
    Side side{};
    int rank{}, count{};
    bool operator==(const Position&) const = default;
};

struct Control {
    Hit id;
    Rect bounds;
    std::u8string_view label;
    Position position;
    bool focused{}, selected{}, grabbed{}; // selected is the single priority tab
    bool operator==(const Control&) const = default;
};

// Packed in keyboard order, without hidden controls. All text has static lifetime.
struct Controls {
    std::array<Control, 2 + 4 * panel_count> items{};
    std::size_t count{};
    [[nodiscard]] auto begin() const noexcept { return items.begin(); }
    [[nodiscard]] auto end() const noexcept { return items.begin() + count; }
    bool operator==(const Controls&) const = default;
};

enum class Cue {
    None, Grabbed, Insert, Resize, Unchanged, InvalidDrop, Limit, Cancelled, Committed, Reset
};
struct Feedback {
    Cue cue{};
    Hit source;
    std::u8string_view message;
    Position position;
    int width_dip{};
    Rect outline, marker; // Preview column and insertion line or resize grip, client px.
    bool commit_ready{};
    bool operator==(const Feedback&) const = default;
};

// Normalized key presses, never OS events. Host reports changes to modifiers
// independently, including release, loss of focus and accessibility settings.
enum class Key { Next, Previous, Activate, Escape, Left, Right, Tuck, Reset };
enum class Modifier { Up, Down, Latched, Locked, Active, Inactive, Unknown };
struct Modifiers {
    Modifier shift{}, control{}, alt{}, meta{};
    bool operator==(const Modifiers&) const = default;
};
[[nodiscard]] std::u8string_view modifier_label(Modifier state) noexcept;

// Host-owned storage. The record excludes screen size, DPI and transient state.
using SavedLayout = std::array<std::uint8_t, 29>;

enum class Status { Ok, Invalid, Unsupported, Busy, Stale, Denied, WrongTarget, WrongOwner };
enum class Source { Pen, Mouse, Legacy };
struct Stream {
    Source source{};
    std::uint32_t device{}, pointer{}; // local route IDs, not hardware serials
    bool operator==(const Stream&) const = default;
};
struct PointerSample {
    Event event{};
    Stream stream{};
    std::uint64_t time_us{};
    int x{}, y{}; // client px
    bool eraser{};
    std::optional<std::uint16_t> pressure; // retained by host, never a release condition
    bool operator==(const PointerSample&) const = default;
};
struct Route {
    Status status;
    Hit hit{};
    bool eraser{}; // tip at Begin
    std::size_t samples{};
    bool operator==(const Route&) const = default;
};

// Public, transport-independent operation definitions. The host grants one
// capability on one workspace, separately from the untrusted request.
enum class Permission { Read, Arrange, Input, Notify };
struct Dock { Panel panel; Side side; int rank; };
struct Width { Panel panel; int dip; };
struct Visibility { Panel panel; bool open; };
struct KeyPress { Key key; bool text_input; };
using Samples = std::span<const PointerSample>;
using Arguments = std::variant<std::monostate, Dock, Width, Visibility, bool, Panel,
                               Viewport, Hit, KeyPress, Modifiers, Samples, SavedLayout, std::uint32_t>;
struct Field {
    std::string_view name, type;
    std::int64_t minimum;
    std::uint64_t maximum;
    std::string_view unit{};
    bool optional{};
};
struct Operation {
    enum class Code { Inspect, Dock, Width, Open, Mirror, Detach, Tuck, Tab, Restore,
                      Reset, Resize, Focus, Key, Modifiers, Pointer, Pending };
    enum class Output { Receipt, Snapshot, Routing };
    Code code;
    std::string_view id;
    std::u8string_view purpose;
    Permission permission;
    std::span<const Field> fields;
    Arguments example;
    Viewport example_view{};
    std::uint32_t version = 1;
    [[nodiscard]] constexpr bool requires_revision() const noexcept {
        return permission == Permission::Arrange || permission == Permission::Input;
    }
    [[nodiscard]] constexpr bool requires_idle() const noexcept {
        return permission == Permission::Arrange || code == Code::Focus;
    }
    [[nodiscard]] constexpr Output output() const noexcept {
        if (code == Code::Inspect) return Output::Snapshot;
        if (code == Code::Pointer) return Output::Routing;
        return Output::Receipt;
    }
};
[[nodiscard]] std::span<const Operation> operations() noexcept;
[[nodiscard]] std::u8string_view recovery(Status status) noexcept;

struct Request {
    std::string_view id;
    std::uint32_t version;
    std::uint64_t workspace;
    std::optional<std::uint64_t> expected_revision;
    Arguments arguments;
};
struct State {
    Preferences preferences;
    SavedLayout saved;
    Layout layout;
    Controls controls;
    Feedback feedback;
    Hit focus, captured;
    std::optional<Stream> stream;
    std::uint64_t last_time_us;
    bool eraser;
    Modifiers modifiers;
    std::optional<Viewport> deferred;
    bool tucked;
    std::uint32_t pending_results;
    bool operator==(const State&) const = default;
};
struct Reply {
    Status status;
    std::uint64_t revision;
    std::optional<State> state{}; // Inspect
    std::optional<Route> route{}; // Pointer
};

// Single UI thread. During a grab only the owner can preview or commit.
class Workspace {
public:
    // Throws std::invalid_argument for an invalid initial viewport.
    explicit Workspace(Viewport viewport = {});
    Workspace(Viewport viewport, std::uint64_t workspace_id);
    [[nodiscard]] std::uint64_t id() const noexcept { return id_; }
    [[nodiscard]] std::uint64_t revision() const noexcept { return revision_; }
    [[nodiscard]] State state() const noexcept;
    [[nodiscard]] Reply execute(const Request& request, Permission grant) noexcept;
    [[nodiscard]] const Preferences& preferences() const noexcept { return prefs_; }
    [[nodiscard]] const Layout& layout() const noexcept { return layout_; }
    [[nodiscard]] bool tucked() const noexcept { return tucked_; }
    // Positive sizes, 48..768 DPI. The last valid resize during capture is deferred.
    bool resize(Viewport viewport) noexcept;
    // The destination side is physical, the final rank includes closed panels.
    bool dock(Panel panel, Side side, int rank) noexcept;
    bool set_width(Panel panel, int dip) noexcept;
    bool set_open(Panel panel, bool open) noexcept;
    bool set_left_handed(bool left) noexcept;
    bool set_assistant_detached(bool detached) noexcept;
    // Temporary views. Neither changes the saved configuration.
    bool set_tucked(bool tucked) noexcept;
    bool select_tab(Panel panel) noexcept;
    // Explicit repair, even with no visible panels. Invalid restore is atomic.
    bool reset() noexcept;

    [[nodiscard]] Hit focus() const noexcept { return focus_; }
    [[nodiscard]] Controls controls() const noexcept;
    [[nodiscard]] Feedback feedback() const noexcept;
    [[nodiscard]] Modifiers modifiers() const noexcept { return modifiers_; }
    bool set_modifiers(Modifiers modifiers) noexcept;
    bool set_focus(Hit hit) noexcept;
    // Activate a header or splitter, preview with physical arrows, then
    // Activate again to commit or Escape to cancel.
    bool key(Key key, bool text_input = false) noexcept;
    [[nodiscard]] bool busy() const noexcept { return capture_.has_value(); }
    [[nodiscard]] Hit captured() const noexcept { return capture_ ? capture_->hit : Hit{}; }
    [[nodiscard]] std::optional<Stream> stream() const noexcept;
    // One contact or a contiguous fragment. The host retains the samples,
    // passes each accepted canvas point to ink, and never injects OS events.
    [[nodiscard]] Route input(std::span<const PointerSample> samples) noexcept;
    // Passive, absolute inbox count. No need to open or focus the assistant.
    void set_pending_results(std::uint32_t count) noexcept { results_ = count; }
    [[nodiscard]] std::uint32_t pending_results() const noexcept { return results_; }

    // Route canvas/body input to the host using the initial hit until end/cancel.
    // Outside or competing downs return Outside. Moves preview, end commits once.
    [[nodiscard]] Hit begin(std::uint32_t pointer, int x, int y) noexcept;
    [[nodiscard]] std::optional<std::uint32_t> owner() const noexcept;
    bool move(std::uint32_t pointer, int x, int y) noexcept;
    bool end(std::uint32_t pointer, int x, int y) noexcept;
    bool cancel(std::uint32_t pointer) noexcept;

    [[nodiscard]] SavedLayout save() const noexcept;
    [[nodiscard]] bool restore(std::span<const std::uint8_t> bytes) noexcept;

private:
    struct Capture {
        std::optional<Stream> stream; // absent on a keyboard grab
        Hit hit;
        int x;
        std::uint64_t time_us{};
        bool eraser{};
        int width_delta{}; // keyboard displacement in DIP from the initial grip
    };
    [[nodiscard]] Hit press(Stream stream, int x, int y) noexcept;
    void motion(int x, int y) noexcept;
    void lift(int x, int y) noexcept;
    void arrange() noexcept;
    void preview(const Preferences& next, Cue cue) noexcept;
    void insert_at(Side side, std::size_t slot) noexcept;
    void drag(int x, int y) noexcept;
    void step(Side direction) noexcept;
    void release(bool commit) noexcept;

    Preferences prefs_{};
    Preferences preview_{};
    std::uint64_t id_{}, revision_{};
    Layout layout_{};
    bool tucked_{};
    Panel selected_ = Panel::Tools;
    Hit focus_{Part::Canvas}, last_{};
    Cue cue_{};
    Modifiers modifiers_{};
    std::uint32_t results_{};
    std::optional<Capture> capture_;
    std::optional<Viewport> pending_;
};

} // namespace slopigment::studio::docking
