// SPDX-License-Identifier: Apache-2.0
#include "modules/panels/module.hpp"
#include "test_support.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>

#ifdef NDEBUG
#error "Panel checks must remain enabled in Release"
#endif

namespace {
using namespace slopigment;
using namespace slopigment::studio;
using namespace slopigment::studio::panels;
using Snapshot = std::shared_ptr<const Layout>;

struct Fixture {
    LayerModel layers;
    Editor editor;

    Fixture(int width = 200, int height = 300, Page page = {254}, std::uint64_t revision = 3)
        : layers(width, height), editor(layers, {7, revision, layers.selected_id()}, page) {}

    Token token() const { return editor.state().token; }
    Reply send(const Command& command, Origin origin = Origin::Human) {
        return editor.execute(token(), origin, command, {token().target});
    }
    Reply ok(const Command& command, Origin origin = Origin::Human) {
        auto reply = send(command, origin);
        if (reply.status != Status::Ok)
            throw std::runtime_error(std::string(operations()[command.index()].id) +
                                     " failed: " + std::string(status_id(reply.status)));
        CHECK(reply.state == editor.state());
        CHECK(reply.layout);
        return reply;
    }
    Snapshot view(bool committed = false) { return ok(Inspect{committed}).layout; }
    void reject(const Command& command, Status status, Origin origin = Origin::Human) {
        const auto before = editor.state();
        auto result = send(command, origin);
        CHECK(result.status == status);
        CHECK(!result.layout && result.dirty.empty());
        CHECK(editor.state() == before && result.state == before);
    }
};

std::vector<PanelId> ids(const Layout& layout) {
    std::vector<PanelId> result;
    for (const auto& p : layout.panels) result.push_back(p.id);
    return result;
}

Cut vertical(double x, double mm = 2) { return {{x, 0}, {x, 1}, mm}; }
Cut horizontal(double y, double mm = 2) { return {{0, y}, {1, y}, mm}; }

bool close(double actual, double expected, double tolerance = 1e-8) {
    return std::abs(actual - expected) <= tolerance;
}

double cross(Point a, Point b, Point p) {
    return (b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x);
}

double area(const Polygon& polygon) {
    double sum = 0;
    for (std::size_t i = 2; i < polygon.size(); ++i)
        sum += cross(polygon[0], polygon[i - 1], polygon[i]);
    return sum / 2;
}

bool separated(const Polygon& a, const Polygon& b) {
    Point from = a.back();
    for (auto to : a) {
        if (std::all_of(b.begin(), b.end(), [&](Point p) { return cross(from, to, p) <= 1e-6; }))
            return true;
        from = to;
    }
    return false;
}

// Independent checks on the renderer output. The convex pieces must tile
// the requested safe rectangle exactly once, including the gutter masks.
void check_tiling(const Layout& layout, std::optional<Bounds> clip = {}) {
    auto r = layout.safe_px;
    if (clip) {
        r.left = std::max(r.left, double(clip->left));
        r.top = std::max(r.top, double(clip->top));
        r.right = std::min(r.right, double(clip->right));
        r.bottom = std::min(r.bottom, double(clip->bottom));
    }
    double sum = 0;
    std::vector<const Polygon*> seen;
    const auto check = [&](const Polygon& ring) {
        if (ring.empty()) return;
        CHECK(ring.size() >= 3 && area(ring) > 0);
        Point a = ring.back();
        for (auto b : ring) {
            CHECK(a != b);
            CHECK(b.x >= r.left && b.x <= r.right && b.y >= r.top && b.y <= r.bottom);
            for (auto p : ring) CHECK(cross(a, b, p) >= -1e-6);
            a = b;
        }
        for (const auto* other : seen) CHECK(separated(ring, *other) || separated(*other, ring));
        seen.push_back(&ring);
        sum += area(ring);
    };
    for (const auto& p : layout.panels) {
        if (!clip) CHECK(!p.polygon.empty());
        check(p.polygon);
    }
    for (const auto& d : layout.divisions) {
        if (!clip) CHECK(d.gutter.empty() == (d.cut.gutter_mm == 0));
        check(d.gutter);
    }
    const double expected = std::max(0.0, r.right - r.left) * std::max(0.0, r.bottom - r.top);
    CHECK(close(sum, expected, std::max(1e-7, expected * 1e-12)));
}

void check_gap(const Layout& layout, const Division& d) {
    const auto cut = d.cut;
    const double length = std::hypot(cut.b.x - cut.a.x, cut.b.y - cut.a.y);
    const double half = cut.gutter_mm * layout.page.dpi / 50.8;
    double low = 0, high = 0;
    for (auto p : d.gutter) {
        const double distance = cross(cut.a, cut.b, p) / length;
        CHECK(std::abs(distance) <= half + 1e-8);
        low = std::min(low, distance);
        high = std::max(high, distance);
    }
    CHECK(close(low, -half) && close(high, half));
    for (const auto& p : layout.panels) {
        if (p.id != d.low && p.id != d.high) continue;
        double nearest = std::numeric_limits<double>::infinity();
        for (auto v : p.polygon)
            nearest = std::min(nearest, std::abs(cross(cut.a, cut.b, v)) / length);
        CHECK(close(nearest, half));
    }
}

void physical_gutters() {
    Fixture f(200, 200, {254, {1, 2, 3, 1}});
    const auto base = f.view();
    CHECK(base->safe_px == Rect{10, 20, 170, 190});
    const auto split = f.ok(Split{1, {{0, 30}, {200, 180}, 1.5}});
    CHECK(split.dirty.left == 10 && split.dirty.top == 20 &&
          split.dirty.right == 170 && split.dirty.bottom == 190);
    const auto& layout = *split.layout;
    check_tiling(layout);
    check_gap(layout, layout.divisions.front());
    // A 3:4 slope gives a vertical separation of 15 * 5/4, not 15 px.
    CHECK(close(area(layout.divisions[0].gutter), 160 * 15 * 1.25));
    auto same = f.ok(Adjust{1, {{200, 180}, {0, 30}, 1.5}});
    CHECK(same.state == split.state && same.dirty.empty() && *same.layout == layout);
    CHECK(*f.view(true) == *base);
    f.ok(Cancel{});
    CHECK(*f.view() == *base && f.editor.state().undo_depth == 0);

    for (auto dpi : {254u, 300u, 600u, 1200u}) {
        for (auto cut : {vertical(300), horizontal(300), Cut{{0, 0}, {600, 600}, 1.25},
                         Cut{{450, -100}, {150, 700}, 0.05}, Cut{{0, 600}, {600, 0}, 0}}) {
            Fixture page(600, 600, {dpi});
            auto staged = page.ok(Split{1, cut}).layout;
            check_gap(*staged, staged->divisions[0]);
            check_tiling(*staged);
            CHECK(*page.ok(Commit{}).layout == *staged);
            CHECK(page.view()->page.dpi == dpi);
        }
    }
}

void clipped_polygons() {
    Fixture f(250, 300, {300, {1, 1, 1, 1}});
    f.ok(Split{1, {{10, 110}, {220, 200}, 2.25}});
    f.ok(Split{2, {{80, 10}, {160, 130}, 0.6}});
    f.ok(Split{3, {{170, 120}, {110, 260}, 3.1}});
    const auto layout = f.view();
    check_tiling(*layout);
    for (const auto& d : layout->divisions) check_gap(*layout, d);
    for (auto clip : {Bounds{45, 32, 112, 203}, Bounds{0, 0, 12, 12}, Bounds{160, 195, 161, 196},
                      Bounds{260, 310, 340, 330}, Bounds{12, 12, 12, 13}, Bounds{23, 10, 2, 49},
                      Bounds{-40, -64, 210, 800}, Bounds{0, 0, 250, 300}}) {
        auto cropped = f.ok(Inspect{false, clip});
        CHECK(cropped.dirty.empty());
        CHECK(ids(*cropped.layout) == ids(*layout));
        check_tiling(*cropped.layout, clip);
        CHECK(f.view() == layout);
    }
    auto original = f.ok(Inspect{true, Bounds{22, 23, 25, 27}}).layout;
    CHECK(original->panels.size() == 1 && close(area(original->panels[0].polygon), 12));
}

void reading_order() {
    // The author made the column break first, then two aligned row cuts.
    for (double mm : {0.0, 2.0}) {
        Fixture f;
        CHECK(f.view()->direction == Direction::RightToLeft);
        f.ok(Split{1, vertical(100, mm)});
        CHECK(ids(*f.view()) == std::vector<PanelId>{3, 2});
        f.ok(Split{2, horizontal(120, mm)});
        CHECK(ids(*f.view()) == std::vector<PanelId>{3, 4, 5});
        f.ok(Split{3, horizontal(120, mm)});
        CHECK(ids(*f.view()) == std::vector<PanelId>{6, 4, 7, 5});
        f.ok(SetReadingOrder{Direction::LeftToRight, {}});
        CHECK(ids(*f.view()) == std::vector<PanelId>{4, 6, 5, 7});
        check_tiling(*f.view());
        f.ok(SetReadingOrder{});
        CHECK(ids(*f.view()) == std::vector<PanelId>{6, 4, 7, 5});
    }

    // Overlapping y ranges on a slanted row boundary must not interleave
    // panels. Inverting either drag has no effect.
    Fixture a, b;
    for (auto [panel, cut] : std::array{
             Split{1, {{0, 75}, {200, 165}, 1}},
             Split{2, {{80, 0}, {135, 180}, 1}},
             Split{3, {{100, 100}, {80, 300}, 1}}}) {
        a.ok(Split{panel, cut});
        std::swap(cut.a, cut.b);
        b.ok(Split{panel, cut});
        CHECK(*a.view() == *b.view());
    }
    CHECK(ids(*a.view()) == std::vector<PanelId>{5, 4, 7, 6});
    a.ok(SetReadingOrder{Direction::LeftToRight, {}});
    CHECK(ids(*a.view()) == std::vector<PanelId>{4, 5, 6, 7});
}

void order_only() {
    Fixture f;
    f.ok(Split{1, vertical(100)});
    auto before = f.ok(Commit{}).layout;
    const auto rtl = Direction::RightToLeft;
    f.reject(SetReadingOrder{rtl, {2, 2}}, Status::InvalidOrder);
    f.reject(SetReadingOrder{rtl, {3, 1}}, Status::InvalidOrder);
    f.reject(SetReadingOrder{rtl, {2}}, Status::InvalidOrder);
    f.reject(SetReadingOrder{rtl, {2, 3, 4}}, Status::InvalidOrder);
    f.reject(SetReadingOrder{static_cast<Direction>(17), {}}, Status::InvalidOrder);
    auto after = f.ok(SetReadingOrder{rtl, {2, 3}}).layout;
    CHECK(f.view(true) == before);
    CHECK(after->divisions == before->divisions);
    CHECK(after->panels[0] == before->panels[1] && after->panels[1] == before->panels[0]);
    f.ok(Commit{});
    CHECK(f.ok(Undo{}).layout == before);
    CHECK(f.ok(Redo{}).layout == after);
    f.ok(Split{2, horizontal(200)});
    CHECK(ids(*f.view()) == std::vector<PanelId>{4, 5, 3});
    f.ok(Merge{2});
    CHECK(*f.view() == *after);
    const auto no_change = f.ok(Commit{});
    CHECK(no_change.state.undo_depth == 2 && no_change.dirty.empty());
    f.ok(SetReadingOrder{});
    CHECK(*f.view() == *before);
}

void gutter_fill() {
    Fixture f(200, 400);
    f.layers.selected_canvas().dab({100, 200, 42000, true}, 1);
    f.ok(Split{1, horizontal(100)});
    f.ok(Split{3, horizontal(200)});
    f.ok(Split{5, horizontal(300)});
    auto clear = f.ok(Commit{}).layout;
    auto white = color::Rgba16{65535, 65535, 65535, 65535};
    auto shade = color::Rgba16{5000, 5000, 5000, 65535};
    const std::array ramp{white, color::mix_swatches(white, shade, 1, 2), shade};
    for (std::size_t i = 0; i < ramp.size(); ++i) {
        const auto& d = clear->divisions[i];
        CHECK(d.fill == color::Rgba16{});
        auto reply = f.ok(SetGutterFill{d.id, ramp[i]});
        CHECK(reply.layout->panels == clear->panels);
        CHECK(reply.layout->divisions[i].gutter == d.gutter);
        CHECK(reply.dirty.left == 0 && reply.dirty.right == 200);
        CHECK(reply.dirty.top == int(i + 1) * 100 - 10 && reply.dirty.bottom == reply.dirty.top + 20);
    }
    f.reject(SetGutterFill{1, {4, 2, 1, 3}}, Status::InvalidColor);
    f.reject(SetGutterFill{2, white}, Status::UnknownDivision);
    const auto tinted = f.ok(Commit{}).layout;
    for (std::size_t i = 0; i < ramp.size(); ++i)
        CHECK(tinted->divisions[i].fill == ramp[i]);
    check_tiling(*tinted);
    const auto crop = f.ok(Inspect{false, Bounds{15, 188, 185, 201}}).layout;
    CHECK(crop->divisions[0].gutter.empty() && crop->divisions[2].gutter.empty());
    CHECK(close(area(crop->divisions[1].gutter), 170 * 11));
    CHECK(f.ok(Undo{}).layout == clear);
    CHECK(f.ok(Redo{}).layout == tinted);
    CHECK(f.layers.layer_count() == 2 && f.layers.selected_canvas().alpha(100, 200) == 42000);
}

void content_clearance() {
    Fixture f(200, 200, {254, {1, 1, 1, 1}});
    f.ok(Split{1, {{0, 0}, {200, 200}, 0}});
    // At the diagonal a rectangle can touch the edge without crossing it.
    f.reject(CheckArea{2, {60, 20, 100, 60}}, Status::OutsidePanel);
    f.ok(CheckArea{2, {60, 20, 100, 60}, 0});
    f.reject(CheckArea{2, {66, 20, 100, 60}}, Status::OutsidePanel);
    f.ok(CheckArea{2, {68, 20, 100, 60}});
    f.reject(CheckArea{2, {70, 20, 100, 71}, 0}, Status::OutsidePanel);
    f.reject(CheckArea{2, {60, 13, 100, 20}}, Status::OutsideSafeArea);
    f.ok(CheckArea{2, {60, 15, 100, 20}});
    f.reject(CheckArea{1, {60, 15, 100, 20}}, Status::UnknownPanel);
    f.ok(CheckArea{1, {60, 15, 100, 20}, 0.5, {}, true});
    CHECK(!f.editor.state().undo_depth);
    f.ok(Adjust{1, {{0, 0}, {200, 200}, 2}});
    f.reject(CheckArea{2, {68, 20, 100, 60}}, Status::OutsidePanel);
    f.ok(CheckArea{2, {85, 20, 125, 60}});
}

void display_slices() {
    Fixture f(600, 2400);
    const auto before = f.view();
    const auto token = f.token();
    const Rect lettering{30, 390, 250, 430};
    f.ok(CheckArea{1, lettering, 0, Display{300, 400}});
    f.reject(CheckArea{1, lettering, 0, Display{600, 400}}, Status::OutsideSlice);
    f.ok(CheckArea{1, {30, 360, 250, 400}, 0, Display{600, 400}});
    f.ok(CheckArea{1, {30, 400, 250, 440}, 0, Display{600, 400}});
    f.reject(CheckArea{1, {30, 400, 250, 440}, 0, Display{600, 400, 8}}, Status::OutsideSlice);
    f.ok(CheckArea{1, {30, 408, 250, 448}, 0, Display{600, 400, 8}});
    f.reject(CheckArea{1, {15, 20, 250, 80}, 0, Display{300, 400, 8}}, Status::OutsideSlice);
    f.ok(CheckArea{1, {16, 20, 250, 80}, 0, Display{300, 400, 8}});
    f.reject(CheckArea{1, {16, 100, 250, 1200}, 0, Display{300, 400}}, Status::OutsideSlice);
    for (auto screen : {Display{0, 20}, Display{30, -2}, Display{40, 20, 10}, Display{7, 12, -1}})
        f.reject(CheckArea{1, lettering, 0, screen}, Status::InvalidArea);
    CHECK(before == f.view() && f.token() == token);
}

void small_pages() {
    // At 254 dpi, 0.1 mm == 1 px. At a centred split both children need
    // one pixel of width in addition to the requested gap.
    for (int width = 1; width <= 8; ++width) {
        for (int height = 1; height <= 8; ++height) {
            for (int gap = 0; gap <= 9; ++gap) {
                for (bool rows : {false, true}) {
                    Fixture f(width, height);
                    const auto initial = f.view();
                    const double mm = gap / 10.0;
                    const int side = rows ? height : width;
                    const auto cut = rows ? horizontal(height / 2.0, mm) : vertical(width / 2.0, mm);
                    if (side < gap + 2) {
                        f.reject(Split{1, cut}, Status::TooSmall);
                        CHECK(f.view() == initial);
                    } else {
                        auto layout = f.ok(Split{1, cut}).layout;
                        check_tiling(*layout);
                        check_gap(*layout, layout->divisions[0]);
                        CHECK(close(area(layout->panels[0].polygon), (side - gap) * 0.5 * (rows ? width : height)));
                        CHECK(f.ok(Cancel{}).layout == initial);
                    }
                }
            }
        }
    }
    Fixture f(8, 8);
    f.reject(SetPage{{254, {0.4, 0, 0.4, 0}}}, Status::InvalidPage);
    f.reject(SetPage{{254, {0.35, 0, 0.36, 0}}}, Status::InvalidPage);
    f.reject(Split{1, vertical(4)}, Status::TooSmall);
    f.reject(Split{1, vertical(0, 0)}, Status::TooSmall);
    f.reject(Split{1, horizontal(9, 0)}, Status::TooSmall);
    f.reject(Split{1, {{0, 1.2}, {1.2, 0}, 0}}, Status::TooSmall);
    auto triangle = f.ok(Split{1, {{0, 1.5}, {1.5, 0}, 0}}).layout;
    CHECK(triangle->panels[0].polygon.size() == 3);
    check_tiling(*triangle);
    f.reject(SetPage{{254, {}, 0.11}}, Status::TooSmall);
    CHECK(f.view() == triangle);
    f.ok(Cancel{});
    auto strip = f.ok(SetPage{{254, {0.35, 0, 0.35, 0}}}).layout;
    CHECK(close(area(strip->panels[0].polygon), 8));
    f.reject(Split{1, vertical(4, 0)}, Status::TooSmall);
    check_tiling(*f.ok(Split{1, horizontal(4, 0.6)}).layout);
}

void page_limits() {
    constexpr int side = 32768;
    constexpr int high = std::numeric_limits<int>::max();
    constexpr int low = std::numeric_limits<int>::min();
    Fixture f(side, side, {1200, {2, 3, 4, 5}});
    const auto initial = f.view();
    f.ok(Split{1, {{-1048576, -1048576}, {1048576, 1048576}, 0.025}});
    f.ok(Split{2, vertical(21000, 3.25)});
    f.ok(Split{3, horizontal(16000, 0.01)});
    const auto layout = f.ok(Commit{}).layout;
    check_tiling(*layout);
    for (const auto& d : layout->divisions) check_gap(*layout, d);
    CHECK(*f.ok(Inspect{false, Bounds{low, low, high, high}}).layout == *layout);
    const Bounds crop{side - 312, side - 256, high, high};
    check_tiling(*f.ok(Inspect{false, crop}).layout, crop);
    CHECK(f.ok(Undo{}).layout == initial);
    CHECK(f.layers.selected_canvas().tile_count() == 0);

    Fixture tall(1, side), wide(side, 1);
    check_tiling(*tall.ok(Split{1, horizontal(side / 2, 2.25)}).layout);
    check_tiling(*wide.ok(Split{1, vertical(side / 2, 2.25)}).layout);
    tall.ok(CheckArea{3, {0, side - 1, 1, side}, 0, Display{high, high}});
    tall.reject(CheckArea{3, {0, side - 1.5, 1, side}, 0, Display{high, high}}, Status::OutsideSlice);
    CHECK(!tall.layers.selected_canvas().tile_count() && !wide.layers.selected_canvas().tile_count());
}

void invalid_geometry() {
    constexpr double infinity = std::numeric_limits<double>::infinity();
    constexpr double nan = std::numeric_limits<double>::quiet_NaN();
    const double huge = std::numeric_limits<double>::max();
    Fixture f;
    CHECK(rejects([&] { Editor e(f.layers, f.token().target, Page{}); }));
    CHECK(rejects([&] { Editor e(f.layers, {0, 0, 1}, Page{254}); }));
    CHECK(rejects([&] { Editor e(f.layers, {7, 0, 0}, Page{254}); }));
    CHECK(rejects([&] { Editor e(f.layers, {7, 0, 99}, Page{254}); }));
    for (double bad : {-1.0, infinity, -infinity, nan, huge}) {
        f.reject(SetPage{{300, {bad, 0, 0, 0}}}, Status::InvalidPage);
        f.reject(SetPage{{300, {}, bad}}, Status::InvalidPage);
        f.reject(Split{1, vertical(100, bad)}, Status::InvalidGutter);
        f.reject(CheckArea{1, {0, 0, 10, 10}, bad}, Status::InvalidArea);
    }
    for (auto cut : {vertical(infinity), horizontal(nan), vertical(huge), vertical(-1048577),
                     Cut{{12, 1}, {12, 1}, 0}, Cut{{0, 0}, {0, 1e-10}, 0}})
        f.reject(Split{1, cut}, Status::InvalidCut);
    f.reject(Split{1, horizontal(50, 1e-10)}, Status::InvalidGutter);
    f.reject(SetPage{{0}}, Status::InvalidPage);
    for (auto bad : {Rect{nan, 1, 3, 7}, Rect{0, 0, 2, infinity}, Rect{2, 1, 2, 2}, Rect{4, 7, 5, 6}})
        f.reject(CheckArea{1, bad}, Status::InvalidArea);
    f.reject(Split{9, vertical(10)}, Status::UnknownPanel);
    f.reject(Adjust{1, vertical(10)}, Status::UnknownDivision);
    f.reject(Merge{1}, Status::UnknownDivision);
    CHECK(!f.editor.state().owner);
    f.ok(Split{1, vertical(100)});
    CHECK(f.view()->divisions[0].low == 2);
    f.reject(Split{1, horizontal(100)}, Status::UnknownPanel);
    f.reject(Adjust{1, {{0, 0}, {0, 0}, 1}}, Status::InvalidCut);
}

void reclip_and_merge() {
    Fixture f;
    const auto original = f.view();
    f.ok(Split{1, horizontal(160)});
    f.ok(Split{2, horizontal(80, 1)});
    f.ok(Split{3, vertical(80, 1)});
    f.ok(SetGutterFill{2, {23, 34, 45, 120}});
    auto base = f.ok(Commit{}).layout;
    CHECK(f.editor.state().undo_depth == 1);
    CHECK(ids(*base) == std::vector<PanelId>{4, 5, 7, 6});
    f.reject(Merge{1}, Status::HasDescendants);
    f.reject(Adjust{1, horizontal(90)}, Status::TooSmall);
    f.reject(SetPage{{254, {8, 0, 0, 0}}}, Status::TooSmall);
    CHECK(f.view() == base);
    auto angled = f.ok(Adjust{1, {{0, 120}, {200, 190}, 0.7}}).layout;
    CHECK(ids(*angled) == ids(*base));
    CHECK(angled->divisions[1] == base->divisions[1]);
    CHECK(angled->divisions[2].gutter != base->divisions[2].gutter);
    CHECK(angled->panels[0] == base->panels[0]);
    CHECK(angled->panels[1] != base->panels[1]);
    check_tiling(*angled);
    f.reject(Adjust{1, horizontal(50)}, Status::TooSmall);
    CHECK(f.view() == angled && f.view(true) == base);
    f.ok(Commit{});
    auto joined = f.ok(Merge{2}).layout;
    CHECK(ids(*joined) == std::vector<PanelId>{2, 7, 6});
    check_tiling(*joined);
    f.ok(Commit{});
    CHECK(f.ok(Undo{}).layout == angled);
    CHECK(f.ok(Undo{}).layout == base);
    CHECK(f.ok(Undo{}).layout == original);
    CHECK(f.ok(Redo{}).layout == base);
    CHECK(f.ok(Redo{}).layout == angled);
    CHECK(f.ok(Redo{}).layout == joined);

    Fixture pivot(200, 200);
    pivot.ok(Split{1, {{0, 1}, {200, 199}, 0.5}});
    CHECK(pivot.view()->divisions[0].low == 2);
    // The same physical side keeps its ID when a slight rotation changes
    // which axis controls the reading direction.
    pivot.ok(Adjust{1, {{1, 0}, {199, 200}, 0.5}});
    CHECK(pivot.view()->divisions[0].high == 2);
    CHECK(ids(*pivot.view()) == std::vector<PanelId>{2, 3});
    check_tiling(*pivot.view());
}

void proposal_guard() {
    Fixture f;
    const auto first = f.token();
    const auto first_layout = f.view();
    const auto id = f.layers.selected_id();
    f.layers.selected_canvas().dab({14, 27, 12345, true}, 1);
    f.reject(Commit{}, Status::NoPreview);
    f.reject(Cancel{}, Status::NoPreview);
    f.reject(Undo{}, Status::NoHistory);
    f.reject(Redo{}, Status::NoHistory);
    f.reject(Split{1, vertical(90)}, Status::Invalid, static_cast<Origin>(9));
    const auto proposal = f.ok(Split{1, vertical(90)}, Origin::Assistant);
    CHECK(proposal.state.owner == Origin::Assistant);
    CHECK(proposal.state.token.target == first.target && proposal.state.token.sequence == 1);
    CHECK(f.view(true) == first_layout && f.view() == proposal.layout);
    f.reject(Adjust{1, vertical(100)}, Status::Busy);
    f.reject(Undo{}, Status::Busy, Origin::Assistant);
    f.reject(Redo{}, Status::Busy, Origin::Assistant);
    f.reject(Commit{}, Status::Busy, Origin::Automation);
    f.reject(Cancel{}, Status::Busy, Origin::Automation);
    CHECK(f.editor.synchronize({7, 4, id}) == Status::Busy);
    auto blocked = [&](Token token, Live live, Status status) {
        auto reply = f.editor.execute(token, Origin::Human, Commit{}, live);
        CHECK(reply.status == status && reply.state == proposal.state);
        CHECK(!reply.layout && reply.dirty.empty());
        CHECK(f.editor.state() == proposal.state);
    };
    blocked(first, {first.target}, Status::Stale);
    blocked({{7, 3, 0}, 1}, {first.target}, Status::Invalid);
    blocked(f.token(), {{0, 3, id}}, Status::Invalid);
    blocked(f.token(), {{7, 3, 0}}, Status::Invalid);
    blocked(f.token(), {{8, 3, id}}, Status::Stale);
    blocked(f.token(), {{7, 4, id}}, Status::Stale);
    blocked(f.token(), {{7, 3, id + 1}}, Status::Stale);
    blocked(f.token(), {first.target, true}, Status::Busy);
    blocked(f.token(), {first.target, false, true}, Status::Locked);
    f.layers.set_visible(id, false);
    blocked(f.token(), {first.target}, Status::Locked);
    f.layers.set_visible(id, true);
    f.layers.set_opacity(id, 0);
    blocked(f.token(), {first.target}, Status::Locked);
    f.layers.set_opacity(id, 65535);
    const auto other = f.layers.create_layer();
    blocked(f.token(), {first.target}, Status::Stale);
    f.layers.select_layer(id);
    f.layers.move_layer(id, 2);
    auto accepted = f.ok(Commit{});
    CHECK(accepted.layout == proposal.layout);
    CHECK(accepted.state.undo_depth == 1 && accepted.state.token.target == Target{7, 4, id});
    CHECK(!accepted.state.owner);
    CHECK(f.layers.selected_id() == id && f.layers.layer_at(2).id == id);
    CHECK(f.layers.selected_canvas().alpha(14, 27) == 12345);
    CHECK(f.layers.layer_count() == 3 && !f.layers.canvas(other).tile_count());
    auto replay = f.editor.execute(proposal.state.token, Origin::Human, Commit{}, {first.target});
    CHECK(replay.status == Status::Stale);
    f.ok(Adjust{1, vertical(110)}, Origin::Assistant);
    f.layers.delete_layer(id);
    f.reject(Commit{}, Status::Stale, Origin::Assistant);
    auto discard = f.editor.execute(f.token(), Origin::Human, Cancel{}, {{7, 5, other}, true, true});
    CHECK(discard.status == Status::Ok && discard.layout == proposal.layout);
    CHECK(discard.state.undo_depth == 1 && !discard.state.owner);
    f.reject(Undo{}, Status::Stale);
    CHECK(f.editor.synchronize({7, 5, other}) == Status::Stale);
}

void history_and_revision() {
    Fixture f;
    const auto original = f.view();
    f.ok(Split{1, horizontal(120)});
    auto first = f.ok(Commit{});
    f.ok(Split{3, vertical(80)});
    auto second = f.ok(Commit{});
    CHECK(second.state.undo_depth == 2 && second.state.token.target.revision == 5);
    CHECK(f.ok(Undo{}).layout == first.layout);
    CHECK(f.editor.state().redo_depth == 1 && f.token().target.revision == 6);
    f.reject(Adjust{1, horizontal(1)}, Status::TooSmall);
    auto discarded = f.ok(Split{2, vertical(100)});
    CHECK(discarded.layout->divisions.back().high == 7);
    f.reject(Commit{}, Status::Busy, Origin::Assistant);
    f.reject(Cancel{}, Status::Busy, Origin::Assistant);
    CHECK(f.ok(Cancel{}).layout == first.layout && f.editor.state().redo_depth == 1);
    CHECK(f.ok(Redo{}).layout == second.layout && f.token().target.revision == 7);
    f.ok(Undo{});
    auto branch = f.ok(Split{2, vertical(70)});
    CHECK(branch.layout->divisions.back().low == 8);
    f.ok(Commit{});
    f.reject(Redo{}, Status::NoHistory);
    CHECK(f.ok(Undo{}).layout == first.layout);
    CHECK(f.ok(Undo{}).layout == original);
    const auto old = f.token();
    CHECK(f.editor.synchronize({7, 1, 1}) == Status::Stale);
    CHECK(f.editor.synchronize({8, 50, 1}) == Status::Stale);
    CHECK(f.editor.synchronize({7, 50, 1}) == Status::Ok);
    CHECK(f.editor.state().redo_depth == 0 && f.token().target.revision == 50);
    CHECK(f.editor.execute(old, Origin::Automation, Split{1, vertical(50)}, {old.target}).status == Status::Stale);
    f.ok(Split{1, vertical(50)});
    CHECK(f.ok(Commit{}).state.token.target.revision == 51);

    constexpr auto last = std::numeric_limits<std::uint64_t>::max();
    Fixture ceiling(8, 8, {254}, last - 1);
    ceiling.ok(Split{1, vertical(4, 0)});
    CHECK(ceiling.ok(Commit{}).state.token.target.revision == last);
    ceiling.reject(Undo{}, Status::Limit);
    ceiling.reject(Adjust{1, vertical(3, 0)}, Status::Limit);
    CHECK(ceiling.view()->panels.size() == 2);
}

void interleaved_history() {
    Fixture f;
    f.ok(Split{1, horizontal(140)});
    const auto first = f.ok(Commit{}).layout; // r4
    CHECK(f.editor.synchronize({7, 5, 1}) == Status::Ok); // Other tool's edit.
    f.ok(Split{2, vertical(90)});
    const auto second = f.ok(Commit{}).layout; // r6
    CHECK(f.ok(Undo{}).layout == first);
    constexpr auto cursor = ExternalChange::HistoryTraversal;
    CHECK(f.editor.synchronize({7, 8, 1}, cursor) == Status::Ok); // External Undo.
    CHECK(f.ok(Undo{}).layout->panels.size() == 1);
    CHECK(f.editor.state().redo_depth == 2);
    CHECK(f.ok(Redo{}).layout == first);
    CHECK(f.editor.synchronize({7, 11, 1}, cursor) == Status::Ok); // External Redo.
    CHECK(f.ok(Redo{}).layout == second);
    CHECK(f.token().target.revision == 12);
    f.ok(Undo{});
    CHECK(f.editor.synchronize({7, 14, 1}, static_cast<ExternalChange>(9)) == Status::Invalid);
    CHECK(f.editor.state().redo_depth == 1 && f.token().target.revision == 13);
    CHECK(f.editor.synchronize({7, 14, 1}, ExternalChange::NewEdit) == Status::Ok);
    f.reject(Redo{}, Status::NoHistory);
}

void resource_limits() {
    Fixture f;
    f.ok(Split{1, horizontal(120)});
    f.ok(Commit{});
    for (std::size_t i = 1; i <= Editor::max_history + 2; ++i) {
        f.ok(SetGutterFill{1, {0, 0, 0, static_cast<std::uint16_t>(i)}});
        f.ok(Commit{});
    }
    CHECK(f.editor.state().undo_depth == Editor::max_history);
    for (std::size_t i = 0; i < Editor::max_history; ++i) f.ok(Undo{});
    f.reject(Undo{}, Status::NoHistory);
    CHECK(f.view()->divisions[0].fill.a == 2);
    CHECK(f.editor.state().redo_depth == Editor::max_history);
    for (std::size_t i = 0; i < Editor::max_history; ++i) f.ok(Redo{});
    CHECK(f.view()->divisions[0].fill.a == Editor::max_history + 2);

    // Deep, one-pixel strips exercise the iterative tree traversal.
    Fixture deep(4, int(Editor::max_panels) + 1);
    PanelId last = root_id;
    for (std::size_t i = 1; i < Editor::max_panels; ++i) {
        auto split = deep.ok(Split{last, horizontal(double(i), 0)});
        last = split.layout->divisions.back().high;
    }
    deep.reject(Split{last, horizontal(double(Editor::max_panels), 0)}, Status::Limit);
    auto staged = deep.view();
    CHECK(staged->panels.size() == Editor::max_panels && staged->panels.back().id == last);
    check_tiling(*staged);
    deep.ok(Commit{});
    CHECK(deep.ok(Undo{}).layout->panels.size() == 1);
    CHECK(deep.ok(Redo{}).layout == staged);
}

void picking() {
    Fixture f(200, 200, {254, {1, 1, 1, 1}});
    f.ok(Split{1, vertical(100, 2)});
    f.ok(Split{2, {{10, 10}, {90, 90}, 0}});
    const auto token = f.token();
    CHECK(!f.ok(Pick{{9, 10}}).hit);
    CHECK(!f.ok(Pick{{190, 10}}).hit);
    CHECK(!f.ok(Pick{{100, 190}}).hit);
    CHECK(f.ok(Pick{{10, 10}}).hit == Hit{Part::Panel, 5});
    CHECK(f.ok(Pick{{80, 20}}).hit == Hit{Part::Panel, 4});
    CHECK(f.ok(Pick{{20, 80}}).hit == Hit{Part::Panel, 5});
    CHECK(f.ok(Pick{{150, 150}}).hit == Hit{Part::Panel, 3});
    CHECK(f.ok(Pick{{50, 51}, 1}).hit == Hit{Part::Division, 2});
    CHECK(f.ok(Pick{{89, 89}, 2}).hit == Hit{Part::Division, 1});
    CHECK(f.ok(Pick{{90, 10}}).hit == Hit{Part::Division, 1});
    CHECK(f.ok(Pick{{110, 10}}).hit == Hit{Part::Panel, 3});
    CHECK(f.ok(Pick{{90, 10}, 0, true}).hit == Hit{Part::Panel, 1});
    f.reject(Pick{{10, 10}, -0.1}, Status::InvalidArea);
    f.reject(Pick{{10, std::numeric_limits<double>::quiet_NaN()}}, Status::InvalidArea);
    CHECK(f.token() == token);
    f.ok(SetReadingOrder{Direction::LeftToRight, {5, 3, 4}});
    CHECK(f.ok(Pick{{80, 20}}).hit == Hit{Part::Panel, 4});
}

Point centre_of(const Polygon& ring) {
    Point centre{};
    for (auto v : ring) {
        centre.x += v.x;
        centre.y += v.y;
    }
    return {centre.x / double(ring.size()), centre.y / double(ring.size())};
}

void geometry_sweep() {
    // Centre each new cut in an existing convex polygon. Include zero
    // gaps, tiny gaps, outside anchors, and clips tangent to earlier cuts.
    std::uint32_t seed = 123456;
    const auto next = [&]() {
        seed = seed * 1664525u + 1013904223u;
        return seed;
    };
    for (int trial = 0; trial < 240; ++trial) {
        const int w = 64 + int(next() % 925);
        const int h = 64 + int(next() % 925);
        Fixture f(w, h, {300, {0.2, 0.4, 0.3, 0.1}});
        for (int pass = 0; pass < 12; ++pass) {
            const auto original = f.view();
            const auto& p = original->panels[next() % original->panels.size()];
            const Point centre = centre_of(p.polygon);
            CHECK(f.ok(Pick{centre}).hit == Hit{Part::Panel, p.id});
            const double dx = int(next() % 11) - 5;
            const double dy = dx == 0 ? 1 : int(next() % 11) - 5;
            const double offset = (trial % 5 == 0) ? 100000 : 2;
            const auto gap = std::array{0.0, 0.0001, 0.125, 1.0, 3.0}[next() % 5];
            const Cut cut{{centre.x - dx * offset, centre.y - dy * offset},
                          {centre.x + dx * offset, centre.y + dy * offset}, gap};
            auto result = f.send(Split{p.id, cut});
            if (result.status == Status::TooSmall) {
                CHECK(pass > 0 && f.view() == original);
                continue;
            }
            CHECK(result.status == Status::Ok && result.layout);
            check_tiling(*result.layout);
            check_gap(*result.layout, result.layout->divisions.back());
            if (gap > 0) {
                const auto& strip = result.layout->divisions.back().gutter;
                CHECK(f.ok(Pick{centre_of(strip)}).hit == Hit{Part::Division, p.id});
            }
            const int x = int(next() % std::uint32_t(w)), y = int(next() % std::uint32_t(h));
            const Bounds crop{x, y, x + int(next() % 300), y + int(next() % 300)};
            check_tiling(*f.ok(Inspect{false, crop}).layout, crop);
        }
        auto preview = f.view();
        CHECK(f.ok(Commit{}).layout == preview);
        CHECK(f.ok(Undo{}).layout->panels.size() == 1);
        CHECK(f.ok(Redo{}).layout == preview);
    }
}

void catalog_examples() {
    const auto guide = operation_guide();
    CHECK(!guide.empty() && guide.front() == '{');
    const auto ops = operations();
    CHECK(ops.size() == std::variant_size_v<Command>);
    for (std::size_t i = 0; i < ops.size(); ++i) {
        CHECK(ops[i].version == 1);
        CHECK(ops[i].example().index() == i);
        CHECK(guide.find(ops[i].id) != guide.npos);
        CHECK(ops[i].example_step > 0 && ops[i].example_step <= ops.size());
        for (std::size_t j = 0; j < i; ++j) {
            CHECK(ops[i].id != ops[j].id);
            CHECK(ops[i].example_step != ops[j].example_step);
        }
    }
    for (int i = 0; i <= int(Status::OutsideSlice); ++i) {
        const auto code = status_id(static_cast<Status>(i));
        CHECK(!code.empty() && guide.find(code) != guide.npos);
        CHECK((code == "invalid") == (i == int(Status::Invalid)));
    }

    Snapshot reference;
    for (auto origin : {Origin::Human, Origin::Assistant, Origin::Automation}) {
        Fixture f;
        const auto initial = f.token();
        const auto wrong = [&](std::string_view id, std::uint32_t version, Command command) {
            const auto reply = f.editor.execute_named(initial, origin, id, version, command, {initial.target});
            CHECK(reply.status == Status::Unsupported && f.token() == initial);
        };
        wrong("panels.unknown", 1, Split{1, {}});
        wrong("panels.commit", 1, Cancel{});
        wrong("panels.commit", 2, Commit{});
        for (std::size_t step = 1; step <= ops.size(); ++step) {
            const auto& op = *std::find_if(ops.begin(), ops.end(), [=](const auto& o) {
                return o.example_step == step;
            });
            const auto reply = f.editor.execute_named(f.token(), origin, op.id, op.version,
                                                      op.example(), {f.token().target});
            CHECK(reply.status == Status::Ok && reply.layout);
            if (step == 9 || step == 11) CHECK(ids(*reply.layout) == std::vector<PanelId>{1});
            if (step == 13) CHECK(reply.hit == Hit{Part::Division, 1});
        }
        const auto state = f.editor.state();
        CHECK(state.token == Token{{7, 6, 1}, 10});
        CHECK(!state.owner && state.undo_depth == 1 && state.redo_depth == 0);
        CHECK(ids(*f.view()) == std::vector<PanelId>{2, 3});
        if (reference) CHECK(*f.view() == *reference);
        reference = f.view();
    }
}

} // namespace

int main() {
    try {
        catalog_examples();
        physical_gutters();
        clipped_polygons();
        reading_order();
        order_only();
        gutter_fill();
        content_clearance();
        display_slices();
        small_pages();
        page_limits();
        invalid_geometry();
        reclip_and_merge();
        proposal_guard();
        history_and_revision();
        interleaved_history();
        resource_limits();
        picking();
        geometry_sweep();
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
