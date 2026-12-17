// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "product/workbench/detail.hpp"

namespace slopigment::studio::dockui::provider {
// Shared by the Studio overlay and the embedded panel. The PNG swatch has
// its own colour space and must never go through a UI colour substitution.
inline aiworkspace::Panel::Colors colors(const workbench::Palette& p = {}) {
    return {p.panel,p.head,p.menu,p.rule,p.ink,p.soft,p.dim,p.chosen,p.accent,p.focus};
}
} // namespace slopigment::studio::dockui::provider
