// SPDX-License-Identifier: Apache-2.0
#include "modules/sprite/module.hpp"
#include "test_support.hpp"
#include <algorithm>
#include <array>
#include <climits>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <set>
#include <string_view>
#include <utility>
#include <vector>

namespace {
using namespace slopigment;
using namespace slopigment::studio;
using namespace slopigment::studio::sprite;

constexpr Rgba red{255, 0, 0, 128};
constexpr Rgba blue{0, 0, 255, 255};
constexpr std::array colors{blue, red, red, Rgba{255, 0, 0, 255}};

Cell first(const Document& d) {
    return {d.frames().front().id, d.layers().front().id};
}

template<class Error>
bool fails(auto operation) {
    try { operation(); }
    catch (const Error&) { return true; }
    return false;
}

std::vector<Index> pixels(const Document& d) {
    std::vector<Index> result;
    for (auto frame : d.frames())
        for (auto layer : d.layers())
            for (int y = 0; y < d.height(); ++y)
                for (int x = 0; x < d.width(); ++x)
                    result.push_back(d.pixel({frame.id, layer.id}, x, y));
    return result;
}

void dimensions_and_indices() {
    constexpr int m = Document::max_side;
    for (int bad : {INT_MIN, -1, 0, m + 1, INT_MAX}) {
        CHECK(rejects([&] { Document d(bad, 1); }));
        CHECK(rejects([&] { Document d(1, bad); }));
    }
    for (auto [w, h] : {std::pair{1, 1}, {m, 1}, {1, m}, {257, 129}, {m, m}}) {
        Document d(w, h);
        const auto cell = first(d);
        CHECK(d.width() == w && d.height() == h && !d.tile_count());
        for (int y : {0, h - 1}) for (int x : {0, w - 1}) {
            d.pen(cell, x, y, 1);
            CHECK(d.pixel(cell, x, y) == 1);
            if (w > 2) CHECK(d.pixel(cell, x ? x - 1 : x + 1, y) == 0);
            if (h > 2) CHECK(d.pixel(cell, x, y ? y - 1 : y + 1) == 0);
        }
        CHECK(d.tile_count() == (w == 1 ? 1u : 2u) * (h == 1 ? 1u : 2u));
        const auto revision = d.revision();
        for (int bad : {INT_MIN, -1, w, INT_MAX}) {
            CHECK(rejects([&] { d.pen(cell, bad, 0, 1); }));
            CHECK(rejects([&] { (void)d.pixel(cell, bad, 0); }));
        }
        CHECK(rejects([&] { d.erase(cell, 0, h); }));
        CHECK(rejects([&] { (void)d.composite(cell.frame, 0, -1); }));
        CHECK(rejects([&] { d.pen({cell.layer, cell.frame}, 0, 0, 1); }));
        CHECK(rejects([&] { d.remove_frame(cell.frame); }));
        CHECK(rejects([&] { d.remove_layer(cell.layer); }));
        CHECK(d.revision() == revision && !d.drawing());
    }

    CHECK(rejects([] { Document d(1, 1, {}, 0); }));
    std::array<Rgba, 257> too_many{};
    CHECK(rejects([&] { Document d(1, 1, too_many, 0); }));
    CHECK(rejects([] { Document d(1, 1, colors, -1); }));
    CHECK(rejects([] { Document d(1, 1, colors, 4); }));
    Document d(1, 1, std::array{blue}, 0);
    for (int i = 1; i < 256; ++i) CHECK(d.add_color(red) == i);
    d.pen(first(d), 0, 0, 255);
    CHECK(d.pixel(first(d), 0, 0) == 255 && d.composite(first(d).frame, 0, 0) == red);
    const auto rev = d.revision();
    CHECK(fails<std::length_error>([&] { d.add_color(blue); }));
    for (int bad : {-1, 256, INT_MAX}) {
        CHECK(rejects([&] { d.set_color(bad, blue); }));
        CHECK(rejects([&] { d.pen(first(d), 0, 0, bad); }));
    }
    CHECK(d.revision() == rev && d.palette().size() == Document::max_colors);
    CHECK(d.undo_count() == Document::max_history);
    while (d.undo()) {}
    CHECK(d.redo_count() == Document::max_history);
    while (d.redo()) {}
    CHECK(d.pixel(first(d), 0, 0) == 255);
}

void shared_palette() {
    Document d(80, 48, colors, 3, 73);
    const auto [a, lower] = first(d);
    const auto b = d.add_frame(141);
    const auto upper = d.add_layer();
    const std::array cells{Cell{a, lower}, Cell{a, upper}, Cell{b, lower}, Cell{b, upper}};
    const auto blank = pixels(d);
    CHECK(std::ranges::all_of(blank, [](Index x) { return x == 3; }));
    for (Cell cell : cells) {
        d.pen(cell, 32, 31, 1);
        CHECK(d.pixel(cell, 32, 31) == 1 && d.composite(cell.frame, 32, 31) == red);
        const auto changed = d.pen(cell, 32, 31, 2);
        CHECK(changed.left == 32 && changed.top == 31 && changed.right == 33 && changed.bottom == 32);
        const auto rev = d.revision();
        CHECK(d.pen(cell, 32, 31, 2).empty() && d.revision() == rev);
        CHECK(d.pixel(cell, 32, 31) == 2 && d.composite(cell.frame, 32, 31) == red);
        CHECK(std::ranges::count(pixels(d), 2) == 1);
        d.erase(cell, 32, 31);
        CHECK(pixels(d) == blank && d.tile_count() == 0);
        CHECK(d.composite(cell.frame, 32, 31) == Rgba{});
        CHECK(d.transparent_index() == 3 && std::ranges::equal(d.palette(), colors));
    }
    int x = 0;
    for (Cell cell : cells) {
        d.pen(cell, x, 1, 1);
        d.pen(cell, x++, 2, 2);
    }
    const auto before = pixels(d);
    d.set_color(2, blue);
    CHECK(pixels(d) == before);
    x = 0;
    for (Cell cell : cells) {
        CHECK(d.composite(cell.frame, x, 1) == red);
        CHECK(d.composite(cell.frame, x++, 2) == blue);
    }
    CHECK(d.undo() && std::ranges::equal(d.palette(), colors) && pixels(d) == before);
    CHECK(d.redo() && d.palette()[2] == blue);
    const auto invisible = d.add_color({7, 8, 9, 0});
    d.pen(first(d), 0, 0, invisible);
    CHECK(d.composite(a, 0, 0) == Rgba{} && d.pixel(first(d), 0, 0) == invisible);
    d.set_color(invisible, blue);
    CHECK(d.composite(a, 0, 0) == blue);
}

void layers_and_frames() {
    Document d(35, 17, colors, 3, 81);
    const auto [a, lower] = first(d);
    const auto upper = d.add_layer();
    d.pen({a, lower}, 31, 4, 0);
    d.pen({a, upper}, 31, 4, 1);
    CHECK(d.composite(a, 31, 4) == Rgba{128, 0, 127, 255});
    d.set_visible(upper, false);
    CHECK(d.composite(a, 31, 4) == blue && d.pixel({a, upper}, 31, 4) == 1);
    d.set_visible(upper, true);
    d.move_layer(upper, 0);
    CHECK(d.layers()[0].id == upper && d.composite(a, 31, 4) == blue);
    CHECK(d.undo() && d.layers()[1].id == upper);
    d.set_locked(upper, true);
    CHECK(fails<std::logic_error>([&] { d.pen({a, upper}, 1, 1, 0); }));
    CHECK(fails<std::logic_error>([&] { d.remove_layer(upper); }));
    const auto blank = d.add_frame(23);
    const auto copy = d.duplicate_frame(a);
    CHECK(d.frames()[1] == Frame{copy, 81} && d.frames()[2].id == blank);
    CHECK(fails<std::logic_error>([&] { d.remove_frame(a); }));
    for (auto layer : d.layers()) for (int y = 0; y < d.height(); ++y)
        for (int x = 0; x < d.width(); ++x) {
            CHECK(d.pixel({copy, layer.id}, x, y) == d.pixel({a, layer.id}, x, y));
            CHECK(d.pixel({blank, layer.id}, x, y) == 3);
        }
    d.set_locked(upper, false);
    d.pen({copy, lower}, 31, 4, 1);
    CHECK(d.composite(copy, 31, 4) == Rgba{255, 0, 0, 192});
    CHECK(d.pixel({a, lower}, 31, 4) == 0);
    const auto all = pixels(d);
    d.remove_layer(upper);
    d.remove_frame(copy);
    CHECK(d.tile_count() == 1 && d.layers().size() == 1 && d.frames().size() == 2);
    CHECK(rejects([&] { (void)d.pixel({a, upper}, 0, 0); }));
    CHECK(rejects([&] { (void)d.pixel({copy, lower}, 0, 0); }));
    CHECK(d.undo() && d.undo() && pixels(d) == all);
    CHECK(d.redo() && d.redo() && d.tile_count() == 1);
    CHECK(d.undo() && d.undo() && pixels(d) == all);
    CHECK(d.add_layer() != upper && !d.redo());

    // A known translation should cancel exactly, even across a tile boundary.
    d.erase({copy, lower}, 31, 4);
    d.pen({copy, lower}, 32, 4, 0);
    const auto differences = [&] {
        int count = 0;
        for (int y = 0; y < d.height(); ++y) for (int x = 0; x < d.width(); ++x) {
            const auto expected = x == 0 ? 3 : d.pixel({a, lower}, x - 1, y);
            count += expected != d.pixel({copy, lower}, x, y);
        }
        return count;
    };
    CHECK(differences() == 0);
    d.pen({copy, lower}, 6, 7, 1);
    CHECK(differences() == 1);
}

void timeline_and_limits() {
    constexpr auto limit = Document::max_duration_ms;
    Document d(1, 1, colors, 3, 1);
    const auto a = first(d).frame;
    const auto b = d.add_frame(83);
    const auto c = d.add_frame(167);
    CHECK(d.total_duration_ms() == 251);
    for (std::uint64_t t = 0; t < 3 * 251; ++t) {
        const auto phase = t % 251;
        CHECK(d.frame_at_time(t) == (phase == 0 ? a : phase < 84 ? b : c));
    }
    d.move_frame(c, 0);
    d.set_duration(b, limit);
    CHECK(d.frames()[0] == Frame{c, 167} && d.frames()[1] == Frame{a, 1});
    CHECK(d.total_duration_ms() == 168u + limit);
    CHECK(d.frame_at_time(166) == c && d.frame_at_time(167) == a && d.frame_at_time(168) == b);
    CHECK(d.frame_at_time(d.total_duration_ms()) == c);
    const auto revision = d.revision();
    for (std::int64_t bad : std::array{std::int64_t{-1}, std::int64_t{0}, limit + 1,
                                        std::numeric_limits<std::int64_t>::max()}) {
        CHECK(rejects([&] { Document invalid(1, 1, colors, 0, bad); }));
        CHECK(rejects([&] { d.set_duration(b, bad); }));
        CHECK(rejects([&] { d.add_frame(bad); }));
    }
    CHECK(rejects([&] { d.move_frame(a, d.frames().size()); }));
    CHECK(rejects([&] { d.move_layer(first(d).layer, d.layers().size()); }));
    CHECK(rejects([&] { d.duplicate_frame(0); }));
    CHECK(d.revision() == revision && d.total_duration_ms() == 168u + limit);

    Document sequence(1, 1, colors, 3, 2);
    const auto original = first(sequence);
    sequence.pen(original, 0, 0, 0);
    sequence.add_frame(1);
    const auto next = sequence.add_frame(2);
    sequence.pen({next, original.layer}, 0, 0, 1);
    const auto hold = sequence.duplicate_frame(next);
    sequence.set_duration(hold, 1);
    constexpr std::array expected{0, 0, 3, 1, 1, 1};
    for (std::size_t t = 0; t < expected.size(); ++t)
        CHECK(sequence.pixel({sequence.frame_at_time(t), original.layer}, 0, 0) == expected[t]);
    CHECK(sequence.frame_at_time(6, Playback::Once) == hold);
    CHECK(sequence.frame_at_time(6, Playback::Loop) == original.frame);
    CHECK(sequence.frame_at_time(UINT64_MAX, Playback::Once) == hold);

    Document full(Document::max_side, Document::max_side, colors, 3, limit);
    while (full.layers().size() < Document::max_layers) full.add_layer();
    while (full.frames().size() < Document::max_frames) full.add_frame(limit);
    const auto rev = full.revision();
    CHECK(fails<std::length_error>([&] { full.add_layer(); }));
    CHECK(fails<std::length_error>([&] { full.add_frame(1); }));
    CHECK(fails<std::length_error>([&] { full.duplicate_frame(first(full).frame); }));
    CHECK(full.revision() == rev && !full.tile_count());
    constexpr std::uint64_t last = std::numeric_limits<std::uint64_t>::max();
    CHECK(full.total_duration_ms() == static_cast<std::uint64_t>(limit) * Document::max_frames);
    CHECK(full.frame_at_time(last) == full.frames()[(last / limit) % Document::max_frames].id);
    const auto old = full.frames().back().id;
    CHECK(full.undo() && full.add_frame(1) != old && !full.redo());
    CHECK(rejects([&] { (void)full.composite(old, 0, 0); }));
    const auto latest = full.frames().back().id;
    full.move_frame(latest, 0);
    CHECK(full.frame_at_time(0) == latest && full.frame_at_time(1) == full.frames()[1].id);
    full.pen(first(full), 0, 0, 1);
    CHECK(full.composite(latest, 0, 0) == red && full.undo() && !full.tile_count());
}

// Independent reference: minimize perpendicular error at each major-axis
// coordinate, visiting minor coordinates from low to high to break ties.
bool on_segment(int x, int y, int x0, int y0, int x1, int y1) {
    if (std::abs(y1 - y0) > std::abs(x1 - x0))
        return on_segment(y, x, y0, x0, y1, x1);
    if (x < std::min(x0, x1) || x > std::max(x0, x1)) return false;
    int best = INT_MAX, row = 0;
    for (int i = std::min(y0, y1); i <= std::max(y0, y1); ++i) {
        const int error = std::abs((x - x0) * (y1 - y0) - (i - y0) * (x1 - x0));
        if (error < best) {
            best = error;
            row = i;
        }
    }
    return y == row;
}

void exact_lines() {
    Document d(7, 5);
    const auto cell = first(d);
    int cases = 0;
    for (int y0 = -2; y0 <= 6; ++y0) for (int x0 = -2; x0 <= 8; ++x0)
        for (int y1 = -2; y1 <= 6; ++y1) for (int x1 = -2; x1 <= 8; ++x1) {
            d.ink(cell, 1, {Event::Begin, 7, {x0, y0, 1, true}});
            d.ink(cell, 1, {Event::Move, 7, {x1, y1, 65535, true}});
            Bounds expected{};
            for (int y = 0; y < d.height(); ++y) for (int x = 0; x < d.width(); ++x) {
                const bool hit = on_segment(x, y, x0, y0, x1, y1);
                CHECK(d.pixel(cell, x, y) == hit);
                if (hit) expected.include({x, y, x + 1, y + 1});
            }
            const auto b = d.ink(cell, 1, {Event::Cancel, 7, {}});
            CHECK(b.left == expected.left && b.top == expected.top &&
                  b.right == expected.right && b.bottom == expected.bottom);
            CHECK(!d.drawing() && !d.tile_count() && !d.revision() && !d.undo_count());
            ++cases;
        }
    CHECK(cases == 9801);
    for (int end : {INT_MIN, INT_MAX}) {
        const int start = end == INT_MIN ? INT_MAX : INT_MIN;
        d.ink(cell, 1, {Event::Begin, 7, {start, start, 1, true}});
        d.ink(cell, 1, {Event::Move, 7, {end, end, 1, true}});
        for (int y = 0; y < d.height(); ++y) for (int x = 0; x < d.width(); ++x)
            CHECK(d.pixel(cell, x, y) == (x == y));
        d.ink(cell, 1, {Event::Cancel, 7, {}});
    }
    d.ink(cell, 1, {Event::Begin, 7, {0, 1, 1, true}});
    d.ink(cell, 1, {Event::Move, 7, {2, -1, 1, true}});
    d.ink(cell, 1, {Event::Move, 7, {4, 1, 1, true}});
    for (int y = 0; y < d.height(); ++y) for (int x = 0; x < d.width(); ++x)
        CHECK(d.pixel(cell, x, y) == ((y == 1 && (x == 0 || x == 4)) ||
                                     (y == 0 && (x == 1 || x == 3))));
    d.ink(cell, 1, {Event::Cancel, 7, {}});
    CHECK(d.tile_count() == 0);
}

void pen_transaction() {
    Document d(97, 5, colors, 3);
    const auto cell = first(d);
    const Cell other{d.add_frame(1), d.add_layer()};
    d.pen(cell, 1, 2, 0);
    d.pen(other, 3, 4, 2);
    CHECK(d.undo());
    const auto before = pixels(d);
    const auto revision = d.revision();
    const auto commands = d.undo_count();
    const auto event = [&](Event type, Sample sample = {}) {
        return d.ink(cell, 1, {type, 8, sample});
    };
    event(Event::Begin, {2, 2, 65535, false});
    event(Event::Move, {3, 2, 65535, true});
    CHECK(!d.drawing() && pixels(d) == before);
    event(Event::Begin, {1, 2, 0, true});
    event(Event::End, {8, 2, 65535, true});
    CHECK(d.revision() == revision && d.redo_count() == 1);

    std::vector<Index> painted;
    for (auto end : {Event::Cancel, Event::End}) {
        event(Event::Begin, {0, 2, 0, true});
        CHECK(d.drawing() && pixels(d) == before);
        CHECK(fails<std::logic_error>([&] { d.set_color(1, blue); }));
        CHECK(fails<std::logic_error>([&] { d.undo(); }));
        CHECK(fails<std::logic_error>([&] { d.redo(); }));
        CHECK(fails<std::logic_error>([&] { d.pen(other, 0, 0, 1); }));
        CHECK(fails<std::logic_error>([&] { d.add_frame(1); }));
        event(Event::Move, {1, 2, 1, true});
        CHECK(d.composite(cell.frame, 1, 2) == red);
        for (auto action : {Event::Begin, Event::Move, Event::End, Event::Cancel})
            CHECK(d.ink(other, 2, {action, 9, {90, 0, 65535, true}}).empty());
        d.ink(other, 2, {Event::Move, 8, {33, 2, 65535, true}});
        event(Event::Move, {50, 2, 0, true});
        event(Event::Move, {70, 2, 1, true});
        event(Event::Move, {72, 2, 65535, false});
        event(Event::Move, {96, 2, 123, true});
        event(Event::Move, {9, 2, 0, true});
        event(Event::Move, {1, 2, 1, true});
        CHECK(d.tile_count() == 4 && d.drawing() && d.revision() == revision);
        for (int y = 0; y < d.height(); ++y) for (int x = 0; x < d.width(); ++x) {
            const bool hit = y == 2 && ((1 <= x && x <= 33) || x == 70 || x == 96);
            CHECK(d.pixel(cell, x, y) == (hit ? 1 : 3));
            CHECK(d.pixel(other, x, y) == 3);
        }
        painted = pixels(d);
        const auto bounds = event(end);
        CHECK(!d.drawing() && bounds.left == 1 && bounds.right == 97 &&
              bounds.top == 2 && bounds.bottom == 3);
        if (end == Event::Cancel) {
            CHECK(d.revision() == revision && d.undo_count() == commands && d.redo_count() == 1);
            CHECK(d.tile_count() == 1 && pixels(d) == before);
        }
    }
    CHECK(pixels(d) == painted && d.revision() == revision + 1);
    CHECK(d.undo_count() == commands + 1 && !d.redo());
    CHECK(d.undo() && pixels(d) == before && d.tile_count() == 1);
    CHECK(d.redo() && pixels(d) == painted && d.tile_count() == 4);
    CHECK(d.revision() == revision + 3);
    d.ink(cell, 3, {Event::Begin, 2, {0, 2, 1, true}});
    d.ink(cell, 3, {Event::Move, 2, {96, 2, 1, true}});
    CHECK(!d.tile_count());
    d.ink(cell, 3, {Event::End, 2, {}});
    CHECK(!d.tile_count() && d.undo() && pixels(d) == painted && d.redo() && !d.tile_count());
}

void same_art(const Document& a, const Document& b) {
    CHECK(a.width() == b.width() && a.height() == b.height());
    CHECK(a.transparent_index() == b.transparent_index());
    CHECK(std::ranges::equal(a.palette(), b.palette()));
    CHECK(std::ranges::equal(a.layers(), b.layers()));
    CHECK(std::ranges::equal(a.frames(), b.frames()));
    CHECK(a.holds() == b.holds());
    CHECK(a.tile_count() == b.tile_count() && pixels(a) == pixels(b));
    for (auto frame : a.frames()) {
        CHECK(a.frame_locked(frame.id) == b.frame_locked(frame.id));
        for (auto layer : a.layers()) {
            const Cell cell{frame.id, layer.id};
            CHECK(a.cell_source(cell) == b.cell_source(cell));
        }
        CHECK(a.preview(frame.id, a.width(), a.height()) ==
              b.preview(frame.id, b.width(), b.height()));
    }
}

void onion_display() {
    Document d(4, 4, colors, 3);
    const auto [a, layer] = first(d);
    const auto b = d.add_frame(27);
    const auto c = d.add_frame(42);
    const auto hidden = d.add_layer();
    const auto clear = d.add_color({3, 9, 5, 0});
    d.set_visible(hidden, false);
    const OnionSkin skin{{255, 0, 0, 128}, {0, 0, 255, 128}};
    for (int y = 0; y < 3; ++y) {
        const auto id = d.frames()[static_cast<std::size_t>(y)].id;
        for (int x = 0; x < 4; ++x) {
            d.pen({id, layer}, x, y, std::array{1, 2, 3, 1}[static_cast<std::size_t>(x)]);
            d.pen({id, hidden}, x, 3, 0);
        }
    }
    d.pen({a, layer}, 0, 3, clear);
    d.pen({a, layer}, 1, 3, 0);
    d.pen({b, layer}, 1, 3, 0);
    d.pen({a, layer}, 2, 3, 0);
    d.pen({c, layer}, 2, 3, 0);
    d.pen({b, layer}, 3, 3, 1);
    d.pen({c, layer}, 3, 3, 0);
    d.pen({c, layer}, 0, 3, 1);
    CHECK(d.undo());
    const auto before = d.save();
    const auto normal = d.preview(b, 4, 4);
    const auto ghost = d.preview(b, 4, 4, skin);
    const auto undo = d.undo_count();
    for (int y = 0; y < 4; ++y) for (int x = 0; x < 4; ++x) {
        const auto i = static_cast<std::size_t>(y * 4 + x);
        CHECK(ghost[i] == d.onion_skin(b, x, y, skin));
        CHECK(normal[i] == d.composite(b, x, y));
        CHECK(normal[i] == d.onion_skin(b, x, y, {{}, {}}));
        if (y < 3) {
            const Rgba expected = x == 2 ? Rgba{} : y == 0 ? Rgba{255, 0, 0, 64} :
                y == 1 ? red : Rgba{0, 0, 255, 64};
            CHECK(ghost[i] == expected);
        }
    }
    CHECK(ghost[12] == Rgba{} && ghost[13] == blue);
    CHECK(ghost[14] == Rgba{85, 0, 170, 192});
    CHECK(ghost[15] == Rgba{170, 0, 85, 192});
    CHECK(d.onion_skin(a, 0, 2, skin) == Rgba{} && d.onion_skin(c, 0, 0, skin) == Rgba{});
    CHECK(d.onion_skin(b, 0, 2, {skin.previous, {}}) == Rgba{});
    CHECK(d.save() == before && d.undo_count() == undo && d.redo_count() == 1);
    CHECK(d.timeline({Event::Begin, 3, {c, 0, 48}}));
    CHECK(d.onion_skin(b, 0, 2, skin) == Rgba{});
    CHECK(d.timeline({Event::Cancel, 3}) && d.save() == before);
    d.ink({b, layer}, 0, {Event::Begin, 4, {1, 0, 1, true}});
    CHECK(d.onion_skin(b, 1, 0, skin) == blue);
    d.ink({}, 0, {Event::Cancel, 4});
    CHECK(d.preview(b, 4, 4) == normal && d.save() == before);
    CHECK(rejects([&] { (void)d.onion_skin(0, 0, 0); }));
    CHECK(rejects([&] { (void)d.preview(a, 0, 3); }));
    CHECK(fails<std::length_error>([&] { (void)d.preview(a, 4097, 4096); }));
}

void preview_parity() {
    Document d(70, 65, colors, 3);
    const auto [a, base] = first(d);
    const auto b = d.add_frame(40);
    d.add_frame(70);
    const auto top = d.add_layer(), hidden = d.add_layer();
    d.set_visible(hidden, false);
    d.add_color({2, 7, 27, 0});
    d.add_color({26, 91, 223, 93});
    d.pen({a, base}, 31, 31, 1);
    d.pen({a, base}, 32, 31, 2);
    d.pen({a, base}, 69, 64, 0);
    const Cell held{b, base};
    d.link_cell(held, a);
    for (auto f : d.frames()) {
        for (int y : {0, 31, 32, 33, 63, 64}) for (int x = 0; x < d.width(); ++x) {
            d.pen({f.id, top}, x, y, (static_cast<int>(f.id) + x + 2 * y) % 6);
            d.pen({f.id, hidden}, x, y, 0);
        }
    }
    const auto saved = d.save();
    const auto verify = [&] {
        const auto region = d.indices(held, {1, 1, 70, 65});
        for (int y = 1; y < 65; ++y) for (int x = 1; x < 70; ++x)
            CHECK(region.indices[static_cast<std::size_t>(69 * (y - 1) + x - 1)] == d.pixel(held, x, y));
        for (const auto f : d.frames()) {
            for (auto [w, h] : {std::pair{1, 1}, {70, 65}, {91, 101}, {34, 47}}) {
                const OnionSkin skin{{73, 112, 29, 139}, {221, 121, 199, 187}};
                const auto normal = d.preview(f.id, w, h);
                const auto onion = d.preview(f.id, w, h, skin);
                std::size_t i = 0;
                for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x, ++i) {
                    const auto sx = static_cast<int>((x + 0.5) * d.width() / w);
                    const auto sy = static_cast<int>((y + 0.5) * d.height() / h);
                    CHECK(normal[i] == d.composite(f.id, sx, sy));
                    CHECK(onion[i] == d.onion_skin(f.id, sx, sy, skin));
                }
            }
        }
    };
    verify();
    d.ink(held, 3, {Event::Begin, 7, {31, 31, 1, true}});
    CHECK(d.pixel(held, 31, 31) == 3 && d.pixel({a, base}, 31, 31) == 1);
    verify(); // a staged empty tile must override the populated source
    d.ink({}, 0, {Event::Cancel, 7});
    d.ink(held, 5, {Event::Begin, 7, {25, 5, 1, true}});
    d.ink({}, 0, {Event::Move, 7, {66, 62, 1, true}});
    verify();
    d.ink({}, 0, {Event::Cancel, 7});
    CHECK(d.timeline({Event::Begin, 7, {b, 0, 10}}));
    verify();
    CHECK(d.timeline({Event::Cancel, 7}) && d.save() == saved);

    // A thumbnail can skip entire source tiles on either axis.
    Document sparse(Document::max_side, Document::max_side);
    sparse.pen(first(sparse), Document::max_side / 2, Document::max_side / 2, 1);
    const auto tiny = sparse.preview(first(sparse).frame, 3, 3);
    CHECK(tiny[4].a == 255 && std::ranges::count(tiny, Rgba{}) == 8);
}

void palette_resize_and_recolor() {
    Document d(4, 1, colors, 3);
    const auto cell = first(d);
    d.pen(cell, 0, 0, 1);
    d.pen(cell, 1, 0, 2);
    d.pen(cell, 3, 0, 1);
    const auto original = d.save();
    d.resize(6, 1);
    CHECK(pixels(d) == std::vector<Index>{1, 2, 2, 3, 1, 1});
    CHECK(d.undo() && pixels(d) == std::vector<Index>{1, 2, 3, 1});
    d.resize(3, 1);
    CHECK(pixels(d) == std::vector<Index>{1, 3, 1});
    CHECK(d.undo() && d.redo_count() == 1);
    const auto before = d.save();
    d.resize(4, 1);
    CHECK(rejects([&] { d.resize(0, 1); }));
    CHECK(rejects([&] { d.resize(1, INT_MAX); }));
    CHECK(d.save() == before && d.redo_count() == 1 && d.redo());

    for (bool separate : {true, false}) {
        auto draft = Document::load(original);
        if (!separate) draft->pen(cell, 1, 0, 1);
        draft->resize(8, 2);
        auto reloaded = Document::load(draft->save());
        const auto ids = pixels(*reloaded);
        reloaded->set_color(separate ? 2 : 1, blue);
        int outside = 0;
        for (int y = 0; y < 2; ++y) for (int x = 0; x < 8; ++x) {
            const auto color = reloaded->composite(cell.frame, x, y);
            if (x == 2 || x == 3) CHECK(color == blue);
            else outside += (color != draft->composite(cell.frame, x, y));
        }
        CHECK(outside == (separate ? 0 : 8));
        CHECK(pixels(*reloaded) == ids && reloaded->undo());
        same_art(*draft, *reloaded);
    }
}

void sparse_resize() {
    Document d(35, 33, colors, 3, 9);
    const auto [a, lower] = first(d);
    const auto b = d.add_frame(12);
    const auto upper = d.add_layer();
    d.set_visible(upper, false);
    d.add_color({1, 2, 3, 0});
    for (auto frame : d.frames()) for (auto layer : d.layers()) {
        if (frame.id == b && layer.id == lower) continue;
        for (int y = 0; y < d.height(); ++y) for (int x = 0; x < d.width(); ++x)
            d.pen({frame.id, layer.id}, x, y, (x + 2 * y + (layer.id == lower) + (frame.id == a)) % 5);
    }
    d.link_cell({b, lower}, a);
    const auto bytes = d.save();
    for (auto [w, h] : {std::pair{1, 1}, {1, 51}, {47, 1}, {31, 32}, {32, 34}, {67, 70}}) {
        auto resized = Document::load(bytes);
        resized->resize(w, h);
        CHECK(resized->undo_count() == 1 && resized->revision() == d.revision() + 1);
        CHECK(std::ranges::equal(resized->palette(), d.palette()) && resized->transparent_index() == 3);
        CHECK(std::ranges::equal(resized->layers(), d.layers()));
        CHECK(std::ranges::equal(resized->frames(), d.frames()));
        CHECK(resized->cell_source({b, lower}) == a);
        for (auto frame : d.frames()) {
            CHECK(resized->preview(frame.id, w, h) == d.preview(frame.id, w, h));
            for (auto layer : d.layers()) for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
                const Cell cell{frame.id, layer.id};
                const int sx = static_cast<int>((x + 0.5) * d.width() / w);
                const int sy = static_cast<int>((y + 0.5) * d.height() / h);
                CHECK(resized->pixel(cell, x, y) == d.pixel(cell, sx, sy));
            }
        }
        auto after = Document::load(resized->save());
        CHECK(resized->undo());
        same_art(*resized, d);
        CHECK(resized->redo());
        same_art(*resized, *after);
    }
    d.set_locked(upper, true);
    CHECK(fails<std::logic_error>([&] { d.resize(5, 7); }));
    CHECK(d.undo());
    d.set_frame_locked(b, true);
    CHECK(fails<std::logic_error>([&] { d.resize(5, 7); }));
    Document large(1, 1);
    large.pen(first(large), 0, 0, 1);
    const auto old = large.save();
    CHECK(fails<std::length_error>([&] { large.resize(Document::max_side, Document::max_side); }));
    CHECK(large.save() == old && large.undo());
    large.resize(Document::max_side, Document::max_side);
    CHECK(!large.tile_count() && large.undo() && large.width() == 1);
}

void all_palette_slots() {
    std::array<Rgba, 256> palette{};
    std::array<Index, 256> row{};
    for (std::size_t i = 0; i < row.size(); ++i) {
        row[i] = static_cast<Index>(i);
        palette[i] = {7, 8, 9, static_cast<Index>(i / 2)};
    }
    palette[207].a = 255;
    Document d(256, 1, palette, 207);
    const auto c = first(d);
    d.put_indices(c, {0, 0, 256, 1}, row);
    const auto held = d.add_frame(9);
    d.link_cell({held, c.layer}, c.frame);
    const auto before = d.save();
    CHECK(d.put_indices({held, c.layer}, {0, 0, 256, 1}, row).empty() && d.save() == before);
    d.ink({held, c.layer}, 1, {Event::Begin, 1, {0, 0, 1, true}});
    CHECK(d.tile_count() == 9 && d.pixel({held, c.layer}, 255, 0) == 255);
    d.ink({}, 0, {Event::End, 1, {}});
    CHECK(d.tile_count() == 16 && d.cell_source({held, c.layer}) == held);
    d.erase({held, c.layer}, 255, 0);
    d.pen(c, 240, 0, 241);
    CHECK(d.pixel(c, 255, 0) == 255 && d.pixel({held, c.layer}, 240, 0) == 240);
    CHECK(d.undo() && d.undo() && d.undo());
    same_art(d, *Document::load(before));
    d.resize(512, 2);
    auto loaded = Document::load(d.save());
    CHECK(loaded->transparent_index() == 207 && std::ranges::equal(loaded->palette(), palette));
    CHECK(loaded->cell_source({held, c.layer}) == c.frame);
    for (auto frame : loaded->frames()) for (int y = 0; y < 2; ++y) for (int x = 0; x < 512; ++x) {
        CHECK(loaded->pixel({frame.id, c.layer}, x, y) == x / 2);
        CHECK(loaded->composite(frame.id, x, y).a == (x / 2 == 207 ? 0 : x / 4));
    }
}

void timeline_parity() {
    Document d(80, 48, colors, 3, 41);
    const auto [a, layer] = first(d);
    const auto b = d.add_frame(62);
    const auto c = d.add_frame(103);
    d.pen({a, layer}, 79, 47, 1);
    d.pen({b, layer}, 33, 45, 2);
    d.pen({c, layer}, 0, 0, 0);
    d.remove_frame(b);
    CHECK(d.undo() && d.redo_count() == 1);
    const auto base = d.save();
    const auto count = d.undo_count();
    auto typed = Document::load(base);
    CHECK(typed->save() == base && !typed->undo_count() && !typed->redo_count());
    const FrameEdit final{b, 2, 75};
    typed->edit_frame(final);
    for (auto end : {Event::Cancel, Event::End}) {
        CHECK(d.timeline({Event::Begin, 9, {b, 1, 62}}));
        CHECK(d.timeline({Event::Move, 9, {b, 0, 5}}));
        CHECK(d.dragging() && d.frame_at_time(4) == b && d.frame_at_time(5) == a);
        CHECK(!d.timeline({Event::Move, 8, final}) && !d.timeline({Event::Cancel, 8}));
        CHECK(!d.timeline({Event::Begin, 9, final}) && !d.timeline({Event::Move, 9, {c, 1, 10}}));
        CHECK(rejects([&] { d.timeline({Event::Move, 9, {b, 1, 0}}); }));
        CHECK(d.frames().front() == Frame{b, 5});
        CHECK(fails<std::logic_error>([&] { d.set_duration(a, 1); }));
        CHECK(fails<std::logic_error>([&] { d.resize(1, 1); }));
        CHECK(fails<std::logic_error>([&] { (void)d.save(); }));
        CHECK(fails<std::logic_error>([&] { d.undo(); }));
        CHECK(d.ink({a, layer}, 1, {Event::Begin, 7, {1, 1, 1, true}}).empty() && !d.drawing());
        CHECK(d.timeline({Event::Move, 9, final}));
        CHECK(d.undo_count() == count && d.redo_count() == 1);
        same_art(d, *typed);
        CHECK(d.timeline({end, 9}) && !d.dragging());
        CHECK(!d.timeline({end, 9}));
        if (end == Event::Cancel) CHECK(d.save() == base && d.redo_count() == 1);
    }
    CHECK(d.save() == typed->save() && d.undo_count() == count + 1 && !d.redo());
    CHECK(d.total_duration_ms() == 219 && d.frame_at_time(143) == c &&
          d.frame_at_time(144) == b && d.frame_at_time(219) == a);
    CHECK(d.undo() && typed->undo() && d.save() == typed->save());
    CHECK(d.timeline({Event::Begin, 9, {b, 0, 42}}));
    CHECK(d.timeline({Event::Move, 9, {b, 1, 62}}));
    CHECK(d.timeline({Event::End, 9}) && d.redo_count() == 1);
    CHECK(d.redo() && typed->redo() && d.save() == typed->save());
    const auto stable = d.save();
    d.ink({a, layer}, 1, {Event::Begin, 11, {4, 4, 55, true}});
    CHECK(!d.timeline({Event::Begin, 11, final}));
    CHECK(fails<std::logic_error>([&] { d.edit_frame(final); }));
    CHECK(fails<std::logic_error>([&] { d.resize(10, 10); }));
    CHECK(fails<std::logic_error>([&] { (void)d.save(); }));
    d.ink({}, 0, {Event::Cancel, 11});
    CHECK(d.save() == stable);
    auto reopened = Document::load(stable);
    reopened->set_duration(b, 16);
    reopened->ink({b, layer}, 1, {Event::Begin, 1, {33, 45, 1, true}});
    reopened->ink({}, 0, {Event::End, 1});
    d.set_duration(b, 16);
    d.pen({b, layer}, 33, 45, 1);
    CHECK(reopened->save() == d.save());
    same_art(d, *Document::load(reopened->save()));
}

void interval_holds() {
    Document d(37, 2, colors, 3, 41);
    const auto lower = first(d).layer;
    const auto hidden = d.add_layer();
    d.set_visible(hidden, false);
    for (int i = 1; i < 24; ++i) d.add_frame((i + 1) * 1000 / 24 - i * 1000 / 24);
    const auto id = [&](std::size_t n) { return d.frames()[n - 1].id; };
    d.pen({id(1), lower}, 33, 0, 1);
    d.pen({id(1), lower}, 1, 1, 0);
    for (auto i : {5u, 6u, 11u, 24u}) d.link_cell({id(i), lower}, id(1));
    d.pen({id(8), lower}, 11, 1, 1);
    d.pen({id(12), lower}, 7, 1, 0);
    d.pen({id(7), hidden}, 0, 0, 2);
    for (auto i : {5u, 8u, 12u}) d.set_frame_locked(id(i), true);
    const auto before = d.save();
    const auto count = d.undo_count();
    const auto change = [&](std::span<const PixelEdit> edits, std::span<const Exposure> times = {}) {
        return d.edit_interval(lower, id(5), id(12), edits, times);
    };
    const PixelEdit point{id(6), 33, 0, 2};
    for (auto i : {1u, 5u, 8u, 12u, 24u}) {
        CHECK(fails<std::logic_error>([&] { change(std::array{point, PixelEdit{id(i), 4, 1, 2}}); }));
    }
    CHECK(rejects([&] { change(std::array{point, point}); }));
    CHECK(rejects([&] { change(std::array{point, PixelEdit{id(10), 1, 0, 4}}); }));
    CHECK(fails<std::logic_error>([&] { d.pen({id(1), lower}, 0, 0, 1); }));
    CHECK(fails<std::logic_error>([&] { d.pen({id(12), lower}, 0, 0, 1); }));
    CHECK(fails<std::logic_error>([&] { d.remove_frame(id(5)); }));
    CHECK(fails<std::logic_error>([&] { d.remove_layer(lower); }));
    CHECK(fails<std::logic_error>([&] { d.set_duration(id(6), 5); }));
    CHECK(fails<std::logic_error>([&] { d.duplicate_frame(id(7)); }));
    CHECK(fails<std::logic_error>([&] { d.move_frame(id(6), 8); }));
    CHECK(fails<std::logic_error>([&] { change({}, std::array{Exposure{id(6), 40}, Exposure{id(9), 44}}); }));
    CHECK(fails<std::logic_error>([&] { change({}, std::array{Exposure{id(6), 1}}); }));
    CHECK(change(std::array{PixelEdit{id(6), 33, 0, 1}}).empty());
    d.ink({id(6), lower}, 2, {Event::Begin, 3, {33, 0, 1, true}});
    CHECK(d.pixel({id(6), lower}, 33, 0) == 2 && d.pixel({id(1), lower}, 33, 0) == 1);
    d.ink({}, 0, {Event::Cancel, 3});
    CHECK(d.save() == before && d.undo_count() == count);

    const auto damage = change(std::array{point, PixelEdit{id(7), 0, 0, 1},
        PixelEdit{id(9), 1, 1, 1}, PixelEdit{id(10), 2, 1, 0}, PixelEdit{id(11), 1, 1, 3}});
    CHECK(damage.left == 0 && damage.top == 0 && damage.right == 34 && damage.bottom == 2);
    CHECK(d.undo_count() == count + 1 && d.total_duration_ms() == 1000);
    const auto saved = d.save();
    const auto original = Document::load(before);
    CHECK(std::ranges::equal(d.frames(), original->frames()));
    CHECK(d.cell_source({id(6), lower}) == id(6) && d.pixel({id(6), lower}, 33, 0) == 2);
    CHECK(d.pixel({id(6), lower}, 1, 1) == 0 && d.pixel({id(11), lower}, 1, 1) == 3);
    for (std::size_t n = 1; n <= 24; ++n) {
        const Cell cell{id(n), lower};
        if (n <= 5 || n == 8 || n >= 12) {
            CHECK(d.cell_source(cell) == original->cell_source(cell));
            CHECK(d.preview(id(n), 37, 2) == original->preview(id(n), 37, 2));
        }
        for (int y = 0; y < 2; ++y) for (int x = 0; x < 37; ++x) {
            if (n <= 5 || n == 8 || n >= 12)
                CHECK(d.pixel(cell, x, y) == original->pixel(cell, x, y));
            CHECK(d.pixel({id(n), hidden}, x, y) == original->pixel({id(n), hidden}, x, y));
        }
        CHECK(d.frame_at_time((n - 1) * 1000 / 24) == id(n));
    }
    CHECK(d.undo());
    same_art(d, *original);
    CHECK(d.redo());
    same_art(d, *Document::load(saved));
    const auto duplicate = d.duplicate_frame(id(24));
    CHECK(d.cell_source({duplicate, lower}) == duplicate && d.pixel({duplicate, lower}, 33, 0) == 1);
    d.link_cell({id(24), lower}, id(24));
    CHECK(d.cell_source({id(24), lower}) == id(24));
    CHECK(d.undo() && d.cell_source({id(24), lower}) == id(1));
}

void retime_and_split() {
    Document d(1, 1, colors, 3, 10);
    const auto [a, layer] = first(d);
    const auto left = d.add_frame(20), x = d.add_frame(30), y = d.add_frame(40);
    const auto right = d.add_frame(50);
    d.add_frame(60);
    d.pen({a, layer}, 0, 0, 1);
    d.link_cell({left, layer}, a);
    d.link_cell({x, layer}, a);
    d.set_frame_locked(left, true);
    d.set_frame_locked(right, true);
    const auto before = d.save();
    d.edit_interval(layer, left, right, std::array{PixelEdit{x, 0, 0, 2}},
                    std::array{Exposure{x, 40}, Exposure{y, 30}});
    CHECK(d.frame_at_time(69) == x && d.frame_at_time(70) == y &&
          d.frame_at_time(99) == y && d.frame_at_time(100) == right);
    CHECK(d.cell_source({left, layer}) == a && d.cell_source({x, layer}) == x);
    CHECK(d.pixel({x, layer}, 0, 0) == 2 && d.pixel({left, layer}, 0, 0) == 1);
    auto saved = Document::load(d.save());
    CHECK(d.undo());
    same_art(d, *Document::load(before));
    CHECK(d.redo());
    same_art(d, *saved);
}

// Alter fields and recompute the check value so the decoder must inspect
// structure, including parts that do not affect the displayed pixels.
void seal(Archive& bytes) {
    std::uint32_t value = 2166136261u;
    for (std::size_t i = 0; i < bytes.size() - 4; ++i) {
        value ^= bytes[i];
        value *= 16777619u;
    }
    for (unsigned i = 0; i != 4; ++i)
        bytes[bytes.size() - 4 + i] = static_cast<std::uint8_t>(value >> (i * 8));
}

void archive_protection() {
    Document d(80, 48, colors, 3, 19);
    const auto [a, lower] = first(d);
    const auto upper = d.add_layer();
    const auto b = d.add_frame(Document::max_duration_ms);
    d.set_visible(upper, false);
    d.move_layer(upper, 0);
    d.move_frame(b, 0);
    d.add_color({1, 3, 5, 0});
    d.add_color({5, 7, 3, 219}); // unused slot
    d.pen({a, lower}, 79, 47, 2);
    d.pen({a, upper}, 79, 47, 4);
    d.link_cell({b, lower}, a);
    d.set_locked(upper, true);
    d.set_frame_locked(b, true);
    const auto retired = d.add_frame(13);
    CHECK(d.undo());
    const auto bytes = d.save();
    auto reopened = Document::load(bytes);
    CHECK(reopened->save() == bytes && reopened->revision() == d.revision());
    same_art(d, *reopened);
    CHECK(reopened->add_frame(1) > retired);
    CHECK(reopened->undo());
    reopened->set_duration(a, 23);
    reopened->set_frame_locked(b, false);
    reopened->pen({b, lower}, 79, 47, 1);
    Archive destination = bytes;
    reopened->save_to(destination, bytes);
    same_art(*reopened, *Document::load(destination));
    const auto recent = destination;
    CHECK(fails<std::logic_error>([&] { reopened->save_to(destination, bytes); }));
    CHECK(fails<std::logic_error>([&] { d.save_to(destination, recent); }));
    CHECK(fails<std::logic_error>([&] { reopened->save_to(destination, destination); }));
    CHECK(fails<std::logic_error>([&] { reopened->save_to(destination, {}); }));
    CHECK(destination == recent);
    Document diverged(2, 2);
    auto other = Document(3, 3).save();
    const auto other_base = other;
    CHECK(fails<std::logic_error>([&] { diverged.save_to(other, other_base); }));
    CHECK(other == other_base);

    Host host(43, Document::load(bytes));
    const auto checked = [&](const Archive& current, const Archive& expected) {
        const std::array<Argument, 2> args{std::span<const Index>{current}, std::span<const Index>{expected}};
        return host.invoke({43, d.revision(), "sprite.save.checked", 1, args}, Access::Save, Origin::Human);
    };
    CHECK(checked(bytes, bytes).status == Status::Blocked);
    const auto independent = bytes;
    CHECK(std::get<Archive>(checked(bytes, independent).value) == bytes);
    const auto invalid = [&](Archive data) {
        const auto copy = data;
        CHECK(rejects([&] { (void)Document::load(data); }));
        CHECK(rejects([&] { d.save_to(data, copy); }));
        const auto result = checked(data, copy);
        CHECK(result.status == Status::Invalid && std::holds_alternative<std::monostate>(result.value));
        CHECK(data == copy);
    };
    invalid({0, 1, 2});
    invalid({'{', '}', '\n'});
    for (std::size_t n = 0; n < bytes.size(); ++n)
        invalid(Archive(bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(n)));
    for (std::size_t n = 0; n < bytes.size(); ++n) {
        auto corrupt = bytes;
        corrupt[n] ^= static_cast<std::uint8_t>(1u << (n % 8));
        invalid(std::move(corrupt));
    }
    auto extra = bytes;
    extra.insert(extra.end() - 4, 0);
    seal(extra);
    invalid(extra);
    constexpr std::size_t layer = 60 + 4 * 6, frame = layer + 2 * 9;
    constexpr std::size_t link = frame + 2 * 13, tile = link + 24;
    CHECK(bytes.size() == tile + 2 * (24 + 1024) + 4);
    const auto alter = [&](std::size_t offset, std::uint8_t value) {
        auto malformed = bytes;
        malformed[offset] = value;
        seal(malformed);
        invalid(std::move(malformed));
    };
    for (auto offset : {0u, 4u, 8u, 20u, 27u, 31u, 35u, 39u, 43u})
        alter(offset, 255);
    alter(12, 0);
    alter(52, 0);
    alter(layer + 8, 4);
    alter(layer + 9, bytes[layer]);
    alter(frame, bytes[layer]);
    alter(frame + 12, 2);
    alter(frame + 13, bytes[frame]);
    alter(frame + 21, 0);
    alter(link + 16, bytes[link]);
    alter(tile, bytes[link]);
    alter(tile + 8, 0);
    alter(tile + 16, 2);
    alter(tile + 24, 255);
    alter(tile + 24 + 31, 0); // right padding
    alter(tile + 24 + 15 * 32 + 15, 3); // empty tile
    CHECK(d.save() == bytes && host.document()->save() == bytes && d.redo_count() == 1);
}

using I = std::int64_t;
using U = std::uint64_t;

void callable_examples() {
    std::set<std::string_view> ids;
    std::set<Status> failures;
    for (const auto& error : errors()) {
        CHECK(failures.insert(error.status).second && !error.id.empty() && !error.guidance_ja.empty());
    }
    CHECK(failures.size() == 8 && !failures.contains(Status::Ok));
    for (const auto& op : operations()) {
        CHECK(op.id.starts_with("sprite.") && ids.insert(op.id).second);
        CHECK(op.version == 1 && !op.purpose_ja.empty());
        std::vector<Argument> args;
        std::set<std::string_view> names;
        for (const auto& field : op.parameters) {
            CHECK(field.required && !field.name.empty() && names.insert(field.name).second && !field.unit.empty());
            const auto fields = field.fields();
            if (std::holds_alternative<std::span<const PixelEdit>>(field.example)) {
                CHECK(fields.size() == 4 && fields[0].name == "frame" && fields[1].name == "x" &&
                      fields[2].name == "y" && fields[3].name == "index");
                CHECK(fields[3].maximum == Document::max_colors - 1);
            } else if (std::holds_alternative<std::span<const Exposure>>(field.example)) {
                CHECK(fields.size() == 2 && fields[1].unit == "ms" &&
                      fields[1].maximum == Document::max_duration_ms);
            } else if (std::holds_alternative<Rgba>(field.example) ||
                       std::holds_alternative<std::span<const Rgba>>(field.example)) {
                CHECK(fields.size() == 4 && fields[3].name == "a" && fields[3].maximum == 255);
            } else CHECK(fields.empty());
            args.push_back(field.example);
        }
        Host host(7);
        U rev = 0;
        CHECK(op.setup.empty() == (op.access == Access::Open));
        for (const auto& step : op.setup) {
            const auto definition = std::ranges::find(operations(), step.operation, &Operation::id);
            CHECK(definition != operations().end() && definition->version == step.version);
            auto prepared = host.invoke({7, rev, step.operation, step.version, step.arguments},
                                        definition->access, Origin::Automation);
            CHECK(prepared.status == Status::Ok);
            rev = prepared.revision;
        }
        const auto before = host.document() ? host.document()->undo_count() : 0;
        CHECK((op.prerequisite() == Prerequisite::EmptyHost) == !host.document());
        CHECK((op.prerequisite() == Prerequisite::MatchingInput) ==
              (host.document() && (host.document()->drawing() || host.document()->dragging())));
        auto extra = args;
        extra.emplace_back(I{1});
        CHECK(host.invoke({7, rev, op.id, op.version, extra}, op.access, Origin::Automation).status
              == Status::Unsupported);
        if (!args.empty()) {
            const auto missing = std::span(args).first(args.size() - 1);
            CHECK(host.invoke({7, rev, op.id, op.version, missing}, op.access, Origin::Automation).status
                  == Status::Unsupported);
        }
        auto bad = args;
        for (auto& value : bad) {
            const auto saved = value;
            if (std::holds_alternative<bool>(value)) value = I{1};
            else value = true;
            CHECK(host.invoke({7, rev, op.id, op.version, bad}, op.access, Origin::Automation).status
                  == Status::Invalid);
            value = saved;
        }
        const Request r{7, rev, op.id, op.version, args};
        const auto wrong = op.access == Access::Read ? Access::Edit : Access::Read;
        CHECK(host.invoke(r, wrong, Origin::Automation).status == Status::Denied);
        CHECK(host.invoke({7, rev, op.id, 2, args}, op.access, Origin::Automation).status == Status::Unsupported);
        const auto result = host.invoke(r, op.access, Origin::Automation);
        CHECK(result.status == Status::Ok && result.revision == host.document()->revision());
        CHECK(result.value.index() == static_cast<std::size_t>(op.output));
        const auto& d = *host.document();
        const bool recorded = op.history == History::Commit || op.history == History::End ||
                              op.history == History::Redo;
        const bool undo = op.history == History::Undo;
        CHECK(result.revision == rev + (recorded || undo));
        CHECK(d.undo_count() + undo == before + recorded);
        CHECK(d.redo_count() == static_cast<std::size_t>(undo));
        if (recorded || undo)
            CHECK(host.invoke(r, op.access, Origin::Automation).status == Status::Stale);
        if (op.output == Output::Flag) CHECK(std::get<bool>(result.value));
        if (op.id == "sprite.interval.edit") {
            CHECK(d.frame_at_time(99) == 5 && d.frame_at_time(100) == 6);
            CHECK(d.cell_source({3, 1}) == 2 && d.cell_source({4, 1}) == 4);
            CHECK(d.pixel({4, 1}, 1, 0) == 2 && d.pixel({2, 1}, 1, 0) == 1);
            CHECK(host.invoke(r, op.access, Origin::Automation).status == Status::Stale);
        }
        if (op.input == InputKind::Timeline && op.history == History::End)
            CHECK(d.frames()[4].id == 7 && d.frames()[5].id == 6);
        if (op.input == InputKind::Timeline && op.history == History::Cancel)
            CHECK(d.frames()[4].id == 6 && d.frames()[5].id == 7);
    }
    CHECK(ids.size() == 42);
}

Reply run(Host& host, std::string_view operation, Access granted,
          std::initializer_list<Argument> args, Origin origin = Origin::Automation) {
    const auto rev = host.document() ? host.document()->revision() : 0;
    return host.invoke({42, rev, operation, 1, args}, granted, origin);
}

void ordered_input() {
    const auto fields = input_order_fields();
    CHECK(fields.size() == 3 && fields[0].name == "session" && fields[1].name == "gesture" &&
          fields[2].name == "sequence");
    const InputOrder first_event{std::get<U>(fields[0].example), std::get<U>(fields[1].example),
                                 std::get<U>(fields[2].example)};
    for (bool ink : {false, true}) for (bool cancel : {false, true}) {
        auto doc = std::make_unique<Document>(8, 2, colors, 3, 21);
        const auto [a, layer] = first(*doc);
        const Cell held{doc->add_frame(62), layer};
        doc->pen({a, layer}, 1, 1, 1);
        doc->link_cell(held, a);
        doc->add_layer();
        CHECK(doc->undo());
        const auto base = doc->save();
        const auto rev = doc->revision();
        const auto count = doc->undo_count();
        Host host(42, std::move(doc), 91);
        const auto& live = *host.document();
        const auto state = [&] { return std::get<State>(run(host, "sprite.state", Access::Read, {}).value); };
        CHECK(state().last_input == InputOrder{91, 0, 0});
        const auto send = [&](std::string_view action, std::initializer_list<Argument> args,
                              InputOrder order, Origin origin = Origin::Human) {
            return host.invoke({42, rev, action, 1, args, order}, Access::Input, origin).status;
        };
        const auto begin = [&](InputOrder stamp) {
            return ink ? send("sprite.ink.begin", {I{9}, held.frame, layer, I{2}, I{1}, I{1}, I{0}, true}, stamp)
                       : send("sprite.timeline.begin", {I{9}, held.frame, I{1}, I{62}}, stamp);
        };
        const auto move = [&](InputOrder stamp, I x) {
            return ink ? send("sprite.ink.move", {I{9}, x, I{1}, I{1}, true}, stamp)
                       : send("sprite.timeline.move", {I{9}, held.frame, I{0}, x}, stamp);
        };
        const auto finish = ink ? "sprite.ink.end" : "sprite.timeline.end";
        const auto discard = ink ? "sprite.ink.cancel" : "sprite.timeline.cancel";
        CHECK(begin({90, 1, 1}) == Status::Stale);
        CHECK(begin({91, 0, 1}) == Status::Invalid);
        CHECK(begin({91, 1, 2}) == Status::Blocked);
        CHECK(begin(first_event) == Status::Ok);
        if (cancel) CHECK(move({91, 1, 2}, 6) == Status::Ok);
        CHECK(send(cancel ? discard : finish, {I{9}}, {91, 1, cancel ? 3u : 2u}) == Status::Ok);
        CHECK(live.save() == base && live.redo_count() == 1);
        CHECK(begin({91, 1, 1}) == Status::Stale);
        CHECK(begin({91, 2, 1}) == Status::Ok);
        CHECK(run(host, discard, Access::Input, {I{9}}, Origin::Human).status == Status::Unsupported);
        CHECK(send(discard, {I{9}}, {91, 2, 2}, Origin::Assistant) == Status::Busy);
        CHECK(send(discard, {I{8}}, {91, 2, 2}) == Status::Busy);
        CHECK(move({91, 1, 2}, 7) == Status::Stale);
        for (auto old : {finish, discard}) CHECK(send(old, {I{9}}, {91, 1, 3}) == Status::Stale);
        CHECK(send(finish, {I{9}}, {91, 2, 4}) == Status::Blocked);
        for (int i = 0; i < 2; ++i) CHECK(move({91, 2, 3}, 5) == Status::Blocked);
        if (!ink) {
            CHECK(send("sprite.timeline.move", {I{9}, a, I{0}, I{8}}, {91, 2, 2}) == Status::Blocked);
        }
        CHECK(state().last_input == InputOrder{91, 2, 1});
        CHECK(state().holds == std::vector<Hold>{{held, a}});
        auto control = Document::load(base);
        same_art(live, *control);
        CHECK(move({91, 2, 2}, 1) == Status::Ok);
        CHECK(move({91, 2, 2}, 7) == Status::Stale);
        CHECK(move({91, 2, 3}, 5) == Status::Ok);
        CHECK(move({91, 2, 2}, 1) == Status::Stale);
        CHECK(live.drawing() == ink && live.dragging() == !ink && live.revision() == rev);
        CHECK(live.undo_count() == count && live.redo_count() == 1);
        if (ink) {
            CHECK(live.pixel(held, 5, 1) == 2 && live.pixel(held, 6, 1) == 3);
            control->put_indices(held, {1, 1, 6, 2}, std::array<Index, 5>{2, 2, 2, 2, 2});
        } else {
            CHECK(live.frames().front() == Frame{held.frame, 5});
            control->edit_frame({held.frame, 0, 5});
        }
        CHECK(send(finish, {I{9}}, {91, 2, 4}) == Status::Ok);
        CHECK(send(finish, {I{9}}, {91, 2, 4}) == Status::Stale);
        CHECK(state().last_input == InputOrder{91, 2, 4});
        CHECK(state().holds.empty() == ink);
        CHECK(live.save() == control->save() && live.undo_count() == count + 1 && !live.redo_count());
        CHECK(run(host, "sprite.undo", Access::Edit, {}).status == Status::Ok);
        same_art(live, *Document::load(base));
        CHECK(run(host, "sprite.redo", Access::Edit, {}).status == Status::Ok);
        same_art(live, *control);
        Host reopened(42, Document::load(base), 92);
        const std::array<Argument, 4> start{I{9}, held.frame, I{1}, I{62}};
        const Request expired{42, rev, "sprite.timeline.begin", 1, start, InputOrder{91, 3, 1}};
        CHECK(reopened.invoke(expired, Access::Input, Origin::Human).status == Status::Stale);
        CHECK(reopened.document()->save() == base);
    }
}

void host_replay() {
    using A = Access;
    constexpr auto human = Origin::Human;
    constexpr auto ai = Origin::Assistant;
    Host pen(42), commands(42);
    for (auto* host : {&pen, &commands}) {
        CHECK(run(*host, "sprite.create", A::Open,
            {I{80}, I{48}, std::span<const Rgba>{colors}, I{3}, I{41}}).status == Status::Ok);
        for (auto ms : {62, 103}) {
            auto r = run(*host, "sprite.frame.add", A::Edit, {I{ms}});
            CHECK(r.status == Status::Ok && std::get<U>(r.value) == (ms == 62 ? 3u : 4u));
        }
    }
    const auto original = pen.document()->save();
    const auto put = [&] {
        CHECK(run(pen, "sprite.ink.begin", A::Input,
                  {I{9}, U{3}, U{1}, I{2}, I{31}, I{5}, I{0}, true}, human).status == Status::Ok);
        CHECK(run(pen, "sprite.ink.move", A::Input,
                  {I{9}, I{32}, I{5}, I{23}, true}, human).status == Status::Ok);
    };
    put();
    CHECK(run(pen, "sprite.ink.cancel", A::Input, {I{9}}, ai).status == Status::Busy);
    CHECK(run(pen, "sprite.ink.cancel", A::Input, {I{8}}, human).status == Status::Busy);
    CHECK(run(pen, "sprite.timeline.cancel", A::Input, {I{9}}, human).status == Status::Busy);
    CHECK(run(pen, "sprite.undo", A::Edit, {}, ai).status == Status::Busy);
    CHECK(run(pen, "sprite.save", A::Save, {}, human).status == Status::Busy);
    CHECK(run(pen, "sprite.ink.cancel", A::Input, {I{9}}, human).status == Status::Ok);
    CHECK(run(pen, "sprite.ink.end", A::Input, {I{9}}, human).status == Status::Blocked);
    CHECK(pen.document()->save() == original);
    put();
    CHECK(run(pen, "sprite.ink.end", A::Input, {I{9}}, human).status == Status::Ok);
    const std::array<Argument, 5> dot{U{3}, U{1}, I{32}, I{5}, I{2}};
    const Request write{42, 2, "sprite.pen", 1, dot};
    CHECK(commands.invoke(write, A::Edit, ai).status == Status::Ok);
    CHECK(commands.invoke(write, A::Edit, ai).status == Status::Stale);
    CHECK(commands.invoke({43, 3, "sprite.pen", 1, dot}, A::Edit, ai).status == Status::Stale);
    CHECK(commands.document()->save() == pen.document()->save());
    CHECK(run(pen, "sprite.timeline.begin", A::Input, {I{9}, U{3}, I{1}, I{62}}, human).status == Status::Ok);
    CHECK(run(pen, "sprite.timeline.move", A::Input, {I{9}, U{3}, I{2}, I{75}}, human).status == Status::Ok);
    CHECK(run(pen, "sprite.timeline.end", A::Input, {I{9}}, human).status == Status::Ok);
    CHECK(run(commands, "sprite.frame.edit", A::Edit, {U{3}, I{2}, I{75}}, ai).status == Status::Ok);
    CHECK(commands.document()->save() == pen.document()->save());
    const auto state = std::get<State>(run(commands, "sprite.state", A::Read, {}).value);
    CHECK(state.total_ms == 219 && state.frames.back() == Frame{3, 75} && state.transparent == 3);
    CHECK(state.undo == 4 && !state.dragging && !state.drawing);
    const auto bytes = std::get<Archive>(run(pen, "sprite.save", A::Save, {}, human).value);
    Host loaded(42);
    CHECK(run(loaded, "sprite.load", A::Open, {std::span<const Index>{bytes}}, ai).status == Status::Ok);
    CHECK(run(loaded, "sprite.load", A::Open, {std::span<const Index>{bytes}}, ai).status == Status::Blocked);
    CHECK(run(loaded, "sprite.resize", A::Edit, {I{160}, I{96}}, ai).status == Status::Ok);
    CHECK(std::get<U>(run(loaded, "sprite.pixel", A::Read, {U{3}, U{1}, I{65}, I{11}}).value) == 2);
    CHECK(run(loaded, "sprite.palette.set", A::Edit, {I{2}, blue}, human).status == Status::Ok);
    CHECK(std::get<Rgba>(run(loaded, "sprite.composite", A::Read, {U{3}, I{65}, I{11}}).value) == blue);
    const auto image = run(loaded, "sprite.preview", A::Read, {U{4}, I{80}, I{48}, Rgba{}, red});
    CHECK(std::get<std::vector<Rgba>>(image.value)[5 * 80 + 32] == red);
    CHECK(std::get<Rgba>(run(loaded, "sprite.onion", A::Read, {U{4}, I{65}, I{11}, Rgba{}, red}).value) == red);
    CHECK(run(loaded, "sprite.undo", A::Edit, {}, ai).status == Status::Ok);
    const auto before = loaded.document()->save();
    CHECK(run(loaded, "sprite.ink.begin", A::Input,
              {I{9}, U{3}, U{1}, I{2}, I{1}, I{1}, I{1}, true, I{45}}).status == Status::Unsupported);
    CHECK(run(loaded, "sprite.ink.begin", A::Input,
              {I{9}, U{3}, U{1}, I{2}, I{1}, I{1}, I{-1}, true}).status == Status::Invalid);
    CHECK(run(loaded, "sprite.frame.duration", A::Edit, {U{3}, I{0}}).status == Status::Invalid);
    CHECK(run(loaded, "sprite.resize", A::Edit, {I{1}, true}).status == Status::Invalid);
    CHECK(run(loaded, "sprite.preview", A::Read,
              {U{3}, I{32768}, I{32768}, Rgba{}, Rgba{}}).status == Status::Limit);
    CHECK(run(loaded, "sprite.unknown", A::Edit, {}).status == Status::Unsupported);
    CHECK(loaded.document()->save() == before && loaded.document()->redo_count() == 1);
    CHECK(run(loaded, "sprite.redo", A::Edit, {}, human).status == Status::Ok);
    same_art(*loaded.document(), *Document::load(loaded.document()->save()));
    const auto current = bytes;
    auto checked = run(loaded, "sprite.save.checked", A::Save,
                       {std::span<const Index>{current}, std::span<const Index>{bytes}});
    CHECK(std::get<Archive>(checked.value) == loaded.document()->save() && current == bytes);
    auto unknown = current;
    unknown.push_back(0);
    CHECK(run(loaded, "sprite.save.checked", A::Save,
              {std::span<const Index>{unknown}, std::span<const Index>{bytes}}).status == Status::Invalid);
    Host retry(42);
    CHECK(run(retry, "sprite.load", A::Open, {std::span<const Index>{unknown}}).status == Status::Invalid);
    CHECK(!retry.document() && unknown.size() == current.size() + 1);
    CHECK(run(retry, "sprite.load", A::Open, {std::span<const Index>{bytes}}).status == Status::Ok);
    CHECK(retry.document()->save() == bytes);
}

void interval_handoff() {
    auto d = std::make_unique<Document>(3, 1, colors, 3, 10);
    const auto [a, layer] = first(*d);
    const auto left = d->add_frame(20), x = d->add_frame(30), y = d->add_frame(40);
    const auto right = d->add_frame(50);
    d->pen({a, layer}, 1, 0, 1);
    d->link_cell({x, layer}, a);
    d->set_frame_locked(left, true);
    d->set_frame_locked(right, true);
    const auto original = d->save();
    const auto rev = d->revision();
    d->ink({y, layer}, 0, {Event::Begin, 9, {2, 0, 1, true}});
    CHECK(rejects([&] { d->ink({}, 0, {static_cast<Event>(99), 9, {}}); }));
    CHECK(fails<std::logic_error>([&] { Host invalid(42, std::move(d)); }));
    CHECK(d && d->drawing() && d->pixel({y, layer}, 2, 0) == 0);
    d->ink({}, 0, {Event::Cancel, 9, {}});

    Host work(42, std::move(d)), draft(42, Document::load(original));
    const std::array changes{PixelEdit{x, 1, 0, 2}};
    const std::array times{Exposure{x, 40}, Exposure{y, 30}};
    const std::array<Argument, 5> args{layer, left, right, std::span<const PixelEdit>{changes},
                                     std::span<const Exposure>{times}};
    Request patch{42, rev, "sprite.interval.edit", 1, args};
    CHECK(draft.invoke(patch, Access::Edit, Origin::Assistant).status == Status::Ok);
    CHECK(draft.document()->cell_source({x, layer}) == x && work.document()->save() == original);
    CHECK(run(work, "sprite.ink.begin", Access::Input,
              {I{11}, y, layer, I{0}, I{2}, I{0}, I{1}, true}, Origin::Human).status == Status::Ok);
    CHECK(work.invoke(patch, Access::Edit, Origin::Assistant).status == Status::Busy);
    CHECK(run(work, "sprite.ink.end", Access::Input, {I{11}}, Origin::Human).status == Status::Ok);
    CHECK(work.invoke(patch, Access::Edit, Origin::Human).status == Status::Stale);
    const auto manual = work.document()->save();
    CHECK(work.document()->pixel({y, layer}, 2, 0) == 0 && work.document()->cell_source({x, layer}) == a);
    Host revised(42, Document::load(manual));
    patch.revision = revised.document()->revision();
    CHECK(revised.invoke(patch, Access::Edit, Origin::Assistant).status == Status::Ok);
    CHECK(work.invoke(patch, Access::Edit, Origin::Human).status == Status::Ok);
    CHECK(work.invoke(patch, Access::Edit, Origin::Human).status == Status::Stale);
    CHECK(work.document()->save() == revised.document()->save());
    CHECK(run(work, "sprite.undo", Access::Edit, {}, Origin::Human).status == Status::Ok);
    same_art(*work.document(), *Document::load(manual));
    CHECK(run(work, "sprite.redo", Access::Edit, {}, Origin::Human).status == Status::Ok);
    same_art(*work.document(), *revised.document());
}

void extend_hold() {
    Document d(5, 2, colors, 3, 41);
    const auto layer = first(d).layer, hidden = d.add_layer();
    d.set_visible(hidden, false);
    std::array<FrameId, 25> id{};
    id[1] = first(d).frame;
    for (std::size_t n = 2; n <= 24; ++n)
        id[n] = d.add_frame(static_cast<I>(n * 1000 / 24 - (n - 1) * 1000 / 24));
    for (auto n : {1u, 5u, 8u, 10u, 12u}) d.pen({id[n], layer}, 1, 0, 1);
    d.pen({id[5], layer}, 2, 0, 0);
    d.pen({id[8], hidden}, 0, 1, 2);
    d.link_cell({id[6], layer}, id[5]);
    for (auto n : {7u, 9u, 24u}) d.link_cell({id[n], layer}, id[1]);
    // The *source* of an outside hold lies inside this edit interval.
    d.link_cell({id[20], layer}, id[10]);
    for (auto n : {5u, 8u, 12u, 20u}) d.set_frame_locked(id[n], true);
    const auto original = d.save();
    Host host(42, Document::load(original));
    const auto& live = *host.document();
    const auto candidate = [&](U revision, std::span<const PixelEdit> pixels,
                               std::span<const Exposure> times = {}) {
        const std::array<Argument, 5> args{layer, id[5], id[12], pixels, times};
        return host.invoke({42, revision, "sprite.interval.edit", 1, args},
                           Access::Edit, Origin::Assistant).status;
    };
    const auto check = [&](const Document& doc, const Document& control) {
        same_art(doc, control);
        CHECK(doc.total_duration_ms() == 1000 && doc.frame_at_time(1000) == id[1]);
        for (std::size_t n = 1; n <= 24; ++n) {
            CHECK(doc.frame_at_time((n - 1) * 1000 / 24) == id[n]);
            CHECK(doc.frame_at_time(n * 1000 / 24 - 1) == id[n]);
        }
    };
    const auto old_revision = live.revision();
    const std::array patch{PixelEdit{id[9], 1, 0, 2}};
    CHECK(run(host, "sprite.cell.link", Access::Edit, {id[7], layer, id[5]},
              Origin::Human).status == Status::Ok);
    d.link_cell({id[7], layer}, id[5]);
    const auto extended = d.save();
    CHECK(live.save() == extended && candidate(old_revision, patch) == Status::Stale);
    CHECK(live.cell_source({id[7], layer}) == id[5] && live.cell_source({id[24], layer}) == id[1]);
    CHECK(candidate(live.revision(), patch) == Status::Ok);
    d.pen({id[9], layer}, 1, 0, 2);
    CHECK(live.save() == d.save() && live.undo_count() == 2);
    const auto accepted = std::get<Archive>(run(host, "sprite.save", Access::Save, {}).value);
    const auto state = std::get<State>(run(host, "sprite.state", Access::Read, {}).value);
    CHECK(!state.last_input && state.holds == std::vector<Hold>{
        {{id[6], layer}, id[5]}, {{id[7], layer}, id[5]},
        {{id[20], layer}, id[10]}, {{id[24], layer}, id[1]}});
    CHECK(run(host, "sprite.undo", Access::Edit, {}).status == Status::Ok);
    check(live, *Document::load(extended));
    const auto before = live.save();
    const std::array invalid{patch[0], PixelEdit{id[10], 1, 0, 2}};
    const std::array times{Exposure{id[9], 41}, Exposure{id[10], 42}};
    CHECK(candidate(live.revision(), invalid, times) == Status::Blocked);
    CHECK(run(host, "sprite.pen", Access::Edit, {id[10], layer, I{1}, I{0}, I{2}}).status
          == Status::Blocked);
    CHECK(live.save() == before && live.undo_count() == 1 && live.redo_count() == 1);
    CHECK(run(host, "sprite.undo", Access::Edit, {}).status == Status::Ok);
    check(live, *Document::load(original));
    CHECK(candidate(old_revision, patch) == Status::Stale && live.redo_count() == 2);
    for (int i = 0; i < 2; ++i) CHECK(run(host, "sprite.redo", Access::Edit, {}).status == Status::Ok);
    check(live, d);
    Host reopened(42);
    CHECK(run(reopened, "sprite.load", Access::Open, {std::span<const Index>{accepted}}).status
          == Status::Ok);
    check(*reopened.document(), d);
    CHECK(reopened.document()->cell_source({id[20], layer}) == id[10]);
    CHECK(reopened.document()->cell_source({id[9], layer}) == id[9]);

    // Change only the exposure of a held frame in the reopened artwork.
    Host direct(42, Document::load(accepted));
    CHECK(run(direct, "sprite.frame.duration", Access::Edit, {id[24], I{72}},
              Origin::Assistant).status == Status::Ok);
    CHECK(run(reopened, "sprite.timeline.begin", Access::Input,
              {I{10}, id[24], I{23}, I{42}}, Origin::Human).status == Status::Ok);
    CHECK(run(reopened, "sprite.timeline.move", Access::Input,
              {I{10}, id[24], I{23}, I{72}}, Origin::Human).status == Status::Ok);
    CHECK(run(reopened, "sprite.timeline.end", Access::Input, {I{10}},
              Origin::Human).status == Status::Ok);
    const auto retimed = reopened.document()->save();
    CHECK(retimed == direct.document()->save() && direct.document()->total_duration_ms() == 1030);
    CHECK(direct.document()->cell_source({id[24], layer}) == id[1]);
    CHECK(run(reopened, "sprite.undo", Access::Edit, {}).status == Status::Ok);
    check(*reopened.document(), d);
    CHECK(run(reopened, "sprite.redo", Access::Edit, {}).status == Status::Ok);
    same_art(*reopened.document(), *Document::load(retimed));
}

void chunked_replay() {
    constexpr std::array events{
        InkEvent{Event::Begin, 7, {29, 1, 0, true}},
        InkEvent{Event::Move, 7, {30, 1, 1, true}},
        InkEvent{Event::Move, 7, {33, 1, 65535, true}},
        InkEvent{Event::Move, 7, {34, 1, 0, true}},
        InkEvent{Event::Move, 7, {35, 1, 77, true}},
        InkEvent{Event::Move, 7, {36, 1, 99, false}},
        InkEvent{Event::Move, 7, {37, 1, 77, true}},
        InkEvent{Event::End, 7, {}}
    };
    Document reference(40, 3, colors, 3);
    const auto c = first(reference);
    const auto blank = reference.save();
    for (auto e : events) reference.ink(c, 2, e);
    for (int x = 0; x < 40; ++x) {
        const bool hit = (x >= 30 && x <= 33) || x == 35 || x == 37;
        CHECK(reference.pixel(c, x, 1) == (hit ? 2 : 3));
    }
    for (unsigned mask = 0; mask < (1u << (events.size() - 1)); ++mask) {
        Host replay(42, Document::load(blank));
        const auto append = [&](std::span<const InkEvent> batch) {
            for (auto [phase, pointer, p] : batch) {
                const auto ink = [&](auto name, std::initializer_list<Argument> args) {
                    CHECK(run(replay, name, Access::Input, args).status == Status::Ok);
                };
                if (phase == Event::Begin)
                    ink("sprite.ink.begin", {I{pointer}, c.frame, c.layer, I{2},
                                             I{p.x}, I{p.y}, I{p.pressure}, p.contact});
                else if (phase == Event::Move)
                    ink("sprite.ink.move", {I{pointer}, I{p.x}, I{p.y}, I{p.pressure}, p.contact});
                else ink("sprite.ink.end", {I{pointer}});
            }
        };
        std::size_t start = 0;
        for (std::size_t i = 0; i < events.size(); ++i) {
            if (i + 1 != events.size() && !(mask & (1u << i))) continue;
            append(std::span(events).subspan(start, i + 1 - start));
            start = i + 1;
        }
        CHECK(replay.document()->save() == reference.save() && replay.document()->undo_count() == 1);
        CHECK(run(replay, "sprite.undo", Access::Edit, {}).status == Status::Ok);
        CHECK(!replay.document()->tile_count());
        CHECK(run(replay, "sprite.redo", Access::Edit, {}).status == Status::Ok);
        same_art(reference, *replay.document());
    }
}

void aligned_indices() {
    Document d(36, 4, colors, 3);
    const auto [a, layer] = first(d);
    const auto b = d.add_frame(33);
    const std::array<Index, 12> strip{3, 1, 1, 3, 3, 2, 2, 3, 3, 3, 3, 3};
    d.put_indices({a, layer}, {29, 0, 33, 3}, strip);
    d.put_indices({b, layer}, {31, 1, 35, 4}, strip);
    Host host(42, Document::load(d.save()));
    const auto region = [&](U frame, I x, I y) {
        auto reply = run(host, "sprite.cell.indices", Access::Read, {frame, layer, x, y, I{4}, I{3}});
        return std::get<IndexedRegion>(reply.value).indices;
    };
    const auto baseline = region(a, 29, 0);
    CHECK(region(b, 31, 1) == baseline && region(b, 29, 0) != baseline);
    const auto isolated = [](const std::vector<Index>& ids) {
        int count = 0;
        for (int y = 0; y < 3; ++y) for (int x = 0; x < 4; ++x) {
            const auto id = ids[static_cast<std::size_t>(4 * y + x)];
            if (id == 3) continue;
            int same = 0;
            for (int j = std::max(0, y - 1); j <= std::min(2, y + 1); ++j)
                for (int i = std::max(0, x - 1); i <= std::min(3, x + 1); ++i)
                    same += ids[static_cast<std::size_t>(4 * j + i)] == id;
            count += same == 1;
        }
        return count;
    };
    CHECK(isolated(baseline) == 0);
    CHECK(run(host, "sprite.pen", Access::Edit, {b, layer, I{34}, I{3}, I{0}}).status == Status::Ok);
    auto changed = region(b, 31, 1);
    CHECK(isolated(changed) == 1);
    changed.back() = 3;
    CHECK(changed == baseline);
    const auto before = host.document()->save();
    CHECK(run(host, "sprite.cell.indices", Access::Read,
              {b, layer, I{33}, I{1}, I{4}, I{3}}).status == Status::Invalid);
    CHECK(rejects([&] { (void)d.indices({a, layer}, {INT_MIN, 0, INT_MAX, 1}); }));
    CHECK(rejects([&] { d.put_indices({b, layer}, {31, 1, 35, 4}, std::array<Index, 1>{0}); }));
    CHECK(host.document()->save() == before);
}

void shade_variants() {
    Document d(4, 2, colors, 3);
    const auto c = first(d);
    const std::array<Index, 8> ids{1, 1, 2, 2, 3, 0, 3, 2};
    d.put_indices(c, {0, 0, 4, 2}, ids);
    Host host(42, Document::load(d.save()));
    const auto reference = d.preview(c.frame, 4, 2);
    for (Index v : std::array<Index, 3>{40, 110, 210}) {
        const Rgba shade{v, v, v, 128};
        const auto rev = host.document()->revision();
        CHECK(run(host, "sprite.palette.set", Access::Edit, {I{2}, shade}).revision == rev + 1);
        auto shown = host.document()->preview(c.frame, 4, 2);
        for (std::size_t i = 0; i < ids.size(); ++i)
            CHECK(shown[i] == (ids[i] == 2 ? shade : reference[i]));
        CHECK(std::ranges::equal(host.document()->indices(c, {0, 0, 4, 2}).indices, ids));
        CHECK(run(host, "sprite.undo", Access::Edit, {}).status == Status::Ok);
        same_art(*host.document(), d);
    }
}

void row_offsets() {
    Document d(5, 3, colors, 3);
    const auto c = first(d);
    const std::array<Index, 15> source{3, 1, 2, 3, 3, 3, 2, 0, 3, 3, 3, 0, 1, 3, 3};
    d.put_indices(c, {0, 0, 5, 3}, source);
    Host host(42, Document::load(d.save()));
    const auto draw = [&](int odd_shift) {
        auto data = run(host, "sprite.cell.indices", Access::Read, {c.frame, c.layer, I{0}, I{0}, I{5}, I{3}});
        const auto& src = std::get<IndexedRegion>(data.value).indices;
        std::array<Index, 15> dest{};
        dest.fill(3);
        for (int y = 0; y < 3; ++y) for (int x = 0; x < 5; ++x) {
            const int sx = x - (y % 2) * odd_shift;
            if (sx >= 0 && sx < 5)
                dest[static_cast<std::size_t>(5 * y + x)] = src[static_cast<std::size_t>(5 * (2 - y) + sx)];
        }
        CHECK(run(host, "sprite.cell.put", Access::Edit,
                  {c.frame, c.layer, I{0}, I{0}, I{5}, I{3}, std::span<const Index>{dest}}).status == Status::Ok);
        const auto result = pixels(*host.document());
        CHECK(run(host, "sprite.undo", Access::Edit, {}).status == Status::Ok);
        same_art(d, *host.document());
        return result;
    };
    CHECK(draw(0) == std::vector<Index>{3, 0, 1, 3, 3, 3, 2, 0, 3, 3, 3, 1, 2, 3, 3});
    CHECK(draw(1) == std::vector<Index>{3, 0, 1, 3, 3, 3, 3, 2, 0, 3, 3, 1, 2, 3, 3});
    CHECK(std::ranges::count(draw(4), 3) == 11);
    auto bad = source;
    bad.back() = 255;
    const auto original = d.save();
    CHECK(rejects([&] { d.put_indices(c, {0, 0, 5, 3}, bad); }));
    CHECK(d.save() == original);
}
} // namespace

int main() {
    dimensions_and_indices();
    shared_palette();
    layers_and_frames();
    timeline_and_limits();
    exact_lines();
    pen_transaction();
    onion_display();
    preview_parity();
    palette_resize_and_recolor();
    sparse_resize();
    all_palette_slots();
    timeline_parity();
    interval_holds();
    retime_and_split();
    archive_protection();
    callable_examples();
    ordered_input();
    host_replay();
    interval_handoff();
    extend_hold();
    chunked_replay();
    aligned_indices();
    shade_variants();
    row_offsets();
    std::cout << "sprite: 9801 segments, onion, timeline, interval, resize, archive, "
              << operations().size() << " operations, 128 replay partitions passed\n";
}
