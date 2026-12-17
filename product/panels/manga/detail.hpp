// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "manga.hpp"
#include "manga_guide.hpp"
#include <algorithm>
#include <cmath>
#include <map>
#include <utility>
#include <vector>

namespace slopigment::studio::dockui::manga {
using surface::Rect;
using gui::Text;
using panels::Hit;
using panels::Part;
using panels::Status;
using panels::Point;
using panels::PanelId;

template<class Items>
auto find_id(const Items& items, PanelId id) {
    return std::find_if(items.begin(), items.end(), [id](const auto& entry) { return entry.id == id; });
}

inline bool horizontal(const panels::Cut& cut) {
    return std::abs(cut.b.x - cut.a.x) >= std::abs(cut.b.y - cut.a.y);
}

inline double spine_half_width(const panels::Layout& page) {
    return std::min(page.width_px * 0.05, page.page.dpi * (2.0 / 25.4));
}

struct Draft {
    panels::Editor editor;
    LayoutPtr saved, visible;
    Hit selection{Part::Panel, panels::root_id}, before{};
    int percent{50};
    double normal{}, gap{};

    Draft(const LayerModel&, Target);
    [[nodiscard]] bool pending() const { return editor.state().owner.has_value(); }
    [[nodiscard]] const panels::Division* division() const;
    [[nodiscard]] double gutter() const;
    [[nodiscard]] bool mergeable() const;
    panels::Reply apply(Origin, const panels::Command&);
};

struct Press {
    Button button{};
    Origin origin{};
    surface::Input start;
    Rect bounds;
    std::optional<Hit> hit;
    LayoutPtr initial;
    Hit selection;
    bool moved{}, staged{}, invalid{};
    std::optional<panels::Rect> box;
};

struct MangaPanel::Impl {
    struct Painter;
    const core::Document* document{};
    Target bound{}, presented{};
    std::map<LayerId, Draft> layers;
    Draft* draft{};
    Mode mode{Mode::Edit};
    Guide guide{Guide::Spread};
    bool comparing{}, recording{};
    std::optional<PanelId> reading_cursor;
    std::optional<Area> area;
    std::vector<PanelId> visits;
    std::optional<Press> press;
    Text notice;
    Rect frame{}, paper{};
    int dpi{96};
    std::vector<surface::Action> actions;

    [[nodiscard]] int px(int dip) const { return (dip * dpi + 48) / 96; }
    [[nodiscard]] Token token() const { return {bound, draft->editor.state().token.sequence}; }
    [[nodiscard]] Point point(int x, int y) const;
    [[nodiscard]] Reading reading() const;
    [[nodiscard]] const LayoutPtr& displayed_page() const;
    [[nodiscard]] const panels::Layout& displayed() const { return *displayed_page(); }
    [[nodiscard]] Hit displayed_selection() const;
    [[nodiscard]] bool enabled(Button) const;
    [[nodiscard]] Status bind(const Context&);
    void reset_checks();
    void abort_press();
    panels::Reply apply(Origin, const panels::Command&);
    Result edit(Origin, const panels::Command&);
    Result invoke(Button, Origin);
    Result route(const Context&, const Input&);
    Result drag(surface::Input);
    Result release(surface::Input);
    Result select(Hit);
    Result visit(PanelId);
    Result check_box(Origin, PanelId, panels::Rect);
    View render(const Context&, Rect, int);
};

[[nodiscard]] Result failure(Status);
[[nodiscard]] inline Result change(Text message = {}) {
    return {true, true, Verdict::Ready, std::move(message)};
}
[[nodiscard]] inline Result handled() {
    return {true, false, Verdict::Ready, {}};
}

} // namespace slopigment::studio::dockui::manga
