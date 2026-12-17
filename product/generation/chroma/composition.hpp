// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "modules/core/module.hpp"

namespace slopigment::studio::generation::chroma {
// Composite the visible stack bottom to top, with one extra premultiplied
// sample between paper and the first editable layer. No temporary document.
color::Rgba16 composite_with_background(const core::Document&, int x, int y, color::Rgba16);
}
