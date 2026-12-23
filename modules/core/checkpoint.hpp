// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "modules/core/module.hpp"
#include <filesystem>

namespace slopigment::studio::core::checkpoint {

// Experimental SLCR v1, not SLPJ. See README.ja.md for the exact wire layout.
// Call on the single writer; saving a live stroke throws std::logic_error.
// Invalid input throws std::invalid_argument; oversized input throws length_error.
inline constexpr std::size_t max_bytes = 160u * 1024 * 1024;
[[nodiscard]] std::vector<std::uint8_t> encode(const Document&, ColorCapacity = ColorCapacity::Standard);
[[nodiscard]] std::unique_ptr<Document> decode(std::span<const std::uint8_t>,
                                               std::uint64_t fresh_id, HistoryLimits = {},
                                               ColorCapacity = ColorCapacity::Standard);

// Streams packed records in bounded blocks to a same-directory staging file.
// Replacement happens only after successful write and close; no fsync promise.
// No destination writes on serialization or staging failure. Only .slcr paths.
void save(const Document&, const std::filesystem::path&,
          ColorCapacity = ColorCapacity::Standard);
[[nodiscard]] std::unique_ptr<Document> open(const std::filesystem::path&,
                                             std::uint64_t fresh_id, HistoryLimits = {},
                                               ColorCapacity = ColorCapacity::Standard);
}
