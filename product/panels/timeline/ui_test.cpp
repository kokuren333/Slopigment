// SPDX-License-Identifier: Apache-2.0
#include "product/panels/timeline/test.hpp"
#include "product/workbench/detail.hpp"

#include <algorithm>
#include <set>

namespace slopigment::studio::dockui::timeline::tests {
using E = surface::Event;

struct Dock : Fixture {
    Rect rect{41, 97, 240, 360};
    int dpi{96};
    View render() {
        auto view = panel.render(context, tools, rect, dpi);
        CHECK(!panel.request_for(0));
        for (const auto& ctrl : view.controls) {
            const auto binding = panel.request_for(ctrl.hit.id);
            CHECK(ctrl.hit.enabled == binding.has_value());
            if (binding) {
                CHECK(binding->expected == context.target && binding->version == 1);
                CHECK(operation_id(binding->command) == ctrl.operation);
            }
        }
        return view;
    }
    Control find(Id id) {
        for (const auto& ctrl : render().controls) if (ctrl.hit.id == id) return ctrl;
        throw std::runtime_error("missing control " + std::to_string(id));
    }
    Result send(E kind, Id id, int x = 0, int y = 0, std::uint32_t pointer = 6,
                Origin origin = Origin::Human) {
        return panel.route(context, tools, {{kind, x, y, pointer}, id, origin, context.target});
    }
    Result at(E kind, Id id, Rect r, std::uint32_t pointer = 6) {
        return send(kind, id, r.x + r.width / 2, r.y + r.height / 2, pointer);
    }
    void press(Id id, bool key = false) {
        const auto ctrl = find(id);
        CHECK(ctrl.hit.enabled);
        if (!key) {
            const auto down = at(E::Down, id, ctrl.hit.bounds);
            CHECK(down.consumed && !down.changed && down.verdict == Verdict::Ready);
            (void)render();
        }
        const auto r = key ? send(E::Activate, id) : at(E::Up, id, ctrl.hit.bounds);
        CHECK(r.verdict == Verdict::Ready && r.consumed && r.changed);
    }
};

bool contains(Rect outer, Rect r) {
    return r.visible() && outer.contains(r.x, r.y) &&
           outer.contains(r.x + r.width - 1, r.y + r.height - 1);
}

bool intersects(Rect a, Rect b) {
    return a.x < b.x + b.width && b.x < a.x + a.width &&
           a.y < b.y + b.height && b.y < a.y + a.height;
}

bool has_text(const View& view, gui::View value) {
    return std::any_of(view.paint.begin(), view.paint.end(), [value](const auto& draw) {
        return draw.op == surface::Op::Text && draw.text == value;
    });
}

void geometry(const View& view, Rect box, int dpi) {
    static const auto guide = assistant::parse(operations_json());
    CHECK(!view.paint.empty() && view.paint.front().bounds == box);
    CHECK(has_text(view, u8"下書き・未保存"));
    std::set<Id> ids;
    std::set<Text> names;
    std::vector<Rect> text_bounds;
    for (const auto& draw : view.paint) {
        CHECK(contains(box, draw.bounds));
        CHECK(draw.rgb <= 0xffffff);
        if (draw.op == surface::Op::Text) {
            CHECK(!draw.text.empty() && assistant::valid_utf8(std::string(draw.text.begin(), draw.text.end())));
            CHECK(draw.bounds.height >= (10 * dpi + 48) / 96);
            int units = 0;
            for (auto ch : draw.text)
                if ((ch & 0xc0) != 0x80) units += ch >= 128 ? 100 : ch == ' ' ? 33 : 60;
            CHECK(units * draw.bounds.height <= (draw.bounds.width + 1) * 100);
            for (auto r : text_bounds) CHECK(!intersects(r, draw.bounds));
            text_bounds.push_back(draw.bounds);
        }
    }
    CHECK(!view.controls.empty());
    int selected = 0;
    for (const auto& item : view.controls) {
        const auto& hit = item.hit;
        CHECK(hit.id && ids.insert(hit.id).second && contains(box, hit.bounds));
        CHECK(hit.bounds.height >= (23 * dpi + 48) / 96);
        CHECK(hit.bounds.width >= (32 * dpi + 48) / 96);
        CHECK(!item.label.empty() && names.insert(item.label).second);
        CHECK(assistant::valid_utf8(std::string(item.label.begin(), item.label.end())));
        CHECK(guide.at("operations").has(item.operation));
        CHECK(std::any_of(text_bounds.begin(), text_bounds.end(), [&](Rect r) {
            return contains(hit.bounds, r);
        }));
        for (const auto& other : view.controls)
            if (other.hit.id != hit.id) CHECK(!intersects(hit.bounds, other.hit.bounds));
        if (item.selected && hit.id > Row) ++selected;
    }
    if (ids.contains(Undo)) CHECK(selected == 1);
}

void scaled_views() {
    for (int dpi : {96, 120, 144, 168, 192, 216, 288, 384, 768}) {
        for (auto [w, h] : {std::pair{240, 360}, std::pair{320, 600}}) {
            Dock d;
            d.rect = {63, 127, (w * dpi + 48) / 96, (h * dpi + 48) / 96};
            d.dpi = dpi;
            geometry(d.render(), d.rect, dpi);
            CHECK(has_text(d.render(), u8"全 24 コマ　1000 ms"));
            d.press(CreateSheet);
            geometry(d.render(), d.rect, dpi);
            CHECK(has_text(d.render(), u8"開始 ms") == (w >= 300));
            CHECK(d.find(Row + 2).label.find(u8"開始 42 ms") != Text::npos);
            if (w >= 300) CHECK(has_text(d.render(), u8"42") && has_text(d.render(), u8"84"));
            d.press(Row + 2);
            d.press(MakeBlank, true);
            const auto view = d.render();
            CHECK(has_text(view, u8"原画") && has_text(view, u8"空白") && has_text(view, u8"未定"));
            CHECK(!d.find(MakeKey).hit.enabled && d.find(Clear).hit.enabled);
            CHECK(d.find(Row + 2).selected && d.find(Row + 1).label.find(u8"再使用") != Text::npos);
            d.press(Clear);
            d.press(Assign);
            d.press(TailMore);
            geometry(d.render(), d.rect, dpi);
            CHECK(has_text(d.render(), u8"保持") && d.find(Row + 3).label.find(u8"参照元 2") != Text::npos);
            CHECK(d.find(Row + 2).label.find(u8"再使用") == Text::npos);
            CHECK(!d.find(Assign).hit.enabled);
            d.press(TailLess);
            d.press(Fix);
            CHECK(has_text(d.render(), u8"手修正"));
            d.press(PageNext);
            CHECK(!d.find(First).selected && d.state().selected > 2);
            geometry(d.render(), d.rect, dpi);
            d.press(Last);
            CHECK(d.state().selected == 24 && d.find(Row + 24).selected);
            d.press(HeadMore);
            CHECK(d.state().sheet.rows[22] == ex::Slot{Kind::Hold, 1, 24});
            d.press(HeadLess);
            d.press(First);
            CHECK(d.find(Row + 1).selected && !d.find(First).hit.enabled);
            CHECK(!d.workspace.unsaved() && d.session.document().undo_depth() == 0);
        }
    }
    Dock d;
    for (Rect rect : {Rect{0, 0, 0, 0}, {5, 9, -1, 8}, {10, 30, 2, 1}, {1, 1, 190, 120}}) {
        d.rect = rect;
        const auto view = d.render();
        CHECK(view.controls.empty());
        for (const auto& draw : view.paint) CHECK(contains(rect, draw.bounds));
    }
    d.rect = {-53, -11, 240, 360};
    d.apply(Create{{ex::Sheet::max_rows, {24'000, 1001}}});
    d.press(Last);
    geometry(d.render(), d.rect, d.dpi);
    CHECK(d.find(Row + ex::Sheet::max_rows).selected);
}

void input_parity() {
    Dock pointer, keyboard;
    Fixture program;
    const auto run = [&](Id id, Command cmd) {
        CHECK(pointer.find(id).operation == operation_id(cmd));
        pointer.press(id);
        keyboard.press(id, true);
        program.apply(cmd, Origin::Assistant);
        const auto s = program.state();
        CHECK(s == pointer.state() && s == keyboard.state());
        for (Frame f = 1; f <= s.sheet.rows.size(); ++f)
            for (auto [x, y] : {std::pair{3, 6}, std::pair{14, 17}, std::pair{27, 22}}) {
                const auto alpha = program.panel.alpha(program.context, f, x, y);
                CHECK(alpha == pointer.panel.alpha(pointer.context, f, x, y));
                CHECK(alpha == keyboard.panel.alpha(keyboard.context, f, x, y));
            }
    };
    const auto ink = [&](int x, int y) {
        pointer.ink(x, y);
        keyboard.ink(x, y);
        program.ink(x, y);
    };

    run(ShorterBlock, Setup{12});
    run(LongerBlock, Setup{24});
    run(Shorter, Setup{23});
    run(Longer, Setup{24});
    run(Fps, Setup{24, {25, 1}});
    ink(3, 6);
    run(Remember, Opening{true});
    ink(14, 17);
    run(CreateSheet, Create{{24, {25, 1}}, 1});
    run(Row + 3, Select{3});
    run(MakeKey, Key{3});
    run(TailMore, ex::Hold{3, 3, 2});
    run(Row + 5, Select{5});
    run(Assign, Inbetween{5});
    run(TailMore, ex::Hold{5, 5, 2});
    run(Back, Select{4});
    run(Later, ex::Retime{3, 6, ex::Notation::Counts, {3, 1}});
    run(Earlier, ex::Retime{3, 6, ex::Notation::Counts, {2, 2}});
    run(Forward, Select{5});
    run(HeadLess, ex::Hold{6, 6, 1});
    run(Assign, Inbetween{5});
    run(Fix, Protect{5});
    run(NextGap, Select{7});
    run(Repeat, Reuse{7, 6});
    run(Forward, Select{8});
    run(MakeBlank, Blank{8});
    run(Clear, Pending{8});
    run(Window, Review{3});
    run(Undo, ex::Undo{});
    run(Redo, ex::Redo{});
    ink(27, 22);
    run(Assign, Inbetween{8});
    run(Balance, ex::Retime{8, 24, ex::Notation::Counts, {9, 8}});
    CHECK(pointer.state().timing.back().source == 24 && pointer.state().timing.back().first == 17);
    CHECK(pointer.session.document().undo_depth() == 3);
    CHECK(pointer.panel.alpha(pointer.context, 1, 27, 22) == 0);
    CHECK(pointer.panel.alpha(pointer.context, 8, 27, 22) == 65535);
}

void review_window() {
    Dock d;
    d.ink(13, 13);
    d.press(CreateSheet);
    d.apply(Inbetween{8});
    d.apply(Key{9});
    d.apply(Blank{13});
    d.apply(Select{12});
    const auto before = d.state();
    const auto check = [&](Frame radius, int pending, int blank, int drawings) {
        CHECK(d.state().radius == radius);
        const auto view = d.render();
        const auto strip = d.find(Window).hit.bounds;
        int empty = 0, hidden = 0, images = 0, strokes = 0;
        for (const auto& p : view.paint) {
            if (p.bounds.y < strip.y || p.bounds.y >= strip.y + strip.height || p.bounds.x >= strip.x)
                continue;
            if (p.op == surface::Op::Text && p.text == u8"未") ++empty;
            if (p.op == surface::Op::Text && p.text == u8"空") ++hidden;
            if (p.op == surface::Op::Fill && p.rgb == workbench::Palette{}.soft) ++images;
            if (p.op == surface::Op::Fill && p.rgb == 0) ++strokes;
        }
        CHECK(empty == pending && hidden == blank && images == drawings);
        CHECK((strokes != 0) == (drawings != 0));
        CHECK(d.state().revision == before.revision && d.state().sheet == before.sheet);
    };
    check(1, 2, 1, 0);
    d.press(Window);
    check(3, 5, 1, 1);
    d.press(Window, true);
    check(5, 8, 1, 2);
    d.press(First);
    check(5, 5, 0, 1);
    d.press(Last);
    check(5, 5, 0, 1);
    d.press(Window);
    check(1, 1, 0, 1);
}

void captured_input() {
    Dock d;
    const auto start = d.find(CreateSheet).hit.bounds;
    CHECK(!d.at(E::Move, CreateSheet, start).consumed);
    CHECK(!d.at(E::Up, CreateSheet, start).changed);
    CHECK(!d.at(E::Down, 0, start).consumed);
    CHECK(!d.send(E::Activate, 0).changed);
    CHECK(d.send(E::Down, CreateSheet, start.x + start.width, start.y).verdict == Verdict::Invalid);
    CHECK(d.at(E::Down, Remember, start).verdict == Verdict::Invalid);
    CHECK(!d.at(E::Up, CreateSheet, start).changed && d.state().sheet.rows.empty());
    d.press(CreateSheet);
    const auto before = d.state();
    const auto row2 = d.find(Row + 2).hit.bounds;
    const auto row4 = d.find(Row + 4).hit.bounds;
    CHECK(d.at(E::Down, Row + 2, row2).consumed);
    CHECK(d.at(E::Down, Row + 4, row4, 7).verdict == Verdict::Busy);
    CHECK(d.at(E::Move, Row + 2, row4).changed);
    CHECK(d.at(E::Up, Row + 2, row4, 7).verdict == Verdict::Busy);
    CHECK(d.send(E::Activate, Forward).verdict == Verdict::Busy);
    d.reject(Inbetween{5}, Verdict::Busy);
    CHECK(d.state() == before);
    const auto preview = d.render();
    CHECK(std::any_of(preview.paint.begin(), preview.paint.end(), [&](const auto& p) {
        return p.op == surface::Op::Outline && contains(row4, p.bounds);
    }));
    CHECK(d.send(E::Cancel, 0, 0, 0, 0).consumed);
    CHECK(!d.at(E::Up, Row + 2, row4).changed && d.state() == before);
    d.at(E::Down, Row + 2, row2);
    CHECK(d.at(E::Up, Row + 2, row4).changed);
    CHECK(d.state().selected == 4);
    const auto key = d.find(MakeKey).hit.bounds;
    const auto other = d.find(Assign).hit.bounds;
    d.at(E::Down, MakeKey, key);
    CHECK(!d.at(E::Up, Assign, other).changed);
    d.at(E::Down, MakeKey, key);
    CHECK(!d.send(E::Up, MakeKey, -200, -100).changed);
    d.at(E::Down, MakeKey, key);
    CHECK(d.send(E::Escape, 0).consumed);
    CHECK(!d.at(E::Up, MakeKey, key).changed);
    d.at(E::Down, MakeKey, key);
    d.context.busy = true;
    CHECK(d.at(E::Up, MakeKey, key).verdict == Verdict::Busy);
    const auto disabled = d.render();
    CHECK(std::none_of(disabled.controls.begin(), disabled.controls.end(), [](const auto& c) {
        return c.hit.enabled;
    }));
    d.context.busy = false;
    CHECK(!d.at(E::Up, MakeKey, key).changed);
    (void)d.render();
    d.at(E::Down, MakeKey, key);
    d.rect.y += 1;
    (void)d.render();
    CHECK(!d.at(E::Up, MakeKey, key).changed);
    d.at(E::Down, MakeKey, key);
    const auto target = d.context.target;
    d.ink(5, 4);
    CHECK(d.at(E::Up, MakeKey, key).verdict == Verdict::Stale);
    CHECK(d.send(E::Activate, MakeKey).verdict == Verdict::Stale);
    (void)d.render();
    CHECK(d.panel.route(d.context, d.tools, {{E::Activate}, MakeKey, Origin::Human, target}).verdict ==
          Verdict::Stale);
    CHECK(d.state().sheet == before.sheet && d.state().selected == 4);
    CHECK(d.send(E::Next, 0).changed && d.send(E::Previous, 0).changed);
    CHECK(d.send(E::Activate, MakeKey).changed);
    CHECK(d.send(E::Activate, MakeKey).verdict == Verdict::Stale);
    CHECK(!d.find(MakeKey).hit.enabled);
    CHECK(d.send(E::Activate, MakeKey).verdict == Verdict::Invalid);
    CHECK(d.state().undo == before.undo + 1 && d.session.document().undo_depth() == 1);
    CHECK(!d.session.document().drawing() && !d.workspace.captured());
}

void contact_and_target_changes() {
    Dock d;
    (void)d.render();
    const auto ready = d.panel.request_for(CreateSheet);
    CHECK(ready);
    const auto visible = d.workspace.layout().visible;
    const auto x = visible.x + visible.width / 2, y = visible.y + visible.height / 2;
    d.workspace.pointer({input::Source::Pen, 42, input::Action::Down, x, y, true, true, 0, true});
    CHECK(d.workspace.inking() && !d.session.document().drawing());
    CHECK(d.send(E::Activate, CreateSheet).verdict == Verdict::Busy);
    CHECK(d.panel.execute(d.context, Origin::Assistant, *ready).verdict == Verdict::Busy);
    CHECK(d.state().sheet.rows.empty() && d.workspace.inking());
    d.workspace.pointer({input::Source::Pen, 42, input::Action::Update, x, y, true, true, 640, true});
    CHECK(d.session.document().drawing());
    CHECK(d.panel.execute(d.context, Origin::Assistant, *ready).verdict == Verdict::Busy);
    d.workspace.capture_lost(42);
    CHECK(!d.workspace.captured() && !d.session.document().drawing());
    CHECK(d.session.document().undo_depth() == 0);
    CHECK(!d.session.document().layers().canvas(1).tile_count());
    d.press(CreateSheet);
    const auto hold = d.find(TailMore);
    const auto old = d.panel.request_for(TailMore);
    CHECK(old && std::get<ex::Hold>(old->command).anchor == 1);
    d.press(TailMore);
    CHECK(!d.panel.request_for(TailMore));
    d.press(Undo);
    CHECK(d.panel.execute(d.context, Origin::Automation, *old).verdict == Verdict::Stale);
    CHECK(d.state().redo == 1);
    (void)d.render();
    CHECK(d.at(E::Down, TailMore, hold.hit.bounds).consumed);
    CHECK(d.send(E::Up, TailMore, hold.hit.bounds.x + 2, hold.hit.bounds.y + 2,
                 6, Origin::Assistant).verdict == Verdict::Invalid);
    CHECK(d.state().redo == 1);
    const auto previous = d.state();
    Fixture foreign;
    Context wrong{d.session, foreign.workspace, d.context.target};
    CHECK(!d.panel.inspect(wrong));
    CHECK(d.panel.execute(wrong, Origin::Human, *old).verdict == Verdict::Invalid);
    CHECK(d.state() == previous);
    d.at(E::Down, TailMore, hold.hit.bounds);
    CHECK(d.session.create_layer(d.context.target) == Verdict::Ready);
    d.sync();
    CHECK(d.at(E::Up, TailMore, hold.hit.bounds).verdict == Verdict::Stale);
    CHECK(d.state().sheet.rows.empty() && d.find(CreateSheet).hit.enabled);
    CHECK(d.session.select_layer(d.context.target, previous.target.layer) == Verdict::Ready);
    d.sync();
    CHECK(d.state().sheet == previous.sheet && d.state().redo == 1);
}

void fractional_layouts() {
    Dock d;
    d.apply(Create{{4096, {24'000, 1001}}});
    d.apply(Key{4088});
    d.apply(Inbetween{4091});
    d.apply(ex::Hold{4091, 4091, 2});
    d.apply(Blank{4094});
    d.apply(Select{4088});
    d.apply(Review{5});
    const auto before = d.state();
    for (int dpi = 96; dpi <= 768; ++dpi) {
        d.dpi = dpi;
        for (const auto& [width, height] : {std::pair{240, 360}, std::pair{320, 600}}) {
            d.rect = {77, -21, (width * dpi + 48) / 96, (height * dpi + 48) / 96};
            const auto view = d.render();
            geometry(view, d.rect, dpi);
            const auto row = std::find_if(view.controls.begin(), view.controls.end(), [](const auto& c) {
                return c.hit.id == Row + 4088;
            });
            CHECK(row != view.controls.end() && row->selected && row->hit.enabled);
        }
    }
    CHECK(before == d.state());
}

void factory_workflow() {
    integration::Session session{515, 64, 48};
    workbench::Workspace workspace(session);
    Context context{session, workspace, session.document().target()};
    Tools tools;
    Ptr panel = make_timeline();
    const auto render = [&] { return panel->render(context, tools, {100, 24, 360, 540}, 144); };
    const auto activate = [&](std::string_view id) {
        const auto view = render();
        const auto it = std::find_if(view.controls.begin(), view.controls.end(), [&](const Control& item) {
            return item.operation == id && item.hit.enabled;
        });
        CHECK(it != view.controls.end());
        const auto r = panel->route(context, tools, {{E::Activate}, it->hit.id, Origin::Human, context.target});
        CHECK(r.consumed && r.changed && r.verdict == Verdict::Ready);
    };
    activate("timeline.create");
    const auto get_row = [&](gui::View name) {
        for (const auto& c : render().controls)
            if (c.operation == "timeline.select" && c.label.starts_with(name)) return c;
        throw std::runtime_error("unavailable exposure");
    };
    const auto row = get_row(u8"3コマ目　未定");
    for (auto e : {E::Down, E::Up}) {
        const auto r = panel->route(context, tools, {{e, row.hit.bounds.x, row.hit.bounds.y, 8},
                                    row.hit.id, Origin::Human, context.target});
        CHECK(r.consumed && r.changed == (e == E::Up));
    }
    activate("timeline.key");
    CHECK(get_row(u8"3コマ目　原画").selected);
    activate("timeline.undo");
    CHECK(get_row(u8"3コマ目　未定").hit.id == row.hit.id);
    CHECK(session.document().target() == context.target && !workspace.unsaved());
}

void ui_tests() {
    factory_workflow();
    scaled_views();
    input_parity();
    review_window();
    captured_input();
    contact_and_target_changes();
    fractional_layouts();
}
} // namespace slopigment::studio::dockui::timeline::tests
