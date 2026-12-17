// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "modules/bridge/module.hpp"
#include "product/gui/png.hpp"
#include "product/slpj/module.hpp"
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>

namespace slopigment::studio::gui {
// Detached, decoded file. The manuscript stays available with its full
// precision, layer identities, outstanding reviews and history intact.
struct Opened {
    GrayImage png;
    std::optional<psd::ImportedPsd> psd;
    std::shared_ptr<const Opened> original;
    LayerId ink{}, destination{};
    std::size_t changed{};
    bool editable{}; // compatible with the black-ink import path
    int width() const { return psd ? psd->width() : png.width; }
    int height() const { return psd ? psd->height() : png.height; }
    bool writable() const { return !psd || psd->can_rewrite(); }
};

bool compatible(const Opened&);
std::u8string document_title(const std::filesystem::path&);

// Bound allocations for both the display and the file adapter.
inline constexpr slpj::Limits gui_limits{project::default_byte_limit,256u*1024*1024,32768,4096*4096};
constexpr bool fits_document(int w, int h) {
    return w > 0 && h > 0 && std::uint32_t(w) <= gui_limits.side &&
           std::uint32_t(h) <= gui_limits.side && std::uint64_t(w)*h <= gui_limits.pixels;
}

// All conversion and file I/O after capture operate on detached storage.
// The decoder budgets four bytes per pixel for each layer and the composite.
constexpr std::size_t psd_layer_limit(int width, int height) {
    if (width <= 0 || height <= 0 || width > 30000 || height > 30000) return 0;
    const auto planes = psd::default_byte_limit / 4 / std::size_t(width) / std::size_t(height);
    return planes > 32768 ? 32767 : planes ? planes-1 : 0;
}

// Pass session.document() on its writer thread, between contacts. Never
// capture the viewport, the selected canvas alone, or an unaccepted preview.
// Automatic keeps the Gray16 paper composite for ink-only manuscripts and
// exports mixed/color stacks as straight RGBA without the fixed paper.
enum class PngBackground { Automatic, Transparent, WhitePaper };
[[nodiscard]] std::vector<std::uint8_t> encode_png(
    const core::Document&, PngBackground = PngBackground::Automatic);
// Bottom to top including hidden layers. Pixel RGBA and layer opacity are
// independently rounded to RGB8 + alpha8 and byte opacity. All IDs must fit lyid.
// Reject locks, document resolution and any nonzero alpha or opacity which
// would round to zero, including on a hidden or black-only layer.
[[nodiscard]] std::vector<std::uint8_t> encode_psd(const core::Document&);

// Legacy detached black-ink snapshot API, preserving its ID-less byte format.
std::vector<std::uint8_t> encode_psd(bridge::Snapshot snapshot);
bool publish_file(const std::filesystem::path& destination, bool replace_png,
                  const std::function<bool(const std::filesystem::path&)>& encode);
} // namespace slopigment::studio::gui
