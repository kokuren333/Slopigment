// SPDX-License-Identifier: Apache-2.0
#include "test.hpp"
#include "product/workbench/detail.hpp"
#include <climits>

namespace slopigment::studio::dockui::selection::tests {
namespace {
using A = input::Action;
using Source = input::Source;

void canvas_coordinates() {
    Sheet s(360, 220);
    s.workspace.resize({1600, 1000, 120});
    CHECK(s.workspace.activate(workbench::Actual).verdict == Verdict::Ready);
    CHECK(s.workspace.wheel(1).verdict == Verdict::Ready);
    const auto& l = s.workspace.layout();
    const auto r = l.paper;
    CHECK(r.width == 450 && r.height == 275 && r == l.visible);
    CHECK(!s.mouse(A::Down, center(r)).consumed);
    s.click(Action::Lasso);
    CHECK(!s.mouse(A::Down, {r.x + r.width, r.y}).consumed);
    CHECK(!s.mouse(A::Down, {r.x, r.y + r.height}).consumed);
    CHECK(!s.state().captured);
    const Point origin{r.x, r.y};
    CHECK(s.mouse(A::Down, origin).consumed && s.state().captured);
    CHECK(s.edit->trace().front() == Point{0, 0});
    for (bool vertical : {false, true}) {
        for (int i = 1; i <= 3; ++i) {
            const Point screen{r.x + (vertical ? 1 : i), r.y + (vertical ? i : 1)};
            const auto pixel = l.pixel_at(screen.x, screen.y);
            CHECK(pixel && s.mouse(A::Update, screen).consumed);
            const auto got = s.edit->trace().back();
            CHECK(got == Point{pixel->x, pixel->y});
            CHECK((vertical ? got.y : got.x) == (i == 1 ? 1 : 2));
        }
    }
    s.mouse(A::Update, {r.x - 1, r.y - 1});
    CHECK(s.edit->trace().back() == Point{-1, -1});
    s.mouse(A::Update, {r.x + r.width, r.y + r.height});
    CHECK(s.edit->trace().back() == Point{360, 220});
    s.mouse(A::Cancel, {});
    CHECK(!s.state().captured && s.edit->trace().empty() && !s.state().owner);
    CHECK(s.mouse(A::Down, origin).consumed);
    s.mouse(A::Update, {r.x + r.width, r.y});
    s.mouse(A::Update, {r.x + r.width, r.y + r.height});
    CHECK(s.mouse(A::Up, {r.x, r.y + r.height}).verdict == Verdict::Ready);
    CHECK(s.state().selected == 360 * 220 && same(s.state().bounds, s.page()));
    CHECK(s.read().back().mask == 65535);
    s.click(Action::Cancel);

    // A captured view cannot silently change scale or origin.
    CHECK(s.mouse(A::Down, center(r)).consumed);
    CHECK(s.workspace.wheel(7).verdict == Verdict::Ready && l.paper != r);
    CHECK(s.mouse(A::Update, center(r)).verdict == Verdict::Stale);
    CHECK(!s.state().captured && !s.state().owner);
    CHECK(l.paper != l.visible);
    CHECK(!s.mouse(A::Down, {l.paper.x, l.paper.y}).consumed);
    CHECK(s.mouse(A::Down, center(l.visible)).consumed);
    CHECK(s.mouse(A::Update, {INT_MAX, INT_MIN}).verdict == Verdict::Invalid);
    CHECK(!s.state().captured && !s.state().owner);

    for (int dpi : {96, 120, 144, 192}) {
        s.workspace.resize({1280 * dpi / 96, 800 * dpi / 96, dpi});
        CHECK(s.workspace.activate(workbench::Fit).verdict == Verdict::Ready);
        CHECK(s.workspace.wheel(3).verdict == Verdict::Ready);
        CHECK(s.workspace.key({gui::Key::Right}).verdict == Verdict::Ready);
        const auto v = l.visible;
        const std::array positions{
            Point{v.x + 12, v.y + 10}, Point{v.x + v.width - 4, v.y + 17},
            Point{v.x + v.width / 2, v.y + v.height / 2},
            Point{v.x + v.width - 7, v.y + v.height - 8}, Point{v.x + 18, v.y + v.height - 19}};
        std::vector<Point> contour;
        for (std::size_t i = 0; i < positions.size(); ++i) {
            const auto client = positions[i];
            const auto p = l.pixel_at(client.x, client.y);
            CHECK(p);
            contour.push_back({p->x, p->y});
            const auto action = i == 0 ? A::Down : i + 1 == positions.size() ? A::Up : A::Update;
            CHECK(s.mouse(action, client).verdict == Verdict::Ready);
            if (action != A::Up) CHECK(s.edit->trace().back() == contour.back());
        }
        Sheet direct(360, 220);
        CHECK(direct.run(Action::Replace).result.verdict == Verdict::Ready);
        CHECK(direct.stage(contour).result.verdict == Verdict::Ready);
        CHECK(s.read() == direct.read() && s.state().selected == direct.state().selected);
        s.click(Action::Cancel);
    }
    CHECK(!s.session.document().drawing() && !s.session.document().undo_depth());
}

void pen_lifetime() {
    Sheet s(48, 32);
    s.click(Action::Lasso, true);
    const auto paper = s.workspace.layout().paper;
    const auto doc = s.page();
    const auto before = s.state().token;
    std::uint64_t contact = 1;
    auto pen = [&](A act, Point point, bool touching, std::optional<unsigned> pressure,
                   std::uint64_t sequence, std::uint32_t pointer = 31, bool range = true) {
        const auto p = mapped(paper, doc, point);
        input::PointerInput packet{Source::Pen, pointer, act, p.x, p.y, range, touching,
                                   pressure, true, {17, contact, sequence}};
        return s.edit->canvas(s.ctx, s.tools, {packet, s.ctx.target});
    };
    CHECK(!pen(A::Update, {8, 5}, false, 100, 1).changed);
    CHECK(!pen(A::Down, {8, 5}, false, 100, 2).changed);
    CHECK(!s.state().captured);
    CHECK(!pen(A::Down, {8, 5}, true, 0, 3).changed && s.state().captured);
    CHECK(!pen(A::Update, {9, 7}, true, {}, 4).changed && s.edit->trace().empty());
    CHECK(!pen(A::Up, {10, 15}, false, 0, 5).changed && !s.state().captured);
    CHECK(!pen(A::Down, {1, 1}, true, 1024, 3).changed && !s.state().captured);
    ++contact;
    CHECK(pen(A::Down, {2, 3}, true, 100, 1).changed);
    CHECK(pen(A::Update, {5, 5}, true, 300, 2, 32).verdict == Verdict::Busy);
    CHECK(pen(A::Update, {5, 5}, true, 300, 1).verdict == Verdict::Busy);
    CHECK(!pen(A::Update, {9, 9}, true, 0, 3).changed);
    CHECK(s.edit->trace().size() == 1 && s.edit->trace()[0] == Point{2, 3});
    CHECK(pen(A::Update, {12, 3}, true, 5, 4).changed);
    CHECK(pen(A::Update, {12, 13}, true, 512, 5).changed);
    CHECK(pen(A::Update, {2, 13}, true, 512, 6).changed);
    CHECK(pen(A::Up, {35, 29}, false, 0, 7).changed);
    CHECK(s.state().selected == 100 && !s.state().captured);
    CHECK(s.mouse(A::Down, center(paper)).verdict == Verdict::Busy);
    CHECK(s.run(Action::Cancel).result.changed);
    ++contact;
    CHECK(pen(A::Down, {3, 3}, true, 600, 1).changed);
    CHECK(pen(A::Update, {10, 3}, true, 600, 2, 31, false).consumed);
    CHECK(!s.state().captured && !s.state().owner);
    ++contact;
    CHECK(pen(A::Down, {3, 3}, true, 600, 1).changed);
    CHECK(pen(A::Disconnect, {}, false, 0, 2, 99, false).consumed);
    CHECK(!s.state().captured && s.edit->trace().empty());
    ++contact;
    CHECK(!pen(A::Down, {3, 3}, true, 600, 1).changed);
    CHECK(!s.state().captured && s.state().token.target == before.target);
    for (auto source : {Source::Touch, Source::PromotedMouse}) {
        input::PointerInput p{source, 15, A::Down, paper.x, paper.y, true, true, 500};
        CHECK(!s.edit->canvas(s.ctx, s.tools, {p, s.ctx.target}).consumed);
    }
    // Explicitly pressureless devices still require actual tip contact.
    input::PointerInput p{Source::Pen, 17, A::Down, paper.x, paper.y, true, true,
                          {}, false, {18, 1, 1}};
    CHECK(s.edit->canvas(s.ctx, s.tools, {p, s.ctx.target}).changed);
    s.edit->capture_lost(16);
    CHECK(s.state().captured && s.edit->trace().size() == 1);
    s.edit->capture_lost(17);
    CHECK(!s.state().captured && s.edit->trace().empty());
    // The same numbered Down cannot start ink after the user exits this tool.
    s.click(Action::Draw);
    CHECK(s.workspace.pointer(p).event.consumed && !s.workspace.inking());
    CHECK(!s.session.document().drawing() && !s.session.document().undo_depth());
}

void dock_capture() {
    Sheet s;
    s.click(Action::Replace);
    const auto paper = s.bounds(Action::Stage);
    const auto before = s.state().token;
    const auto first = mapped(paper, s.page(), {2, 2});
    const auto last = mapped(paper, s.page(), {12, 8});
    CHECK(!s.send(E::Move, Action::Stage, first).changed && s.edit->trace().empty());
    CHECK(s.send(E::Down, Action::Stage, first).changed);
    CHECK(s.send(E::Move, Action::Stage, last, 23).verdict == Verdict::Busy);
    CHECK(s.send(E::Cancel, Action::Stage, last, 23).verdict == Verdict::Busy);
    CHECK(s.state().captured && s.edit->trace().size() == 1);
    CHECK(s.send(E::Move, Action::Stage, last).changed);
    s.render();
    CHECK(s.state().captured && !s.state().owner && !s.state().selected);
    CHECK(std::ranges::any_of(s.view.paint, [&](auto& d) {
        return contains(paper, d.bounds) && d.rgb == workbench::Palette{}.focus;
    }));
    CHECK(s.send(E::Cancel, Action::Stage).changed && s.edit->trace().empty());
    CHECK(!s.send(E::Up, Action::Stage, first).changed && !s.state().captured);
    CHECK(s.send(E::Down, Action::Stage, first).changed);
    CHECK(s.send(E::Escape, Action{}).changed && !s.state().captured);
    CHECK(s.state().token == before);
    CHECK(s.send(E::Down, Action::Stage, first).changed);
    ++s.dpi;
    s.render();
    CHECK(!s.state().captured && s.edit->trace().empty());
    CHECK(s.send(E::Down, Action::Stage, first).changed);
    CHECK(s.send(E::Up, Action::Stage, first).verdict == Verdict::Invalid);
    CHECK(s.state().token == before && !s.state().owner);
    CHECK(s.send(E::Down, Action::Stage, first).changed);
    CHECK(s.send(E::Move, Action{}, {paper.x - 8, paper.y - 6}).changed);
    CHECK(s.edit->trace().back().x < 0 && s.edit->trace().back().y < 0);
    s.edit->capture_lost();
    CHECK(!s.state().captured && s.edit->trace().empty());
}
} // namespace

void canvas_events() {
    canvas_coordinates();
    pen_lifetime();
    dock_capture();
    std::cout << "canvas, capture and pressure checked\n";
}
} // namespace slopigment::studio::dockui::selection::tests
