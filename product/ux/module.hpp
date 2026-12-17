// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "modules/integration/module.hpp"
#include "product/shared/surface.hpp"
#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slopigment::studio::ux {

// Absolute changes for one snapshot. expected.layer is the drawing layer,
// layer is the row acted on. Create takes layer=0. Only Opacity accepts 0..65535.
enum class Edit { Create, Select, Visible, Locked, Opacity };
struct Command {
    Edit edit;
    Target expected;
    LayerId layer{};
    int value{};
};
[[nodiscard]] Verdict apply(integration::Session&, Command);

// Keep the complete layer ID. A surface::Id is only a key into one displayed
// set of actions and must never be used as a document ID or a row number.
enum class Part { Desktop, Create, Select, Eye, Lock, Less, Opacity, More,
                  PageUp, PageDown, Details, Back };
struct Id {
    Part part{Part::Desktop};
    LayerId layer{};
    desktop::Control control{desktop::Control::Count};
    constexpr Id() = default;
    constexpr Id(desktop::Control c) : control(c) {}
    constexpr Id(Part p, LayerId row = 0) : part(p), layer(row) {}
    bool operator==(const Id&) const = default;
};

struct Item {
    Id id;
    surface::Action action;
    std::u8string label, hint;
    bool checked{};
    desktop::Glyph glyph{};
    std::u8string detail{};
};
struct Result {
    surface::Result event;
    Id invoked{}; // stable identity of the action before any reflow
    Verdict verdict{Verdict::Ready};
    desktop::Action request{desktop::Action::Ignored};
};

// One per session, on its writer thread. No borrowed document, pixels or host
// objects. The canvas is exactly the one used by Session::pointer.
class Workspace {
public:
    explicit Workspace(const integration::Session& s) { sync(s); }
    // After external edits, key changes, resize or notifications. Rebuilding
    // cancels a panel press. No sync is needed for individual ink samples.
    void sync(const integration::Session&);
    void cancel();
    [[nodiscard]] surface::List draw() const;
    [[nodiscard]] surface::Rect canvas() const { return layout_.canvas(); }
    [[nodiscard]] std::span<const Item> items() const { return items_; }
    [[nodiscard]] const Item* find(Id id) const;
    [[nodiscard]] Id hit_test(int x, int y) const;
    [[nodiscard]] Id focus() const { return focus_; }
    [[nodiscard]] std::u8string_view hint() const;
    [[nodiscard]] bool captured() const { return pointer_.has_value(); }
    // Only unconsumed pointer events belong to the canvas. On capture loss
    // cancel both the panel and any ink through Session::capture_lost().
    [[nodiscard]] Result route(integration::Session&, surface::Input);
    [[nodiscard]] Result activate(integration::Session&, Id);

private:
    enum class Compact { Inspector, List, Properties };
    void add(Id, surface::Rect, std::u8string label, std::u8string hint,
             bool checked = false, bool enabled = true, desktop::Glyph = {});
    void layers(const integration::Session&, int unit, bool reveal, bool stacked);
    int slider(int x) const;
    void step(bool back);
    Result invoke(integration::Session&, Id);

    desktop::Layout layout_{};
    Target target_{};
    std::vector<Item> items_;
    Id focus_{desktop::Control::Canvas}, hover_{}, pressed_{};
    std::optional<std::uint32_t> pointer_;
    Compact compact_{};
    std::size_t first_{}, capacity_{}, selected_{};
    LayerInfo current_{};
    bool left_{}, narrow_{};
    surface::Rect paper_label_{}, hint_box_{};
    std::u8string tool_hint_, progress_;
    std::optional<int> preview_; // panel-only opacity until release/Enter
};
} // namespace slopigment::studio::ux
