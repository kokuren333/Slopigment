// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "modules/contract.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace slopigment::studio::desktop {

// Client pixels. The right and bottom edges belong to the next rectangle.
struct Rect {
    int x{}, y{}, width{}, height{};
    [[nodiscard]] bool visible() const { return width > 0 && height > 0; }
    [[nodiscard]] bool contains(int px, int py) const;
    bool operator==(const Rect&) const = default;
};

struct Viewport {
    int width = 1280, height = 800, dpi = 96;
    bool operator==(const Viewport&) const = default;
};

// Reading and keyboard order stays the same when the panels are mirrored.
enum class Control : std::uint8_t {
    Canvas, Brush, Eraser, Hand, Picker, Size, Undo, Redo, Panels,
    Color, Navigator, Layers, LeftHand, Assistant,
    Prompt, Scope, Send, Progress, Cancel, Recover, Results, Compare, Reject, Accept, Count
};
inline constexpr auto control_count = static_cast<std::size_t>(Control::Count);

struct Layout {
    Viewport viewport;
    Rect tools, inspector, assistant;
    std::array<Rect, control_count> controls{};
    int dot_px{}, text_px{}, focus_px{};

    [[nodiscard]] Rect bounds(Control control) const;
    [[nodiscard]] Rect canvas() const { return bounds(Control::Canvas); }
    [[nodiscard]] std::optional<Control> hit_test(int x, int y) const;
    bool operator==(const Layout&) const = default;
};

// Opaque sRGB 0xRRGGBB. Draw each set bit as a dot_px square, MSB on the left.
struct Palette {
    static constexpr std::uint32_t paper = 0xffffff, panel = 0xe4faff;
    static constexpr std::uint32_t cyan = 0x65e4f5, ink = 0x07344b;
};
enum class Paper { White, Preserve };
using Glyph = std::array<std::uint8_t, 8>;
enum class Role { Surface, Tool, Button, Disclosure, Switch, TextField, CheckBox, Toggle, Status };

struct Item {
    Role role;
    std::u8string_view name;
    Glyph glyph;
    bool focused{}, checked{}, expanded{}, unread{};
    std::u8string_view unavailable{}, detail{};
    std::optional<int> percent{};
    [[nodiscard]] bool enabled() const { return unavailable.empty(); }
    [[nodiscard]] bool focusable() const { return enabled() && role != Role::Status; }
    [[nodiscard]] std::u8string_view state() const;
    [[nodiscard]] std::u8string_view badge() const;
    [[nodiscard]] std::uint32_t fill() const {
        return checked || expanded ? Palette::cyan : Palette::paper;
    }
};

enum class Key { Next, Previous, Activate, Escape, Panels, Brush, Eraser,
                 Hand, Picker, TemporaryEraser, Undo, Redo, Compare, Reject, Recover };
// Host commands are requests only. The controller never edits a document.
enum class Action { Ignored, Handled, AdjustSize, Undo, Redo, ChooseColor,
                    Navigate, ChooseLayer, ReviewResults,
                    Send, Cancel, Recover, Compare, Reject, Accept };

enum class Purpose { Consult, Annotate, Edit };
struct SendScope {
    std::uint64_t request{}; // host-assigned, increasing, binds one immutable payload
    Target target{};
    Purpose purpose{};
    std::u8string destination, model; // display names only
    std::optional<Rect> region{}; // document pixels, absent for text-only consultation
    [[nodiscard]] std::u8string summary() const;
    bool operator==(const SendScope&) const = default;
};

enum class Phase { Idle, Draft, Confirmed, Running, Interrupted, Recovering, Ready,
                   Applying, Applied, Rejected, Cancelled, Failed };
enum class Report { Progress, Interrupted, Ready, Failed, Applied, ApplyFailed };

// Single UI thread. Deliver notifications and already normalized ink in order.
class Workspace {
public:
    explicit Workspace(Viewport viewport = {}, bool left_handed = false);
    // Positive client size, DPI 48..768. Invalid input throws invalid_argument.
    // During capture the most recent valid request takes effect on release.
    void resize(Viewport viewport);
    [[nodiscard]] const Layout& layout() const { return layout_; }
    // Top-down, tightly packed 0xRRGGBB, one word per client pixel. A short
    // buffer is rejected without writes. Preserve leaves layout().canvas()
    // untouched, for a host that already painted the current canvas rectangle.
    [[nodiscard]] bool render(std::span<std::uint32_t> pixels, Paper paper = Paper::White) const;
    [[nodiscard]] Control focus() const { return focus_; }
    [[nodiscard]] Control tool() const { return held_.value_or(tool_); }
    [[nodiscard]] bool left_handed() const { return left_handed_; }
    [[nodiscard]] std::optional<Item> item(Control control) const;
    Action activate(Control control);
    Action press(int x, int y);
    // Hand, Picker and TemporaryEraser keys and pen switches have down/up edges.
    Action key(Key key, bool down = true);
    Action pen_button(Control tool, bool down);
    void set_history(bool can_undo, bool can_redo);

    // Prepare a fresh snapshot whenever the content or scope changes. The host
    // consumes Send/Recover/Cancel/Accept with scope() on this same UI turn.
    [[nodiscard]] bool prepare(SendScope scope, int document_width, int document_height);
    // A fresh workspace can reattach to a host-verified job. It must be
    // reconciled explicitly, even if its last known progress was 100%.
    [[nodiscard]] bool restore(SendScope scope, int document_width, int document_height,
                               std::optional<int> percent = {});
    [[nodiscard]] const std::optional<SendScope>& scope() const { return scope_; }
    [[nodiscard]] Phase phase() const { return phase_; }
    [[nodiscard]] bool comparing() const { return comparing_; }
    [[nodiscard]] bool report(std::uint64_t request, Report report, int percent = 0);

    // General inbox badge only. Deliver job events through report().
    void result_arrived() noexcept { unread_ = true; }
    [[nodiscard]] bool unread() const { return unread_; }
    [[nodiscard]] Target target() const { return target_; }
    [[nodiscard]] bool set_target(Target target, bool locked = false);

    // Hit-test Begin on the canvas before converting to document coordinates.
    // Forward accepted events to the ink consumer, including End and Cancel.
    // The host handles Hand and Picker gestures separately from ink.
    [[nodiscard]] bool route(const InkEvent& event);
    [[nodiscard]] std::optional<InkEvent> capture_lost();
    [[nodiscard]] std::optional<std::uint32_t> owner() const { return owner_; }
    [[nodiscard]] bool drawing() const { return owner_.has_value(); }

private:
    void arrange(Viewport viewport);
    Action hold(Control tool, bool down, bool pen);
    void leave_preview();
    [[nodiscard]] std::u8string_view unavailable(Control control) const;
    Layout layout_{};
    Control focus_ = Control::Canvas, tool_ = Control::Brush;
    std::optional<Control> held_;
    bool pen_held_{}, release_pending_{};
    bool left_handed_{}, tucked_{}, assistant_open_{}, unread_{};
    bool locked_{}, can_undo_{}, can_redo_{};
    Target target_{};
    std::optional<std::uint32_t> owner_;
    std::optional<Viewport> pending_;
    std::optional<SendScope> scope_;
    std::uint64_t last_sent_{};
    Phase phase_ = Phase::Idle;
    std::optional<int> percent_;
    bool comparing_{};
};

} // namespace slopigment::studio::desktop
