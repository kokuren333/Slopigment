// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "modules/core/module.hpp"
#include <filesystem>

namespace slopigment::studio::core::reference_image {
// Bounded source image decoder. The resulting document layer is independent,
// hidden and locked by default. The original selected layer is preserved.
// A successful result commits exactly one edit, with new ID=last_layer_id().
// Invalid bytes or out-of-canvas placement are rejected without document change.
inline constexpr std::size_t max_pixels = 16u*1024*1024;
inline constexpr std::size_t max_file_bytes = 72u*1024*1024;
[[nodiscard]] Result import_image(Document& doc, const std::filesystem::path& path,
                                  int x = 0, int y = 0,
                                  LayerPosition position = LayerPosition::AbovePaper);
}
