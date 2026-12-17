// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "product/panels/api.hpp"
#include <array>
#include <map>
#include <optional>
#include <span>
#include <string_view>

namespace slopigment::studio::dockui {
using surface::Id;
using surface::Rect;

enum class Kind { Brush, Color, Layers, Selection, Sprite, Manga, Timeline, None };
inline constexpr std::array<std::string_view,7> names{
    "brush", "color", "layers", "selection", "sprite", "manga", "timeline"
};
static_assert(names.size()==static_cast<std::size_t>(Kind::None));
struct Catalog {
    std::array<Ptr,names.size()> panels;
    Ptr& operator[](Kind kind) { return panels.at(static_cast<std::size_t>(kind)); }
};

// App IDs are presentation keys. Panel IDs keep all 32 bits, including when
// several panels use the same local value. Never send the App key to a panel.
enum Button : Id {
    Open = 0x40000001, Close, Reset, Grip, Tab, FirstControl = 0x80000000
};
constexpr Id tab(Kind kind) { return Tab+static_cast<Id>(kind); }
struct Item {
    surface::Action action;
    gui::Text label;
    std::string operation;
    bool selected{};
    Id local{};
};

struct State {
    bool open{};
    int width_dip{320}; // preferred body width, independent of window size
    Kind active{Kind::None};
    bool operator==(const State&) const = default;
};
struct Layout {
    desktop::Viewport viewport;
    Rect client, strip, body, grip, opener;
    bool exclusive{}; // narrow clients show only the dock until dismissed
    int px(int dip) const { return (dip*viewport.dpi+48)/96; }
};

// Owned by the default App on the session's writer thread. The workbench
// always starts at (0,0), so ink and the review surface keep their mapping.
class Host {
public:
    Host(integration::Session&, workbench::Workspace&, Catalog, std::function<int(gui::View,int)>,
         const Host* previous = nullptr);
    void resize(desktop::Viewport);
    void refresh();
    // Local file import only; no document edit or external operation.
    [[nodiscard]] Verdict import_preset(Target expected, Tools next, bool apply_brush, bool load_colors);
    void paint(gui::Frame&, bool force);
    [[nodiscard]] Rect damage() const;
    [[nodiscard]] bool full() const { return full_; }
    [[nodiscard]] const Layout& layout() const { return layout_; }
    [[nodiscard]] State state() const { return state_; }
    [[nodiscard]] const Tools& tools() const { return tools_; }
    [[nodiscard]] std::span<const Item> items() const { return items_; }
    [[nodiscard]] Rect bounds(Id id) const;
    [[nodiscard]] Id focus() const { return focused_ ? focus_ : 0; }
    [[nodiscard]] bool captured() const { return press_.has_value(); }
    [[nodiscard]] bool mouse_captured() const;
    [[nodiscard]] bool contains(int x, int y) const { return layout_.strip.contains(x,y); }
    [[nodiscard]] bool available() const;
    [[nodiscard]] bool busy() const;

    void retire(const input::PointerInput&);
    void pointer(input::PointerInput, input::TrialDevice);
    void capture_lost(std::optional<std::uint32_t> = {});
    void blur();
    bool key(gui::Keys);
    void wheel(int steps);
    // Synchronous, in-process only. The caller supplies the origin and any
    // additional input exclusion (dialogs, file picker, practice, shutdown).
    [[nodiscard]] std::string request(std::string_view, Origin, bool blocked);

private:
    static constexpr int min_width=240, max_width=480;
    struct Press {
        input::Source source;
        input::TrialDevice device;
        std::uint32_t pointer;
        Id id, local;
        Target target;
        int x, y;
        Tools before;
    };

    integration::Session& session_;
    workbench::Workspace& workspace_;
    Catalog catalog_;
    std::function<int(gui::View,int)> measure_;
    Tools tools_;
    State state_;
    Layout layout_{};
    std::vector<Kind> tabs_;
    std::vector<Item> items_;
    std::map<std::pair<Kind,Id>,Id> keys_;
    surface::List paint_;
    Target rendered_{};
    std::uint64_t epoch_{};
    int diameter_{}, density_{};
    bool pressure_{}, rendered_busy_{}, focused_{}, dirty_{true}, full_{true};
    Id focus_{};
    gui::Text message_;
    input::detail::Capture capture_;
    std::optional<Press> press_;
    std::optional<int> preview_width_;

    [[nodiscard]] Context context() const;
    [[nodiscard]] State defaults() const;
    [[nodiscard]] const Item* find(Id) const;
    [[nodiscard]] Id hit(int,int) const;
    [[nodiscard]] int width_limit() const;
    [[nodiscard]] std::optional<int> adjusted_width(std::int64_t delta) const;
    void rebuild();
    void draw_panel(Context&);
    void step(bool back);
    void cycle(bool back);
    void grab_focus(Id);
    void sync_tools();
    void apply_radius();
    Result arrange(State);
    Result activate(Id, Origin);
    Result route(const Input&);
    void cancel(const Press&, int, int);
};
} // namespace slopigment::studio::dockui
