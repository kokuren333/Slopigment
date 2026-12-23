// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "modules/core/module.hpp"
#include <filesystem>

namespace slopigment::studio::core::psd {

// RGB8 PSD v1 exchange, not the native lossless SLCR checkpoint.
// Single writer, committed document only. Includes every ink layer and white
// Paper. No overwrite; invalid input, size limit and I/O errors throw.
inline constexpr int max_side = 30000;
inline constexpr std::uint64_t max_file_bytes = 512ULL * 1024 * 1024;
void export_psd(const Document&, const std::filesystem::path&);

} // namespace slopigment::studio::core::psd
