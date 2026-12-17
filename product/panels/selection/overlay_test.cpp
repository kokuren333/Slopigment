// SPDX-License-Identifier: Apache-2.0
#include "test.hpp"
#include "product/workbench/detail.hpp"
#include <climits>

namespace slopigment::studio::dockui::selection::tests {
namespace {
constexpr workbench::Palette c{};
constexpr unsigned untouched = 0x1000000;

struct Surface {
    Rect bounds;
    std::vector<unsigned> cells;

    explicit Surface(Rect r)
        : bounds(r), cells(static_cast<std::size_t>(r.width * r.height), untouched) {}

    unsigned& at(int x, int y) {
        CHECK(bounds.contains(x, y));
        return cells[static_cast<std::size_t>((y - bounds.y) * bounds.width + x - bounds.x)];
    }
    void draw(Sheet& s, Rect clip) {
        const auto overlay = s.edit->overlay(s.ctx, s.tools, clip);
        CHECK(overlay.status == lasso::Status::Ok);
        for (const auto& d : overlay.paint) {
            CHECK(d.op == surface::Op::Fill && d.text.empty());
            CHECK(contains(clip, d.bounds) && contains(bounds, d.bounds));
            for (int y = d.bounds.y; y < d.bounds.y + d.bounds.height; ++y)
                for (int x = d.bounds.x; x < d.bounds.x + d.bounds.width; ++x)
                    at(x, y) = d.rgb;
        }
    }
};

Surface repaint(Sheet& s) {
    const auto visible = s.workspace.layout().visible;
    Surface whole(visible), parts(visible);
    whole.draw(s, s.workspace.layout().client);
    for (int y = 0; y < visible.height; y += 59) for (int x = 0; x < visible.width; x += 47)
        parts.draw(s, {visible.x + x, visible.y + y, std::min(47, visible.width - x),
                       std::min(59, visible.height - y)});
    CHECK(whole.cells == parts.cells);
    return whole;
}

void collapsed_edges() {
    Sheet s(1600, 1200);
    CHECK(s.workspace.activate(workbench::Fit).verdict == Verdict::Ready);
    s.workspace.resize({340, 260, 96});
    const auto paper = s.workspace.layout().paper;
    CHECK(paper == s.workspace.layout().visible && paper.width < 400);
    s.click(Action::Replace);
    for (const auto p : {Point{0, 0}, Point{1599, 0}, Point{0, 1199}, Point{1599, 1199},
                         Point{24, 15}, Point{671, 889}}) {
        CHECK(s.stage(box(p.x, p.y, p.x + 1, p.y + 1)).state.selected == 1);
        const auto at = mapped(paper, s.page(), p);
        auto view = repaint(s);
        CHECK(view.at(at.x, at.y) == c.accent);
        CHECK(std::ranges::count(view.cells, c.accent) == 1);
        CHECK(s.run(Action::Cancel).result.changed);
    }
}

void bounded_redraw() {
    // Parity across horizontal and vertical strips leaves isolated cells.
    // A single large request exceeds the outline budget. Smaller repaints
    // must still reconstruct every selected pixel without a new selection.
    constexpr int n = 256;
    Sheet s(n, n);
    CHECK(s.workspace.activate(workbench::Actual).verdict == Verdict::Ready);
    const auto r = s.workspace.layout().visible;
    CHECK(r.width == n && r.height == n);
    std::vector<Box> stripes;
    for (int i = 0; i < n; i += 2) {
        stripes.push_back(box(i, 0, i + 1, n));
        stripes.push_back(box(0, i, n, i + 1));
    }
    std::vector<lasso::Contour> contours(stripes.begin(), stripes.end());
    s.click(Action::Lasso);
    const auto staged = s.run(Action::Stage, Stage{contours});
    CHECK(staged.state.selected == n * n / 2);
    const auto full = s.edit->overlay(s.ctx, s.tools, r);
    CHECK(full.status == lasso::Status::Limit && full.paint.empty());
    Surface parts(r);
    for (int y = 0; y < n; y += 64) for (int x = 0; x < n; x += 64)
        parts.draw(s, {r.x + x, r.y + y, 64, 64});
    for (int y = 0; y < n; ++y) for (int x = 0; x < n; ++x)
        CHECK((parts.at(r.x + x, r.y + y) == c.accent) == ((x ^ y) % 2 == 1));
    CHECK(s.state().token == staged.state.token && s.state().owner == Origin::Human);
    CHECK(s.run(Action::Cancel).result.changed && !s.state().selected);
}
} // namespace

void canvas_overlay() {
    collapsed_edges();
    bounded_redraw();
    Sheet s(159, 119);
    const auto outer = box(3, 4, 155, 115), hole = box(32, 22, 79, 77);
    const std::array<lasso::Contour, 2> contours{outer, hole};
    s.click(Action::Replace);
    CHECK(s.workspace.activate(workbench::Actual).verdict == Verdict::Ready);
    const auto& layout = s.workspace.layout();
    CHECK(layout.paper.width == 159 && layout.paper.height == 119);
    CHECK(s.run(Action::Stage, Stage{contours}).result.changed);
    auto preview = repaint(s);
    auto expected = s.read();
    CHECK(preview.cells.size() == expected.size());
    for (std::size_t i = 0; i < expected.size(); ++i)
        CHECK((preview.cells[i] == c.accent) == expected[i].edge);

    CHECK(s.run(Action::Apply).result.changed);
    auto accepted = repaint(s);
    for (std::size_t i = 0; i < expected.size(); ++i)
        CHECK((accepted.cells[i] == c.ink) == expected[i].edge);
    CHECK(accepted.at(layout.paper.x + 128, layout.paper.y + 64) == untouched);
    CHECK(s.run(Action::Undo).result.changed);
    CHECK(s.edit->overlay(s.ctx, s.tools, layout.visible).paint.empty());
    CHECK(s.run(Action::Redo).result.changed && repaint(s).cells == accepted.cells);
    CHECK(s.run(Action::Clear).result.changed && s.edit->overlay(s.ctx, s.tools, layout.visible).paint.empty());
    CHECK(s.run(Action::Cancel).result.changed && repaint(s).cells == accepted.cells);
    CHECK(s.session.document().undo_depth() == 0 && !s.workspace.unsaved());

    s.workspace.resize({1690, 1060, 144});
    CHECK(s.workspace.wheel(11).verdict == Verdict::Ready);
    CHECK(layout.paper != layout.visible);
    const auto v = layout.visible;
    auto zoomed = repaint(s);
    CHECK(std::ranges::count(zoomed.cells, c.ink) > 0);
    const auto original = s.state().token;
    const auto down = Point{v.x + 17, v.y + 25};
    CHECK(s.mouse(input::Action::Down, down).changed);
    CHECK(s.mouse(input::Action::Update, {v.x + v.width - 19, v.y + v.height / 2}).changed);
    CHECK(s.mouse(input::Action::Update, {v.x - 110, v.y + v.height - 47}).changed);
    auto dragging = repaint(s);
    CHECK(std::ranges::count(dragging.cells, c.focus) > 0);
    CHECK(std::ranges::count(dragging.cells, c.soft) > 0);
    CHECK(s.state().token == original && s.state().captured && !s.state().owner);
    s.edit->capture_lost();
    CHECK(repaint(s).cells == zoomed.cells);
    CHECK(s.edit->overlay(s.ctx, s.tools, {INT_MAX - 20, 7, 200, 200}).paint.empty());
    s.ctx.busy = true;
    CHECK(s.edit->overlay(s.ctx, s.tools, v).status == lasso::Status::Busy);
    s.ctx.busy = false;
    s.click(Action::Draw);
    CHECK(s.edit->overlay(s.ctx, s.tools, v).paint.empty());
    s.click(Action::Lasso);
    CHECK(s.session.set_locked(s.ctx.target, true) == Verdict::Ready);
    CHECK(s.edit->overlay(s.ctx, s.tools, v).status == lasso::Status::Stale);
    std::cout << "canvas outlines and partial redraw checked\n";
}
} // namespace slopigment::studio::dockui::selection::tests
