// SPDX-License-Identifier: Apache-2.0
#include "test.hpp"
#include "product/workbench/detail.hpp"
#include <array>

namespace manga_checks {
namespace {
namespace w = workbench;
constexpr w::Palette palette;

std::vector<Rect> numbers(const ui::View& v, Rect page) {
    std::vector<Rect> result;
    for (const auto& d : v.paint) {
        if (d.op != surface::Op::Text || !w::intersect(page, d.bounds).visible()) continue;
        CHECK(d.text == gui::number(result.size() + 1));
        result.push_back(d.bounds);
    }
    return result;
}

bool dash_at(const ui::View& v, Pixel pixel) {
    return std::any_of(v.paint.begin(), v.paint.end(), [&](const auto& d) {
        return d.op == surface::Op::Fill && d.rgb == palette.active && d.bounds.contains(pixel.x, pixel.y);
    });
}
} // namespace

void reading_check() {
    Fixture f;
    f.key("manga.split.rows");
    f.key("manga.select.panel");
    f.key("manga.split.columns");
    const auto paper = f.action("manga.page").bounds;
    f.tap("manga.page", at(paper, 0.5, 0.75));
    f.key("manga.split.columns");
    f.key("manga.commit");
    const auto state = f.state();
    const auto& page = *state.draft;
    CHECK(page.direction == p::Direction::RightToLeft);
    CHECK(ids(page) == std::vector<p::PanelId>{5,4,7,6});
    const auto shown = numbers(f.view(), paper);
    CHECK(shown.size() == 4 && shown[0].x > shown[1].x && shown[0].y < shown[2].y);

    // Repeated first visits and elapsed time are separate observations.
    const auto order = std::array<p::PanelId,4>{5,4,7,6};
    const auto taps = std::array<p::PanelId,5>{4,5,4,7,6};
    const auto fast = m::assess_order(page, taps, 510);
    const auto slow = m::assess_order(page, taps, 8900);
    CHECK(fast == m::Reading{4,2,1,true,510});
    CHECK(slow == m::Reading{4,2,1,true,8900});
    CHECK(m::assess_order(page, order, 8900) == m::Reading{4,0,0,true,8900});
    CHECK(!m::assess_order(page, std::array<p::PanelId,1>{55}));
    CHECK(m::assess_order(page, std::span(order).first(2)) == m::Reading{2,0,0,false,{}});
    f.key("manga.mode.reading");
    f.key("manga.reading.start");
    const auto visit = f.action("manga.reading.visit");
    CHECK(numbers(f.view(), visit.bounds).empty());
    const auto a = at(visit.bounds, 0.25, 0.25), b = at(visit.bounds, 0.75, 0.25);
    const auto c = at(visit.bounds, 0.75, 0.75), d = at(visit.bounds, 0.25, 0.75);
    for (auto spot : {a,b,a,c,d}) f.tap("manga.reading.visit", spot);
    CHECK(f.state().reading == m::Reading{4,2,1,true,{}});
    CHECK(!f.state().recording && f.state().token == state.token);
    CHECK(has_text(f.view(), u8"順違い 2") && has_text(f.view(), u8"再訪 1"));
    CHECK(numbers(f.view(), visit.bounds).size() == 4);
    f.key("manga.reading.start");
    f.key("manga.select.panel");
    CHECK(has_text(f.view(), u8"決定キー"));
    CHECK(f.state().reading_cursor == 4);
    f.key("manga.reading.visit");
    CHECK(f.state().reading.visited == 1 && f.state().reading.out_of_order == 1);
    f.key("manga.mode.edit");
    CHECK(f.state().selected == state.selected);
    f.key("manga.direction");
    CHECK(ids(*f.state().candidate) == std::vector<p::PanelId>{4,5,6,7});
    CHECK(f.state().reading.visited == 0 && f.state().draft == state.draft);
    f.key("manga.cancel");
    CHECK(f.state().draft == state.draft);
    f.no_ink();
}

void vertical_sequence() {
    Fixture f(360, 1800);
    f.ok(p::Split{1, {{0,420}, {360,420}, 2}});
    f.ok(p::Split{3, {{0,1140}, {360,1140}, 2}});
    f.ok(p::Commit{});
    const auto baseline = f.state();
    CHECK(ids(*baseline.draft) == std::vector<p::PanelId>{2,4,5});
    f.key("manga.gutter.wide");
    CHECK(f.state().candidate->divisions[0].cut.gutter_mm == 2);
    CHECK(f.state().candidate->divisions[1].cut.gutter_mm == 6);
    f.key("manga.select.division");
    CHECK(!f.action("manga.merge").enabled);
    f.key("manga.gutter.wide");
    const auto alternate = f.state().candidate;
    CHECK(alternate->divisions[0].cut == p::Cut{{0,420}, {360,420}, 6});
    CHECK(alternate->divisions[1].cut == p::Cut{{0,1140}, {360,1140}, 6});
    CHECK(ids(*baseline.draft) == ids(*alternate));
    CHECK(f.state().draft == baseline.draft && f.state().undo_depth == 1);
    f.key("manga.commit");
    f.key("manga.undo");
    CHECK(f.state().draft == baseline.draft);
    f.key("manga.redo");
    CHECK(f.state().draft == alternate);
    f.key("manga.mode.guides");
    f.key("manga.guide.vertical");
    const auto paper = f.action("manga.guide.mark").bounds;
    for (int y : {640, 1280}) {
        const int offset = int(std::round(y * double(paper.height) / 1800));
        CHECK(dash_at(f.view(), {paper.x, paper.y + offset}));
    }
    f.drag("manga.guide.mark", at(paper,0.3,0.32), at(paper,0.7,0.38));
    const auto area = *f.state().area;
    CHECK(area.panel == 4 && area.clearance == Status::OutsideSlice && !area.crosses_spine);
    CHECK(f.run(p::CheckArea{4, area.box_px, 0.5, m::phone}).status == Status::OutsideSlice);
    CHECK(has_text(f.view(), u8"画面端"));
    f.key("manga.guide.spread");
    CHECK(f.state().area->clearance == Status::Ok);
    f.key("manga.guide.vertical");
    f.drag("manga.guide.mark", at(paper,0.3,0.42), at(paper,0.7,0.48));
    CHECK(f.state().area->clearance == Status::Ok && !f.state().area->crosses_spine);
    f.drag("manga.guide.mark", at(paper,0.3,0.16), at(paper,0.7,0.31));
    CHECK(f.state().area->clearance == Status::OutsidePanel);
    CHECK(f.state().draft == alternate && f.state().undo_depth == 2);
    f.no_ink();
}

void spread_focus() {
    Fixture f(1200, 720);
    f.key("manga.mode.guides");
    const auto state = f.state();
    const auto paper = f.action("manga.guide.mark").bounds;
    const auto half = 2.0 * 300 / 25.4 * paper.width / 1200;
    for (auto shift : {-half, half}) {
        const int x = paper.x + int(std::round(paper.width * 0.5 + shift));
        CHECK(dash_at(f.view(), {x,paper.y}));
    }
    const auto left = at(paper, 0.48, 0.43), right = at(paper, 0.52, 0.57);
    f.drag("manga.guide.mark", right, left);
    const auto centre = *f.state().area;
    CHECK(centre.crosses_spine && centre.clearance == Status::Ok);
    CHECK(has_text(f.view(), u8"綴じ目"));
    f.key("manga.guide.left");
    const auto a = *f.state().area;
    CHECK(!a.crosses_spine && a.box_px.left == centre.box_px.left - 60);
    f.key("manga.guide.right");
    CHECK(f.state().area->crosses_spine);
    f.key("manga.guide.right");
    const auto b = *f.state().area;
    CHECK(!b.crosses_spine && b.box_px.right == centre.box_px.right + 60);
    CHECK(a.box_px.bottom == b.box_px.bottom && a.box_px.top == b.box_px.top);
    CHECK(std::abs((a.box_px.right-a.box_px.left) - (b.box_px.right-b.box_px.left)) < 1e-9);
    f.key("manga.guide.clear");
    CHECK(!f.state().area && !f.state().candidate && f.state().token == state.token);
    CHECK(f.state().draft == state.draft);
    f.no_ink();
}
} // namespace manga_checks
