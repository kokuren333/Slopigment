// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "modules/animation/module.hpp"
#include <filesystem>
#include <span>

namespace slopigment::studio::animation {
// Experimental SLAN v1 bundle; embeds SLCR records, independent of SLPJ.
// Caller reserves a fresh timeline ID and a contiguous block of live document
// IDs (one per cel in sorted cel order). Loaded histories start empty.
// Reference identifiers remain metadata; external assets are not embedded.
class TimelineCheckpoint {
public:
    static constexpr std::size_t max_bytes = 320u * 1024 * 1024;
    static constexpr std::uint32_t max_cels = 4096;
    [[nodiscard]] static std::vector<std::uint8_t> encode(const Timeline&);
    [[nodiscard]] static std::unique_ptr<Timeline> decode(
        std::span<const std::uint8_t>, std::uint64_t fresh_timeline,
        std::uint64_t first_document, core::HistoryLimits limits = {},
        core::ColorCapacity allowed_capacity = core::ColorCapacity::Standard);
    // Same-directory staging, single-file replacement after successful close;
    // no fsync/durability promise. Never writes the destination on encode error.
    static void save(const Timeline&, const std::filesystem::path&);
    [[nodiscard]] static std::unique_ptr<Timeline> open(
        const std::filesystem::path&, std::uint64_t fresh_timeline,
        std::uint64_t first_document, core::HistoryLimits limits = {},
        core::ColorCapacity allowed_capacity = core::ColorCapacity::Standard);
};
}
