// SPDX-License-Identifier: Apache-2.0
#include "test.hpp"
#include "product/workbench/detail.hpp"
#include "tools/assistant/json.hpp"
#include <limits>

namespace slopigment::studio::dockui::selection::tests {
namespace {
constexpr workbench::Palette colors{};

bool utf8(gui::View text) {
    return !text.empty() && text.find_first_of(u8"\n\r\0", 0, 3) == text.npos &&
           assistant::valid_utf8(std::string(text.begin(), text.end()));
}

void inspect(const Sheet& s, bool active = true) {
    const auto& out = s.view;
    std::set<surface::Id> ids;
    std::set<std::string> ops;
    std::set<gui::Text> labels;
    std::vector<Rect> text;
    for (const auto& d : out.paint) {
        CHECK(contains(s.rect, d.bounds) && d.rgb <= 0xffffff);
        if (d.op == surface::Op::Text) {
            CHECK(utf8(d.text));
            CHECK(d.bounds.height >= (11 * s.dpi + 48) / 96);
            for (auto r : text) CHECK(!overlaps(r, d.bounds));
            text.push_back(d.bounds);
        } else CHECK(d.text.empty());
    }
    for (const auto& a : out.controls) {
        CHECK(a.hit.id && ids.insert(a.hit.id).second && contains(s.rect, a.hit.bounds));
        CHECK(utf8(a.label) && labels.insert(a.label).second && ops.insert(a.operation).second);
        const auto action = static_cast<Action>(a.hit.id);
        CHECK(a.operation == operation(action) && a.operation.starts_with("selection."));
        for (const auto& other : out.controls)
            if (a.hit.id != other.hit.id) CHECK(!overlaps(a.hit.bounds, other.hit.bounds));
        if (action == Action::Stage) continue;
        CHECK(a.hit.bounds.height >= (26 * s.dpi + 48) / 96);
        CHECK(std::ranges::count_if(text, [&](auto r) { return contains(a.hit.bounds, r); }) == 1);
        if (a.selected) {
            CHECK(std::ranges::any_of(out.paint, [&](const auto& d) {
                return d.op == surface::Op::Fill && contains(a.hit.bounds, d.bounds) &&
                       d.bounds.width == a.hit.bounds.width && d.bounds.height < a.hit.bounds.height;
            }));
        }
    }
    if (!active) return;
    CHECK(out.controls.size() == 14);
    CHECK(s.control(Action::Lasso).selected == s.tools.lasso);
    CHECK(s.control(Action::Draw).selected != s.tools.lasso);
    CHECK(s.control(Action::Apply).hit.enabled == (s.state().owner == Origin::Human));
    CHECK(s.control(Action::Cancel).hit.enabled == (s.state().owner == Origin::Human));
}

bool has(const View& view, gui::View text) {
    return std::ranges::any_of(view.paint, [&](const auto& d) { return d.text == text; });
}

void layout_and_pointer() {
    Sheet s;
    CHECK(s.state().mode == lasso::Mode::Replace && !s.tools.lasso && !s.state().selected);
    CHECK(!s.control(Action::Stage).hit.enabled && !s.control(Action::Clear).hit.enabled);
    CHECK(!s.control(Action::Detail).hit.enabled && !s.control(Action::Undo).hit.enabled);
    std::size_t layouts = 0;
    for (auto window : {Rect{37, 61, 240, 360}, Rect{213, 127, 320, 600},
                        Rect{-51, -16, 210, 300}, Rect{4, 9, 237, 453}}) {
        for (int dpi = 48; dpi <= 288; ++dpi) {
            s.dpi = dpi;
            const auto px = [dpi](int x) { return (x * dpi + 48) / 96; };
            s.rect = {window.x, window.y, px(window.width), px(window.height)};
            s.render();
            inspect(s);
            ++layouts;
        }
    }
    for (int dpi : {96, 120, 144, 168, 192, 240, 384, 768}) {
        s.dpi = dpi;
        s.rect = {101, 73, 240 * dpi / 96, 360 * dpi / 96};
        s.click(Action::Lasso);
        CHECK(s.control(Action::Stage).hit.enabled);
        const auto control = s.bounds(Action::Add);
        const auto start = center(control);
        const auto at_edge = Point{control.x + control.width, start.y};
        CHECK(!s.send(E::Down, Action::Add, at_edge).consumed);
        CHECK(!s.send(E::Down, Action::Add, {control.x - s.rect.x, control.y - s.rect.y}).consumed);
        CHECK(!s.send(E::Down, Action::Add, center(s.bounds(Action::Replace))).consumed);
        CHECK(s.send(E::Down, Action::Add, start).consumed);
        CHECK(s.send(E::Up, Action::Add, start, 10).verdict == Verdict::Busy && s.state().captured);
        CHECK(s.send(E::Activate, Action::Draw).verdict == Verdict::Busy && s.tools.lasso);
        CHECK(s.send(E::Up, Action::Add, at_edge).consumed && !s.state().captured);
        CHECK(s.state().mode == lasso::Mode::Replace);
        CHECK(s.send(E::Down, Action::Add, start).consumed);
        CHECK(s.send(E::Up, Action::Subtract, start).consumed && !s.state().captured);
        CHECK(s.state().mode == lasso::Mode::Replace);
        CHECK(s.send(E::Down, Action::Add, start).consumed);
        CHECK(s.send(E::Cancel, Action::Add).consumed && !s.state().captured);
        CHECK(!s.send(E::Up, Action::Add, start).changed);
        CHECK(s.send(E::Down, Action::Add, start).consumed);
        ++s.rect.x;
        s.render();
        CHECK(!s.state().captured && !s.send(E::Up, Action::Add, start).changed);
        CHECK(s.click(Action::Add, true).changed && s.state().mode == lasso::Mode::Add);
        CHECK(!s.click(Action::Add).changed);
        s.click(Action::Replace);
        s.trace_in_dock(box(2, 2, 10, 8));
        CHECK(s.state().selected == 48 && has(s.view, u8"仮選択"));
        inspect(s);
        const auto paper = s.bounds(Action::Stage);
        for (int y = 0; y < 10; ++y) for (int x = 0; x < 14; ++x) {
            const auto color = pixel(s.view, mapped(paper, s.page(), {x, y}));
            const bool selected = x >= 2 && x < 10 && y >= 2 && y < 8;
            CHECK(color == (selected ? colors.accent : colors.dim));
        }
        s.click(Action::Cancel, true);
        CHECK(!s.state().selected && !s.state().undo);
        s.click(Action::Draw);
    }

    s.dpi = 96;
    for (auto tiny : {Rect{}, Rect{0, 0, 0, 100}, Rect{51, 42, 1, 1}, Rect{7, 3, 64, 150},
                      Rect{7, 3, 240, 220}, Rect{std::numeric_limits<int>::max(), 3, 240, 360}}) {
        s.rect = tiny;
        s.render();
        CHECK(s.view.controls.empty());
        inspect(s, false);
    }
    std::cout << layouts << " scaled layouts checked\n";
}

void padded_inspection() {
    Sheet s(24, 18);
    s.rect = {49, 27, 640, 1200};
    s.dpi = 192;
    s.click(Action::Replace);
    s.trace_in_dock(box(7, 5, 15, 11));
    const auto before = s.read();
    CHECK(!s.state().detail && s.state().selected == 48);
    s.click(Action::Detail);
    CHECK(s.state().detail && s.read() == before && s.state().undo == 0);
    CHECK(has(s.view, u8"8 × 6 px"));
    const auto paper = s.bounds(Action::Stage);
    const Bounds expanded{6, 4, 16, 12};
    for (int y = 4; y < 12; ++y) for (int x = 6; x < 16; ++x) {
        const auto color = pixel(s.view, mapped(paper, expanded, {x, y}));
        const bool margin = x == 6 || x == 15 || y == 4 || y == 11;
        CHECK(color == (margin ? colors.dim : colors.accent));
    }
    s.click(Action::Apply);
    s.click(Action::Add);
    s.trace_in_dock(box(6, 6, 8, 9), expanded);
    CHECK(s.state().selected == 51 && same(s.state().bounds, {6, 5, 15, 11}));
    s.click(Action::Cancel);
    CHECK(s.read() == before);
    s.click(Action::Page);
    s.click(Action::Replace);
    s.trace_in_dock(box(0, 0, 11, 9));
    s.click(Action::Detail);
    const auto corner = s.bounds(Action::Stage);
    CHECK(pixel(s.view, mapped(corner, {0, 0, 13, 11}, {0, 0})) == colors.accent);
    CHECK(pixel(s.view, mapped(corner, {0, 0, 13, 11}, {11, 9})) == colors.dim);
    CHECK(s.send(E::Escape, Action{}).changed && s.read() == before);
}

void reduced_pixel_centres() {
    // Reduce by just one row and column. The client cell with centre over
    // (1,1) must not paint the selection in the preceding cell.
    Sheet s(193, 161);
    s.rect = {43, 66, 222, 600};
    s.click(Action::Replace);
    const auto paper = s.bounds(Action::Stage);
    CHECK(paper.width == 192 && paper.height == 160);
    const auto cell = [&](int x, int y) { return Point{paper.x + x, paper.y + y}; };
    for (const auto p : {Point{1, 1}, Point{19, 43}, Point{161, 154}}) {
        s.trace_in_dock(box(p.x, p.y, p.x + 1, p.y + 1));
        CHECK(s.state().selected == 1 && same(s.state().bounds, {p.x, p.y, p.x + 1, p.y + 1}));
        const Point at = mapped(paper, s.page(), p);
        CHECK(pixel(s.view, at) == colors.focus);
        CHECK(pixel(s.view, {at.x - 1, at.y}) == colors.dim);
        CHECK(pixel(s.view, {at.x, at.y - 1}) == colors.dim);
        CHECK(pixel(s.view, {at.x - 1, at.y - 1}) == colors.dim);
        s.click(Action::Cancel);
    }
    // Source cells skipped by the thumbnail's centre samples stay visible.
    CHECK(s.stage(box(96, 80, 97, 81)).result.changed);
    s.render();
    CHECK(pixel(s.view, cell(96, 80)) == colors.focus);
    CHECK(s.state().selected == 1);
}
} // namespace

std::uint32_t pixel(const View& view, Point p) {
    for (auto i = view.paint.rbegin(); i != view.paint.rend(); ++i) {
        if (!i->bounds.contains(p.x, p.y)) continue;
        if (i->op == surface::Op::Fill) return i->rgb;
        if (i->op == surface::Op::Outline && !workbench::inset(i->bounds, 1).contains(p.x, p.y))
            return i->rgb;
    }
    throw std::runtime_error("unpainted pixel");
}

void geometry() {
    layout_and_pointer();
    padded_inspection();
    reduced_pixel_centres();
}
} // namespace slopigment::studio::dockui::selection::tests
