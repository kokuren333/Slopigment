// SPDX-License-Identifier: Apache-2.0
#include "layer_model.hpp"
#include <algorithm>
#include <stdexcept>
#include <utility>

namespace slopigment {
namespace {
// Round a normalized product to the nearest 16-bit value.
std::uint16_t scale(std::uint32_t value, std::uint32_t factor) {
    return static_cast<std::uint16_t>((value * factor + 32767u) / 65535u);
}
} // namespace

LayerModel::LayerModel(int width, int height) : width_(width), height_(height) {
    layers_.push_back({{paper_id}, nullptr});
    create_layer(); // Canvas validates both dimensions
}

bool LayerModel::valid_name(std::string_view name) noexcept {
    std::size_t i = 0;
    while (i < name.size()) {
        const auto lead = static_cast<unsigned char>(name[i++]);
        if (lead == 0) return false;
        if (lead < 0x80) continue;
        if (lead < 0xc2 || lead > 0xf4) return false;
        const unsigned count = lead < 0xe0 ? 1 : lead < 0xf0 ? 2 : 3;
        if (count > name.size() - i) return false;
        // Exclude overlong sequences, UTF-16 surrogates and values above U+10FFFF.
        const auto second = static_cast<unsigned char>(name[i]);
        if ((lead == 0xe0 && second < 0xa0) || (lead == 0xed && second >= 0xa0) ||
            (lead == 0xf0 && second < 0x90) || (lead == 0xf4 && second >= 0x90))
            return false;
        for (unsigned j = 0; j < count; ++j)
            if ((name[i++] & 0xc0) != 0x80) return false;
    }
    return true;
}

LayerModel::LayerModel(int width, int height, std::span<const InitialLayer> ink,
                       LayerId selected, LayerId last_issued)
    : width_(width), height_(height), selected_(selected), next_id_(last_issued + 1) {
    bool found = false;
    for (auto it = ink.begin(); it != ink.end(); ++it) {
        const auto id = it->info.id;
        if (!id || id > last_issued ||
            std::any_of(ink.begin(), it, [id](const auto& layer) { return layer.info.id == id; }))
            throw std::invalid_argument("invalid layer ID");
        if (!valid_name(it->name)) throw std::invalid_argument("invalid layer name");
        found |= id == selected;
    }
    if (!found) throw std::invalid_argument("missing selected ink layer");
    layers_.reserve(ink.size() + 1);
    layers_.push_back({{paper_id}, nullptr});
    for (const auto& layer : ink)
        layers_.push_back({layer.info, std::make_unique<Canvas>(width, height), std::string(layer.name)});
}

std::string_view LayerModel::name(LayerId id) const {
    return layers_[ink_index(id)].name;
}

void LayerModel::insert_tile(LayerId id, int column, int row, const Canvas::Tile& pixels) {
    auto& layer = layers_[ink_index(id)];
    if (layer.color) throw std::invalid_argument("color layer cannot import ink tiles");
    layer.ink->insert_tile(column, row, pixels);
}

LayerModel LayerModel::clone() const {
    if (has_color()) throw std::invalid_argument("ink clone cannot preserve color layers");
    LayerModel copy(width_, height_);
    copy.layers_.resize(1); // retain the fixed paper
    copy.layers_.reserve(layer_count());
    for (std::size_t i = 1; i < layer_count(); ++i) {
        const auto& layer = layers_[i];
        copy.layers_.push_back({layer.info, std::make_unique<Canvas>(*layer.ink), layer.name});
    }
    copy.selected_ = selected_;
    copy.next_id_ = next_id_;
    return copy;
}

LayerInfo LayerModel::layer_at(std::size_t index) const {
    if (index >= layer_count()) throw std::invalid_argument("invalid layer index");
    return layers_[index].info;
}

std::size_t LayerModel::ink_index(LayerId id) const {
    if (id == paper_id) throw std::invalid_argument("paper is fixed");
    for (std::size_t i = 1; i < layer_count(); ++i)
        if (layers_[i].info.id == id) return i;
    throw std::invalid_argument("unknown layer ID");
}

LayerId LayerModel::create_layer() {
    if (next_id_ == paper_id) throw std::overflow_error("layer IDs exhausted");
    layers_.push_back({{next_id_}, std::make_unique<Canvas>(width_, height_)});
    selected_ = next_id_++;
    return selected_;
}

void LayerModel::select_layer(LayerId id) {
    (void)ink_index(id);
    selected_ = id;
}

void LayerModel::set_visible(LayerId id, bool visible) {
    layers_[ink_index(id)].info.visible = visible;
}

void LayerModel::set_opacity(LayerId id, int opacity) {
    if (opacity < 0 || opacity > 65535) throw std::invalid_argument("opacity must be in 0..65535");
    layers_[ink_index(id)].info.opacity = static_cast<std::uint16_t>(opacity);
}

void LayerModel::move_layer(LayerId id, std::size_t index) {
    if (index == 0 || index >= layer_count()) throw std::invalid_argument("invalid ink position");
    const auto from = layers_.begin() + static_cast<std::ptrdiff_t>(ink_index(id));
    const auto to = layers_.begin() + static_cast<std::ptrdiff_t>(index);
    if (from < to) std::rotate(from, from + 1, to + 1);
    else std::rotate(to, from, from + 1);
}

void LayerModel::delete_layer(LayerId id) {
    const auto index = ink_index(id);
    if (layer_count() == 2) throw std::invalid_argument("cannot delete the last ink layer");
    if (layers_[index].color) --color_layers_;
    const auto above = layers_.erase(layers_.begin() + static_cast<std::ptrdiff_t>(index));
    if (selected_ == id)
        selected_ = (above == layers_.end() ? layers_.back() : *above).info.id;
}

void LayerModel::set_color(LayerId id, std::shared_ptr<studio::color::Surface> color) {
    auto& layer = layers_[ink_index(id)];
    if (layer.color) --color_layers_;
    layer.color = std::move(color);
    if (layer.color) ++color_layers_;
}

Canvas& LayerModel::selected_canvas() {
    auto& layer = layers_[ink_index(selected_)];
    if (layer.color) throw std::invalid_argument("color layer requires RGBA editing");
    return *layer.ink;
}

const Canvas& LayerModel::canvas(LayerId id) const {
    const auto& layer = layers_[ink_index(id)];
    if (layer.color) throw std::invalid_argument("ink canvas cannot preserve color layer");
    return *layer.ink;
}

std::uint16_t LayerModel::sample_gray(int x, int y) const {
    if (x < 0 || x >= width_ || y < 0 || y >= height_)
        throw std::invalid_argument("sample outside document");
    if (has_color()) throw std::invalid_argument("color document requires RGBA compositing");
    std::uint16_t gray = 65535;
    for (std::size_t i = 1; i < layer_count(); ++i) {
        const auto& layer = layers_[i];
        if (!layer.info.visible || !layer.info.opacity) continue;
        const auto alpha = scale(layer.ink->alpha(x, y), layer.info.opacity);
        gray = scale(gray, 65535u - alpha);
        if (!gray) break;
    }
    return gray;
}
} // namespace slopigment
