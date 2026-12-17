// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "module.hpp"

namespace slopigment::studio::panels::detail {

// These work on an unpublished copy, so a failure can discard the whole edit.
[[nodiscard]] Status rebuild(Layout& layout);
[[nodiscard]] Status change(Layout& layout, const Command& command, PanelId next_id);
[[nodiscard]] Status check_area(const Layout& layout, const CheckArea& area);
[[nodiscard]] Status pick(const Layout& layout, const Pick& request, std::optional<Hit>& hit);
void clip(Layout& layout, Bounds bounds);
[[nodiscard]] Bounds damage(const Layout& before, const Layout& after);

} // namespace slopigment::studio::panels::detail
