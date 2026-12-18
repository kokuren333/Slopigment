// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "product/panels/api.hpp"
#include "product/panels/brush/controls.hpp"
#include "modules/brush/module.hpp"
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace slopigment::studio::dockui::brush_panel {
struct Operation {
    Action action;
    std::string_view id;
    unsigned version;
};
[[nodiscard]] std::span<const Operation> operations() noexcept;
[[nodiscard]] std::span<const Operation> studio_operations() noexcept;
[[nodiscard]] std::string_view catalogue() noexcept;

struct Command {
    std::string_view operation;
    Target expected;
    Origin origin{Origin::Human};
    std::optional<int> value{}; // 0..100 stabilization, 0..65535 levels, 0 or 1 for Wet.
    unsigned version{1};
};

struct Preview {
    Action profile{Action::Vary};
    int pressure{65535}; // Simulated calibrated peak. Independent of device calibration.
    bool live{}; // Apply the Studio pen to a separate miniature document.
    int density{100};
    bool operator==(const Preview&) const = default;
};

struct StrokeSample {
    static constexpr int width = 209, height = 64;
    struct Response {
        std::uint16_t pressure;
        brush::Dab tip; // Before paint transfer and overlap.
    };
    std::array<Response, 3> readings{}; // Entry, centre, exit.
    std::vector<color::Rgba16> ink; // Detached, row major. Live wet includes the test stripe.
    std::vector<std::uint32_t> rgb; // Composited over the sample ground for display.
};
[[nodiscard]] std::optional<StrokeSample> sample(const Tools&, Preview = {});

class BrushPanel final : public Panel {
public:
    gui::Text title() const override;
    View render(const Context&, const Tools&, surface::Rect, int dpi) override;
    Result route(Context&, Tools&, const Input&) override;

    // Absolute commands do not require a presentation or simulated pointer.
    [[nodiscard]] Result execute(Context&, Tools&, const Command&);
    [[nodiscard]] Preview preview() const noexcept { return preview_; }

private:
    struct Press {
        Action action;
        surface::Rect bounds;
        std::uint32_t pointer;
        Origin origin;
        Target target;
        Tools initial;
        int diameter;
        int stabilization;
        int value;
        bool inside;
    };
    struct Cached {
        Tools tools;
        Preview preview;
        surface::List runs;
        std::array<StrokeSample::Response, 3> readings;
    };
    std::optional<Press> press_;
    std::optional<Cached> cache_;
    Preview preview_;
    surface::Rect bounds_{};
    int dpi_{};
    Target presented_{};
    std::vector<surface::Action> hits_;

    [[nodiscard]] bool current(const Context&, const Tools&) const;
    [[nodiscard]] const Cached* swatch(const Tools&, Preview);
};
} // namespace slopigment::studio::dockui::brush_panel
