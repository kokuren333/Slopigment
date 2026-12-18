// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "product/gui/gui.hpp"
#include "product/panels/brush/controls.hpp"
#include "product/ux/module.hpp"
#ifdef SLOPIGMENT_LIVEPAINT
#include "product/generation/livepaint/paint.hpp"
#endif
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace slopigment::studio::workbench {
using C = desktop::Control;
using Id = surface::Id;
using Rect = surface::Rect;
using Text = gui::Text;
using View = gui::View;
using Session = integration::Session;
using gui::control;
using gui::Key;
using gui::Keys;

// Keep the GUI's numeric namespace. Row + n is only an address within
// this particular presentation. The full identity lives in Item::binding.
enum Local : Id {
    FoldBrush = 300, FoldInspector, FoldNavigator, Fit, Actual, ZoomOut, ZoomIn,
    Pressure, SwapTone, DocumentInfo, Opacity, PressureWidth,
    PageUp = gui::Previous, PageDown = gui::Next,
    Tone = 400, Eye = 0x100000, Lock = 0x200000
};
inline constexpr int tones[]{100, 90, 80, 70, 60, 50, 40, 32, 24, 16, 8, 1};
inline constexpr Id Stabilization = dockui::brush_panel::stabilization.button;

enum class Area { Menu, Context, Rail, Brushes, Navigation, Layers, Assistant, Status, Artwork, Popup };
struct Item {
    surface::Action action;
    ux::Id binding;                   // Full desktop or UX identity, including 64-bit row.
    std::optional<ux::Command> edit;   // Absolute and versioned. Slider previews stay local.
    Area area;
    Text label, hint;                 // UTF-8 accessibility name and description.
    bool checked{};
    Rect track{};                     // Actual value range, inclusive of both endpoints.
    int value{}, minimum{}, maximum{}; // opacity in 0..65535, size in px, density and stabilization in %.
    const gui::Route* panel_route{}; // Pinned panel controls use their panel's operation catalogue.
};

struct Layout {
    desktop::Viewport viewport;
    Rect client, menu, context, status, rail, brushes, inspector, navigation,
         layers, assistant, view, paper, visible, map, window, fixed_paper, popup;
    int dpi{}, font{};
    [[nodiscard]] int px(int dip) const { return (dip * dpi + 48) / 96; }
    [[nodiscard]] double magnification() const;
    [[nodiscard]] bool can_zoom(bool in) const;
    [[nodiscard]] std::optional<rendering::DocumentPixel> pixel_at(int x, int y) const;
    int document_width{}, document_height{};
};

struct SharingStatus {
    enum Mode { Off, Manual, Codex, Error } mode{};
    View label;
};

// Commands with an external owner are opt-in. The front end suspends input
// until the same opening is completed. There is no I/O or provider here.
struct Services {
    std::function<int(View, int)> measure; // Same font and pixel em as Text in the returned frame.
    std::vector<gui::Command> handled;       // File commands, Practice, FreeText, Settings, Quit, HelpMenu.
    Text title{u8"名称未設定"};
    PressureCurve curve{};
    bool high_contrast{};
    // A host with its own review panel can reopen the current job via F8.
    std::function<gui::Page()> assistant;
    // Otherwise require a pressure sample unless the curve explicitly opts out.
    bool host_tracks_pressure_axis{};
    std::function<bool()> file_busy;
    std::function<Text(std::string_view)> layer_label; // empty result uses the stable ID
#ifdef SLOPIGMENT_LIVEPAINT
    livepaint::BrushInput brush;
#endif
#ifdef SLOPIGMENT_LIVEPAINT_DISPLAY
    // Tracks the format of cached layer previews in ink-only Paper builds.
    std::vector<LayerId> color_thumbnails;
#endif
    // A native file includes the selected layer and externally committed edits.
    // Standalone panel hosts continue tracking their own edits only.
    bool track_project{};
    std::function<SharingStatus()> sharing_status;
};
struct Request {
    std::uint64_t token{};
    gui::Command command{};
    Target target{};
};
struct Result {
    surface::Result event{};
    ux::Id invoked{};
    Verdict verdict{Verdict::Ready};
    desktop::Action request{desktop::Action::Ignored};
    Bounds damage{};       // Already queued for paint. Never replay an executed edit.
    bool committed{};
};
struct Counters {
    std::uint64_t builds{}, measurements{}, symbols{}, brush_strips{}, thumbnails{},
        ink_packets{}, canvas_pixels{}, source_pixels{}, ui_pixels{}, full_frames{};
};

// One instance per integration::Session, on its writer thread. The session
// outlives the adapter. The workspace is the sole hit tester in client pixels.
class Workspace {
public:
    explicit Workspace(Session&, Services = {});
    // Keep window preferences and replay protection when switching documents.
    Workspace(Session&, Services, const Workspace& previous, bool unsaved);
    ~Workspace();
    Workspace(const Workspace&) = delete;
    Workspace& operator=(const Workspace&) = delete;

    void resize(desktop::Viewport);
    // After *external* commands. With no damage hint, refresh all document pixels.
    void sync(std::optional<Bounds> changed = std::nullopt, integration::RequestId preview = 0);
    // After the final packet / at an idle presentation boundary. Never needed
    // per sample. Also flushes coalesced pen hovers outside the canvas.
    // Returns true if there is a deferred refresh to present.
    bool idle();
    void capture_lost(std::optional<std::uint32_t> pointer = {});
    void end_ink(); // preserve the last contact before a host close request
    void focus_lost();

    Result pointer(input::PointerInput);
    // A numbered contact consumed by a host surface cannot start here later.
    void retire(const input::PointerInput&);
    Result route(surface::Input); // Mouse/keyboard convenience, including canvas.
    Result key(Keys);
    Result key(desktop::Key, bool down = true);
    Result hold(desktop::Key, bool down); // Hand, Picker or TemporaryEraser.
    Result wheel(int steps, int x, int y);
    Result wheel(int steps);
    Result activate(Id);                     // Synchronous action on current view.
    Result activate(Id, std::uint64_t epoch); // For queued accessibility events.
    Result activate(ux::Id);
    Result apply(ux::Command);                // Same checked edits, including off-page rows.
    Result command(gui::Command);             // Common keyboard/menu command gate.

    [[nodiscard]] const Layout& layout() const;
    [[nodiscard]] std::span<const Item> items() const; // Only the active input plane.
    [[nodiscard]] const Item* find(Id) const;
    [[nodiscard]] const Item* find(ux::Id) const;
    [[nodiscard]] Rect bounds(Id) const;
    [[nodiscard]] Id hit_test(int x, int y) const;
    [[nodiscard]] Id focus() const;
    [[nodiscard]] Id hover() const;
    [[nodiscard]] Id menu() const;
    [[nodiscard]] bool captured() const;
    [[nodiscard]] bool adjusting() const; // a slider has an uncommitted value
    [[nodiscard]] bool inking() const; // includes a contact waiting for pressure
    [[nodiscard]] bool mouse_captured() const;
    [[nodiscard]] std::uint64_t epoch() const;
    [[nodiscard]] View hint() const;
    [[nodiscard]] View status() const { return hint(); }
    [[nodiscard]] const Session& session() const;
    [[nodiscard]] int diameter() const;
    [[nodiscard]] int density() const;
    [[nodiscard]] int stabilization() const; // 0..100. Zero keeps the original input path.
    [[nodiscard]] Verdict set_stabilization(Target expected, int value);
    [[nodiscard]] bool pressure_enabled() const; // Density only.
    [[nodiscard]] bool pressure_width_enabled() const;
    [[nodiscard]] double zoom() const; // Actual screen pixels per document pixel.
    [[nodiscard]] bool unsaved() const;
    [[nodiscard]] std::optional<Request> pending() const;
    bool complete(std::uint64_t token, bool saved = false);
    bool saved(Target); // detached save finished after the file picker closed
    void title(Text);
    void notice(Text);
    bool calibrate(PressureCurve);
#ifdef SLOPIGMENT_LIVEPAINT
    // Commit a checked dock selection for future contacts. No document edit.
    [[nodiscard]] Verdict select_paint(Target expected, const dockui::Tools&);
    [[nodiscard]] Verdict select_brush_preset(Target expected, const dockui::Tools&, bool activate_brush = true);
    [[nodiscard]] bool has_paint_settings() const;
#endif

    // A retained opaque target is required. Apply background, bitmaps and
    // foreground in that order. Borrowed pixels remain valid until the next
    // non-const call. damage() describes the last returned frame, not the next.
    [[nodiscard]] bool needs_paint() const;
    // Conservative invalidations before paint. The last slot is the popup.
    [[nodiscard]] std::array<Rect,6> invalidations() const;
    [[nodiscard]] gui::Frame paint(bool force = false);
    [[nodiscard]] std::span<const Rect> damage() const;
    // Gray16 readback, empty for streamed (oversize) monochrome documents.
    // A color stack requires layerio and throws std::invalid_argument here.
    [[nodiscard]] std::span<const std::uint16_t> composite();
    [[nodiscard]] const Counters& counters() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace slopigment::studio::workbench
