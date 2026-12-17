// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "product/panels/layers/module.hpp"
#include <array>
#include <map>

namespace slopigment::studio::dockui::layers {
using surface::Id;
using surface::Rect;
using gui::Text;

namespace op {
inline constexpr std::string_view create = "layer.create", select = "layer.select",
    visible = "layer.visible", lock = "layer.lock", opacity = "layer.opacity",
    page = "layer.page", source = "layer.preview.source", mode = "layer.preview.mode",
    mask = "layer.preview.mask", clip = "layer.preview.clip";
}

// The preview has a bounded sampling cost regardless of document size or DPI.
struct Image {
    static constexpr int width = 32, height = 20;
    static constexpr std::size_t count = width * height;
    std::array<color::Rgba16, count> pixels{};
};
using Levels = std::array<std::uint16_t, Image::count>;
[[nodiscard]] Levels mask_levels(Mask);
[[nodiscard]] Levels thumbnail(const LayerModel&, LayerId);
[[nodiscard]] std::optional<Image> compose(const core::Document&, std::size_t selected, Preview);

// Keep the complete ID even for rows that move between pages. A surface ID
// is only a handle to a binding, never an index into LayerModel.
enum class Part {
    Create, Previous, Next, Less, Track, More, Eye, Select, Lock,
    Source, Normal, Multiply, Screen, Clip, White, Gray, Black, Opening, Four
};
struct Binding {
    surface::Action hit;
    Part part;
    Command command;
};
struct Press {
    Id id;
    Origin origin;
    std::optional<std::uint32_t> pointer; // No pointer for keyboard adjustment.
    std::optional<int> value;             // Local opacity until Up / Activate.
};
struct Thumbnail {
    LayerId layer{};
    Levels alpha{};
};
struct LayerPanel::Impl {
    struct Renderer;
    Target shown{};
    Rect bounds{};
    int dpi{};
    bool outdated{};
    std::size_t count{}, capacity{}, page{};
    std::uint64_t document{};
    std::map<std::pair<Part, LayerId>, Id> handles;
    std::vector<Binding> items;
    std::optional<Press> press;
    Preview preview;
    // Only the current page and one preview, for the committed shown target.
    // A provisional stroke must never replace a committed thumbnail.
    std::vector<Thumbnail> thumbnails;
    Preview sampled;
    std::optional<Image> image;

    void attach(std::uint64_t);
    [[nodiscard]] const Binding* find(Id) const;
    [[nodiscard]] Result dispatch(Context&, Command);
    [[nodiscard]] Result route(Context&, const Input&);
};

[[nodiscard]] Verdict readiness(const Context&, Target);
[[nodiscard]] std::size_t selected_index(const LayerModel&);
} // namespace slopigment::studio::dockui::layers
