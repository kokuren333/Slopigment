// SPDX-License-Identifier: Apache-2.0
#include "modules/rendering/module.hpp"
#include "test_support.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <climits>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <limits>
#include <string_view>
#include <vector>

namespace slopigment::studio::rendering {
namespace {

using Pixel = std::uint16_t;
constexpr Bounds all{INT_MIN, INT_MIN, INT_MAX, INT_MAX};

bool same(Bounds a, Bounds b) {
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

std::vector<Pixel> full(const LayerModel& doc, Preview preview = {}) {
    const Bounds page{0, 0, doc.width(), doc.height()};
    const auto stride = static_cast<std::size_t>(doc.width());
    std::vector<Pixel> pixels(stride * static_cast<std::size_t>(doc.height()));
    CHECK(same(render(doc, {page, pixels, stride}, all, all, preview), page));
    return pixels;
}

void clipping_and_storage() {
    LayerModel doc(5, 5);
    doc.selected_canvas().dab({3, 2, 12345, true}, 1);
    // Five rows of eight pixels, three padding words between rows, two guards.
    std::array<Pixel, 54> memory;
    const Gray16View view{{-2, 1, 6, 6}, std::span{memory}.subspan(1, 52), 11};
    auto check = [&](Bounds dirty, Bounds clip, Bounds expected) {
        memory.fill(0x5a5a);
        auto wanted = memory;
        for (int y = expected.top; y < expected.bottom; ++y) {
            for (int x = expected.left; x < expected.right; ++x) {
                wanted[static_cast<std::size_t>(1 + 11 * (y - 1) + x + 2)] = doc.sample_gray(x, y);
            }
        }
        CHECK(same(render(doc, view, dirty, clip), expected));
        CHECK(memory == wanted);
    };
    check(all, all, {0, 1, 5, 5});
    check({1, INT_MIN, INT_MAX, 4}, {INT_MIN, 2, 4, INT_MAX}, {1, 2, 4, 4});
    check({4, 4, 7, 7}, all, {4, 4, 5, 5});
    check({0, 0, 3, 4}, {3, 0, 5, 5}, {});
    check({2, 2, 2, 3}, all, {});
    check(all, {4, 4, 1, 0}, {});
    check({INT_MIN, INT_MIN, -1, -1}, all, {});
    CHECK(same(render(doc, {}, all, all), {}));

    const auto initial = memory;
    const auto huge = std::numeric_limits<std::size_t>::max() / 2 + 1;
    for (Gray16View bad : {Gray16View{view.bounds, view.pixels, 0},
                           Gray16View{view.bounds, view.pixels, 7},
                           Gray16View{view.bounds, view.pixels.first(51), 11},
                           Gray16View{view.bounds, view.pixels, huge},
                           Gray16View{all, view.pixels, 11},
                           Gray16View{view.bounds, {}, 11}}) {
        CHECK(rejects([&] { (void)render(doc, bad, {0, 1, 1, 2}, all); }));
        CHECK(memory == initial);
    }
}

void sparse_corner() {
    LayerModel doc(32768, 32768);
    auto& ink = doc.selected_canvas();
    std::array<Pixel, 5> pixels{0, 0, 42, 0, 0};
    const Bounds corner{32766, 32766, 32768, 32768};
    const Gray16View view{corner, pixels, 3};
    CHECK(same(render(doc, view, all, all), corner));
    CHECK(pixels == std::array<Pixel, 5>{65535, 65535, 42, 65535, 65535});
    CHECK(ink.tile_count() == 0);
    ink.dab({32767, 32767, 1, true}, 1);
    const Bounds last{32767, 32767, 32768, 32768};
    CHECK(same(render(doc, view, last, all), last));
    CHECK(pixels.back() == 65534 && ink.tile_count() == 1);
}

void layer_tiles() {
    constexpr int w = 257, h = 129;
    LayerModel doc(w, h);
    const auto bottom = doc.selected_id();
    auto& ink = doc.selected_canvas();
    ink.dab({0, 0, 65535, true}, 1);
    ink.dab({w - 1, 0, 1, true}, 1);
    ink.dab({w - 1, h - 1, 65534, true}, 1);
    ink.dab({64, 64, 30000, true}, 7);
    const auto middle = doc.create_layer();
    doc.selected_canvas().dab({64, 64, 65535, true}, 9);
    doc.set_opacity(middle, 32768);
    const auto top = doc.create_layer();
    doc.selected_canvas().dab({64, 64, 12345, true}, 4);

    auto verify = [&] {
        const auto reference = full(doc);
        CHECK(reference.front() == 0 && reference[w - 1] == 65534);
        CHECK(reference[(h - 1) * w] == 65535 && reference.back() == 1);
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                CHECK(reference[static_cast<std::size_t>(y * w + x)] == doc.sample_gray(x, y));
            }
        }
        for (int side : {64, 37}) {
            std::vector<Pixel> split(w * h, 0xaaaa);
            const Gray16View view{{0, 0, w, h}, split, w};
            for (int y = 0; y < h; y += side) {
                for (int x = 0; x < w; x += side) {
                    const Bounds tile{x, y, x + side, y + side};
                    const Bounds expected{x, y, std::min(w, x + side), std::min(h, y + side)};
                    CHECK(same(render(doc, view, tile, all), expected));
                }
            }
            CHECK(split == reference);
        }
        return reference[64 * w + 64];
    };
    CHECK(verify() == 14420);
    doc.move_layer(bottom, 3);
    CHECK(verify() == 14421); // Rounding at each layer makes order significant.
    doc.set_visible(top, false);
    doc.set_opacity(middle, 0);
    CHECK(verify() == 35535);
}

void preview_levels() {
    constexpr Pixel levels[]{0, 1, 32767, 32768, 65534, 65535};
    for (Pixel base : levels) {
        LayerModel doc(1, 1);
        doc.selected_canvas().dab({0, 0, base, true}, 1);
        for (Pixel alpha : levels) {
            // A second document with a real top layer is the reference.
            LayerModel reference(1, 1);
            reference.selected_canvas().dab({0, 0, base, true}, 1);
            const auto top = reference.create_layer();
            reference.selected_canvas().dab({0, 0, alpha, true}, 1);
            for (Pixel opacity : levels) {
                reference.set_opacity(top, opacity);
                const auto pixel = full(doc, {&reference.canvas(top), opacity}).front();
                CHECK(pixel == reference.sample_gray(0, 0));
            }
        }
    }
}

void preview_and_cancel() {
    constexpr int w = 257, h = 129;
    constexpr int center = 64 * w + 64;
    LayerModel doc(w, h);
    const auto selected = doc.selected_id();
    auto& ink = doc.selected_canvas();
    ink.dab({64, 64, 1, true}, 1);
    const auto tiles = ink.tile_count();
    const auto original = full(doc);
    auto display = original;
    const Gray16View view{{0, 0, w, h}, display, w};
    auto update = [&](Bounds dirty, Preview preview) {
        CHECK(same(render(doc, view, dirty, all, preview), dirty));
        CHECK(display == full(doc, preview));
    };

    Canvas overlay(w, h);
    Stroke tip(overlay, {4});
    const auto first = tip.append({64, 64, 32768, true});
    update(first, {&overlay, 1});
    CHECK(display[center] == 65533); // Rounding just once would yield 65534.
    update(first, {&overlay, 32768});
    CHECK(display[center] == 49150);
    update(first, {&overlay});
    CHECK(display[center] == 32767);
    update(first, {&overlay}); // Repainting must not accumulate coverage.
    update(first, {&overlay, 0});
    CHECK(display == original);
    update(first, {&overlay});
    update(first, {});
    CHECK(display == original && overlay.alpha(64, 64) == 32768);
    CHECK(doc.layer_count() == 2 && doc.selected_id() == selected);
    CHECK(ink.tile_count() == tiles && full(doc) == original);

    update(first, {&overlay});
    const auto with_preview = display;
    Stroke pen(ink, {6});
    update(pen.append({62, 63, 40000, true}), {&overlay});
    update(pen.append({129, 64, 25000, true}), {&overlay});
    update(pen.append({256, 128, 65535, true}), {&overlay});
    CHECK(display.back() == 0 && pen.saved_tile_count() > 0 && ink.tile_count() > tiles);
    update(pen.cancel(), {&overlay});
    CHECK(display == with_preview && ink.tile_count() == tiles);
    update(tip.cancel(), {&overlay});
    CHECK(display == original && overlay.tile_count() == 0);
}

void near(Point a, Point b) {
    CHECK(std::abs(a.x - b.x) <= 1e-8 && std::abs(a.y - b.y) <= 1e-8);
}

void viewport_coordinates() {
    const Point origin{-13.125, 7.375}, drag{5.25, -0.625}, anchor{221.625, -35.875};
    const Point points[]{{}, {0.5, 0.5}, {-9.375, 7.25}, {32768, 0}, {0, 32768},
                         {32768, 32768}, {64, 64}, {123.45, 123.45}, {32767.5, 32767.5}};
    for (double dpi : {48., 96., 120., 144., 168., 192., 768.}) {
        for (double zoom : {1. / 32768, 0.125, 0.67, 0.8, 1., 1.25, 2.75, 16., 32768.}) {
            const Viewport view(zoom, dpi, origin);
            for (auto p : points) {
                const auto device = view.to_device(p);
                near(view.to_document(device), p);
                near(view.to_device(view.to_document(p)), p);
                near(view.panned(drag).to_device(p), {device.x + drag.x, device.y + drag.y});
            }
            const auto changed = view.zoom_at(1.375, anchor);
            near(changed.to_device(view.to_document(anchor)), anchor);
            near(changed.to_document(anchor), view.to_document(anchor));
            CHECK(changed.dpi() == dpi && changed.zoom() == 1.375);
            CHECK(view.origin_px() == origin && view.zoom_at(zoom, anchor).origin_px() == origin);
        }
    }

    // A physical drag is not multiplied by DPI. An integer edge belongs
    // to the cell on its right, even when the inverse division rounds down.
    near(Viewport(1.25, 144, origin).to_device({4, 8}), {-5.625, 22.375});
    near(Viewport(0.8, 137.5).to_device({96, -48}), {110, -55});
    LayerModel doc(257, 129);
    const Viewport view(0.7, 120, {-0.3, 0.1});
    const auto left = [](double x) { return std::nextafter(x, -std::numeric_limits<double>::infinity()); };
    for (int x = 0; x <= doc.width(); ++x) {
        const auto edge = view.to_device({double(x), 128});
        const auto at = view.pixel_at(edge, doc);
        const auto before = view.pixel_at({left(edge.x), edge.y}, doc);
        if (x == doc.width()) CHECK(!at);
        else CHECK(at == DocumentPixel{x, 128});
        if (x == 0) CHECK(!before);
        else CHECK(before == DocumentPixel{x - 1, 128});
        if (at) CHECK(view.pixel_at({edge.x, left(edge.y)}, doc) == DocumentPixel{x, 127});
    }
    CHECK(!view.pixel_at(view.to_device({0, 129}), doc));
    CHECK(!view.pixel_at(view.to_device({2, -0.01}), doc));
    CHECK(!view.pixel_at({1e30, -1e30}, doc));

    // Storing just the rounded translation after zooming used to select
    // (4,4) here. The same pixel must own the anchor through every cycle.
    Viewport anchored(0.7, 120, {-3.875, -3.875});
    constexpr Point center{0.5, 0.5};
    for (int i = 0; i < 128; ++i) {
        anchored = anchored.zoom_at(i % 2 ? 0.7 : 1.33, center);
        CHECK(anchored.to_device({5, 5}) == center);
        CHECK(anchored.pixel_at(center, doc) == DocumentPixel{5, 5});
        const auto patch = anchored.project({5, 5, 6, 6}, all);
        const int side = i % 2 ? 1 : 2;
        CHECK(same(patch, {0, 0, side, side}));
    }

    // Subtracting half a pixel before rounding can lose this distinction.
    const Viewport aligned(1, 96, {-0.5, -0.5});
    const Viewport shifted(1, 96, {std::nextafter(-0.5, 0.), -0.5});
    CHECK(same(aligned.project({0, 0, 2, 2}, all), {-1, -1, 1, 1}));
    CHECK(same(shifted.project({0, 0, 2, 2}, all), {0, -1, 1, 1}));
}

void viewport_validation() {
    const auto inf = std::numeric_limits<double>::infinity();
    const auto nan = std::numeric_limits<double>::quiet_NaN();
    for (double bad : {-inf, -1., 0., 1e-100, 1e100, inf, nan}) {
        CHECK(rejects([&] { (void)Viewport(bad, 96); }));
        CHECK(rejects([&] { (void)Viewport(1, bad); }));
        CHECK(rejects([&] { (void)Viewport{}.zoom_at(bad, {}); }));
    }
    for (double bad : {-inf, inf, nan}) {
        CHECK(rejects([&] { (void)Viewport(1, 96, {bad, 0}); }));
        CHECK(rejects([&] { (void)Viewport{}.panned({0, bad}); }));
        CHECK(rejects([&] { (void)Viewport{}.to_device({bad, 0}); }));
        CHECK(rejects([&] { (void)Viewport{}.to_document({0, bad}); }));
        CHECK(rejects([&] { (void)Viewport{}.zoom_at(1, {0, bad}); }));
    }
    const Viewport huge(32768, 768, {0x1p34, -0x1p34});
    CHECK(rejects([&] { (void)huge.panned({1, 0}); }));
    CHECK(same(huge.project(all, all), all));
    CHECK(huge.project({0, 0, 32768, 32768}, all).empty());
    CHECK(huge.project({4, 0, -1, 1}, all).empty());
    CHECK(huge.project(all, {}).empty());
    LayerModel doc(32768, 32768);
    std::array<Pixel, 5> pixels{1, 2, 3, 4, 5};
    const auto untouched = pixels;
    const Bounds area{INT_MAX - 2, INT_MIN, INT_MAX, INT_MIN + 2};
    for (auto stride : {std::size_t{0}, std::size_t{1}, std::size_t{4},
                        std::numeric_limits<std::size_t>::max()}) {
        CHECK(rejects([&] { ViewportRenderer bad(doc, {area, pixels, stride}); }));
        CHECK(pixels == untouched);
    }
    ViewportRenderer display(doc, {area, pixels, 3});
    const Viewport corner(1., 96., {double(INT_MAX) - 32768, double(INT_MIN) + 2 - 32768});
    CHECK(same(display.update(corner, {}, all).front(), area));
    CHECK(pixels == std::array<Pixel, 5>{65535, 65535, 3, 65535, 65535});
    CHECK(doc.selected_canvas().tile_count() == 0);
    doc.selected_canvas().dab({32767, 32767, 1, true}, 1);
    CHECK(same(display.update(corner, {32767, 32767, INT_MAX, INT_MAX}, all).front(),
               {INT_MAX - 1, INT_MIN + 1, INT_MAX, INT_MIN + 2}));
    CHECK(pixels.back() == 65534 && pixels[2] == 3);
    std::array<Bounds, 3> changes{{{32767, INT_MIN, INT_MAX, INT_MAX}, {0, 32767, 32768, 32768}, {}}};
    pixels.fill(7);
    const auto result = display.update_sparse(corner, changes, all);
    CHECK(result.pixels == 3 && same(result.extent, area));
    CHECK(pixels == std::array<Pixel, 5>{7, 65534, 7, 65534, 65534});
}

bool contains(Bounds area, int x, int y) {
    return area.left <= x && x < area.right && area.top <= y && y < area.bottom;
}

void projected_tiles() {
    constexpr int w = 129, h = 65;
    LayerModel doc(w, h);
    Canvas overlay(w, h);
    for (int y = 0; y < h; y += 4) {
        for (int x = 0; x < w; x += 4) {
            doc.selected_canvas().dab({x, y, Pixel(1 + y * w + x), true}, 2);
            overlay.dab({x, y, 40000, true}, 1);
        }
    }
    const Preview preview{&overlay, 50000};
    const auto reference = full(doc, preview);
    constexpr Bounds surface{-9, -7, 79, 61}, clip{-3, -10, 85, 56};
    constexpr auto index = [](int x, int y) { return std::size_t(1 + 91 * (y + 7) + x + 9); };
    constexpr Pixel background = 4242;
    // The reference uses integer arithmetic in 1/32 device px. One pan
    // places the (64,64) tile boundary precisely on a device pixel centre.
    for (int density : {4, 5, 6, 8}) {
        for (int eighths : {2, 5, 8, 11, 22}) {
            const int step = density * eighths;
            for (int offset : {0, 173, 36 * 32 + 16 - 64 * step}) {
                const int oy = offset == 0 ? 0 : offset - 14 * 32;
                const Viewport view(eighths / 8., density * 24., {offset / 32., oy / 32.});
                auto source = [step](int device, int origin) {
                    const int distance = device * 32 + 16 - origin;
                    return distance < 0 ? -1 : distance / step;
                };
                std::vector<Pixel> memory(index(78, 60) + 2, 0x5a5a);
                ViewportRenderer display(doc, {surface, std::span{memory}.subspan(1, memory.size() - 2), 91},
                                         background);
                auto verify = [&](Bounds dirty, bool first = false) {
                    auto wanted = memory;
                    Bounds exact{};
                    for (int y = surface.top; y < surface.bottom; ++y) {
                        for (int x = surface.left; x < surface.right; ++x) {
                            if (!contains(clip, x, y)) continue;
                            const int sx = source(x, offset), sy = source(y, oy);
                            const bool paper = contains({0, 0, w, h}, sx, sy);
                            if (first) {
                                const auto hit = view.pixel_at({x + 0.5, y + 0.5}, doc);
                                if (paper) CHECK(hit == DocumentPixel{sx, sy});
                                else CHECK(!hit);
                            } else if (!paper || !contains(dirty, sx, sy)) continue;
                            exact.include({x, y, x + 1, y + 1});
                            wanted[index(x, y)] = paper ? reference[std::size_t(sy * w + sx)] : background;
                        }
                    }
                    const auto damage = display.update(view, dirty, clip, preview);
                    CHECK(same(damage.front(), exact));
                    for (std::size_t i = 1; i < damage.size(); ++i) CHECK(damage[i].empty());
                    CHECK(memory == wanted);
                };
                verify({}, true);
                const auto complete = memory;
                // Poison just the page. Every sampled cell must be replaced.
                for (auto& value : memory) {
                    if (value != background && value != 0x5a5a) value ^= 0xffff;
                }
                for (int y = 0; y < h; y += 32) {
                    for (int x = 0; x < w; x += 32) verify({x, y, x + 32, y + 32});
                }
                CHECK(memory == complete);
                verify({});
                verify({1, 1, 0, 2});
                verify({INT_MIN, INT_MIN, 0, 0});

                // Poison every word, including the holes between strokes.
                // The union must restore each sampled member exactly once.
                std::array<Bounds, 15> edits{{
                    {0, 0, 1, 1}, {6, 3, 17, 9}, {12, 7, 21, 20}, {17, 3, 30, 9},
                    {58, 62, 69, 65}, {62, 40, 66, 65}, {58, 62, 69, 65},
                    {33, 8, 41, 17}, {33, 3, 41, 8}, {33, 19, 41, 21}, {33, 5, 41, 12},
                    {128, 0, INT_MAX, 65}, {INT_MIN, 23, 9, 25}, {8, 8, 2, 1}, {}}};
                for (auto& value : memory) value ^= 0xffff;
                auto wanted = memory;
                SparseDamage expected{};
                for (int y = surface.top; y < surface.bottom; ++y) {
                    for (int x = surface.left; x < surface.right; ++x) {
                        if (!contains(clip, x, y)) continue;
                        const int sx = source(x, offset), sy = source(y, oy);
                        if (!contains({0, 0, w, h}, sx, sy)) continue;
                        if (!std::ranges::any_of(edits, [&](Bounds b) { return contains(b, sx, sy); }))
                            continue;
                        wanted[index(x, y)] = complete[index(x, y)];
                        expected.extent.include({x, y, x + 1, y + 1});
                        ++expected.pixels;
                    }
                }
                const auto result = display.update_sparse(view, edits, clip, preview);
                CHECK(same(result.extent, expected.extent) && result.pixels == expected.pixels);
                CHECK(memory == wanted);
            }
        }
    }
}

void incremental_views() {
    constexpr int w = 216, h = 128;
    constexpr Bounds screen{0, 0, w, h}, inset{10, 10, 192, 115}, narrow{0, 0, 60, h};
    constexpr Pixel background = 1234;
    LayerModel doc(129, 65);
    doc.selected_canvas().dab({64, 32, 23456, true}, 7);
    const auto selected = doc.create_layer();
    auto& ink = doc.selected_canvas();
    ink.dab({62, 32, 4281, true}, 3);
    const auto tiles = ink.tile_count();
    const auto original = full(doc);
    std::vector<Pixel> memory(w * h, 0xaaaa);
    ViewportRenderer display(doc, {screen, memory, w}, background);
    auto batched = memory;
    ViewportRenderer sparse(doc, {screen, batched, w}, background);

    Bounds previous_clip{};
    Viewport previous;
    auto check = [&](Viewport view, Bounds dirty, Bounds clip, Preview preview = {}) {
        const auto before = memory;
        const auto page = full(doc, preview);
        const auto damage = display.update(view, dirty, clip, preview);
        std::array<Bounds, 2> duplicate{dirty, dirty};
        const auto batch = sparse.update_sparse(view, duplicate, clip, preview);
        CHECK(batched == memory);
        std::vector<bool> written(w * h);
        Bounds extent{};
        int rectangles = 0;
        for (const auto area : damage) {
            if (area.empty()) continue;
            extent.include(area);
            ++rectangles;
            CHECK(area.left >= 0 && area.top >= 0 && area.right <= w && area.bottom <= h);
            for (int y = area.top; y < area.bottom; ++y) {
                for (int x = area.left; x < area.right; ++x) {
                    const auto index = std::size_t(y * w + x);
                    CHECK(!written[index]);
                    written[index] = true;
                }
            }
        }
        const bool moved = previous != view;
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                const auto index = std::size_t(y * w + x);
                const Point center{x + 0.5, y + 0.5};
                const auto src = view.pixel_at(center, doc);
                const bool exposed = !contains(previous_clip, x, y);
                const bool changed = moved ? src || previous.pixel_at(center, doc)
                                           : src && contains(dirty, src->x, src->y);
                const bool visible = contains(clip, x, y);
                CHECK(written[index] == (visible && (exposed || changed)));
                const auto gray = src ? page[std::size_t(src->y * doc.width() + src->x)] : background;
                CHECK(memory[index] == (visible ? gray : before[index]));
            }
        }
        CHECK(same(batch.extent, extent));
        CHECK(batch.pixels == std::size_t(std::count(written.begin(), written.end(), true)));
        previous_clip = clip;
        previous = view;
        return rectangles;
    };

    const Viewport start(1, 120, {18.5, 17.75});
    const auto small = start.zoom_at(0.625, {92.5, 56.5});
    const auto pan = small.panned({-60.125, 10.75});
    const Viewport high(pan.zoom(), 192, pan.origin_px());
    CHECK(check(start, {}, inset) == 1);
    CHECK(check(small, {}, screen) == 9); // four new strips, four vacated strips, new page
    check(pan, {}, screen);
    check(high, {}, screen);
    CHECK(check(high, {}, all) == 0);
    check(high.panned({500, 0}), {}, screen);
    CHECK(std::all_of(memory.begin(), memory.end(), [](Pixel p) { return p == background; }));
    check(high, {}, screen);
    const auto initial = memory;
    CHECK(full(doc) == original && ink.tile_count() == tiles);

    CHECK(check(high, {}, narrow) == 0);
    Stroke pen(ink, {5});
    CHECK(check(high, pen.append({112, 32, 43210, true}), narrow) == 0);
    CHECK(check(high, {}, screen) == 1 && memory != initial);
    check(high, pen.append({64, 32, 65535, true}), screen);
    check(high, pen.append({20, 64, 37999, true}), screen);
    Canvas overlay(129, 65);
    Stroke tip(overlay, {3});
    const auto mark = tip.append({64, 32, 45000, true});
    check(high, mark, screen, {&overlay, 32768});
    check(high, pen.cancel(), screen, {&overlay, 32768});
    CHECK(memory != initial && full(doc) == original);
    check(high, mark, screen);
    CHECK(memory == initial && ink.tile_count() == tiles);
    CHECK(check(start, all, {}) == 0);
    CHECK(check({}, {}, screen) == 1);
    CHECK(doc.selected_id() == selected && doc.layer_count() == 3 && full(doc) == original);
}

void sparse_memory_and_rollback() {
    constexpr int side = 32768, w = 129, h = 65;
    constexpr Bounds screen{0, 0, w, h};
    LayerModel doc(side, side);
    auto& ink = doc.selected_canvas();
    const auto top = doc.create_layer();
    auto& upper = doc.selected_canvas();
    CHECK(!ink.tile_count() && !upper.tile_count());
    std::array<Pixel, w * h> pixels{};
    ViewportRenderer display(doc, {screen, pixels, w});
    auto show = [&](int left, int y0, std::span<Bounds> edits = {}) {
        const auto lower_tiles = ink.tile_count(), upper_tiles = upper.tile_count();
        const Viewport view(1, 96, {-double(left), -double(y0)});
        const auto damage = display.update_sparse(view, edits, screen);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
                CHECK(pixels[std::size_t(y * w + x)] == doc.sample_gray(left + x, y0 + y));
        CHECK(ink.tile_count() == lower_tiles && upper.tile_count() == upper_tiles);
        CHECK(doc.layer_count() == 3 && doc.selected_id() == top);
        return damage;
    };

    // A small window inside the enclosing box, between two distant marks.
    constexpr int gap = 16256;
    CHECK(show(gap, gap).pixels == pixels.size());
    std::array<Bounds, 128> lines{};
    Stroke pen(ink, {16});
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const int c = 32 + 256 * int(i);
        lines[i] = pen.append({c - 6, c, 16000, true});
        lines[i].include(pen.append({c + 6, c, 32000, true}));
        CHECK(ink.tile_count() == i + 1 && pen.saved_tile_count() == 0);
        CHECK(ink.alpha(c, c) && ink.alpha(c + 6, c) == 32000);
        pen.finish();
    }
    CHECK(ink.tile_count() * Canvas::tile_bytes() == 1024 * 1024);
    CHECK(show(gap, gap, lines).pixels == 0);
    CHECK(show(0, 0).pixels == pixels.size());
    const auto original = pixels;

    // One live stroke revisits an existing tile, then enters one new tile.
    std::array<Bounds, 1024> repeats{};
    for (std::size_t i = 0; i < repeats.size(); ++i) {
        repeats[i] = pen.append({i % 2 ? 26 : 38, 32, 50000, true});
        CHECK(ink.tile_count() == lines.size() && pen.saved_tile_count() == 1);
    }
    CHECK(show(0, 0, repeats).pixels == 45 * 33 && pixels != original);
    std::array<Bounds, 1> single{pen.append({96, 32, 60000, true})};
    CHECK(ink.tile_count() == lines.size() + 1 && pen.saved_tile_count() == 1);
    CHECK(show(0, 0, single).pixels > 0);
    single[0] = pen.cancel();
    CHECK(show(0, 0, single).pixels > 0 && pixels == original);
    CHECK(ink.tile_count() == lines.size() && pen.saved_tile_count() == 0);

    // Independent layers allow both contacts to be rolled back. Include a
    // four-tile corner, a partially visible tip, a tangent and a distant tip.
    struct PairCase { DocumentPixel point; std::size_t new_tiles, writes; };
    constexpr PairCase cases[]{
        {{32, 32}, 1, 17 * 17}, {{46, 32}, 1, 31 * 17}, {{96, 32}, 1, 34 * 17},
        {{64, 64}, 4, 17 * 17 + 17 * 9}, {{135, 32}, 2, 19 * 17},
        {{137, 32}, 1, 17 * 17}, {{32544, 32544}, 1, 17 * 17}};
    for (auto [point, new_tiles, writes] : cases) {
        Stroke a(ink, {8}), b(upper, {8});
        std::array edits{a.append({32, 32, 32768, true}), b.append({point.x, point.y, 32768, true})};
        CHECK(a.saved_tile_count() == 1 && b.saved_tile_count() == 0);
        CHECK(upper.tile_count() == new_tiles);
        CHECK(show(0, 0, edits).pixels == writes);
        show(point.x - 32, point.y - 32);
        edits = {b.cancel(), a.cancel()};
        show(point.x - 32, point.y - 32, edits);
        show(0, 0);
        CHECK(pixels == original && ink.tile_count() == lines.size() && upper.tile_count() == 0);
        CHECK(!a.saved_tile_count() && !b.saved_tile_count());
    }
}

// Optional Release benchmark. The default CTest does not depend on the clock.
constexpr std::size_t warmup = 16, frames = 128;
struct Timings {
    std::array<double, frames> us{};
    std::size_t writes{};

    void measure(std::size_t frame, auto operation) {
        using Clock = std::chrono::steady_clock;
        const auto start = Clock::now();
        const auto pixels = operation();
        const auto elapsed = Clock::now() - start;
        if (frame >= warmup) {
            us[frame - warmup] += std::chrono::duration<double, std::micro>(elapsed).count();
            writes += pixels;
        }
    }

    void print(std::string_view name) {
        std::ranges::sort(us);
        std::cout << ',' << name << ',' << writes << ',' << us[(frames - 1) / 2]
                  << ',' << us[(95 * frames + 99) / 100 - 1] << ',' << us.back() << '\n';
    }
};

std::size_t area(const Damage& damage) {
    std::size_t count = 0;
    for (auto b : damage) {
        if (!b.empty()) count += std::size_t(b.right - b.left) * std::size_t(b.bottom - b.top);
    }
    return count;
}

// Four samples per frame. Zero offset selects one continuous folded line.
// Other cases are two short strokes symmetric about the centre of the page.
void benchmark(std::string_view name, int offset) {
    constexpr Bounds screen{1920, 1968, 2176, 2128};
    constexpr int width = 256, height = 160;
    LayerModel doc(4096, 4096);
    std::size_t fixed_tiles = 0;
    for (int i = 0; i < 7; ++i) {
        doc.selected_canvas().dab({2016, 2016, 1000, true}, 16);
        fixed_tiles += doc.selected_canvas().tile_count();
        doc.create_layer();
    }
    auto& ink = doc.selected_canvas();
    Stroke pen(ink, {16});
    std::vector<Pixel> batched(width * height), individual(width * height), enclosed(width * height);
    ViewportRenderer sparse(doc, {screen, batched, width}), single(doc, {screen, individual, width}),
                     box(doc, {screen, enclosed, width});
    for (auto display : {&sparse, &single, &box}) (void)display->update({}, {}, screen);

    Timings stroke, batch, separate, merged;
    std::size_t peak_saved = 0, missing = 0;
    for (std::size_t frame = 0; frame < warmup + frames; ++frame) {
        std::array<Bounds, 4> dirty;
        std::array<Sample, 4> points;
        std::array<Pixel, 4> expected;
        for (std::size_t i = 0; i < points.size(); ++i) {
            const int seq = int(4 * frame + i);
            if (offset) {
                const int sign = i < 2 ? -1 : 1;
                points[i] = {2048 + sign * offset + (i % 2 ? 6 : -6), 2048 + sign * 32,
                             Pixel(128 + seq), true};
            } else {
                points[i] = {1952 + 16 * std::abs(12 - seq % 24), 2048, Pixel(8192 + 64 * seq), true};
            }
            // At a real tip, pressure increases within each stroke. The
            // two short strokes are disjoint, so read their base up front.
            const std::uint64_t base = offset ? ink.alpha(points[i].x, points[i].y) : 0u;
            const auto delta = (65535 - base) * points[i].pressure;
            expected[i] = Pixel(base + (delta + 32767) / 65535);
        }
        for (std::size_t i = 0; i < points.size(); ++i) {
            stroke.measure(frame, [&] {
                dirty[i] = pen.append(points[i]);
                return std::size_t{0};
            });
            if (dirty[i].empty() || ink.alpha(points[i].x, points[i].y) != expected[i]) ++missing;
            peak_saved = std::max(peak_saved, pen.saved_tile_count());
            if (offset && i % 2) pen.finish();
        }

        // Rotate execution order. Each path owns its persistent output.
        for (std::size_t turn = 0; turn < 3; ++turn) {
            const auto path = (frame + turn) % 3;
            if (path == 0) batch.measure(frame, [&] {
                auto scratch = dirty;
                return sparse.update_sparse({}, scratch, screen).pixels;
            });
            if (path == 1) separate.measure(frame, [&] {
                std::size_t writes = 0;
                for (auto b : dirty) writes += area(single.update({}, b, screen));
                return writes;
            });
            if (path == 2) merged.measure(frame, [&] {
                Bounds hull{};
                for (auto b : dirty) hull.include(b);
                return area(box.update({}, hull, screen));
            });
        }
        CHECK(batched == individual && batched == enclosed);
        std::size_t index = 0;
        for (int y = screen.top; y < screen.bottom; ++y)
            for (int x = screen.left; x < screen.right; ++x)
                CHECK(batched[index++] == doc.sample_gray(x, y));
    }
    CHECK(missing == 0 && batch.writes <= separate.writes && batch.writes <= merged.writes);
    if (offset > width / 2 + 16 + 6) CHECK(batch.writes == 0 && merged.writes > 0);
    const auto tiles = fixed_tiles + ink.tile_count(); // no tile deletions in this replay
    const auto report = [&](std::string_view stage, Timings& times) {
        std::cout << name << ',' << frames << ',' << frames * 4 << ',' << missing << ',' << tiles
                  << ',' << peak_saved << ',' << (tiles + peak_saved) * Canvas::tile_bytes();
        times.print(stage);
    };
    report("stroke", stroke);
    report("sparse", batch);
    report("individual", separate);
    report("box", merged);
}

} // namespace
} // namespace slopigment::studio::rendering

int main(int argc, char** argv) {
    using namespace slopigment::studio::rendering;
    try {
        if (argc == 2 && std::string_view(argv[1]) == "--benchmark") {
            std::cout << std::fixed << std::setprecision(3)
                      << "case,frames,contacts,missing,tiles,saved_peak,tile_payload_bytes,"
                         "stage,writes,p50_us,p95_us,max_us\n";
            benchmark("continuous", 0);
            benchmark("separated", 96);
            benchmark("edge", 136);
            benchmark("outside", 1888);
            return 0;
        }
        if (argc != 1) {
            std::cerr << "usage: test_rendering [--benchmark]\n";
            return 2;
        }
        clipping_and_storage();
        sparse_corner();
        layer_tiles();
        preview_levels();
        preview_and_cancel();
        viewport_coordinates();
        viewport_validation();
        projected_tiles();
        incremental_views();
        sparse_memory_and_rollback();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    std::cout << "PASS gray16, clipping, stride, preview, rollback, viewport, DPI and sparse updates\n";
}
