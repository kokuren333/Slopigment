// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "product/panels/api.hpp"
#include "modules/blend/module.hpp"
#include <optional>
#include <string_view>

namespace slopigment::studio::dockui::layers {

// Absolute, synchronous commands. expected.layer is the drawing layer at
// capture. layer is the row being edited and is never a surface::Id.
struct Command {
    std::string_view operation;
    Target expected;
    LayerId layer{};
    int value{};
    Origin origin{Origin::Human};
    unsigned version{1};
};
[[nodiscard]] std::string_view operation_guide() noexcept; // Embedded UTF-8 JSON

enum class Source { Swatches, InkPair };
enum class Mask { White, Gray, Black, Opening, FourOpenings };
struct Preview {
    Source source{Source::Swatches};
    blend::Mode mode{blend::Mode::Normal};
    Mask mask{Mask::White};
    bool clip{};
    bool operator==(const Preview&) const = default;
};

// One per dock. The host supplies its existing session and workbench on
// the writer thread. No retained references to the manuscript or canvas.
class LayerPanel final : public Panel {
public:
    LayerPanel();
    ~LayerPanel() override;
    gui::Text title() const override;
    bool supports_pixels(const Context& ctx) const override {
        return !ctx.session.document().layers().has_color();
    }
    View render(const Context&, const Tools&, surface::Rect, int dpi) override;
    Result route(Context&, Tools&, const Input&) override;

    [[nodiscard]] Result execute(Context&, Command);
    // Copy of the absolute action in the last view. For the slider this
    // reports its displayed value. The operation name has static lifetime.
    [[nodiscard]] std::optional<Command> binding(surface::Id) const;
    [[nodiscard]] Preview preview() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace slopigment::studio::dockui::layers
