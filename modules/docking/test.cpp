// SPDX-License-Identifier: Apache-2.0
#include "modules/docking/module.hpp"
#include "modules/contract.hpp"
#include "test_support.hpp"

#include <algorithm>
#include <climits>
#include <iostream>
#include <utility>

namespace {
using namespace slopigment::studio::docking;
constexpr std::array ids{Panel::Tools, Panel::Color, Panel::Layers, Panel::Assistant};
constexpr std::array minimum{56, 96, 112, 160};
constexpr auto ix(Panel p) { return static_cast<std::size_t>(p); }
int px(int dip, int dpi) { return (dip * dpi + 95) / 96; }
Viewport standard(int dpi) { return {px(1280, dpi), px(800, dpi), dpi}; }

int checked_layouts = 0;
int checked_drops = 0;

void accessible_geometry(const Workspace& w) {
    const auto& l = w.layout();
    const auto list = w.controls();
    std::size_t expected = 1 + (l.restore.visible() ? 1U : 0U);
    for (const auto& a : l.panels)
        expected += (a.tab.visible() ? 1U : 0U) + (a.header.visible() ? 3U : 0U);
    CHECK(list.count == expected);
    int focused = 0, grabbed = 0, selected = 0;
    for (const auto& c : list) {
        const auto rect = c.bounds;
        CHECK(!c.label.empty() && rect.visible() && rect == l.bounds(c.id));
        for (const auto& other : list) {
            if (&other == &c) continue;
            CHECK(other.id != c.id && other.label != c.label);
        }
        for (int x : {rect.x, rect.x + rect.width - 1})
            for (int y : {rect.y, rect.y + rect.height - 1}) CHECK(l.hit_test(x, y) == c.id);
        CHECK(c.focused == (w.focus() == c.id));
        if (c.id.panel != Panel::Count) {
            CHECK(c.position.rank >= 0 && c.position.rank < c.position.count);
            if (c.id.part == Part::Header)
                CHECK((c.position.side == Side::Left) == (rect.x < l.canvas.x));
        }
        if (c.selected) CHECK(c.id.part == Part::Tab && l.panels[ix(c.id.panel)].header.visible());
        selected += c.selected;
        focused += c.focused;
        grabbed += c.grabbed;
    }
    CHECK(focused == 1 && selected == l.compact);
    const auto part = w.captured().part;
    CHECK(grabbed == (part == Part::Header || part == Part::Splitter));
    const auto f = w.feedback();
    CHECK(f.message.empty() == (f.cue == Cue::None));
    for (Rect r : {f.outline, f.marker}) {
        if (!r.visible()) CHECK(r == Rect{});
        else CHECK(r.x >= 0 && r.y >= 0 && r.width <= l.viewport.width - r.x &&
                   r.height <= l.viewport.height - r.y);
    }
    CHECK(f.marker.visible() == f.commit_ready);
    if (f.cue != Cue::Limit)
        CHECK(f.commit_ready == (f.cue == Cue::Resize || f.cue == Cue::Insert));
    if (f.cue == Cue::Insert) {
        CHECK(f.outline.visible() && f.marker.width == px(2, l.viewport.dpi));
        CHECK(l.hit_test(f.marker.x, f.marker.y) == f.source);
    }
    if (f.cue == Cue::Resize) CHECK(l.bounds(f.source) == f.marker);
}

// A disjoint cover of the entire client, independently of hit-test order.
void verify(const Layout& l) {
    const auto [w, h, dpi] = l.viewport;
    std::int64_t total = 0;
    std::array<Rect, 18> seen{};
    std::size_t count = 0;
    auto check = [&](Rect r, Hit hit) {
        if (!r.visible()) {
            CHECK(r == Rect{});
            return;
        }
        CHECK(r.x >= 0 && r.y >= 0 && r.width <= w - r.x && r.height <= h - r.y);
        const int right = r.x + r.width, bottom = r.y + r.height;
        for (std::size_t i = 0; i < count; ++i) {
            const Rect s = seen[i];
            CHECK(s.x >= right || s.y >= bottom || s.x + s.width <= r.x || s.y + s.height <= r.y);
        }
        seen[count++] = r;
        total += std::int64_t{r.width} * r.height;
        for (int x : {r.x, right - 1}) {
            for (int y : {r.y, bottom - 1}) CHECK(l.hit_test(x, y) == hit);
            CHECK(l.hit_test(x, r.y - 1) != hit && l.hit_test(x, bottom) != hit);
        }
        for (int y : {r.y, bottom - 1})
            CHECK(l.hit_test(r.x - 1, y) != hit && l.hit_test(right, y) != hit);
    };
    const int target = px(48, dpi);
    CHECK(l.canvas.visible());
    CHECK(l.canvas.width >= std::min(w, px(l.compact ? 48 : 192, dpi)));
    check(l.canvas, {Part::Canvas});
    check(l.restore, {Part::Restore});
    for (Panel p : ids) {
        const auto& [header, body, grip, tab] = l.panels[ix(p)];
        CHECK(header.visible() == body.visible() && body.visible() == grip.visible());
        if (body.visible()) {
            CHECK(header.width == body.width && body.width >= px(minimum[ix(p)], dpi));
            CHECK(header.x == body.x && body.y == header.y + target);
            CHECK(header.height == target && body.height >= target);
            CHECK(grip.width == px(8, dpi) && grip.height == header.height + body.height);
            CHECK(grip.x + grip.width == body.x || body.x + body.width == grip.x);
        }
        if (tab.visible()) CHECK(l.compact && tab.height == target && tab.width >= target);
        check(header, {Part::Header, p});
        check(body, {Part::Body, p});
        check(grip, {Part::Splitter, p});
        check(tab, {Part::Tab, p});
    }
    CHECK(total == std::int64_t{w} * h);
    CHECK(l.hit_test(-1, 0) == Hit{} && l.hit_test(0, -1) == Hit{});
    CHECK(l.hit_test(w, h - 1) == Hit{} && l.hit_test(w - 1, h) == Hit{});
    CHECK(l.hit_test(INT_MIN, INT_MAX) == Hit{});
    ++checked_layouts;
}

void mirrored(Workspace w) {
    const auto before = w.layout();
    CHECK(w.set_left_handed(!w.preferences().left_handed));
    const auto& after = w.layout();
    verify(after);
    auto flip = [&](Rect r) {
        if (r.visible()) r.x = before.viewport.width - r.x - r.width;
        return r;
    };
    CHECK(after.canvas == flip(before.canvas) && after.restore == flip(before.restore));
    for (Panel p : ids) {
        const auto& a = before.panels[ix(p)];
        CHECK(after.panels[ix(p)] == Area{flip(a.header), flip(a.body), flip(a.splitter), flip(a.tab)});
    }
}

void defaults() {
    for (int dpi : {48, 96, 120, 137, 144, 192, 768}) for (bool left : {false, true}) {
        const auto view = standard(dpi);
        Workspace w(view);
        CHECK(w.set_left_handed(left));
        const auto initial = w.layout();
        verify(initial);
        mirrored(w);
        CHECK(initial.canvas.width * 10 >= 7 * view.width);
        CHECK(initial.panels[0].body.x == (left ? view.width - px(80, dpi) : 0));
        CHECK(initial.panels[3] == Area{});
        for (Panel p : ids) {
            CHECK(min_width_dip(p) == minimum[ix(p)]);
            if (p != Panel::Assistant) CHECK(initial.panels[ix(p)].body.visible());
        }
        CHECK(w.set_open(Panel::Assistant, true));
        const auto shown = w.layout();
        verify(shown);
        mirrored(w);
        CHECK(shown.panels[3].body.width == px(224, dpi) && shown.canvas.width * 2 >= view.width);
        CHECK(w.set_assistant_detached(true) && w.layout().detached_assistant);
        CHECK(w.layout().canvas == initial.canvas && w.layout().panels == initial.panels);
        CHECK(w.set_assistant_detached(false) && w.layout() == shown);
        CHECK(w.set_open(Panel::Assistant, false) && w.layout() == initial);

        const auto saved = w.save();
        CHECK(w.set_tucked(true) && w.save() == saved);
        verify(w.layout());
        mirrored(w);
        CHECK(w.layout().canvas.width > initial.canvas.width);
        const auto rail = w.layout().restore;
        CHECK(w.begin(1, rail.x, 0) == Hit{Part::Restore} && w.end(1, rail.x, 0));
        CHECK(w.layout() == initial && !w.tucked());
    }
}

void drag_panels() {
    for (bool left : {false, true}) for (Panel p : ids) {
        Workspace w;
        CHECK(w.set_left_handed(left) && w.set_open(Panel::Assistant, true));
        const auto area = w.layout().panels[ix(p)];
        const bool from_left = area.body.x < w.layout().canvas.x;
        const int x = area.splitter.x;
        const int sign = from_left ? 1 : -1;
        const auto saved = w.save();
        const auto initial = w.layout();
        CHECK(w.begin(0, x, 0) == Hit{Part::Splitter, p});
        CHECK(w.move(0, x + sign * 5, INT_MIN) && w.layout() == initial);
        CHECK(w.move(0, x + sign * 6, 0) && w.layout().panels[ix(p)].body.width == area.body.width + 6);
        CHECK(w.move(0, x + sign * 16, 0) && w.save() == saved);
        auto keys = Workspace{};
        CHECK(keys.restore(saved) && keys.set_width(p, area.body.width + 16));
        CHECK(w.layout() == keys.layout());
        CHECK(w.move(0, x, 0) && w.layout() == initial);
        CHECK(w.end(0, x + sign * 16, 0) && w.save() == keys.save());

        const int grip = w.layout().panels[ix(p)].splitter.x;
        CHECK(w.begin(1, grip, 0) == Hit{Part::Splitter, p});
        CHECK(w.end(1, from_left ? INT_MIN : INT_MAX, 0));
        CHECK(w.layout().panels[ix(p)].body.width == minimum[ix(p)]);
        CHECK(w.begin(1, w.layout().panels[ix(p)].splitter.x, 0) == Hit{Part::Splitter, p});
        CHECK(w.end(1, from_left ? INT_MAX : INT_MIN, 0));
        CHECK(w.layout().canvas.width == 192);
        verify(w.layout());

        // Drop outside the outermost panel on the opposite side.
        CHECK(w.restore(saved) && keys.restore(saved));
        const int drop = from_left ? 1279 : 0;
        CHECK(w.begin(2, area.header.x, 0) == Hit{Part::Header, p});
        CHECK(w.move(2, drop, 64) && w.save() == saved);
        CHECK(keys.dock(p, from_left ? Side::Right : Side::Left, 0));
        CHECK(w.layout() == keys.layout());
        CHECK(w.cancel(2) && w.layout() == initial);
        CHECK(w.begin(2, area.header.x, 0) == Hit{Part::Header, p});
        CHECK(w.end(2, drop, 0) && w.save() == keys.save());
        CHECK(w.layout().panels[ix(p)].header.contains(drop, 0));
    }

    Workspace w;
    CHECK(w.begin(0, 1279, 0) == Hit{Part::Header, Panel::Layers});
    CHECK(w.end(0, 1020, 0)); // Inner half of Color.
    CHECK(w.layout().panels[1].header.contains(1279, 0));
    const auto old = w.save();
    CHECK(w.begin(0, 0, 0).part == Part::Header && w.end(0, 600, 0));
    CHECK(w.save() == old);
    CHECK(w.dock(Panel::Tools, Side::Right, 0));
    CHECK(w.begin(0, 1279, 0).part == Part::Header && w.end(0, 0, 0)); // Bare edge.
    CHECK(w.save() == old);
}

// Two separately committed drags. With no clamping the inverse motion must
// restore both the logical preference and every pixel, even below 96 DPI.
void inverse_drags() {
    for (int dpi = 48; dpi <= 768; ++dpi) for (bool left : {false, true}) {
        Workspace w(standard(dpi));
        CHECK(w.set_left_handed(left) && w.set_open(Panel::Assistant, true));
        for (Panel p : ids) for (int extra = 0; extra < 14; ++extra) {
            CHECK(w.set_width(p, minimum[ix(p)] + 55 + extra));
            const auto before = w.layout();
            const auto saved = w.save();
            const int dx = px(6, dpi) + extra;
            const int sign = before.panels[ix(p)].body.x < before.canvas.x ? 1 : -1;
            for (int direction : {sign, -sign}) {
                const int x = w.layout().panels[ix(p)].splitter.x;
                CHECK(w.begin(0, x, 0) == Hit{Part::Splitter, p});
                CHECK(w.end(0, x + direction * dx, 0));
                if (direction == sign)
                    CHECK(w.layout().panels[ix(p)].body.width > before.panels[ix(p)].body.width);
            }
            CHECK(w.layout() == before && w.save() == saved);
        }
        // No room to grow. A rejected expansion at a fractional pixel boundary
        // must not silently replace the preferred width with the clipped one.
        CHECK(w.set_width(Panel::Tools, max_width_dip));
        const auto clipped = w.layout();
        const auto saved = w.save();
        const int x = clipped.panels[0].splitter.x;
        CHECK(clipped.canvas.width == px(192, dpi));
        CHECK(w.begin(0, x, 0) == Hit{Part::Splitter, Panel::Tools});
        CHECK(w.end(0, left ? INT_MIN : INT_MAX, 0));
        CHECK(w.layout() == clipped && w.save() == saved);
        CHECK(w.resize({INT_MAX, INT_MAX, dpi}));
        CHECK(w.layout().panels[0].body.width == px(max_width_dip, dpi));
    }
}

void paper_edges() {
    for (int dpi : {96, 144, 192}) for (bool left : {false, true}) {
        Workspace w(standard(dpi));
        CHECK(w.set_left_handed(left));
        const auto initial = w.layout();
        const auto saved = w.save();
        const int sign = left ? -1 : 1;
        const int x = left ? initial.canvas.x + initial.canvas.width - 1 : initial.canvas.x;
        const int grip = initial.panels[0].splitter.x;
        for (int trial = 0; trial < 30; ++trial) for (int d = 0; d < 3; ++d) {
            const int outside = x - sign * px(((trial + d) % 3) * 4, dpi);
            const int y = px(60 + 11 * trial, dpi);
            for (bool stop : {false, true}) {
                CHECK(w.begin(0, x, y) == Hit{Part::Canvas});
                CHECK(w.begin(UINT32_MAX, grip, y) == Hit{} && w.owner() == 0);
                CHECK(!w.move(UINT32_MAX, x, y) && !w.cancel(UINT32_MAX) && !w.end(UINT32_MAX, x, y));
                CHECK(w.move(0, outside, stop ? y : y + px(100, dpi)) && w.layout() == initial);
                CHECK(w.end(0, outside, y) && w.layout() == initial && w.save() == saved);
            }
            CHECK(w.begin(0, grip, y) == Hit{Part::Splitter, Panel::Tools});
            CHECK(w.move(0, x + sign * px(16, dpi), y) && w.layout() != initial);
            CHECK(w.cancel(0) && w.layout() == initial && w.save() == saved);
            CHECK(w.begin(0, grip, y) == Hit{Part::Splitter, Panel::Tools});
            CHECK(w.move(0, outside, y) && w.end(0, x + sign * px(16, dpi), y));
            CHECK(w.layout().panels[0].body.width > initial.panels[0].body.width);
            CHECK(w.restore(saved));
        }
    }
}

void capture() {
    Workspace w;
    CHECK(!w.move(0, 0, 0) && !w.cancel(0));
    CHECK(w.begin(0, -1, 0) == Hit{} && !w.owner());
    const auto original = w.layout();
    const auto saved = w.save();
    for (int x : {0, 80, 400}) for (bool cancel : {false, true}) {
        CHECK(w.begin(UINT32_MAX, x, 100).part != Part::Outside);
        CHECK(w.move(UINT32_MAX, 0, 0));
        CHECK(w.owner() == UINT32_MAX && w.save() == saved);
        CHECK(!w.set_open(Panel::Assistant, true) && !w.set_left_handed(true));
        CHECK(!w.dock(Panel::Layers, Side::Left, 0) && !w.set_width(Panel::Layers, 300));
        CHECK(!w.set_tucked(true) && !w.set_assistant_detached(true) && !w.restore(saved));
        CHECK(w.resize({800, 600, 120}) && w.resize({513, 777, 144}));
        CHECK(!w.resize({0, 0, 96}) && w.layout().viewport == original.viewport);
        if (cancel) CHECK(w.cancel(UINT32_MAX));
        else CHECK(w.end(UINT32_MAX, x, 100));
        CHECK(!w.owner() && !w.end(UINT32_MAX, 0, 0) && !w.cancel(UINT32_MAX));
        CHECK(w.layout().viewport == Viewport{513, 777, 144});
        CHECK(w.resize(original.viewport) && w.layout() == original && w.save() == saved);
    }
}

void small_screens() {
    for (int dpi : {96, 137, 144, 192}) for (bool left : {false, true}) {
        Workspace w(standard(dpi));
        CHECK(w.set_open(Panel::Assistant, true) && w.set_left_handed(left));
        const auto initial = w.layout();
        const auto saved = w.save();
        int required = px(192, dpi);
        for (Panel added : ids) {
            required += px(minimum[ix(added)], dpi) + px(8, dpi);
            for (int delta : {-px(1, dpi), -1, 0, 1, px(1, dpi)}) {
                CHECK(w.resize({required + delta, px(540, dpi), dpi}));
                verify(w.layout());
                mirrored(w);
                for (Panel p : ids)
                    CHECK(w.layout().panels[ix(p)].body.visible() ==
                          (ix(p) < ix(added) || (p == added && (delta >= 0 || p == Panel::Tools))));
                if (w.layout().compact) for (Panel p : ids) {
                    auto key = w, pen = w;
                    const Rect r = w.layout().panels[ix(p)].tab;
                    CHECK(key.select_tab(p) && key.layout().panels[ix(p)].body.visible());
                    CHECK(pen.begin(0, r.x, 0) == Hit{Part::Tab, p} && pen.end(0, r.x, 0));
                    CHECK(pen.layout() == key.layout() && pen.save() == saved);
                    verify(pen.layout());
                    CHECK(pen.resize(initial.viewport) && pen.layout() == initial);
                }
                CHECK(w.resize(initial.viewport) && w.layout() == initial && w.save() == saved);
            }
        }
    }

    for (int dpi = 48; dpi <= 768; ++dpi) {
        const int target = px(48, dpi);
        const int narrow = px(160, dpi) + px(8, dpi) + target;
        Workspace w;
        CHECK(w.set_open(Panel::Assistant, true));
        for (int delta : {-1, 0, 1}) {
            for (Viewport view : {Viewport{narrow + delta, target * 3, dpi},
                                 {narrow, target * 3 + delta, dpi},
                                 {INT_MAX, target * 2 + delta, dpi},
                                 {1, 1, dpi}, {INT_MAX, INT_MAX, dpi}}) {
                CHECK(w.resize(view));
                const auto current = w.layout();
                verify(current);
                mirrored(w);
                if (view.width < narrow || view.height < (view.width == INT_MAX ? 2 : 3) * target)
                    CHECK(current.canvas == Rect{0, 0, view.width, view.height});
                else CHECK(current.panels[0].body.visible());
                CHECK(w.set_tucked(true));
                verify(w.layout());
                CHECK(w.set_tucked(false) && w.layout() == current);
            }
        }
    }
}

// Count screen positions independently from the saved slots. The paper
// occupies one position. Both halves facing the same gap must agree.
void gap_parity(const Workspace& w) {
    auto bounds = [](const Workspace& view, Panel p) {
        const auto& area = view.layout().panels[ix(p)];
        return area.tab.visible() ? area.tab : area.header;
    };
    auto position = [&](const Workspace& view, Panel p) {
        const auto& prefs = view.preferences();
        int result = (prefs.panels[ix(p)].side == Side::Right) != prefs.left_handed;
        for (Panel other : ids) {
            const Rect rect = bounds(view, other);
            if (rect.visible() && rect.x < bounds(view,p).x) ++result;
        }
        return result;
    };
    for (Panel p : ids) for (Panel q : ids) {
        const auto source = w.layout().panels[ix(p)].header;
        const auto target = bounds(w,q);
        if (p == q || !source.visible() || !target.visible()) continue;
        const int src = position(w,p), dest = position(w,q);
        for (bool right : {false,true}) {
            const int x = target.x + (right ? target.width - 1 : 0);
            const int start = x < source.x + source.width / 2 ? source.x + source.width - 1 : source.x;
            const int final = dest + right - (src < dest);
            auto key = w, pen = w;
            const Hit handle{Part::Header,p};
            CHECK(pen.begin(21,start,source.y) == handle && pen.move(21,x,target.y));
            CHECK(key.set_focus(handle) && key.key(Key::Activate));
            for (int i = src; i < final; ++i) CHECK(key.key(Key::Right));
            for (int i = src; i > final; --i) CHECK(key.key(Key::Left));
            CHECK(key.layout() == pen.layout() && key.save() == w.save() && pen.save() == w.save());
            CHECK(pen.feedback().commit_ready == (src != final));
            if (src != final) CHECK(pen.feedback() == key.feedback());
            accessible_geometry(pen);
            const auto preview = pen.layout();
            CHECK(key.key(Key::Activate) && pen.end(21,x,target.y));
            CHECK(key.state() == pen.state() && key.layout() == preview);
            CHECK(position(key,p) == final && (src != final || key.save() == w.save()));
            ++checked_drops;
        }
    }
}

// All partitions of the panel order between the two edges, including empty edges.
void round_trips() {
    auto order = ids;
    int cases = 0;
    do {
        for (int split = 0; split <= 4; ++split) for (bool left : {false, true}) {
            Workspace w;
            CHECK(w.set_left_handed(left));
            for (int i = 0; i < 4; ++i) {
                Panel p = order[static_cast<std::size_t>(i)];
                CHECK(w.dock(p, i < split ? Side::Left : Side::Right, i < split ? i : i - split));
                CHECK(w.set_width(p, 160 + i * 47));
            }
            for (int mask = 0; mask < 16; ++mask) for (bool detach : {false, true}) {
                CHECK(w.set_assistant_detached(detach));
                for (Panel p : ids) CHECK(w.set_open(p, (mask & (1 << ix(p))) != 0));
                int lo = 0, hi = 1280;
                for (int i = 0; i < 4; ++i) {
                    const Panel p = order[static_cast<std::size_t>(i)];
                    const auto& area = w.layout().panels[ix(p)];
                    if (!(mask & (1 << ix(p))) || (p == Panel::Assistant && detach)) {
                        CHECK(area == Area{});
                        continue;
                    }
                    if (i < split) {
                        CHECK(area.body.x == lo);
                        lo += area.body.width + 8;
                    } else {
                        CHECK(area.body.x + area.body.width == hi);
                        hi -= area.body.width + 8;
                    }
                }
                verify(w.layout());
                accessible_geometry(w);
                gap_parity(w);
                const auto bytes = w.save();
                Workspace copy({517, 769, 151});
                CHECK(copy.restore(bytes) && copy.preferences() == w.preferences());
                verify(copy.layout());
                accessible_geometry(copy);
                gap_parity(copy);
                CHECK(copy.save() == bytes && copy.resize({}) && copy.layout() == w.layout());
                ++cases;
            }
        }
    } while (std::next_permutation(order.begin(), order.end()));
    CHECK(cases == 7680);
}

void reorder_parity() {
    for (const int dpi : {48, 96, 137, 144, 192, 768}) for (bool left : {false, true})
    for (bool compact : {false, true}) {
        Workspace w(standard(dpi));
        CHECK(w.dock(Panel::Color, Side::Left, 1) && w.dock(Panel::Assistant, Side::Left, 2));
        CHECK(w.dock(Panel::Layers, Side::Left, 3) && w.set_open(Panel::Assistant, true));
        CHECK(w.set_open(Panel::Color, false) && w.set_left_handed(left));
        if (compact) CHECK(w.resize({px(320, dpi), px(640, dpi), dpi}));
        const auto base = w.layout();
        const auto saved = w.save();
        CHECK(base.compact == compact);
        const auto source = base.panels[0].header;
        const auto dest = compact ? base.panels[3].tab : base.panels[3].body;
        CHECK(source.visible() && dest.visible());
        CHECK(base.panels[3].body.visible() != compact);
        auto key = w, pen = w, direct = w;
        const Hit tools{Part::Header, Panel::Tools};
        CHECK(key.set_focus(tools) && key.key(Key::Activate));
        CHECK(key.busy() && !key.owner() && key.captured() == tools);
        CHECK(key.begin(0, source.x, source.y) == Hit{} && !key.reset());
        CHECK(key.key(left ? Key::Left : Key::Right));
        const int x = left ? source.x + source.width - 1 : source.x;
        const int tx = left ? dest.x : dest.x + dest.width - 1;
        CHECK(pen.begin(0, x, source.y) == tools && pen.move(0, tx, dest.y));
        CHECK(pen.move(0, tx, dest.y)); // Destination is measured against the original.
        CHECK(pen.feedback() == key.feedback() && key.feedback().cue == Cue::Insert);
        const Side side = left ? Side::Right : Side::Left;
        CHECK(pen.feedback().position == Position{side, 2, 4});
        CHECK(direct.dock(Panel::Tools, side, 2));
        CHECK(key.layout() == direct.layout() && pen.layout() == direct.layout());
        CHECK(key.save() == saved && pen.save() == saved);
        accessible_geometry(key);
        accessible_geometry(pen);
        auto undo = key;
        CHECK(undo.key(Key::Escape) && !undo.busy() && undo.layout() == base);
        CHECK(undo.save() == saved && undo.feedback().cue == Cue::Cancelled);
        undo = key;
        CHECK(undo.key(left ? Key::Right : Key::Left) && undo.key(Key::Activate));
        CHECK(undo.feedback().cue == Cue::Unchanged && undo.save() == saved);
        CHECK(key.key(Key::Activate) && pen.end(0, tx, dest.y));
        CHECK(key.save() == direct.save() && pen.save() == direct.save());
        CHECK(key.feedback() == pen.feedback() && key.feedback().cue == Cue::Committed);
        CHECK(key.feedback().position == Position{side, 2, 4} && key.focus() == tools);
        CHECK(key.resize(standard(dpi)) && key.set_left_handed(false));
        CHECK(key.set_open(Panel::Color, true));
        int start = 0;
        for (Panel p : {Panel::Color, Panel::Assistant, Panel::Tools, Panel::Layers}) {
            const auto area = key.layout().panels[ix(p)];
            CHECK(area.header.x == start);
            start += area.header.width + area.splitter.width;
        }
        CHECK(w.set_focus(tools) && w.key(Key::Activate) && w.key(left ? Key::Right : Key::Left));
        CHECK(w.feedback().cue == Cue::Limit && w.key(Key::Activate) && w.save() == saved);
        CHECK(w.begin(0, x, source.y) == tools);
        CHECK(w.move(0, tx, dest.y) && w.move(0, INT_MAX, INT_MIN));
        CHECK(w.feedback().cue == Cue::InvalidDrop && !w.feedback().marker.visible());
        CHECK(w.end(0, INT_MAX, INT_MIN) && w.save() == saved && w.layout() == base);
    }
}

// Synthetic host uses the actual layer and stroke core. Fit-to-paper makes
// a stolen column independently observable in both zoom and document points.
void pending_while_drawing() {
    using namespace slopigment;
    constexpr int width = 100, height = 64;
    for (const auto v : {standard(96), standard(137), Viewport{336, 480, 96}})
    for (bool left : {false, true}) for (bool tucked : {false, true}) {
        Workspace w(v);
        CHECK(w.set_left_handed(left) && w.set_tucked(tucked));
        auto zoom = [&] {
            const auto paper = w.layout().canvas;
            return std::min(paper.width / width, paper.height / height);
        };
        auto point = [&](int x, int y) {
            const auto paper = w.layout().canvas;
            return std::pair{(x - paper.x) / zoom(), (y - paper.y) / zoom()};
        };
        const auto before = w.layout();
        const auto saved = w.save();
        const int scale = zoom();
        CHECK(scale >= 1 && !w.preferences().panels[3].open);
        if (!tucked && v == Viewport{}) {
            CHECK(w.set_open(Panel::Assistant, true) && zoom() != scale);
            CHECK(w.set_open(Panel::Assistant, false) && w.layout() == before);
        }
        const int y = before.canvas.y + 16 * scale;
        const int start = before.canvas.x + 5 * scale;
        const Stream stream{Source::Pen, 12, 42};
        const std::array down{PointerSample{studio::Event::Begin, stream, 0, start, y, false, 0}};
        CHECK(w.input(down) == Route{Status::Ok, {Part::Canvas}, false, 1});
        LayerModel doc(width, height);
        const studio::Target target{9, 7, doc.create_layer()};
        Stroke pen(doc.selected_canvas(), {2});
        const auto controls = w.controls();
        CHECK(w.resize({771, 541, 120}));
        std::array<Sample, 4> expected{{{5,16,8192,true}, {23,16,19000,true},
                                        {40,16,65535,true}, {93,16,32768,true}}};
        std::uint32_t count = 0;
        for (const auto sample : expected) {
            CHECK(pen.active() == (count != 0));
            const int x = before.canvas.x + sample.x * scale;
            const std::array move{PointerSample{studio::Event::Move, stream,
                static_cast<std::uint64_t>(sample.x), x, y, false, sample.pressure}};
            const auto previous = point(x, y);
            const auto revision = w.revision();
            const Request queued{"docking.pointer", 1, w.id(), revision, Samples{move}};
            const Request report{"docking.pending", 1, w.id(), {}, ++count};
            CHECK(w.execute(report, Permission::Notify).status == Status::Ok);
            CHECK(w.execute(report, Permission::Notify).status == Status::Ok);
            const auto query = w.execute({"docking.inspect", 1, w.id(), {}, {}}, Permission::Read);
            CHECK(query.state && query.state->pending_results == count && query.revision == revision);
            CHECK(w.execute(queued, Permission::Input).route == Route{Status::Ok,{Part::Canvas},false,1});
            CHECK(w.pending_results() == count && !w.set_open(Panel::Assistant, true));
            CHECK(!w.key(Key::Escape) && !w.key(Key::Tuck) && !w.reset());
            CHECK(w.owner() == 42 && w.focus() == Hit{Part::Canvas} && w.captured() == w.focus());
            CHECK(w.controls() == controls && w.layout() == before && w.save() == saved);
            CHECK(!w.layout().detached_assistant && w.layout().panels[3] == Area{});
            CHECK(zoom() == scale && point(x, y) == previous && doc.selected_id() == target.layer);
            CHECK(studio::check_proposal(target, target, w.busy()) == studio::Verdict::Busy);
            const auto [dx, dy] = point(x, y);
            CHECK(dx == sample.x && dy == sample.y);
            pen.append({dx, dy, *move[0].pressure, true});
        }
        pen.finish();
        const std::array up{PointerSample{studio::Event::End, stream, 100, start, y, false, {}}};
        CHECK(w.input(up).status == Status::Ok && w.layout().viewport == Viewport{771, 541, 120});
        CHECK(w.pending_results() == 4 && w.save() == saved && !w.busy());
        Canvas control(width, height);
        draw_stroke(control, {2}, expected);
        CHECK(control.alpha(40, 16) > 0);
        for (int row = 0; row < height; ++row) for (int col = 0; col < width; ++col)
            CHECK(doc.canvas(target.layer).alpha(col, row) == control.alpha(col, row));
        w.set_pending_results(0);
        CHECK(!w.pending_results() && !w.preferences().panels[3].open);
    }
}

void command_parity() {
    CHECK(rejects([] { Workspace bad({}, 0); }));
    const auto list = operations();
    CHECK(list.size() == 16);
    for (auto status : {Status::Invalid,Status::Unsupported,Status::Busy,Status::Denied,
                        Status::Stale,Status::WrongOwner,Status::WrongTarget})
        CHECK(!recovery(status).empty());
    CHECK(recovery(Status::Ok).empty());
    for (const auto& op : list) {
        Workspace w(op.example_view, 35);
        CHECK(op.id.starts_with("docking.") && !op.purpose.empty() && op.version == 1);
        for (const auto& other : list)
            if (&op != &other) CHECK(op.id != other.id && op.code != other.code);
        for (const auto& f : op.fields)
            CHECK(!f.name.empty() && !f.type.empty() &&
                  (f.minimum < 0 || static_cast<std::uint64_t>(f.minimum) <= f.maximum));
        const Request example{op.id, op.version, w.id(), w.revision(), op.example};
        const auto before = w.state();
        auto reject = [&](Request r, Permission grant, Status status) {
            const auto reply = w.execute(r, grant);
            CHECK(reply.status == status && !reply.state && reply.revision == 0);
            CHECK(w.state() == before && !w.revision());
        };
        for (auto grant : {Permission::Read, Permission::Arrange, Permission::Input, Permission::Notify})
            if (grant != op.permission) reject(example, grant, Status::Denied);
        auto bad = example;
        bad.version = 2;
        reject(bad, op.permission, Status::Unsupported);
        bad = example;
        bad.workspace = 36;
        reject(bad, op.permission, Status::WrongTarget);
        bad = example;
        bad.expected_revision = 1;
        reject(bad, op.permission, Status::Stale);
        if (op.permission == Permission::Input || op.permission == Permission::Arrange) {
            bad.expected_revision = {};
            reject(bad, op.permission, Status::Invalid);
        }
        bad = example;
        bad.arguments = std::holds_alternative<bool>(example.arguments) ? Arguments{} : Arguments{true};
        reject(bad, op.permission, Status::Invalid);
        bad.id = "docking.unknown";
        reject(bad, op.permission, Status::Unsupported);

        const auto reply = w.execute(example, op.permission);
        CHECK(reply.status == Status::Ok && reply.revision == w.revision());
        CHECK(reply.state.has_value() == (op.output() == Operation::Output::Snapshot));
        CHECK(reply.route.has_value() == (op.output() == Operation::Output::Routing));
        CHECK(op.requires_revision() == (reply.revision != 0));
        if (op.permission == Permission::Read) {
            CHECK(reply.state == before && !w.revision());
        } else if (op.permission == Permission::Notify) {
            CHECK(w.pending_results() == 3 && !w.revision() && w.layout() == before.layout);
        } else {
            CHECK(w.revision() > 0);
            const auto after = w.state();
            CHECK(w.execute(example, op.permission).status == Status::Stale && w.state() == after);
        }
        if (op.code == Operation::Code::Pointer)
            CHECK(reply.route == Route{Status::Ok, {Part::Header,Panel::Tools}, false,3});
        accessible_geometry(w);
    }

    Workspace api, key, pen;
    auto send = [](Workspace& w, std::string_view id, Arguments a, Permission grant) {
        return w.execute({id, 1, w.id(), w.revision(), a}, grant).status;
    };
    CHECK(send(api, "docking.place", Dock{Panel::Tools,Side::Right,0}, Permission::Arrange) == Status::Ok);
    for (auto k : {Key::Next,Key::Activate,Key::Right,Key::Right,Key::Right,Key::Activate})
        CHECK(send(key, "docking.key", KeyPress{k,false}, Permission::Input) == Status::Ok);
    for (auto& op : list) if (op.code == Operation::Code::Pointer)
        CHECK(send(pen, op.id, op.example, op.permission) == Status::Ok);
    CHECK(api.layout() == pen.layout() && api.save() == pen.save());
    CHECK(key.state() == pen.state() && api.feedback() == pen.feedback());
    auto saved = api.save();
    CHECK(send(api,"docking.reset",{},Permission::Arrange) == Status::Ok);
    CHECK(send(api,"docking.restore",saved,Permission::Arrange) == Status::Ok);
    CHECK(key.save() == api.save() && api.layout() == key.layout());
    CHECK(api.begin(4, api.layout().canvas.x, 20).part == Part::Canvas);
    const auto captured = api.state();
    CHECK(send(api,"docking.reset",{},Permission::Arrange) == Status::Busy);
    CHECK(api.state() == captured && api.cancel(4));
}

void modifier_feedback() {
    const Workspace base;
    const auto list = base.controls();
    for (const auto m : {Modifier::Up, Modifier::Down, Modifier::Latched, Modifier::Locked,
                         Modifier::Active, Modifier::Inactive, Modifier::Unknown}) {
        const bool up = m == Modifier::Up || m == Modifier::Inactive;
        auto w = base;
        CHECK(w.set_modifiers({m}) && w.modifiers().shift == m && !modifier_label(m).empty());
        for (int i = 0; i < static_cast<int>(Modifier::Unknown) + 1; ++i) {
            const auto other = static_cast<Modifier>(i);
            CHECK((modifier_label(m) == modifier_label(other)) == (m == other));
        }
        CHECK(!w.key(Key::Next, true) && w.focus() == base.focus() && w.modifiers().shift == m);
        CHECK(w.key(Key::Next) == (m != Modifier::Unknown));
        CHECK(w.modifiers().shift == (m == Modifier::Latched ? Modifier::Up : m));
        CHECK(w.key(Key::Next) == (m != Modifier::Unknown));
        const auto dest = up ? 2 : m == Modifier::Latched || m == Modifier::Unknown ? 0 : list.count - 2;
        CHECK(w.focus() == list.items[dest].id);
        CHECK(w.save() == base.save());

        for (auto mods : {Modifiers{m}, Modifiers{Modifier::Up,m},
                          Modifiers{Modifier::Up,Modifier::Up,m},
                          Modifiers{Modifier::Up,Modifier::Up,Modifier::Up,m}}) {
            w = base;
            CHECK(w.key(Key::Next) && w.key(Key::Activate));
            CHECK(w.set_modifiers(mods) && w.modifiers() == mods);
            const auto before = w.state();
            CHECK(!w.key(Key::Right, true) && w.state() == before);
            CHECK(w.key(Key::Right) == up);
            if (!up) CHECK(w.state() == before);
            else CHECK(w.layout() != base.layout());
            CHECK(w.set_modifiers({}) && w.key(Key::Escape) && w.save() == base.save());
        }
    }
    Workspace w;
    CHECK(!w.set_modifiers({static_cast<Modifier>(-1)}) && w.modifiers() == Modifiers{});
    CHECK(!w.key(static_cast<Key>(99)) && !w.key(Key::Left));
    CHECK(!w.set_focus({Part::Header,Panel::Assistant}) && !w.set_focus({Part::Canvas,Panel::Tools}));
    CHECK(!w.set_focus({Part::Header,static_cast<Panel>(99)}));
}

void focus_reflow() {
    for (bool left : {false,true}) {
        Workspace w;
        CHECK(w.set_left_handed(left) && w.set_open(Panel::Assistant,true));
        const auto saved = w.save();
        CHECK(w.set_focus({Part::Header,Panel::Assistant}));
        CHECK(w.resize({320,480,96}) && w.focus() == Hit{Part::Tab,Panel::Assistant});
        CHECK(w.key(Key::Activate) && w.layout().panels[3].body.visible());
        CHECK(w.key(Key::Escape) && w.focus() == Hit{Part::Canvas});
        const auto list = w.controls();
        for (const auto& c : list) {
            CHECK(w.focus() == c.id);
            accessible_geometry(w);
            const auto state = w.state();
            w.set_pending_results(1);
            CHECK(w.focus() == c.id && w.controls() == state.controls);
            CHECK(w.key(Key::Next) && w.key(Key::Previous) && w.focus() == c.id);
            CHECK(w.key(Key::Next));
        }
        CHECK(w.focus() == Hit{Part::Canvas});
        CHECK(w.set_focus({Part::Header,Panel::Assistant}) && w.key(Key::Tuck));
        CHECK(w.focus() == Hit{Part::Restore});
        accessible_geometry(w);
        CHECK(w.key(Key::Activate) && !w.tucked() && w.save() == saved);
        CHECK(w.resize({}) && w.set_focus({Part::Body,Panel::Assistant}));
        CHECK(w.set_assistant_detached(true) && w.focus() == Hit{Part::Canvas});
        CHECK(w.resize({1,1,768}) && w.key(Key::Previous) && w.controls().count == 1);
        accessible_geometry(w);
    }
}

void reset_layout() {
    using slopigment::studio::Event;
    for (const auto v : {Viewport{}, Viewport{320,480,96}, Viewport{1,1,768}})
    for (bool closed : {false,true}) for (auto finish : {Event::End, Event::Cancel}) {
        Workspace w(v);
        CHECK(w.set_left_handed(true) && w.set_assistant_detached(true));
        CHECK(w.set_width(Panel::Tools, 701) && w.dock(Panel::Layers, Side::Right, 0));
        if (closed) for (auto p : ids) CHECK(w.set_open(p,false));
        const auto record = w.save();
        CHECK(w.restore(record));
        if (closed) CHECK(w.controls().count == 1 && w.layout().canvas.width == v.width);
        else CHECK(w.key(Key::Tuck));
        w.set_pending_results(7);
        const auto before = w.state();
        auto bad = record;
        bad[6] ^= 1;
        CHECK(!w.restore(bad) && w.state() == before);
        const Stream pen{Source::Pen, 1, 0};
        const Rect paper = w.layout().canvas;
        for (auto e : {Event::Begin,Event::Move}) {
            const std::array sample{PointerSample{e,pen,5,paper.x,paper.y,false,0}};
            CHECK(w.input(sample).hit == Hit{Part::Canvas});
            const auto drawing = w.state();
            CHECK(!w.key(Key::Reset) && !w.reset() && !w.restore(record));
            CHECK(w.state() == drawing && w.stream() == pen);
        }
        const std::array end{PointerSample{finish,pen,6,paper.x,paper.y,false,{}}};
        CHECK(w.input(end).status == Status::Ok && w.save() == record && w.layout() == before.layout);
        CHECK(w.key(Key::Reset) && w.feedback().cue == Cue::Reset);
        CHECK(w.focus() == Hit{Part::Canvas} && !w.tucked() && !w.busy());
        CHECK(w.save() == Workspace{}.save() && w.layout() == Workspace(v).layout());
        CHECK(w.pending_results() == 7 && w.reset() && w.restore(record) && w.save() == record);
    }
}

void keyboard_limits() {
    for (bool left : {true,false}) {
        const auto inward = left ? Key::Left : Key::Right;
        const auto outward = left ? Key::Right : Key::Left;
        Workspace w;
        CHECK(w.set_left_handed(left) && w.set_focus({Part::Header,Panel::Tools}));
        CHECK(w.key(Key::Activate));
        for (int i = 0; i < 3; ++i) CHECK(w.key(inward) && w.feedback().cue == Cue::Insert);
        const auto edge = w.layout();
        CHECK(w.key(inward) && w.feedback().cue == Cue::Limit && w.feedback().commit_ready);
        accessible_geometry(w);
        CHECK(w.key(Key::Activate) && w.layout() == edge && w.feedback().cue == Cue::Committed);
        CHECK(w.reset() && w.set_left_handed(left) && w.resize({256,400,96}));
        CHECK(w.set_focus({Part::Splitter,Panel::Tools}));
        const auto before = w.save();
        CHECK(w.key(Key::Activate) && w.key(inward) && w.key(outward));
        CHECK(w.feedback().cue == Cue::Limit && !w.feedback().commit_ready);
        CHECK(w.key(Key::Activate) && w.save() == before);
        CHECK(w.resize({}) && w.key(Key::Activate));
        CHECK(w.key(inward) && w.feedback().width_dip == 81);
        accessible_geometry(w);
        CHECK(w.resize({701,600,137}) && w.layout().viewport == Viewport{});
        CHECK(w.key(Key::Escape) && w.save() == before && w.layout().viewport == Viewport{701,600,137});
        CHECK(w.resize({}) && w.key(Key::Activate));
        for (int i = 0; i < 16; ++i) CHECK(w.key(inward));
        auto pen = Workspace{};
        CHECK(pen.restore(before));
        const int grip = pen.layout().panels[0].splitter.x;
        const int x = grip + (left ? -16 : 16);
        CHECK(pen.begin(0,grip,0) == w.focus() && pen.move(0,x,0));
        CHECK(pen.feedback() == w.feedback() && w.key(Key::Activate) && pen.end(0,x,0));
        CHECK(w.state() == pen.state());
    }
}

void pointer_replay() {
    using slopigment::studio::Event;
    constexpr Stream own{Source::Pen, 7, 25};
    constexpr Hit handle{Part::Header, Panel::Tools};
    Workspace mouse;
    constexpr Stream other_path{Source::Mouse, 7, 25};
    const std::array drag{
        PointerSample{Event::Begin,other_path,0,0,0,false,{}},
        PointerSample{Event::Move,other_path,1,1279,0,false,{}},
        PointerSample{Event::End,other_path,2,1279,0,false,{}}};
    CHECK(mouse.input({}).status == Status::Invalid);
    for (int i = 0; i < 3; ++i) {
        auto bad = drag;
        if (i == 0) bad.back().pressure = 0;
        if (i == 1) bad.back().eraser = true;
        if (i == 2) bad.back().event = static_cast<Event>(99);
        CHECK(mouse.input(bad).status == Status::Unsupported);
        CHECK(mouse.state() == Workspace{}.state() && !mouse.revision());
    }
    CHECK(mouse.input(drag) == Route{Status::Ok,handle,false,3});
    CHECK(mouse.feedback().position == Position{Side::Right,0,4});
    CHECK(mouse.revision() == 3);
    for (bool canvas : {false, true}) for (bool cancel : {false, true}) {
        const Hit start = canvas ? Hit{Part::Canvas} : handle;
        const std::array events{
            PointerSample{Event::Begin, own, 7, canvas ? 130 : 10, 10, false, 312},
            PointerSample{Event::Move, own, 8, 600, 100, true, 0},
            PointerSample{Event::Move, own, 9, 1279, 10, true, {}},
            PointerSample{cancel ? Event::Cancel : Event::End, own, 10, 1279, 10, true, 0}
        };
        Workspace reference;
        const auto initial = reference.save();
        if (!canvas && !cancel) CHECK(reference.dock(Panel::Tools, Side::Right, 0));
        // All eight groupings. Each notification contains its last point exactly once.
        for (unsigned mask = 0; mask < 8; ++mask) {
            Workspace w;
            std::size_t offset = 0, notifications = 0, samples = 0;
            for (std::size_t i = 0; i < events.size(); ++i) {
                if (i + 1 < events.size() && !(mask & (1U << i))) continue;
                const auto batch = std::span{events}.subspan(offset, i + 1 - offset);
                const auto result = w.input(batch);
                CHECK(result == Route{Status::Ok, start, false, batch.size()});
                ++notifications;
                samples += result.samples;
                offset = i + 1;
                if (i + 1 == events.size()) break;
                CHECK(w.stream() == own && w.owner() == 25 && w.captured() == start);
                CHECK(w.save() == initial);
                const auto state = w.state();
                CHECK(!state.eraser && state.last_time_us == events[i].time_us);
                const auto revision = w.revision();
                w.set_pending_results(8);
                CHECK(w.revision() == revision && w.state().controls == state.controls);
                w.set_pending_results(0);
                CHECK(w.state() == state);
                const auto before = w.layout();
                const auto feedback = w.feedback();
                for (auto other : {Stream{Source::Mouse,7,25}, Stream{Source::Pen,8,25},
                                   Stream{Source::Pen,7,26}}) {
                    for (auto phase : {Event::Begin, Event::Move, Event::End, Event::Cancel}) {
                        const std::array stray{PointerSample{phase, other, 20, 0, 0, false, {}}};
                        CHECK(w.input(stray).status == (phase == Event::Begin ?
                              Status::Busy : Status::WrongOwner));
                    }
                }
                CHECK(!w.move(25, 0, 0) && !w.end(25, 0, 0) && !w.cancel(25));
                const std::array stale{PointerSample{Event::End, own, 6, 15, 15, false, {}}};
                CHECK(w.input(stale).status == Status::Stale);
                CHECK(w.layout() == before && w.feedback() == feedback && w.stream() == own);
            }
            CHECK(samples == events.size() && notifications == 1 + (mask & 1U) +
                  ((mask >> 1) & 1U) + ((mask >> 2) & 1U));
            CHECK(!w.busy() && w.save() == reference.save() && w.layout() == reference.layout());
            CHECK(w.input(std::span{events}.last(1)).status == Status::WrongOwner);
            const int x = w.layout().canvas.x;
            const std::array erase{PointerSample{Event::Begin, own, 11, x, 0, true, 123},
                                   PointerSample{Event::End, own, 12, x, 0, false, {}}};
            CHECK(w.input(erase) == Route{Status::Ok, {Part::Canvas}, true, 2});
            CHECK(!w.busy());
        }
        Workspace w;
        auto bad = events;
        bad[2].stream.source = Source::Legacy;
        CHECK(w.input(bad).status == Status::Unsupported);
        bad = events;
        bad[2].event = Event::End;
        CHECK(w.input(bad).status == Status::WrongOwner);
        CHECK(!w.busy() && w.save() == initial && w.layout() == Workspace{}.layout());
    }
}

void tip_switch() {
    using slopigment::studio::Event;
    Workspace w;
    slopigment::Canvas ink(32,16);
    const Stream pen{Source::Pen, 5, 4};
    const int x = w.layout().canvas.x;
    for (const bool erase : {false,true}) {
        const std::array points{
            PointerSample{Event::Begin,pen,0,x+4,8,erase,65535},
            PointerSample{Event::Move,pen,1,x+20,8,!erase,65535},
            PointerSample{Event::End,pen,2,x+20,8,!erase,0}};
        const auto route = w.input(points);
        CHECK(route == Route{Status::Ok,{Part::Canvas},erase,3});
        slopigment::Stroke stroke(ink,{1,1,route.eraser});
        for (const auto& point : points) if (point.event != Event::End)
            stroke.append({point.x-x, point.y, *point.pressure, true});
        stroke.finish();
        for (int col = 4; col <= 20; ++col) CHECK(ink.alpha(col,8) == (erase ? 0 : 65535));
    }
    const std::array eraser{PointerSample{Event::Begin,pen,3,0,0,true,65535}};
    CHECK(w.input(eraser).status == Status::Unsupported && !w.busy());
}

void bad_inputs() {
    Workspace w;
    CHECK(rejects([] { Workspace invalid({-1, 640, 96}); }));
    CHECK(w.set_left_handed(true) && w.set_width(Panel::Tools, 333) && w.set_tucked(true));
    const auto before = w.layout();
    const auto saved = w.save();
    const Panel bad = static_cast<Panel>(255);
    CHECK(!w.resize({INT_MIN, 1, 96}) && !w.resize({1, 0, 96}));
    CHECK(!w.resize({1, 1, 47}) && !w.resize({1, 1, 769}));
    CHECK(!w.dock(bad, Side::Left, 0) && !w.dock(Panel::Tools, static_cast<Side>(2), 0));
    CHECK(!w.dock(Panel::Layers, Side::Left, -1) && !w.dock(Panel::Layers, Side::Left, 3));
    CHECK(!w.set_width(bad, 128) && !w.set_open(Panel::Count, true) && !w.select_tab(bad));
    for (Panel p : ids) {
        CHECK(!w.set_width(p, minimum[ix(p)] - 1));
        CHECK(!w.set_width(p, max_width_dip + 1));
    }
    CHECK(w.layout() == before && w.save() == saved);

    constexpr SavedLayout v1{'S','P','D',1,0, 0,0,1,80,0, 1,1,1,112,0,
                             1,0,1,144,0, 1,2,0,224,0, 98,234,135,50};
    CHECK(Workspace{}.save() == v1);
    int rejected = 0;
    auto reject = [&](std::span<const std::uint8_t> bytes) {
        CHECK(!w.restore(bytes));
        CHECK(w.save() == saved && w.layout() == before && w.tucked());
        ++rejected;
    };
    for (std::size_t n = 0; n < v1.size(); ++n) reject(std::span{v1}.first(n));
    std::array<std::uint8_t, v1.size() + 1> extra{};
    std::copy(v1.begin(), v1.end(), extra.begin());
    reject(extra);
    for (std::size_t i = 0; i < v1.size(); ++i) for (unsigned bit = 0; bit < 8; ++bit) {
        auto bytes = v1;
        bytes[i] ^= static_cast<std::uint8_t>(1u << bit);
        reject(bytes);
    }

    // Correct the check value so each malformed field reaches its own validator.
    for (auto [offset, value] : std::array<std::pair<std::size_t, std::uint8_t>, 12>{{
            {0, 0}, {3, 2}, {4, 4}, {5, 2}, {6, 1}, {11, 0}, {16, 255}, {21, 1},
            {17, 2}, {8, 55}, {14, 8}, {23, 159}}}) {
        auto bytes = v1;
        bytes[offset] = value;
        std::uint32_t sum = 2166136261u;
        for (std::size_t i = 0; i < 25; ++i) sum = (bytes[i] ^ sum) * 16777619u;
        for (std::size_t i = 25; i < 29; ++i) {
            bytes[i] = static_cast<std::uint8_t>(sum);
            sum >>= 8;
        }
        reject(bytes);
    }
    CHECK(rejected == 274);
    CHECK(w.restore(v1) && !w.tucked() && w.layout() == Workspace{}.layout());
}
} // namespace

int main() {
    try {
        defaults();
        drag_panels();
        inverse_drags();
        paper_edges();
        capture();
        small_screens();
        round_trips();
        reorder_parity();
        pending_while_drawing();
        pointer_replay();
        tip_switch();
        command_parity();
        modifier_feedback();
        focus_reflow();
        reset_layout();
        keyboard_limits();
        bad_inputs();
        std::cout << "Docking passed, " << checked_layouts << " layouts, "
                  << checked_drops << " keyboard/pen drops checked\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
