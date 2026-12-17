// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "manga.hpp"
#include "test_support.hpp"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <stdexcept>
#include <string>

#ifdef NDEBUG
#error "dock_manga requires active assertions, including in Release"
#endif

namespace manga_checks {
using namespace slopigment::studio;
namespace ui = dockui;
namespace m = dockui::manga;
namespace p = panels;
using E = surface::Event;
using surface::Rect;
using surface::Id;
using p::Status;
struct Pixel { int x{}, y{}; };

inline Pixel at(Rect r, double x = 0.5, double y = 0.5) {
    return {r.x + int(x * r.width), r.y + int(y * r.height)};
}
inline p::Point document_point(Rect r, const p::Layout& page, Pixel p) {
    return {(p.x - r.x + 0.5) * page.width_px / r.width, (p.y - r.y + 0.5) * page.height_px / r.height};
}

inline ui::Control find(const ui::View& view, std::string_view operation) {
    for (const auto& control : view.controls)
        if (control.operation == operation) return control;
    throw std::runtime_error("missing control " + std::string(operation));
}

inline bool has_text(const ui::View& view, gui::View value) {
    return std::any_of(view.paint.begin(), view.paint.end(), [&](const auto& draw) {
        return draw.op == surface::Op::Text && draw.text.find(value) != gui::View::npos;
    });
}

inline std::vector<p::PanelId> ids(const p::Layout& page) {
    std::vector<p::PanelId> result;
    for (const auto& panel : page.panels) result.push_back(panel.id);
    return result;
}

struct Fixture {
    integration::Session session;
    workbench::Workspace workspace{session};
    ui::Context context{session, workspace, session.document().target()};
    ui::Ptr dock = ui::make_manga();
    m::MangaPanel& panel = dynamic_cast<m::MangaPanel&>(*dock);
    ui::Tools tools{{100, 200, 300, 64000}, 7, 100, 1200, true, true};
    Rect bounds{71, 46, 320, 600};
    int dpi{96};
    Fixture(int width = 600, int height = 900) : session(1, width, height) {
        assert(dock && dock->title() == u8"コマ割り");
    }
    m::Snapshot state() {
        auto state = panel.inspect(context);
        CHECK(state);
        return *state;
    }
    ui::View view() { return dock->render(context, tools, bounds, dpi); }
    surface::Action action(std::string_view name) { return find(view(), name).hit; }
    ui::Result event(E kind, Id id, Pixel xy = {}, std::uint32_t pointer = 7,
                     Origin origin = Origin::Human, std::optional<Target> expected = {}) {
        return dock->route(context, tools,
            {{kind, xy.x, xy.y, pointer}, id, origin, expected.value_or(context.target)});
    }
    void key(std::string_view op, Origin origin = Origin::Human) {
        const auto a = action(op);
        if (!a.enabled) throw std::runtime_error("disabled action " + std::string(op));
        const auto r = event(E::Activate, a.id, {-2000, -2000}, 0, origin);
        if (!r.consumed || r.verdict != Verdict::Ready)
            throw std::runtime_error(std::string(op) + " " + gui::bytes(r.message));
    }
    void tap(std::string_view op, std::optional<Pixel> spot = {}) {
        const auto a = action(op);
        CHECK(a.enabled);
        const auto pixel = spot.value_or(at(a.bounds));
        const auto down = event(E::Down, a.id, pixel);
        CHECK(down.consumed && down.verdict == Verdict::Ready && !down.changed);
        (void)view();
        const auto up = event(E::Up, a.id, pixel);
        CHECK(up.consumed && up.verdict == Verdict::Ready);
    }
    void drag(std::string_view op, Pixel a, Pixel b) {
        const auto hit = action(op);
        CHECK(hit.enabled && hit.bounds.contains(a.x,a.y) && hit.bounds.contains(b.x,b.y));
        CHECK(event(E::Down, hit.id, a).consumed);
        CHECK(event(E::Move, hit.id, b).verdict == Verdict::Ready);
        (void)view();
        const auto up = event(E::Up, hit.id, b);
        CHECK(up.consumed && up.verdict == Verdict::Ready && up.changed);
    }
    m::Reply run(const p::Command& command, Origin origin = Origin::Automation) {
        const auto op = p::operations()[command.index()];
        return panel.execute_named(context, state().token, origin, op.id, op.version, command);
    }
    m::Reply ok(const p::Command& command, Origin origin = Origin::Automation) {
        const auto reply = run(command, origin);
        if (reply.status != Status::Ok || !reply.layout)
            throw std::runtime_error(std::string(p::operations()[command.index()].id) + " " +
                                     std::string(p::status_id(reply.status)));
        CHECK(reply.token == state().token);
        return reply;
    }
    void no_ink() const {
        const auto& doc = session.document();
        CHECK(doc.target() == Target{1, 0, 1} && !doc.drawing() && !doc.undo_depth() && !doc.redo_depth());
        CHECK(doc.layers().layer_count() == 2 && !doc.layers().canvas(1).tile_count());
        CHECK(!workspace.unsaved() && !workspace.captured());
        CHECK(tools.foreground == color::Rgba16{100, 200, 300, 64000});
        CHECK(tools.wet && tools.lasso && tools.radius_px == 7 && tools.pickup == 100 && tools.deposit == 1200);
    }
};

void surface_layout();
void diagonal_drag();
void spacing_comparison();
void dense_grid();
void page_margins();
void reading_check();
void vertical_sequence();
void spread_focus();
} // namespace manga_checks
