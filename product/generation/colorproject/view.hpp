// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "product/generation/api.hpp"

namespace slopigment::studio::colorproject {
// A display-only read. The optional ink is borrowed from Session::preview_ink.
// Committed project and interchange encoders never include this overlay.
inline color::Rgba16 display(const core::Document& doc, int x, int y, const Canvas* overlay) {
    const auto p = generation::composite(doc,x,y);
    return overlay ? color::source_over({0,0,0,overlay->alpha(x,y)},p) : p;
}
} // namespace slopigment::studio::colorproject
