// SPDX-License-Identifier: Apache-2.0
#include "test.hpp"
#include "product/workbench/detail.hpp"
#include "tools/assistant/json.hpp"
#include <map>
#include <set>

namespace manga_checks {
namespace {
namespace w = workbench;
constexpr w::Palette palette;

Rect sheet(const ui::View& view) {
    for (const auto& d : view.paint)
        if (d.op == surface::Op::Fill && d.rgb == palette.white) return d.bounds;
    throw std::runtime_error("no paper fill");
}

using Controls = std::map<Id, std::pair<std::string, std::string>>;

void check_frame(Fixture& f, Controls& seen) {
    const auto v = f.view();
    CHECK(!v.controls.empty() && !v.paint.empty());
    CHECK(v.paint.front().bounds == f.bounds && v.paint.front().rgb == palette.panel);
    const auto inside = [&](Rect r) {
        CHECK(r.visible() && w::intersect(r, f.bounds) == r);
    };
    std::set<Id> ids;
    std::set<gui::Text> labels;
    std::vector<Rect> rects;
    CHECK(has_text(v, u8"下書き") && has_text(v, u8"プレビュー"));
    for (const auto& d : v.paint) {
        inside(d.bounds);
        CHECK(d.rgb <= 0xffffff);
        if (d.op != surface::Op::Text) continue;
        CHECK(!d.text.empty() && assistant::valid_utf8(gui::bytes(d.text)));
        CHECK(d.bounds.height >= (11 * f.dpi + 48) / 96);
    }
    for (const auto& c : v.controls) {
        const auto r = c.hit.bounds;
        inside(r);
        CHECK(c.hit.id && ids.insert(c.hit.id).second);
        CHECK(!c.label.empty() && labels.insert(c.label).second);
        CHECK(c.operation.starts_with("manga.") && assistant::valid_utf8(gui::bytes(c.label)));
        for (auto other : rects) CHECK(!w::intersect(r, other).visible());
        rects.push_back(r);
        const auto value = std::pair{c.operation, gui::bytes(c.label)};
        CHECK(seen.try_emplace(c.hit.id, value).first->second == value);
        if (r == sheet(v)) continue;
        CHECK(r.width >= 24 * f.dpi / 96 && r.height >= 24 * f.dpi / 96);
        CHECK(std::any_of(v.paint.begin(), v.paint.end(), [&](const auto& run) {
            return run.op == surface::Op::Text && w::intersect(run.bounds, r) == run.bounds;
        }));
    }
}

struct Raster {
    Rect rect;
    std::vector<w::Pixel> pixels;
    w::Pixel& pixel(int x, int y) {
        return pixels.at(static_cast<std::size_t>((y - rect.y) * rect.width + (x - rect.x)));
    }
    explicit Raster(const ui::View& v) : rect(sheet(v)), pixels(w::pixels(rect), 0x1010101) {
        for (const auto& d : v.paint) {
            if (d.op == surface::Op::Text) continue;
            const auto r = w::intersect(d.bounds, rect);
            for (int y = r.y; y < w::bottom(r); ++y)
                for (int x = r.x; x < w::right(r); ++x)
                    if (d.op == surface::Op::Fill || !w::inset(d.bounds, 1).contains(x,y))
                        pixel(x,y) = d.rgb;
        }
    }
};

// Independent signed-distance oracle for a single arbitrary cut. Exercise
// every painted sample except exact ties on half-open boundaries.
void check_slanted_paint(const ui::View& v, const p::Layout& page, int dpi) {
    Raster r(v);
    const auto paper = r.rect;
    const auto& cut = page.divisions.front().cut;
    const double dx = cut.b.x - cut.a.x, dy = cut.b.y - cut.a.y;
    const double norm = std::hypot(dx,dy);
    const double half = cut.gutter_mm * page.page.dpi / 50.8;
    const double gradient = std::hypot(dy * page.width_px / paper.width, dx * page.height_px / paper.height) / norm;
    const int line = (dpi + 48) / 96;
    std::size_t gap{}, dark{}, light{};
    for (int y = paper.y; y < w::bottom(paper); ++y) {
        for (int x = paper.x; x < w::right(paper); ++x) {
            const auto pt = document_point(paper, page, {x,y});
            const auto distance = std::abs((pt.x-cut.a.x)*dy - (pt.y-cut.a.y)*dx) / norm;
            const double border = (distance - half) / gradient;
            if (std::abs(border) < 1e-7 || std::abs(border-line) < 1e-7) continue;
            if (border < 0) {
                CHECK(r.pixel(x,y) == palette.accent);
                ++gap;
            } else if (border < line || !w::inset(paper, line).contains(x,y)) {
                CHECK(r.pixel(x,y) == palette.edge);
                ++dark;
            } else {
                CHECK(r.pixel(x,y) == palette.ink);
                ++light;
            }
        }
    }
    CHECK(gap && dark && light);
    CHECK(v.paint.size() < static_cast<std::size_t>(paper.height * 6 + 100));
}

int band_height(const ui::View& v) {
    Raster r(v);
    int n = 0;
    for (int y = r.rect.y; y < w::bottom(r.rect); ++y)
        n += r.pixel(w::mid_x(r.rect), y) == palette.accent;
    return n;
}
} // namespace

void surface_layout() {
    Controls seen;
    for (const int dpi : {96, 120, 144, 168, 192, 288, 384, 768}) {
        for (const auto [width, height] : {Pixel{240,360}, Pixel{320,600}}) {
            Fixture f;
            f.dpi = dpi;
            f.bounds = {dpi == 144 ? -53 : 121, 87, width*dpi/96, height*dpi/96};
            check_frame(f, seen);
            const auto idle = f.view();
            const auto page = find(idle, "manga.page").hit;
            CHECK(sheet(idle) == page.bounds);
            CHECK(has_text(idle, u8"50%") && has_text(idle, u8"2.0 mm"));
            CHECK(has_text(idle, u8"仮 300 dpi"));
            CHECK(f.event(E::Move, page.id, at(page.bounds)).consumed == false);
            CHECK(f.view().paint.size() == idle.paint.size());
            f.tap("manga.split.columns");
            check_frame(f, seen);
            CHECK(f.action("manga.page").bounds == page.bounds);
            CHECK(f.state().candidate->divisions.front().cut == p::Cut{{300,0},{300,900},2});
            f.tap("manga.compare");
            check_frame(f, seen);
            CHECK(!f.action("manga.commit").enabled);
            f.key("manga.compare");
            f.key("manga.commit");
            f.key("manga.mode.preview");
            check_frame(f, seen);
            CHECK(sheet(f.view()).height >= page.bounds.height);
            f.key("manga.mode.reading");
            check_frame(f, seen);
            f.key("manga.reading.start");
            check_frame(f, seen);
            f.key("manga.reading.reveal");
            f.key("manga.mode.guides");
            check_frame(f, seen);
            f.key("manga.guide.mark");
            check_frame(f, seen);
            f.key("manga.guide.vertical");
            check_frame(f, seen);
            f.key("manga.mode.edit");
            f.tap("manga.select.panel");
            f.tap("manga.select.division");
            check_frame(f, seen);
            f.no_ink();
        }
    }
    const auto info = assistant::parse(m::operation_guide());
    CHECK(seen.size() == info.at("controls").list().size());
    for (const auto& def : info.at("controls").list()) {
        const auto& row = def.list();
        const auto id = static_cast<Id>(row[0].u64());
        CHECK(seen.at(id) == std::pair{row[2].str(), row[3].str()});
    }
    Fixture f;
    for (auto r : {Rect{}, Rect{99,99,5,1}, Rect{23,98,73,44}, Rect{0,0,-1,20}}) {
        const auto view = f.dock->render(f.context, f.tools, r, 192);
        CHECK(view.controls.empty());
        for (const auto& d : view.paint) CHECK(w::intersect(d.bounds,r) == d.bounds);
    }
}

void diagonal_drag() {
    for (const int dpi : {96, 144, 192}) {
        Fixture f;
        f.bounds = {37, 109, 240*dpi/96, 360*dpi/96};
        f.dpi = dpi;
        const auto page = f.action("manga.page");
        const auto from = at(page.bounds, 0.08, 0.17), to = at(page.bounds, 0.89, 0.72);
        const auto mid = at(page.bounds, 0.67, 0.78);
        CHECK(f.event(E::Down, page.id, from).consumed);
        CHECK(!f.state().candidate);
        CHECK(f.event(E::Move, page.id, mid).changed);
        const auto staged = f.state();
        CHECK(staged.candidate->panels.size() == 2 && !staged.undo_depth && staged.draft->panels.size() == 1);
        check_slanted_paint(f.view(), *staged.candidate, dpi);
        CHECK(f.event(E::Up, page.id, to).changed);
        const auto current = f.state();
        CHECK(current.owner == Origin::Human && !current.captured && current.candidate != staged.candidate);
        CHECK(ids(*staged.candidate) == ids(*current.candidate));
        check_slanted_paint(f.view(), *current.candidate, dpi);
        Fixture code;
        const auto a = document_point(page.bounds, *current.draft, from);
        const auto b = document_point(page.bounds, *current.draft, to);
        const auto expected = code.ok(p::Split{1, {b, a, 2}});
        CHECK(*expected.layout == *current.candidate);
        f.tap("manga.commit");
        CHECK(f.state().draft == current.candidate && f.state().undo_depth == 1);
        f.key("manga.undo");
        CHECK(f.state().draft == staged.draft && f.state().redo_depth == 1);
        f.key("manga.redo");
        CHECK(f.state().draft == current.candidate);

        const Pixel centre{(from.x+to.x)/2, (from.y+to.y)/2};
        const Pixel down{centre.x, centre.y + dpi/8};
        f.drag("manga.page", centre, down);
        CHECK(f.state().candidate->divisions.size() == 1);
        CHECK(f.state().candidate->divisions.front().cut != current.candidate->divisions.front().cut);
        CHECK(f.event(E::Escape, 0).changed);
        CHECK(f.state().draft == current.candidate && !f.state().candidate);
        f.key("manga.merge");
        CHECK(f.state().candidate->panels.size() == 1);
        f.key("manga.commit");
        CHECK(f.state().undo_depth == 2);
        f.no_ink();
    }
}

void spacing_comparison() {
    Fixture f;
    f.tap("manga.split.rows");
    f.key("manga.commit");
    const auto original = f.state();
    const auto before = f.view();
    const auto h = band_height(before);
    CHECK(h > 0);
    f.key("manga.gutter.wide");
    const auto after = f.view();
    const auto candidate = f.state().candidate;
    CHECK(candidate->divisions.front().cut.gutter_mm == 6);
    CHECK(sheet(before) == sheet(after));
    CHECK(std::abs(band_height(after) - h * 3) <= 3);
    CHECK(ids(*candidate) == ids(*original.draft));
    CHECK(f.state().draft == original.draft);
    CHECK(has_text(after, u8"6.0 mm"));
    f.key("manga.compare");
    CHECK(f.state().comparing && f.state().displayed == original.draft && sheet(f.view()) == sheet(before));
    CHECK(Raster(f.view()).pixels == Raster(before).pixels);
    CHECK(has_text(f.view(), u8"2.0 mm") && !has_text(f.view(), u8"6.0 mm"));
    CHECK(!f.action("manga.gutter.decrease").enabled);
    f.key("manga.compare");
    f.key("manga.commit");
    f.key("manga.undo");
    CHECK(f.state().draft == original.draft);
    f.key("manga.redo");
    CHECK(f.state().draft == candidate);
    f.key("manga.gutter.normal");
    f.key("manga.gutter.increase");
    CHECK(f.state().candidate->divisions.front().cut.gutter_mm == 2.5);
    for (int i = 0; i < 5; ++i) f.key("manga.gutter.decrease");
    CHECK(f.state().candidate->divisions.front().gutter.empty());
    f.key("manga.commit");
    CHECK(band_height(f.view()) > 0);
    f.key("manga.mode.preview");
    CHECK(band_height(f.view()) == 0);
    f.key("manga.mode.edit");
    const auto paper = f.action("manga.page").bounds;
    f.drag("manga.page", at(paper), at(paper, 0.5, 0.6));
    CHECK(f.state().candidate->divisions.size() == 1);
    CHECK(f.state().candidate->divisions.front().cut.gutter_mm == 0);
    f.key("manga.cancel");
    f.key("manga.undo");
    f.ok(p::SetGutterFill{1, {0, 0, 0, 65535}});
    f.key("manga.mode.preview");
    Raster preview(f.view());
    CHECK(preview.pixel(w::mid_x(preview.rect), w::mid_y(preview.rect)) == 0);
    f.key("manga.compare");
    Raster previous(f.view());
    CHECK(previous.pixel(w::mid_x(previous.rect), w::mid_y(previous.rect)) == palette.white);
    f.key("manga.cancel");
    f.no_ink();
}

void dense_grid() {
    Fixture f(1600, 1600);
    std::vector<p::PanelId> rows;
    p::PanelId tail = p::root_id;
    for (double y = 100; y < 1600; y += 100) {
        const auto r = f.ok(p::Split{tail, {{0,y}, {1600,y}, 0}});
        rows.push_back(r.layout->divisions.back().low);
        tail = r.layout->divisions.back().high;
    }
    rows.push_back(tail);
    for (auto id : rows) {
        for (double x = 100; x < 1600; x += 100) {
            const auto r = f.ok(p::Split{id, {{x,0}, {x,1600}, 0}});
            id = r.layout->divisions.back().high;
        }
    }
    f.key("manga.commit");
    const auto state = f.state();
    CHECK(state.draft->panels.size() == p::Editor::max_panels && state.undo_depth == 1);
    const auto limit = f.run(p::Split{state.draft->panels[0].id, {{0,50}, {1600,50}, 0}});
    CHECK(limit.status == Status::Limit && f.state().token == state.token);
    for (int dpi : {96, 192, 384}) {
        f.dpi = dpi;
        f.bounds = {27, 59, 320*dpi/96, 600*dpi/96};
        const auto v = f.view();
        CHECK(v.paint.size() <= 3 * p::Editor::max_panels + 100);
        Raster raster(v);
        const auto marker = at(raster.rect, 1500.0/1600, 1550.0/1600);
        CHECK(raster.pixel(marker.x,marker.y) == palette.accent);
    }
    f.key("manga.select.panel");
    CHECK(!f.action("manga.split.rows").enabled);
    f.key("manga.undo");
    CHECK(f.state().draft->panels.size() == 1);
    f.no_ink();
}

void page_margins() {
    Fixture f;
    f.bounds = {-121, 28, 375, 563};
    f.dpi = 150;
    f.ok(p::SetPage{{254, {4, 5, 6, 7}, 2}});
    f.key("manga.commit");
    CHECK(f.state().draft->safe_px == p::Rect{40, 50, 540, 830});
    const auto v = f.view();
    const auto a = find(v, "manga.page").hit;
    Raster bitmap(v);
    const auto outside = at(a.bounds, 0.05, 0.5);
    const auto inside = at(a.bounds, 0.1, 0.5);
    CHECK(bitmap.pixel(outside.x,outside.y) == palette.white);
    CHECK(bitmap.pixel(inside.x,inside.y) == palette.ink);
    CHECK(f.event(E::Down, a.id, outside).verdict == Verdict::Invalid);
    CHECK(!f.state().captured && !f.state().candidate);
    f.key("manga.position.increase");
    f.key("manga.gutter.decrease");
    CHECK(f.state().next_gutter_mm == 1.5);
    f.key("manga.split.columns");
    const auto candidate = f.state().candidate;
    const auto line = candidate->divisions.at(0).cut;
    CHECK(line == p::Cut{{315,50}, {315,830}, 1.5});
    CHECK(candidate->panels.front().id == 3);
    f.key("manga.division.backward");
    CHECK(f.state().candidate->divisions[0].cut.a.x == 309);
    f.key("manga.division.forward");
    CHECK(*f.state().candidate == *candidate);
    f.key("manga.select.panel");
    f.key("manga.split.rows");
    const auto nested = f.state().candidate;
    CHECK(nested->divisions.size() == 2 && nested->divisions[1].id == 3);
    CHECK(std::abs(nested->divisions[1].cut.a.x - 322.5) < 1e-8);
    CHECK(std::abs(nested->divisions[1].cut.a.y - 479) < 1e-8);
    CHECK(nested->divisions[1].cut.b.x == 540);
    f.key("manga.commit");
    f.key("manga.undo");
    CHECK(f.state().draft->panels.size() == 1 && f.state().draft->page.dpi == 254);
    f.key("manga.undo");
    CHECK(f.state().draft->page.dpi == 300);
    f.no_ink();
}
} // namespace manga_checks
