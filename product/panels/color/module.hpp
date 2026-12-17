// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "product/panels/api.hpp"
#include <array>
#include <optional>
#include <string_view>
#include <variant>

namespace slopigment::studio::dockui::picker {

// Stable local control IDs. The current swatch is a readout.
enum Id : surface::Id { Plane = 1, HueStrip = 2, AlphaStrip = 3, Previous = 4,
                        SaturationTrack = 5, ValueTrack = 6 };
inline constexpr surface::Id FirstPreset = ValueTrack + 1;

struct Hsv {
    int h{}, s{}, v{}; // tenths of a degree (0..3600), tenths of a percent (0..1000)
    bool operator==(const Hsv&) const = default;
};
struct Swatch {
    Hsv hsv;
    color::Srgba8 srgb; // straight choice, retained even at zero opacity
    color::Rgba16 ink;  // exact shared foreground, including imported 16-bit values
    // Keep the original ratio through opacity changes when sRGB bytes lose precision.
    std::optional<color::Rgba16> source{};
    bool operator==(const Swatch&) const = default;
};
struct State {
    Swatch current, previous;
    bool operator==(const State&) const = default;
};

struct Set { int r, g, b, a; }; // straight sRGB bytes
struct Hue { int h; };
struct SV { int s, v; };
struct Saturation { int s; };
struct Value { int v; };
struct Opacity { int a; }; // 0..255
struct Swap {};
struct Inspect {};
using Command = std::variant<Set, Hue, SV, Saturation, Value, Opacity, Swap, Inspect>;

struct Reply {
    Result result;
    State state; // valid when Ready
};

[[nodiscard]] std::string_view operation_guide() noexcept;

// One per dock. All calls run on the host writer thread. No session or image ownership.
class ColorPanel final : public Panel {
public:
    gui::Text title() const override { return u8"カラー"; }
    View render(const Context&, const Tools&, surface::Rect, int dpi) override;
    Result route(Context&, Tools&, const Input&) override;

    // Both entries work without render(). Origin comes from the trusted caller.
    [[nodiscard]] Reply execute(const Context&, Tools&, Origin, Target, const Command&);
    [[nodiscard]] std::string execute_json(const Context&, Tools&, Origin, std::string_view);

private:
    struct Drag {
        Id id;
        std::uint32_t pointer;
        Origin origin;
        Target target;
        surface::Rect bounds;
        Swatch preview;
    };
    State state_{};
    bool initialized_{};
    std::optional<Drag> drag_;
    std::array<surface::Rect, FirstPreset + palette_limit> hits_{};
    decltype(Tools::palette) displayed_palette_;
    Target displayed_{};
    surface::Rect client_{};
    int dpi_{};

    void sync(color::Rgba16);
    Result commit(Tools&, const Command&);
    Result select_preset(Tools&, surface::Id);
    Result apply(Tools&, const Swatch&, bool swap);
};

} // namespace slopigment::studio::dockui::picker
