// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "product/generation/creative.hpp"
#include <cstddef>
#include <memory>

namespace slopigment::studio::creative {
inline constexpr int reference_max_side = 4096;
inline constexpr std::size_t reference_max_count = 3;
inline constexpr std::size_t reference_total_pixels = 24u * 1024 * 1024;
inline constexpr std::size_t reference_max_bytes = gui::png_byte_limit;

// Single-writer draft. Only pixel copies are kept, without encoded files or names.
// Indices are zero based. Invalid changes throw std::invalid_argument without editing the set.
class ReferenceSet {
public:
    [[nodiscard]] std::size_t size() const noexcept { return images_.size(); }
    void add(std::span<const std::uint8_t> encoded);
    void add(const gui::RgbaImage& pixels);
    void remove(std::size_t index);
    void reorder(std::size_t from, std::size_t to); // final position, keep other images in order
    [[nodiscard]] gui::RgbaImage thumbnail(std::size_t index, int max_side) const;

    // Supply request, mode, document dimensions and optional crop. This set is
    // the only source of references. Review and dispatch the same immutable copy.
    [[nodiscard]] std::shared_ptr<const Job> freeze(const Job& draft) const;

private:
    std::vector<gui::RgbaImage> images_;
};
} // namespace slopigment::studio::creative
