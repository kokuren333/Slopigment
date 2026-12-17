// SPDX-License-Identifier: Apache-2.0
#include "modules/transform/module.hpp"
#include "test_support.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <vector>

namespace {
using namespace slopigment;
using namespace slopigment::studio;
using namespace slopigment::studio::transform;

constexpr Target target{42, 3, 1};
constexpr std::array dpis{96.0, 120.0, 137.5, 144.0, 168.0};
constexpr double infinity = std::numeric_limits<double>::infinity();
constexpr double nan_value = std::numeric_limits<double>::quiet_NaN();

void close_to(Point actual, Point expected) {
    CHECK(std::abs(actual.x - expected.x) <= 1e-8);
    CHECK(std::abs(actual.y - expected.y) <= 1e-8);
}

Point grip(const Mapping& mapping, Handle handle) {
    for (const auto& item : mapping.handles())
        if (item.handle == handle) return item.device;
    throw std::runtime_error("missing handle");
}

void inverse_and_cells() {
    const Affine skew{-2, 1, 0.5, 3, 32, -5};
    close_to(skew.map({2.75, 3.5}), {30, 6.875});
    close_to(skew.inverse().value().map({30, 6.875}), {2.75, 3.5});
    for (double k : {1e-180, 1e180}) {
        const Affine m{-k, 0, 0, k};
        close_to(m.inverse().value().map(m.map({3, 4})), {3, 4});
    }
    const auto diamond = Mapping::make({{0, 0, 10, 10}, {1, -1, 1, 1}}).value();
    CHECK(!diamond.pixel_at({9, 1})); // Inside the bounding box only.
    CHECK(diamond.pixel_at({-1, 10}) == Pixel{4, 5});
    CHECK(!diamond.pixel_at({nan_value, 0}));
    CHECK(!diamond.hit_test({0, infinity}));

    // Independent forward construction: reflect, skew, rotate a quarter turn,
    // translate, then apply display scale and pan. Include a ring of misses.
    for (double dpi : dpis) for (double zoom : {0.625, 1.0, 2.375})
    for (double x_sign : {-1.0, 1.0}) for (double y_sign : {-1.0, 1.0}) {
        const View view{zoom, dpi, {-12.375, 10.25}};
        const double scale = zoom * dpi / 96;
        const Affine m{-0.5 * x_sign, -1.5 * y_sign, 1.25 * x_sign, 0.25 * y_sign, 12.375, -33.25};
        const auto mapping = Mapping::make({{3, 5, 20, 16}, m}, view).value();
        for (int y = 4; y <= 16; ++y) for (int x = 2; x <= 20; ++x) {
            const Point p{x + 0.125, y + 0.875};
            const double u = p.x * x_sign, v = p.y * y_sign;
            const Point device{-12.375 + scale * (12.375 - u / 2 - 1.5 * v),
                               10.25 + scale * (1.25 * u + v / 4 - 33.25)};
            close_to(mapping.to_device(p), device);
            if (x >= 3 && x < 20 && y >= 5 && y < 16) {
                close_to(mapping.source_at(device).value(), p);
                CHECK(mapping.pixel_at(device) == Pixel{x, y});
            } else {
                CHECK(!mapping.source_at(device));
            }
        }
    }
}

void edges_and_dpi() {
    for (double dpi : dpis) for (double zoom : {0.75, 1.375, 3.0})
    for (double sign : {-1.0, 1.0}) {
        const View view{zoom, dpi, {31.125, -14.75}};
        const Placement start{{2, 3, 82, 63}, {sign, 0, 0, sign, 5.75, -7.25}};
        const auto mapping = Mapping::make(start, view).value();
        for (int i = 2; i <= 82; ++i) {
            const Point e = mapping.to_device({double(i), 9.25});
            const auto prev = mapping.pixel_at({std::nextafter(e.x, -sign * infinity), e.y});
            const auto next = mapping.pixel_at({std::nextafter(e.x, sign * infinity), e.y});
            CHECK(i == 2 ? !prev : prev == Pixel{i - 1, 9});
            CHECK(i == 82 ? !next : next == Pixel{i, 9});
            CHECK(mapping.pixel_at(e) == next);
        }
        CHECK(mapping.pixel_at(mapping.to_device({2, 3})) == Pixel{2, 3});
        CHECK(!mapping.pixel_at(mapping.to_device({7.5, 63})));
        CHECK(!mapping.pixel_at(mapping.to_device({82, 3})));
        for (const auto& item : mapping.handles()) CHECK(mapping.hit_test(item.device) == item.handle);
        const Point left = grip(mapping, Handle::Left);
        const double r = dpi / 96 * 6;
        CHECK(mapping.radius_px() == r);
        CHECK(mapping.hit_test({left.x - sign * (r - 0.01), left.y}) == Handle::Left);
        CHECK(!mapping.hit_test({left.x - sign * (r + 0.01), left.y}));
        Session tangent(target, start);
        CHECK(tangent.begin_drag(5, left, view) == Handle::Left);
        CHECK(tangent.end_drag(5, {left.x, left.y + 12}));
        CHECK(tangent.preview()->transform == start.transform);
        CHECK(!tangent.commit(target, false, false).edit);
        const Point centre = grip(mapping, Handle::Move);
        Session s(target, start);
        CHECK(s.begin_drag(0, centre, view) == Handle::Move);
        const double unit = zoom * (dpi / 96);
        CHECK(s.end_drag(0, {centre.x + 2.25 * unit, centre.y - 0.75 * unit}));
        const auto after = s.commit(target, false, false).edit.value().after.transform;
        close_to({after.tx, after.ty}, {8, -8});
    }
}

void oblique_edges() {
    // On an oblique edge, perturb both device coordinates by one representable
    // step along the signs of its normal. The middle sample belongs to the
    // cell on the positive source side, including after reflection.
    const auto step = [](double v, double direction) {
        return direction == 0 ? v : std::nextafter(v, std::copysign(infinity, direction));
    };
    for (double dpi : dpis) for (double zoom : {0.625, 1.0, 2.375})
    for (int k = 0; k < 5; ++k) for (double sign : {-1.0, 1.0}) {
        const double c = std::cos(k * 0.73), s = std::sin(k * 0.73);
        const Affine a{c * sign, c / 4 - 1.5 * s, s * sign, s / 4 + 1.5 * c, 13.25, -33.25};
        const auto m = Mapping::make({{3, 5, 20, 16}, a}, {zoom, dpi, {-12.375, 10.25}}).value();
        for (int x = 3; x <= 20; ++x) for (int y = 5; y <= 16; ++y)
        for (double f : {0.0, 0.125, 0.5, 0.775}) for (bool vertical : {false, true}) {
            const Point q = m.to_device({vertical ? x : x + f, vertical ? y + f : y});
            const Point n = vertical ? Point{sign * a.yy, -sign * a.xy} : Point{-s, c};
            for (int side : {-1, 0, 1}) {
                if (f == 0 && side != 0) continue;
                const int u = x - (vertical && side < 0), v = y - (!vertical && side < 0);
                const auto hit = m.pixel_at({step(q.x, side * n.x), step(q.y, side * n.y)});
                if (u >= 3 && u < 20 && v >= 5 && v < 16) CHECK(hit == Pixel{u, v});
                else CHECK(!hit);
            }
        }
    }
}

void source_neighbours() {
    const auto m = Mapping::make({{0, 0, 8, 8}, {-0.6, -0.5, -0.8, 1}}, {1, 120}).value();
    // The composed rows are (-6,-5)/8 and (-4,5)/4. These inputs are exact
    // multiples of 2^-53. Round once after computing each integer numerator.
    const auto project = [](double x, double y) {
        const auto u = static_cast<std::int64_t>(x * 0x1p53);
        const auto v = static_cast<std::int64_t>(y * 0x1p53);
        return Point{double(-6 * u - 5 * v) * 0x1p-56, double(-4 * u + 5 * v) * 0x1p-55};
    };
    int collapsed = 0;
    for (double fixed = 0.5; fixed < 8; ++fixed) for (bool vertical : {false, true}) {
        const auto screen = [&](double p) { return vertical ? project(p, fixed) : project(fixed, p); };
        CHECK(m.pixel_at(screen(0)));
        CHECK(!m.pixel_at(screen(8)));
        for (double edge = 1; edge <= 7; ++edge) {
            for (double p : {std::nextafter(edge, 0.0), edge, std::nextafter(edge, 8.0)}) {
                const bool same = screen(p) == screen(edge);
                if (p != edge && same) ++collapsed;
                const int cell = static_cast<int>(edge) - (p < edge && !same);
                const int other = static_cast<int>(fixed);
                CHECK(m.pixel_at(screen(p)) == (vertical ? Pixel{cell, other} : Pixel{other, cell}));
            }
        }
    }
    CHECK(collapsed == 36);
}

void resize_and_rotate() {
    const View view{1.375, 137.5, {-20.25, 2.5}};
    const Placement start{{8, 12, 72, 52}, {-1.25, 0.75, 0.5, 1.125, 123.5, 34.5}};
    const auto mapping = Mapping::make(start, view).value();
    constexpr std::array<Point, 8> points{{
        {8, 12}, {72, 12}, {72, 52}, {8, 52}, {40, 12}, {72, 32}, {40, 52}, {8, 32}
    }};
    for (std::size_t i = 0; i < points.size(); ++i) {
        const Point p = points[i], pivot{80 - p.x, 64 - p.y};
        const Point destination{pivot.x - 0.75 * (p.x - pivot.x), pivot.y + 1.5 * (p.y - pivot.y)};
        const Point from = mapping.to_device(p), to = mapping.to_device(destination);
        const Point press{from.x + 1, from.y - 0.5}, end{to.x + 1, to.y - 0.5};
        Session s(target, start);
        CHECK(s.begin_drag(7, press, view) == static_cast<Handle>(i));
        CHECK(s.update_drag(7, press));
        CHECK(s.preview()->transform == start.transform);
        CHECK(s.update_drag(7, {press.x - 3, press.y + 4}));
        const Point fixed = mapping.to_device(pivot);
        CHECK(!s.update_drag(7, {fixed.x + 1, fixed.y - 0.5}));
        CHECK(!s.preview());
        CHECK(s.end_drag(7, end));
        const Affine m = s.preview()->transform;
        close_to(m.map(p), start.transform.map(destination));
        close_to(m.map(pivot), start.transform.map(pivot));
        if (p.x == 40) close_to(m.map({8, pivot.y}), start.transform.map({8, pivot.y}));
        if (p.y == 32) close_to(m.map({pivot.x, 52}), start.transform.map({pivot.x, 52}));
        Session direct(target, start);
        CHECK(direct.begin_drag(7, press, view));
        CHECK(direct.end_drag(7, end));
        CHECK(direct.preview()->transform == m);
    }
    const Point rotate = grip(mapping, Handle::Rotate), top = grip(mapping, Handle::Top);
    const Point centre = grip(mapping, Handle::Move);
    CHECK(std::abs(std::hypot(rotate.x - top.x, rotate.y - top.y) - 24 * view.dpi / 96) < 1e-8);
    CHECK((rotate.x - top.x) * (centre.x - top.x) + (rotate.y - top.y) * (centre.y - top.y) < 0);
    Session s(target, start);
    CHECK(s.begin_drag(1, rotate, view) == Handle::Rotate);
    CHECK(!s.update_drag(1, centre));
    CHECK(!s.preview());
    CHECK(s.end_drag(1, {centre.x - (rotate.y - centre.y), centre.y + (rotate.x - centre.x)}));
    const Affine rotated = s.commit(target, false, false).edit.value().after.transform;
    const Point fixed = start.transform.map({40, 32});
    close_to(rotated.map({40, 32}), fixed);
    for (Point p : points) {
        const Point old = start.transform.map(p);
        close_to(rotated.map(p), {fixed.x - (old.y - fixed.y), fixed.y + (old.x - fixed.x)});
    }
}

void invalid_inputs() {
    const Placement start{{0, 0, 64, 32}, {}};
    CHECK(!Mapping::make({{2, 1, 2, 8}}));
    CHECK(!Mapping::make({{0, 7, 5, 2}}));
    CHECK(rejects([&] { Session bad(target, {}); }));
    CHECK(rejects([&] { Session bad({0, 1, 1}, start); }));
    CHECK(rejects([&] { Session bad({1, 1, 0}, start); }));
    for (Affine m : {Affine{0, 0, 0, 0}, Affine{2, -4, 1, -2}, Affine{1, 1, 1, 1 + 1e-14},
                     Affine{1, 0, 0, -1e-14}, Affine{nan_value}, Affine{1, 0, 0, 1, infinity}}) {
        CHECK(!m.inverse());
        CHECK(!Mapping::make({start.source, m}));
        CHECK(rejects([&] { Session bad(target, {start.source, m}); }));
    }
    CHECK(!Mapping::make({start.source, {1, 0, 0, 1, 1e16, 0}}));
    CHECK(!Mapping::make({start.source, {1, 0, 0, 1, 1e30, 0}}));
    Session s(target, start);
    for (View v : {View{0}, View{-1}, View{nan_value}, View{1, 0}, View{1, infinity},
                   View{1, 96, {nan_value, 0}}, View{1, 96, {}, -0.1}, View{1, 96, {}, nan_value}}) {
        CHECK(!Mapping::make(start, v));
        CHECK(!s.begin_drag(0, {32, 16}, v));
    }
    CHECK(!s.begin_drag(1, {nan_value, 0}));
    CHECK(s.begin_drag(1, {32, 16}) == Handle::Move);
    CHECK(!s.update_drag(1, {infinity, 0}));
    CHECK(!s.preview());
    CHECK(!s.end_drag(1, {nan_value, 0}));
    CHECK(!s.open() && !s.dragging() && s.preview()->transform == start.transform);
    CHECK(!s.commit(target, false, false).edit);
}

void mirror_across_zero() {
    Canvas mask(8, 16);
    for (int x = 0; x < 8; ++x)
        if (x != 1) mask.dab({x, 7, 1, true}, 1);
    const Placement start{{0, 0, 8, 16}, {}};
    const View view{1, 120, {}, 0.1};
    constexpr std::array widths{10.0, 0.4, 0.0, -0.4, -10.0, -0.4, 0.0, 0.4, 10.0};
    Session path(target, start);
    CHECK(path.begin_drag(3, {10, 10}, view, &mask) == Handle::Right);
    for (double width : widths) {
        const bool stable = std::abs(width) == 10;
        const Point cursor{width, 10};
        CHECK(path.update_drag(3, cursor) == stable);
        CHECK(path.preview().has_value() == stable);
        CHECK(path.dragging() && !path.commit(target, false, false).edit);
        if (stable) {
            const auto mapping = Mapping::make(*path.preview(), view).value();
            for (int j = 0; j < 8; ++j) {
                const Point centre{std::min(0.0, width) + (j + 0.5) * 1.25, 10.625};
                const int x = width < 0 ? 7 - j : j;
                CHECK(mapping.pixel_at(centre) == Pixel{x, 8});
                const auto masked = mapping.pixel_at(centre, &mask);
                CHECK(x == 1 ? !masked : masked == Pixel{x, 8});
            }
        }
        Session release(target, start);
        CHECK(release.begin_drag(4, {10, 10}, view) == Handle::Right);
        CHECK(release.end_drag(4, cursor) == stable);
        const auto result = release.commit(target, false, false);
        CHECK(result.verdict == (stable ? Verdict::Ready : Verdict::Invalid));
        CHECK(result.edit.has_value() == (width == -10));
        CHECK(release.preview()->transform.xx == (width == -10 ? -1 : 1));
        CHECK(!release.commit(target, false, false).edit);
        Session canceled(target, start);
        CHECK(canceled.begin_drag(5, {10, 10}, view) == Handle::Right);
        CHECK(canceled.update_drag(5, cursor) == stable);
        CHECK(canceled.cancel());
        CHECK(canceled.preview()->transform == start.transform);
        CHECK(!canceled.commit(target, false, false).edit);
    }
    CHECK(path.end_drag(3, {-10, 10}));
    CHECK(path.commit(target, false, false).edit.value().after.transform.xx == -1);
    // A narrow but invertible span can still be sampled without an input-error budget.
    Session thin(target, start);
    CHECK(thin.begin_drag(6, {10, 10}, {1, 120}) == Handle::Right);
    CHECK(thin.update_drag(6, {0.4, 10}));
    CHECK(!thin.update_drag(6, {0, 10}));
    CHECK(thin.end_drag(6, {-0.4, 10}));
}

void edit_guards() {
    const Placement start{{0, 0, 80, 40}, {}};
    Session s(target, start);
    Canvas mask(80, 40);
    CHECK(!s.begin_drag(2, {16, 12}, {}, &mask));
    mask.dab({16, 12, 25000, true}, 1);
    CHECK(s.begin_drag(2, {16, 12}, {}, &mask) == Handle::Move);
    CHECK(!s.begin_drag(3, {0, 0}));
    CHECK(!s.update_drag(3, {4, 5}) && !s.end_drag(3, {4, 5}));
    CHECK(s.dragging() && s.preview()->transform == start.transform);
    CHECK(s.commit(target, false, false).verdict == Verdict::Busy);
    CHECK(s.end_drag(2, {20, 5}));
    CHECK(!s.end_drag(2, {33, 6}));
    const auto blocked = [&](Target live, bool drawing, bool locked, Verdict expected) {
        const auto result = s.commit(live, drawing, locked);
        CHECK(result.verdict == expected && !result.edit && s.open());
        CHECK(s.preview()->transform == Affine{1, 0, 0, 1, 4, -7});
    };
    blocked({43, 3, 1}, false, false, Verdict::Stale);
    blocked({42, 4, 1}, false, false, Verdict::Stale);
    blocked({42, 3, 2}, false, false, Verdict::Stale);
    blocked({}, false, false, Verdict::Invalid);
    blocked(target, true, false, Verdict::Busy);
    blocked(target, false, true, Verdict::Invalid);
    const auto edit = s.commit(target, false, false).edit.value();
    CHECK(edit.target == target && edit.before.transform == start.transform);
    CHECK(edit.after.transform == s.preview()->transform);
    CHECK(!s.open() && !s.cancel() && !s.begin_drag(2, {4, -7}));
    CHECK(!s.commit(target, false, false).edit);
}

std::vector<std::uint64_t> snapshot(const LayerModel& doc) {
    std::vector<std::uint64_t> values{doc.selected_id(), doc.layer_count()};
    for (std::size_t i = 0; i < doc.layer_count(); ++i) {
        const auto info = doc.layer_at(i);
        values.insert(values.end(), {info.id, info.visible, info.opacity});
        if (i == 0) continue;
        const auto& layer = doc.canvas(info.id);
        values.push_back(layer.tile_count());
        for (int y = 0; y < doc.height(); ++y) for (int x = 0; x < doc.width(); ++x)
            values.push_back(layer.alpha(x, y));
    }
    return values;
}

void preserve_original() {
    LayerModel doc(73, 19);
    doc.selected_canvas().dab({5, 8, 4000, true}, 3);
    const Target live{17, 0, doc.create_layer()};
    doc.set_opacity(live.layer, 32500);
    for (int x = 2; x < 66; x += 2) doc.selected_canvas().dab({x, 7, 65535, true}, 1);
    const auto original = snapshot(doc);
    const Placement start{{2, 1, 66, 17}, {}};
    const auto move = [&](Session& session, double distance) {
        const auto m = Mapping::make(session.preview().value()).value();
        const Point p = grip(m, Handle::Move);
        CHECK(session.begin_drag(9, p) == Handle::Move);
        CHECK(session.end_drag(9, {p.x + distance, p.y}));
        CHECK(snapshot(doc) == original);
    };
    Session small(live, start), large(live, start);
    for (int i = 0; i < 10; ++i) move(small, 0.5);
    move(large, 5);
    const auto edit = small.commit(live, false, false).edit.value();
    CHECK(!small.commit(live, false, false).edit);
    CHECK(large.preview()->transform == edit.after.transform);
    CHECK(large.cancel() && large.preview()->transform == start.transform);
    CHECK(snapshot(doc) == original);
    const auto sample = [&](Placement placement, int shift) {
        const auto m = Mapping::make(placement).value();
        const auto& ink = doc.canvas(live.layer);
        for (int y = 1; y < 17; ++y) for (int x = 2; x < 66; ++x) {
            const Pixel p = m.pixel_at({x + shift + 0.5, y + 0.5}).value();
            CHECK(p == Pixel{x, y});
            CHECK(ink.alpha(p.x, p.y) == ink.alpha(x, y));
            if (y == 8) CHECK(ink.alpha(p.x, p.y) == (x % 2 ? 0 : 65535));
        }
    };
    sample(edit.after, 5);
    sample(edit.before, 0);
    sample(edit.after, 5);
    Session again(live, edit.after);
    move(again, 0.5);
    CHECK(again.begin_drag(9, {7.5, 1}) == Handle::TopLeft);
    CHECK(again.update_drag(9, {75, -10}));
    CHECK(again.cancel());
    CHECK(again.preview()->transform == edit.after.transform);
    CHECK(!again.commit(live, false, false).edit);
    CHECK(snapshot(doc) == original);
}

bool same(Bounds a, Bounds b) {
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

Reply send(Selection& s, const Command& cmd, Origin origin = Origin::Human,
           std::optional<Bounds> viewport = {}) {
    const auto t = s.state().token;
    return s.execute(t, origin, cmd, {t.target, false, false, viewport});
}

Reply ok(Selection& s, const Command& cmd, Origin origin = Origin::Human,
         std::optional<Bounds> viewport = {}) {
    auto r = send(s, cmd, origin, viewport);
    CHECK(r.status == Status::Ok && r.state && r.state->token == s.state().token);
    return r;
}

void mask_channels_and_history() {
    constexpr Bounds page{0, 0, 256, 256};
    LayerModel doc(256, 256);
    doc.selected_canvas().dab({128, 128, 32768, true}, 200);
    doc.set_opacity(target.layer, 12000);
    doc.create_layer();
    doc.selected_canvas().dab({63, 64, 1, true}, 2);
    const auto original = snapshot(doc);
    Selection s(doc, target, {page}, 0);
    CHECK(s.state().tile_count == 0);
    const auto empty = ok(s, Preview{page}).pixels;
    std::vector<std::uint16_t> values(65536);
    for (std::size_t i = 0; i < values.size(); ++i) values[i] = static_cast<std::uint16_t>(i);
    ok(s, Begin{});
    CHECK(same(ok(s, WriteMask{page, values}).dirty, page));
    CHECK(s.state().tile_count == 16);
    const auto shown = ok(s, Preview{page}).pixels;
    CHECK(shown.size() == values.size());
    for (std::size_t i = 0; i < values.size(); ++i) {
        CHECK(shown[i].mask == values[i]);
        CHECK(shown[i].alpha == std::lround(values[i] * 32768.0 / 65535));
        CHECK(shown[i].over(32768) == std::lround(shown[i].alpha + 32768.0 * (1 - shown[i].alpha / 65535.0)));
    }
    CHECK(shown[32768].over(32768) == 40960);
    values.clear(); // No retained borrow.
    ok(s, Commit{});
    CHECK(s.state().undo_count == 1 && s.state().token.target.revision == target.revision + 1);
    ok(s, Undo{});
    CHECK(ok(s, Preview{page}).pixels == empty);
    ok(s, Begin{});
    CHECK(same(ok(s, FillMask{{-10, -9, 1, 2}, 65535}).dirty, {0, 0, 1, 2}));
    ok(s, FillMask{{0, 0, 1, 2}, 0});
    CHECK(ok(s, Commit{}).dirty.empty());
    CHECK(s.state().redo_count == 1 && s.state().token.target.revision == target.revision + 2);
    ok(s, Redo{});
    CHECK(ok(s, Preview{page}).pixels == shown);
    ok(s, Begin{});
    const Bounds patch{63, 63, 66, 65};
    CHECK(same(ok(s, FillMask{patch, 0}).dirty, patch));
    CHECK(s.state().tile_count == 20);
    ok(s, FillMask{patch, 17});
    CHECK(s.state().tile_count == 20);
    ok(s, Cancel{});
    CHECK(s.state().tile_count == 16 && ok(s, Preview{page}).pixels == shown);
    CHECK(snapshot(doc) == original);

    LayerModel clear(3, 1);
    Selection independent(clear, target, {{0, 0, 3, 1}});
    const auto before = ok(independent, Preview{{0, 0, 3, 1}}).pixels;
    ok(independent, Begin{});
    ok(independent, FillMask{{1, 0, 2, 1}, 12345});
    ok(independent, Commit{});
    const auto after = ok(independent, Preview{{0, 0, 3, 1}}).pixels;
    CHECK(before[1].alpha == after[1].alpha && after[1].mask == 12345 && after != before);
    ok(independent, Undo{});
    CHECK(ok(independent, Preview{{0, 0, 3, 1}}).pixels == before);
}

void handle_numeric_parity() {
    constexpr View view{1, 120, {0.25, -1.5}, 0.1};
    constexpr Bounds page{0, 0, 92, 60}, box{29, 12, 53, 28};
    LayerModel doc(92, 60);
    doc.selected_canvas().dab({36, 19, 45000, true}, 12);
    doc.selected_canvas().dab({47, 15, 12345, true}, 3);
    const auto original = snapshot(doc);
    const auto mapping = Mapping::make({box}, view).value();
    struct Case { Handle handle; Affine expected; Point destination; };
    const Point centre = grip(mapping, Handle::Move);
    const Point rotation = grip(mapping, Handle::Rotate);
    const Case cases[]{
        {Handle::Move, {1, 0, 0, 1, -35, 34}, mapping.to_device({6, 54})},
        {Handle::Right, {-1, 0, 0, 1, 58, 0}, mapping.to_device({5, 20})},
        {Handle::TopRight, {2, 0, 0, 0.5, -29, 14}, mapping.to_device({77, 20})},
        {Handle::Rotate, {0, -1, 1, 0, 61, -21}, {centre.x + centre.y - rotation.y, centre.y}}
    };
    for (const auto& c : cases) for (bool cancel : {false, true}) {
        Selection pen(doc, target, {box}), numeric(doc, target, {box});
        const auto start = ok(pen, Preview{page}).pixels;
        const auto both = [&](const Command& cmd) {
            const auto a = ok(pen, cmd), b = ok(numeric, cmd, Origin::Assistant);
            CHECK(same(a.dirty, b.dirty) && a.pixels == b.pixels);
            CHECK(pen.state().token.target == numeric.state().token.target);
            CHECK(pen.state().undo_count == numeric.state().undo_count);
            CHECK(pen.state().redo_count == numeric.state().redo_count);
            return a;
        };
        both(Begin{});
        both(FillMask{{30, 12, 31, 28}, 0});
        both(FillMask{{34, 17, 45, 23}, 16000});
        const auto raw = both(Preview{page, 1, true}).pixels;
        CHECK(ok(pen, BeginDrag{9, grip(mapping, c.handle), view}).handle == c.handle);
        const auto dragged = ok(pen, UpdateDrag{9, c.destination});
        const auto placed = numeric.execute_named(numeric.state().token, Origin::Assistant,
            "transform.place", 1, SetTransform{c.expected}, {target});
        CHECK(placed.status == Status::Ok && placed.state->preview->transform == c.expected);
        CHECK(same(dragged.dirty, placed.dirty) && !dragged.dirty.empty());
        CHECK(pen.state().preview->transform == c.expected);
        CHECK(numeric.state().preview->transform == c.expected);
        if (c.handle == Handle::TopRight) {
            const Affine m = pen.state().preview->transform;
            CHECK(m.xx * m.yy - m.xy * m.yx == 1);
            CHECK(m.map({29, 28}) == Point{29, 28} && m.map({53, 28}).y == 28);
        }
        const auto shown = both(Preview{page}).pixels;
        CHECK(shown != start && shown != raw);
        CHECK(both(Preview{page, 1, true}).pixels == raw);
        if (cancel) {
            both(Cancel{}); // Even while the human pointer is down.
            CHECK(both(Preview{page}).pixels == start);
            CHECK(!pen.state().undo_count && pen.state().token.target == target);
        } else {
            CHECK(ok(pen, EndDrag{9, c.destination}).dirty.empty());
            CHECK(same(both(Commit{}).dirty, dragged.dirty));
            CHECK(pen.state().undo_count == 1 && both(Preview{page}).pixels == shown);
            CHECK(same(both(Undo{}).dirty, dragged.dirty));
            CHECK(both(Preview{page}).pixels == start);
            both(Redo{});
            CHECK(both(Preview{page}).pixels == shown);
            CHECK(pen.state().token.target.revision == target.revision + 3);
        }
        CHECK(snapshot(doc) == original);
    }
}

// Repaint only the reported rectangle into an old buffer. Reference the
// original samples using an independent 2x2 solve, without Mapping or clips.
void clipped_redraw() {
    constexpr Bounds page{0, 0, 41, 27}, box{12, 7, 26, 16};
    LayerModel doc(page.right, page.bottom);
    doc.selected_canvas().dab({17, 12, 32768, true}, 9);
    doc.selected_canvas().dab({20, 7, 50000, true}, 3);
    const auto& ink = doc.canvas(target.layer);
    std::array<std::uint16_t, 14 * 9> mask{};
    for (std::size_t i = 0; i < mask.size(); ++i)
        if (i % 7 != 0) mask[i] = static_cast<std::uint16_t>(i * 501);
    for (Bounds window : {page, Bounds{7, 3, 32, 20}}) {
        Selection s(doc, target, {box}, 0);
        ok(s, Begin{});
        ok(s, WriteMask{box, mask});
        ok(s, Commit{});
        auto buffer = ok(s, Preview{window}).pixels;
        const auto repaint = [&](const Command& action, Affine m) {
            const Bounds dirty = ok(s, action, Origin::Human, window).dirty;
            if (!dirty.empty()) {
                CHECK(dirty.left >= window.left && dirty.top >= window.top);
                CHECK(dirty.right <= window.right && dirty.bottom <= window.bottom);
            }
            const auto patch = ok(s, Preview{dirty});
            CHECK(same(patch.region, dirty));
            std::size_t screen = 0, next = 0;
            for (int y = window.top; y < window.bottom; ++y)
            for (int x = window.left; x < window.right; ++x, ++screen) {
                if (x >= dirty.left && x < dirty.right && y >= dirty.top && y < dirty.bottom)
                    buffer.at(screen) = patch.pixels.at(next++);
                const double dx = x + 0.5 - m.tx, dy = y + 0.5 - m.ty;
                const double determinant = m.xx * m.yy - m.xy * m.yx;
                const double u = (m.yy * dx - m.xy * dy) / determinant;
                const double v = (m.xx * dy - m.yx * dx) / determinant;
                PreviewPixel expected;
                if (u >= box.left && u < box.right && v >= box.top && v < box.bottom) {
                    expected.mask = mask[std::size_t((int(v) - box.top) * 14 + int(u) - box.left)];
                    const auto a = ink.alpha(int(u), int(v));
                    expected.alpha = static_cast<std::uint16_t>(std::lround(a * double(expected.mask) / 65535));
                }
                CHECK(buffer.at(screen) == expected);
            }
            CHECK(next == patch.pixels.size());
            return dirty;
        };
        repaint(Begin{}, {});
        for (int step = -60; step <= 60; ++step) {
            const double t = step * 0.5;
            const Affine m{-1, 0, 0, 1, 38 + t, -t};
            repaint(SetTransform{m}, m);
        }
        const Affine far{1, 0, 0, 1, -1e11, 1e11};
        CHECK(repaint(SetTransform{far}, far).empty()); // Neither footprint intersects.
        for (Affine m : {Affine{1, 0.5, -0.5, 1, -10.5, 7.5},
                         Affine{0, -1, 1, 0, 31, -5}, Affine{1.5, 0, 0, -2, -3, 37}})
            repaint(SetTransform{m}, m);
        repaint(Cancel{}, {});
        repaint(Begin{}, {});
        const Affine left{1, 0, 0, 1, -17.5, 0};
        repaint(SetTransform{left}, left);
        repaint(Commit{}, left);
        repaint(Undo{}, {});
        repaint(Redo{}, left);
        repaint(Begin{}, left);
        repaint(SetTransform{far}, far);
        repaint(Cancel{}, left);
    }

    Selection sparse(doc, target, {box, {0, -1, 1, 0, 31, -5}});
    ok(sparse, Begin{});
    CHECK(same(ok(sparse, FillMask{{18, 9, 19, 10}, 1}).dirty, {21, 13, 22, 14}));
    CHECK(same(ok(sparse, Cancel{}).dirty, {21, 13, 22, 14}));
    const auto reduced = ok(sparse, Preview{{-99, -100, 100, 100}, 4});
    CHECK(same(reduced.region, page) && reduced.pixels.size() == 11 * 7);
    const auto full = ok(sparse, Preview{page}).pixels;
    std::size_t at = 0;
    for (int y = 0; y < 27; y += 4) for (int x = 0; x < 41; x += 4)
        CHECK(reduced.pixels.at(at++) == full[std::size_t(y * 41 + x)]);
}

void mirror_mask_and_invalid_release() {
    constexpr Bounds page{0, 0, 24, 16}, box{8, 0, 16, 16};
    constexpr View view{1, 120, {}, 0.1};
    LayerModel doc(24, 16);
    for (int x = 8; x < 16; ++x) doc.selected_canvas().dab({x, 7, 32768, true}, 1);
    const std::array<std::uint16_t, 8> line{1, 0, 60000, 30000, 7, 65535, 32768, 0};
    for (bool recover : {true, false}) {
        Selection s(doc, target, {box});
        const auto initial = ok(s, Preview{page}).pixels;
        ok(s, Begin{});
        ok(s, WriteMask{{8, 8, 16, 9}, line});
        CHECK(ok(s, BeginDrag{7, {20, 10}, view}).handle == Handle::Right);
        CHECK(send(s, SetTransform{{}}).status == Status::Busy);
        CHECK(send(s, EndDrag{6, {0, 10}}).status == Status::Invalid);
        const auto hidden = send(s, UpdateDrag{7, {10.4, 10}});
        CHECK(hidden.status == Status::Unresolved && same(hidden.dirty, box));
        CHECK(!s.state().preview && s.state().dragging);
        const auto blank = ok(s, Preview{page}).pixels;
        CHECK(std::all_of(blank.begin(), blank.end(), [](PreviewPixel p) { return p == PreviewPixel{}; }));
        CHECK(send(s, UpdateDrag{7, {10, 10}}).status == Status::Unresolved);
        CHECK(send(s, Commit{}).status == Status::Busy);
        if (recover) {
            CHECK(same(ok(s, EndDrag{7, {0, 10}}).dirty, {0, 0, 8, 16}));
            CHECK(s.state().preview->transform == Affine{-1, 0, 0, 1, 16, 0});
            const auto row = ok(s, Preview{{0, 8, 8, 9}}).pixels;
            for (std::size_t x = 0; x < line.size(); ++x) CHECK(row[x].mask == line[7 - x]);
            CHECK(row[0].alpha == 0 && row[1].alpha == 16384 && row[2].alpha == 32768);
            ok(s, Commit{});
            ok(s, Undo{});
        } else {
            const auto end = send(s, EndDrag{7, {10, 10}});
            CHECK(end.status == Status::Canceled && same(end.dirty, box));
            CHECK(!s.state().owner && !s.state().tile_count && s.state().token.target == target);
        }
        CHECK(initial == ok(s, Preview{page}).pixels && !s.state().undo_count);
    }
}

void difference_inside_outside() {
    LayerModel doc(6, 1);
    Selection s(doc, target, {{0, 0, 4, 1}, {1, 0, 0, 1, 1, 0}});
    constexpr std::uint16_t mask[]{1, 0, 32768, 65535};
    ok(s, Begin{});
    ok(s, WriteMask{{0, 0, 4, 1}, mask});
    ok(s, Commit{});
    constexpr Bounds area{0, 0, 6, 1};
    constexpr std::uint16_t original[]{12, 0, 100, 30, 44, 1};
    constexpr std::uint16_t inside[]{12, 4, 100, 27, 65535, 1};
    constexpr std::uint16_t leaking[]{0, 4, 110, 27, 65535, 4};
    CHECK(ok(s, Compare{area, original, inside, 3}).difference == Difference{3, 2, 0});
    CHECK(ok(s, Compare{area, original, leaking, 3}).difference == Difference{3, 2, 2});
    CHECK(ok(s, Compare{area, original, original}).difference == Difference{3, 0, 0});
    CHECK(ok(s, Compare{area, original, leaking, 65535}).difference == Difference{3, 0, 0});
    CHECK(send(s, Compare{area, mask, leaking}).status == Status::Invalid);
    CHECK(send(s, Compare{area, original, leaking, -1}).status == Status::Invalid);
    CHECK(send(s, Compare{{-1, 0, 5, 1}, original, leaking}).status == Status::Invalid);
}

void raster_matches_hit_testing() {
    constexpr Bounds page{0, 0, 17, 13}, source{2, 1, 16, 12};
    LayerModel doc(17, 13);
    doc.selected_canvas().dab({8, 6, 65535, true}, 12);
    Selection s(doc, target, {source});
    std::array<std::uint16_t, 14 * 11> values;
    for (std::size_t i = 0; i < values.size(); ++i) values[i] = static_cast<std::uint16_t>(i + 1);
    ok(s, Begin{});
    ok(s, WriteMask{source, values});
    for (int dx = -34; dx <= 34; ++dx) for (int dy = -26; dy <= 26; ++dy) {
        const Affine shift{1, 0, 0, 1, dx * 0.5, dy * 0.5};
        ok(s, SetTransform{shift});
        const auto placement = Mapping::make({source, shift}).value();
        const auto image = ok(s, Preview{page}).pixels;
        std::size_t i = 0;
        for (int y = 0; y < 13; ++y) for (int x = 0; x < 17; ++x, ++i) {
            const auto hit = placement.pixel_at({x + 0.5, y + 0.5});
            const int gray = hit ? (hit->y - 1) * 14 + hit->x - 1 : 0;
            CHECK(image[i].mask == gray && image[i].alpha == gray);
        }
    }
    ok(s, Cancel{});
}

void replay_stripes() {
    constexpr Bounds page{0, 0, 40, 1}, box{0, 0, 32, 1};
    LayerModel doc(40, 1);
    doc.selected_canvas().dab({20, 0, 65535, true}, 21);
    std::array<std::uint16_t, 32> stripes{};
    for (std::size_t i = 0; i < stripes.size(); i += 2) stripes[i] = 65535;
    std::vector<Command> log{Begin{}, WriteMask{box, stripes}};
    for (int i = 1; i <= 10; ++i) {
        log.emplace_back(SetTransform{{1, 0, 0, 1, i * 0.5, 0}});
        log.emplace_back(Preview{page});
    }
    log.emplace_back(Commit{});
    Selection a(doc, target, {box}), replay(doc, target, {box}), direct(doc, target, {box});
    std::vector<Reply> recorded;
    for (const auto& cmd : log) recorded.push_back(ok(a, cmd, Origin::Assistant));
    auto token = replay.state().token;
    for (std::size_t i = 0; i < log.size(); ++i) {
        const auto& spec = operations()[log[i].index()];
        const auto r = replay.execute_named(token, Origin::Automation, spec.id, spec.version, log[i], {token.target});
        CHECK(r.status == Status::Ok && r.state);
        token = r.state->token;
        CHECK(same(recorded[i].dirty, r.dirty) && recorded[i].pixels == r.pixels);
    }
    CHECK(replay.state().token == a.state().token && replay.state().undo_count == 1);
    ok(direct, Begin{});
    ok(direct, WriteMask{box, stripes});
    ok(direct, SetTransform{{1, 0, 0, 1, 5, 0}});
    ok(direct, Commit{});
    const auto shifted = ok(direct, Preview{page}).pixels;
    CHECK(ok(a, Preview{page}).pixels == shifted && ok(replay, Preview{page}).pixels == shifted);
    for (std::size_t i = 0; i < stripes.size(); ++i) CHECK(shifted[i + 5].alpha == stripes[i]);

    // Counterexample: materializing the nearest sample after each half-step
    // loses the accumulated fractional position, even though contrast survives.
    Selection flattened(doc, target, {box, {1, 0, 0, 1, 0.5, 0}});
    auto input = stripes;
    for (int i = 0; i < 10; ++i) {
        ok(flattened, Begin{});
        ok(flattened, WriteMask{box, input});
        ok(flattened, Commit{});
        const auto frame = ok(flattened, Preview{box}).pixels;
        for (std::size_t j = 0; j < input.size(); ++j) input[j] = frame[j].mask;
    }
    CHECK(input == stripes && input[16] != shifted[16].mask);
}

void catalog_examples() {
    const auto specs = operations();
    CHECK(specs.size() == std::variant_size_v<Command>);
    LayerModel doc(8, 8);
    const auto codes = statuses();
    CHECK(codes.size() == static_cast<std::size_t>(Status::Unsupported) + 1);
    for (std::size_t i = 0; i < codes.size(); ++i) {
        CHECK(static_cast<std::size_t>(codes[i].status) == i && !codes[i].id.empty());
        CHECK(!codes[i].recovery_ja.empty());
        for (std::size_t j = 0; j < i; ++j) CHECK(codes[i].id != codes[j].id);
    }
    for (std::size_t i = 0; i < specs.size(); ++i) {
        const auto& op = specs[i];
        CHECK(op.id.starts_with("transform.") && op.version == 1 && !op.purpose_ja.empty());
        CHECK(op.example.index() == i);
        for (std::size_t j = 0; j < i; ++j) CHECK(op.id != specs[j].id);
        for (const auto& arg : op.arguments)
            CHECK(!arg.name.empty() && !arg.type.empty() && !arg.unit.empty() && arg.minimum <= arg.maximum);
        Selection s(doc, target, {{0, 0, 8, 8}});
        if (op.phase != Phase::Start && op.phase != Phase::Read) ok(s, Begin{});
        if (op.phase == Phase::Dragging) ok(s, BeginDrag{1, {4, 4}});
        if (op.phase == Phase::Finish || op.phase == Phase::Discard || op.phase == Phase::History)
            ok(s, FillMask{{0, 0, 1, 1}, 0});
        if (op.phase == Phase::History) {
            ok(s, Commit{});
            if (std::holds_alternative<Redo>(op.example)) ok(s, Undo{});
        }
        const auto t = s.state().token;
        CHECK(s.execute_named(t, Origin::Human, op.id, 2, op.example, {target}).status == Status::Unsupported);
        CHECK(s.execute_named(t, Origin::Human, "", 1, op.example, {target}).status == Status::Unsupported);
        const auto& wrong = specs[(i + 1) % specs.size()].example;
        CHECK(s.execute_named(t, Origin::Human, op.id, 1, wrong, {target}).status == Status::Unsupported);
        CHECK(s.state().token == t);
        const auto result = s.execute_named(t, Origin::Human, op.id, op.version, op.example, {t.target});
        CHECK(result.status == Status::Ok && result.state && result.state->token == s.state().token);
        CHECK((result.state->token == t) == (op.phase == Phase::Read));
        CHECK(result.handle.has_value() == (op.output == Output::Grip));
        CHECK(!result.pixels.empty() == (op.output == Output::Raster));
        if (op.output == Output::Counts) CHECK(result.difference == Difference{2, 1, 0});
    }
}

void documented_sequence() {
    LayerModel doc(8, 8);
    for (bool cancel : {false, true}) for (auto origin : {Origin::Human, Origin::Assistant}) {
        Selection s(doc, target, {{0, 0, 8, 8}});
        Token token{target};
        const auto example = [&](std::string_view id) {
            const auto specs = operations();
            const auto it = std::find_if(specs.begin(), specs.end(), [&](const auto& op) { return op.id == id; });
            CHECK(it != specs.end());
            auto reply = s.execute_named(token, origin, id, it->version, it->example, {token.target});
            CHECK(reply.status == Status::Ok && reply.state);
            token = reply.state->token;
            return reply;
        };
        const auto original = example("transform.preview").pixels;
        example("transform.begin");
        example("transform.mask.fill");
        if (origin == Origin::Human) {
            CHECK(example("transform.drag.begin").handle == Handle::Move);
            example("transform.drag.update");
            example("transform.drag.end");
        } else {
            example("transform.place");
        }
        CHECK(example("transform.preview").pixels.at(8 + 3).mask == 32768);
        if (cancel) example("transform.cancel");
        else {
            example("transform.commit");
            CHECK(token.target.revision == 4);
            example("transform.undo");
        }
        CHECK(token.target.revision == (cancel ? 3u : 5u));
        CHECK(example("transform.preview").pixels == original);
    }
}

void guarded_edits() {
    LayerModel doc(128, 64);
    constexpr Bounds page{0, 0, 128, 64};
    Selection s(doc, target, {page}, 0);
    CHECK(rejects([&] { Selection bad(doc, target, {page}, 65536); }));
    CHECK(rejects([&] { Selection bad(doc, target, {{-1, 0, 2, 1}}); }));
    CHECK(rejects([&] { Selection bad(doc, {1, 0, 9}, {page}); }));
    CHECK(send(s, Undo{}).status == Status::NoHistory && send(s, Redo{}).status == Status::NoHistory);
    CHECK(send(s, Commit{}).status == Status::Invalid);
    CHECK(send(s, Preview{page, 0}).status == Status::Invalid);
    CHECK(send(s, Preview{{-1, 0, -2, 10}}).status == Status::Invalid);
    CHECK(send(s, Begin{}, static_cast<Origin>(999)).status == Status::Invalid);
    Selection last(doc, {42, std::numeric_limits<std::uint64_t>::max(), 1}, {page});
    CHECK(send(last, Begin{}).status == Status::Limit && !last.state().owner);
    const auto old = s.state().token;
    ok(s, Begin{});
    CHECK(s.execute(old, Origin::Human, Cancel{}, {target}).status == Status::Stale);
    CHECK(send(s, BeginDrag{1, {26, 11}}).status == Status::Invalid); // In a hole away from grips.
    ok(s, FillMask{{26, 11, 27, 12}, 1});
    CHECK(ok(s, BeginDrag{1, {26, 11}}).handle == Handle::Move);
    ok(s, EndDrag{1, {27, 11}});
    const auto pending = s.state().token;
    CHECK(send(s, Begin{}).status == Status::Busy);
    CHECK(send(s, Undo{}).status == Status::Busy);
    CHECK(send(s, Cancel{}, Origin::Assistant).status == Status::Busy);
    CHECK(send(s, Commit{}, Origin::Automation).status == Status::Busy);
    CHECK(send(s, SetTransform{{0, 0, 0, 1}}).status == Status::Invalid);
    CHECK(send(s, SetTransform{{nan_value}}).status == Status::Invalid);
    CHECK(send(s, WriteMask{{1, 1, 3, 3}, {}}).status == Status::Invalid);
    for (int invalid : {-1, 65536}) CHECK(send(s, FillMask{page, invalid}).status == Status::Invalid);
    for (Target other : {Target{41, 3, 1}, Target{42, 4, 1}, Target{42, 3, 2}})
        CHECK(s.execute(pending, Origin::Human, Commit{}, {other}).status == Status::Stale);
    CHECK(s.execute(pending, Origin::Human, Commit{}, {target, true}).status == Status::Busy);
    CHECK(s.execute(pending, Origin::Human, Commit{}, {target, false, true}).status == Status::Locked);
    CHECK(s.state().token == pending && !s.state().undo_count);
    ok(s, Commit{});
    CHECK(s.execute(pending, Origin::Human, Commit{}, {target}).status == Status::Stale);
    const auto committed = s.state().token;
    const auto recovered = s.execute_named(pending, Origin::Human, "transform.state", 1, Inspect{},
                                            {committed.target});
    CHECK(recovered.state && recovered.state->token == committed && same(recovered.state->page, page));
    CHECK(s.execute(pending, Origin::Human, Inspect{}, {target}).status == Status::Stale);
    CHECK(s.execute(pending, Origin::Human, Commit{}, {committed.target}).status == Status::Stale);
    CHECK(s.execute({{41, 0, 1}}, Origin::Human, Inspect{}, {committed.target}).status == Status::Stale);
    CHECK(s.execute({{42, 0, 2}}, Origin::Human, Inspect{}, {committed.target}).status == Status::Stale);
    CHECK(s.execute(committed, Origin::Human, Undo{}, {committed.target, false, true}).status == Status::Locked);
    ok(s, Undo{});
    ok(s, Begin{});
    ok(s, FillMask{page, 700});
    ok(s, Commit{});
    CHECK(!s.state().redo_count && s.state().tile_count == 2); // Old branch released.
    ok(s, Begin{});
    ok(s, FillMask{page, 0});
    doc.create_layer();
    doc.delete_layer(target.layer);
    CHECK(send(s, Commit{}).status == Status::Invalid);
    CHECK(s.execute(s.state().token, Origin::Human, Cancel{}, {{}, true, true}).status == Status::Ok);
    CHECK(!s.state().owner && s.state().tile_count == 2);
}

void selection_handoff() {
    constexpr Bounds page{0, 0, 32, 16};
    LayerModel doc(32, 16);
    doc.selected_canvas().dab({5, 7, 48000, true}, 4);
    const auto original = snapshot(doc);
    Selection s(doc, target, {page}, 0);
    ok(s, Begin{});
    ok(s, FillMask{{4, 4, 8, 9}, 14000});
    CHECK(send(s, Inspect{}, Origin::Assistant).status == Status::Busy);
    ok(s, Commit{});
    const auto before = ok(s, Preview{page}, Origin::Assistant).pixels;
    ok(s, Begin{}, Origin::Assistant);
    ok(s, SetTransform{{1, 0, 0, 1, 5, 0}}, Origin::Assistant);
    CHECK(send(s, Begin{}).status == Status::Busy);
    ok(s, Commit{}, Origin::Assistant);
    const auto moved = ok(s, Preview{page}).pixels;
    CHECK(moved[7 * 32 + 10] == before[7 * 32 + 5] && moved != before);
    ok(s, Undo{});
    CHECK(ok(s, Preview{page}).pixels == before);
    ok(s, Redo{});
    CHECK(ok(s, Preview{page}).pixels == moved);
    CHECK(snapshot(doc) == original);
}

void sparse_limits() {
    constexpr Bounds huge{0, 0, 32768, 32768};
    LayerModel doc(32768, 32768);
    Selection s(doc, target, {huge}, 0);
    CHECK(s.state().tile_count == 0);
    CHECK(send(s, Preview{huge}).status == Status::Limit);
    CHECK(ok(s, Preview{huge, 32768}).pixels.size() == 1);
    ok(s, Begin{});
    constexpr Bounds corner{32767, 32767, 32768, 32768};
    CHECK(same(ok(s, FillMask{corner, 9}).dirty, corner));
    const auto t = s.state().token;
    CHECK(send(s, FillMask{huge, 500}).status == Status::Limit);
    CHECK(s.state().token == t && s.state().tile_count == 1);
    CHECK(ok(s, Preview{corner}).pixels.at(0).mask == 9);
    ok(s, Cancel{});
    CHECK(!s.state().tile_count && !s.state().undo_count);
    for (std::size_t i = 0; i < Selection::max_history; ++i) {
        ok(s, Begin{});
        ok(s, FillMask{corner, int(i + 1)});
        ok(s, Commit{});
    }
    CHECK(send(s, Begin{}).status == Status::Limit);
    for (std::size_t i = Selection::max_history; i > 0; --i) {
        CHECK(ok(s, Preview{corner}).pixels.at(0).mask == i);
        ok(s, Undo{});
    }
    CHECK(!ok(s, Preview{corner}).pixels.at(0).mask);
    CHECK(s.state().redo_count == Selection::max_history && !doc.canvas(target.layer).tile_count());
}

} // namespace

int main() {
    inverse_and_cells();
    edges_and_dpi();
    oblique_edges();
    source_neighbours();
    resize_and_rotate();
    invalid_inputs();
    mirror_across_zero();
    edit_guards();
    preserve_original();
    mask_channels_and_history();
    handle_numeric_parity();
    clipped_redraw();
    mirror_mask_and_invalid_release();
    difference_inside_outside();
    raster_matches_hit_testing();
    replay_stripes();
    catalog_examples();
    documented_sequence();
    guarded_edits();
    selection_handoff();
    sparse_limits();
    std::cout << "transform: mapping, masks, clipped previews, parity, history and replay passed\n";
}
