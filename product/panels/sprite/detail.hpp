// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "product/panels/sprite/sprite.hpp"
#include "sprite_catalog.hpp"
#include <optional>
#include <span>
#include <utility>

namespace slopigment::studio::dockui::sprite_detail {
using Id = surface::Id;
using Rect = surface::Rect;
using Text = gui::Text;
using Args = std::span<const int>;
using Slots = std::array<int, 6>;
using Doc = sprite::Document;
using Color = sprite::Rgba;

// Stable local addresses, independent of the current page and DPI.
enum Local : Id {
    Enter = 1, Leave, Board, Undo, Redo,
    Tab = 10, // + SpriteTab
    Swatch = 20, // + slot
    Grid = 30, Protect, Picker, Left, Right, Up, Down, Magnify,
    Earlier = 40, Later, Replace,
    Narrower = 50, Wider, Shorter, Taller, Half, Double, Reset, Apply,
    Duplicate = 60, Frame = 61, // + frame position
    Shade = 70, // + shadow count
    Tile = 73, Luminance, Actual
};

inline std::string_view name(Op op) { return names[static_cast<std::size_t>(op)]; }
inline Result ready(bool changed = false, Text message = {}) {
    return {true, changed, Verdict::Ready, std::move(message)};
}
inline Result invalid(Text message = u8"操作と引数を確認してください") {
    return {true, false, Verdict::Invalid, std::move(message)};
}
inline Result stale() { return {true, false, Verdict::Stale, u8"対象が変わりました。表示を更新してください"}; }
inline Result busy() { return {true, false, Verdict::Busy, u8"操作が終わるまでお待ちください"}; }

struct Point {
    int x{}, y{};
    bool operator==(const Point&) const = default;
};

class Editor {
public:
    Editor();
    SpriteState state;
    std::unique_ptr<Doc> doc;

    [[nodiscard]] sprite::Cell cell(int frame) const;
    [[nodiscard]] bool inside(Point p) const;
    [[nodiscard]] bool can_draw() const;
    [[nodiscard]] Result execute(Op, Args, Origin);
    // A zero-pressure packet between disconnected runs prevents bridging.
    Result begin(Point, std::uint32_t);
    bool move(std::optional<Point>);
    Result finish();
    void cancel();

private:
    // Ordinary changes use native sprite history. An atomic, multi-write
    // permutation swaps two complete documents at one logical boundary.
    struct Step {
        std::unique_ptr<Doc> other;
        Slots slots{};
        int before{-1}, after{-1};
    };
    std::vector<Step> past_, future_;
    std::uint32_t pointer_{};
    std::optional<Point> previous_;

    void dimensions();
    void sync();
    void record(Step step);
    Result history(bool redo);
    Result permute(Op, Args, Origin);
    bool packet(std::optional<Point>, Event);
};

struct Binding {
    surface::Action hit;
    Op op;
    Slots values{};
    std::size_t count{};
    [[nodiscard]] Args args() const { return Args(values).first(count); }
};
struct Capture {
    Id id;
    std::uint32_t pointer;
    Origin owner;
    Target expected;
    int drop{-1};
};
struct Presentation {
    Rect bounds{};
    int dpi{};
    Target target{};
    std::uint64_t sequence{};
    std::vector<Binding> bindings;
    Point first_pixel{};
    int scale{};
    [[nodiscard]] Point pixel(Rect grid, surface::Input e) const {
        return {first_pixel.x+(e.x-grid.x)/scale, first_pixel.y+(e.y-grid.y)/scale};
    }
    [[nodiscard]] const Binding* find(Id) const;
    [[nodiscard]] int swatch(int x, int y) const;
};

View paint(const Editor&, const Tools&, bool enabled, const std::optional<Capture>&, Presentation&);
} // namespace slopigment::studio::dockui::sprite_detail
