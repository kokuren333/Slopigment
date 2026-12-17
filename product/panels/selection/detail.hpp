// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "product/panels/selection/selection.hpp"
#include <array>
#include <memory>

namespace slopigment::studio::dockui::selection {
using Rect = surface::Rect;
using Point = lasso::Point;
using Mode = lasso::Mode;
using Status = transform::Status;

// Fixed for a captured trace. Pixels outside paper are extrapolated, then
// the lasso engine clips the closed polygon to the source.
struct Projection {
    Rect paper{}, visible{};
    Bounds source{};
    [[nodiscard]] std::optional<Point> point(int x, int y) const;
    bool same_as(const Projection&) const;
};

struct Press {
    Action action;
    std::uint32_t pointer;
    Origin origin;
    Token token;
    Rect bounds;
    bool canvas{};
    Projection projection{};
};

// Only positive tile addresses and counts are retained with a history entry.
// The binary display cache is disposable. No source pixels are stored in it.
constexpr int tile_side = 64;
struct Summary {
    std::size_t count{};
    Bounds bounds{};
    std::vector<Point> tiles;
};
using Rows = std::array<std::uint64_t, tile_side>;
struct DisplayTile {
    Point at;
    Rows bits{};
    Bounds bounds{};
    std::size_t count{};
};
struct Mask {
    transform::Selection engine;
    std::array<Summary, transform::Selection::max_history + 1> history{};
    std::optional<Summary> draft;
    std::vector<DisplayTile> image;

    Mask(const LayerModel&, Target, Bounds);
    const Summary& current() const;
    const DisplayTile* find(Point) const;
    transform::Live live() const;
    Status stage(Origin, lasso::Stage);
    Status clear(Origin);
    Status edit(Origin, const transform::Command&);
    Status cache();
private:
    Bounds dirty_{};
    Status read(Origin, std::span<const Point> tiles, Summary* output, Bounds changed = {});
};

[[nodiscard]] Bounds review_window(Bounds page, const State&);
void paint_preview(surface::List&, const Canvas&, const Mask*, const Projection&,
                   std::span<const Point> trace, int stroke);

class LassoPanel final : public Editor {
public:
    gui::Text title() const override { return u8"選択範囲"; }
    bool supports_pixels(const Context& ctx) const override {
        return !ctx.session.document().layer_pixels(ctx.target.layer).is_color();
    }
    View render(const Context&, const Tools&, Rect, int dpi) override;
    Result route(Context&, Tools&, const Input&) override;
    State state(const Context&) const override;
    Reply execute(Context&, Tools&, const Request&) override;
    Result canvas(Context&, Tools&, const CanvasInput&) override;
    CanvasOverlay overlay(const Context&, const Tools&, Rect clip) override;
    void capture_lost(std::optional<std::uint32_t>) override;
    std::span<const Point> trace() const override { return points_; }

private:
    const integration::Session* session_{};
    Target target_{};
    std::uint64_t sequence_{};
    Mode mode_{Mode::Replace};
    bool detail_{};
    std::unique_ptr<Mask> mask_;

    std::optional<Press> press_;
    std::vector<Point> points_;
    input::detail::Capture capture_;
    bool pressure_axis_{};

    Rect panel_{};
    int dpi_{};
    Token displayed_{};
    std::vector<surface::Action> hits_;
    Projection miniature_{};
    gui::Text notice_;

    bool matches(const Context&) const;
    void bind(const Context&);
    bool pending() const { return mask_ && mask_->draft.has_value(); }
    bool enabled(Action, const Tools&) const;
    const surface::Action* hit(surface::Id) const;
    Result invoke(Context&, Tools&, Action, Origin, Token, Arguments = {});
    Result sample(Context&, Tools&, int x, int y, bool end, bool include = true);
    void release();
};

[[nodiscard]] Verdict check(const Context&, Target);
[[nodiscard]] bool valid(Origin);
[[nodiscard]] Result reject(Verdict);
[[nodiscard]] Result failure(Status);
[[nodiscard]] Projection canvas_projection(const Context&);
} // namespace slopigment::studio::dockui::selection
