// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "canvas.hpp"
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slopigment {
namespace studio::color { class Surface; }
namespace studio::core { class Document; class LayerPixels; class RasterBuilder; }

using LayerId = std::uint64_t;

struct LayerInfo {
    LayerId id;
    bool visible = true;
    std::uint16_t opacity = 65535;
};

// Indices run from fixed white paper at 0 to the top. IDs are stable and
// never reused within a document. Invalid operations throw std::invalid_argument.
class LayerModel {
public:
    static constexpr LayerId paper_id = 0;
    LayerModel(int width, int height);
    struct InitialLayer {
        LayerInfo info;
        std::string_view name{}; // copied, UTF-8 without NUL
    };
    // Initialize a detached stack. Paper is implicit. No ID allocation loop.
    LayerModel(int width, int height, std::span<const InitialLayer> ink,
               LayerId selected, LayerId last_issued);
    [[nodiscard]] static bool valid_name(std::string_view name) noexcept;
    [[nodiscard]] std::string_view name(LayerId id) const;
    [[nodiscard]] LayerId last_layer_id() const noexcept { return next_id_ - 1; }
    [[nodiscard]] LayerModel clone() const;
    // Initialization only. A tile may be supplied once. Padding must be zero.
    void insert_tile(LayerId id, int column, int row, const Canvas::Tile& pixels);
    [[nodiscard]] int width() const { return width_; }
    [[nodiscard]] int height() const { return height_; }
    [[nodiscard]] std::size_t layer_count() const { return layers_.size(); }
    [[nodiscard]] LayerInfo layer_at(std::size_t index) const;
    [[nodiscard]] LayerId selected_id() const { return selected_; }
    [[nodiscard]] bool has_color() const noexcept { return color_layers_ != 0; }

    LayerId create_layer(); // append transparent ink on top and select it
    void select_layer(LayerId id);
    void set_visible(LayerId id, bool visible); // affects compositing only
    void set_opacity(LayerId id, int opacity); // 0..65535
    void move_layer(LayerId id, std::size_t index); // final index in [1, layer_count())
    // Keep at least one ink layer. If selected, prefer the layer above, then below.
    void delete_layer(LayerId id);

    // Ink only. The canvas and clone APIs reject color data they cannot
    // represent. Use core::LayerPixels for mixed stacks. Canvas references
    // survive creation and reordering. Finish any Stroke before deletion.
    [[nodiscard]] Canvas& selected_canvas();
    [[nodiscard]] const Canvas& canvas(LayerId id) const;
    // In bounds only. Visible black ink over paper, 0 black .. 65535 white.
    // Round effective alpha and gray to 16 bits at each layer, bottom to top.
    [[nodiscard]] std::uint16_t sample_gray(int x, int y) const;

private:
    friend class studio::core::Document;
    friend class studio::core::LayerPixels;
    friend class studio::core::RasterBuilder;
    struct Layer {
        LayerInfo info;
        std::unique_ptr<Canvas> ink; // paper needs no pixel storage
        std::string name{};
        // An allocated RGBA tile replaces the whole corresponding ink tile.
        // The original ink remains in place for untouched areas and Undo.
        std::shared_ptr<studio::color::Surface> color{};
    };
    int width_, height_;
    std::vector<Layer> layers_;
    LayerId selected_{}, next_id_ = 1;
    std::size_t color_layers_{};
    [[nodiscard]] std::size_t ink_index(LayerId id) const;
    void set_color(LayerId id, std::shared_ptr<studio::color::Surface> color);
};
} // namespace slopigment
