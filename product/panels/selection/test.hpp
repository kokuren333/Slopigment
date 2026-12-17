// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "product/panels/selection/selection.hpp"
#include "test_support.hpp"
#include <algorithm>
#include <array>
#include <iostream>
#include <set>

#ifdef NDEBUG
#error dock_selection_test requires assertions in Release
#endif

namespace slopigment::studio::dockui::selection::tests {
using E = surface::Event;
using Rect = surface::Rect;
using Point = lasso::Point;
using Box = std::array<Point, 4>;
using MaskPixels = std::vector<lasso::ReviewPixel>;

inline Box box(int l, int t, int r, int b) { return {{{l, t}, {r, t}, {r, b}, {l, b}}}; }

inline bool same(Bounds a, Bounds b) {
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

inline bool contains(Rect outer, Rect inner) {
    return inner.visible() && outer.contains(inner.x, inner.y) &&
           outer.contains(inner.x + inner.width - 1, inner.y + inner.height - 1);
}

inline bool overlaps(Rect a, Rect b) {
    return a.x < b.x + b.width && b.x < a.x + a.width && a.y < b.y + b.height && b.y < a.y + a.height;
}

inline Point center(Rect r) { return {r.x + r.width / 2, r.y + r.height / 2}; }

inline Point mapped(Rect paper, Bounds source, Point p) {
    const auto project = [](int q, int begin, int length, int a, int b) {
        return begin + int((2 * (std::int64_t(q) - a) + 1) * length / (2 * (b - a)));
    };
    return {project(p.x, paper.x, paper.width, source.left, source.right),
            project(p.y, paper.y, paper.height, source.top, source.bottom)};
}

struct Sheet {
    integration::Session session;
    workbench::Workspace workspace;
    Context ctx;
    Tools tools;
    Ptr panel{make_selection()};
    Editor* edit{editor(*panel)};
    Rect rect{37, 61, 240, 360};
    int dpi{96};
    View view;

    explicit Sheet(int w = 14, int h = 10, std::uint64_t id = 41)
        : session(id, w, h), workspace(session), ctx{session, workspace, session.document().target()} {
        CHECK(panel && edit && panel->title() == u8"選択範囲");
        render();
    }
    void sync() {
        workspace.sync();
        ctx.target = session.document().target();
        render();
    }
    void render() { view = panel->render(ctx, tools, rect, dpi); }
    State state() const { return edit->state(ctx); }
    Bounds page() const {
        const auto& layers = session.document().layers();
        return {0, 0, layers.width(), layers.height()};
    }
    const Control& control(Action a) const {
        for (const auto& c : view.controls)
            if (c.hit.id == static_cast<surface::Id>(a)) return c;
        throw std::runtime_error("missing control " + std::string(operation(a)));
    }
    Rect bounds(Action a) const { return control(a).hit.bounds; }
    Result send(E e, Action a, Point p = {}, std::uint32_t pointer = 9, Origin o = Origin::Human) {
        return panel->route(ctx, tools, {{e, p.x, p.y, pointer}, static_cast<surface::Id>(a), o, ctx.target});
    }
    Result click(Action a, bool keyboard = false) {
        render();
        CHECK(control(a).hit.enabled);
        auto point = center(bounds(a));
        if (!keyboard) {
            CHECK(send(E::Down, a, point).consumed);
            render();
        }
        auto result = send(keyboard ? E::Activate : E::Up, a, keyboard ? Point{} : point);
        CHECK(result.consumed && result.verdict == Verdict::Ready);
        render();
        return result;
    }
    Reply run(Action a, Arguments args = {}, Origin origin = Origin::Human) {
        return edit->execute(ctx, tools, {state().token, origin, operation(a), 1, args});
    }
    Reply stage(lasso::Contour contour, Origin origin = Origin::Human) {
        return run(Action::Stage, Stage{{&contour, 1}}, origin);
    }
    MaskPixels read(Origin origin = Origin::Human) {
        auto result = run(Action::Review, lasso::Review{page(), 65535}, origin);
        CHECK(result.result.verdict == Verdict::Ready && !result.result.changed);
        CHECK(result.selected == state().selected && same(result.region, page()));
        return result.pixels;
    }
    void trace_in_dock(lasso::Contour loop, Bounds source = {}) {
        render();
        CHECK(control(Action::Stage).hit.enabled);
        const auto paper = bounds(Action::Stage);
        if (source.empty()) source = page();
        for (std::size_t i = 0; i < loop.size(); ++i) {
            const auto p = mapped(paper, source, loop[i]);
            const auto kind = i == 0 ? E::Down : i + 1 == loop.size() ? E::Up : E::Move;
            const auto result = send(kind, Action::Stage, p);
            CHECK(result.consumed && result.verdict == Verdict::Ready);
            render();
        }
        CHECK(state().owner == Origin::Human && !state().captured);
    }
    Result mouse(input::Action a, Point screen, std::uint32_t pointer = 11) {
        input::PointerInput packet{input::Source::Mouse, pointer, a, screen.x, screen.y, true,
                                   a == input::Action::Down || a == input::Action::Update};
        return edit->canvas(ctx, tools, {packet, ctx.target});
    }
};

std::uint32_t pixel(const View&, Point);
void geometry();
void canvas_events();
void target_guards();
void mask_checks();
void canvas_overlay();
} // namespace slopigment::studio::dockui::selection::tests
