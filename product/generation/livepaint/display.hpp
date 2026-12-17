// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "product/workbench/module.hpp"

namespace slopigment::studio::workbench { struct Paper; }

namespace slopigment::studio::livepaint {
// For builds with an ink-only Paper. Reuse its damage, buffers and counters.
void image(workbench::Paper&, gui::Frame&, const workbench::Layout&, surface::Rect);
void thumbnail(workbench::Paper&, gui::Frame&, surface::Rect, LayerId, int checker);
void layer_thumbnail(workbench::Paper&, std::vector<LayerId>&, gui::Frame&,
                     surface::Rect, LayerId, int checker);
} // namespace slopigment::studio::livepaint
