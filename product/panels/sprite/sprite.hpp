// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "product/panels/api.hpp"
#include "modules/sprite/module.hpp"
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace slopigment::studio::dockui {

enum class SpriteTab { Draw, Palette, Dimensions, Frames, Proof };

struct SpriteState {
    bool active{}, captured{};
    // Local to this inspector. Advances on effective edits and view changes,
    // including history traversal. Independent of the ink document revision.
    std::uint64_t sequence{};
    SpriteTab tab{SpriteTab::Draw};
    int width{16}, height{16}, draft_width{16}, draft_height{16};
    int frame{}, frames{1}, x{7}, y{7}, selected{1};
    // Transparent, outline, deep shadow, light shadow, base, highlight.
    std::array<int, 6> slots{0, 1, 2, 3, 4, 5};
    bool grid{true}, protect{}, picker{}, magnify{};
    int shadows{2};
    bool tiled{}, luminance{}, actual_size{};
    std::size_t undo{}, redo{};
    bool operator==(const SpriteState&) const = default;
};

// Own the arguments so a captured activation survives repainting.
// The origin is supplied separately by the caller.
// Read state() again after each operation. Coordinates are sprite pixels.
struct SpriteCommand {
    Target expected;
    std::uint64_t sequence;
    std::string operation;
    std::vector<int> args{};
    std::uint32_t version{1};
};

[[nodiscard]] std::string_view sprite_operations_json() noexcept;

// One writer, one private sprite document per panel. No ink session is owned.
// document() includes provisional pixels and expires at the next non-const call.
// Use the panel's history counts for grouped palette operations.
class SpritePanel final : public Panel {
public:
    static constexpr int max_side = 128;
    static constexpr int max_frames = 8;
    SpritePanel();
    ~SpritePanel() override;
    gui::Text title() const override;
    View render(const Context&, const Tools&, surface::Rect, int dpi) override;
    Result route(Context&, Tools&, const Input&) override;

    [[nodiscard]] SpriteState state() const noexcept;
    [[nodiscard]] const sprite::Document* document() const noexcept;
    // Absolute keyboard action of an enabled control in the last view.
    // Empty for an unknown control, during capture or after a model change.
    [[nodiscard]] std::optional<SpriteCommand> activation(surface::Id) const;
    [[nodiscard]] Result apply(const Context&, Origin, const SpriteCommand&);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace slopigment::studio::dockui
