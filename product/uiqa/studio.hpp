// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "product/gui/probe.hpp"
#include "product/shared/surface.hpp"
#include "test_support.hpp"

namespace uiqa {
namespace gui = slopigment::studio::gui;

// Inspect the current input plane, then send a real press and release. A
// missing action must fail the test even if its absence would look like Cancel.
inline slopigment::studio::surface::Action action(const gui::App& app, gui::Id id) {
    const auto items = app.actions();
    const auto it = std::ranges::find_if(items, [id](const auto& i) { return i.action.id == id; });
    CHECK(it != items.end() && it->route && it->action.bounds.visible());
    CHECK(it->action.bounds == app.bounds(id));
    return it->action;
}
inline void press(gui::App& app, gui::Id id) {
    const auto item = action(app, id);
    CHECK(item.enabled);
    gui::probe::click(app, item.bounds);
}

void accept_edit(gui::App&);
} // namespace uiqa
