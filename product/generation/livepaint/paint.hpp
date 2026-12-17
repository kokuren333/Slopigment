// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "product/generation/api.hpp"
#include <optional>

namespace slopigment::studio::dockui { struct Tools; }

namespace slopigment::studio::livepaint {
// The writer owns a value, never a pointer to a panel or its drag preview.
// A workspace without a dock can keep using the Session's own paint.
class BrushInput {
public:
    [[nodiscard]] Verdict select(const dockui::Tools&);
    [[nodiscard]] bool selected() const { return selected_.has_value(); }
    // While layout is deferred, distinguish our last commit from an
    // unrelated change between fast contacts.
    void track(Target target) { target_ = target; }
    [[nodiscard]] bool matches(Target target) const { return target_ == target; }
    [[nodiscard]] Verdict begin(integration::Session&) const;

private:
    Target target_{};
    std::optional<generation::Paint> selected_;
};

[[nodiscard]] bool valid(const dockui::Tools&);
} // namespace slopigment::studio::livepaint
