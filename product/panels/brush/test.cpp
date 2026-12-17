// SPDX-License-Identifier: Apache-2.0
#include "product/panels/brush/module.hpp"
#include "product/workbench/detail.hpp"
#include "tools/assistant/json.hpp"
#include "test_support.hpp"
#include <climits>
#include <iostream>
#include <set>

#ifdef NDEBUG
#error "dock_brush_test requires assertions in Release"
#endif

namespace slopigment::studio::dockui::brush_panel::tests {
void sample_tests();
namespace {
namespace wb = workbench;
using surface::Rect;
using surface::Id;
using E = surface::Event;
using wb::mid_x;
using wb::mid_y;
using wb::right;
using wb::bottom;
constexpr Rect small{143, 61, 240, 360};
constexpr Rect large{300, 120, 640, 1200};

struct Fixture {
    integration::Session session{1, 320, 180};
    wb::Workspace ui{session};
    Context ctx{session, ui, session.document().target()};
    Tools tools;
};
bool equal(const Tools& a, const Tools& b) {
    return a.foreground == b.foreground && a.radius_px == b.radius_px && a.wet == b.wet &&
           a.pickup == b.pickup && a.deposit == b.deposit && a.lasso == b.lasso &&
           a.stabilization == b.stabilization;
}
bool equal(const View& a, const View& b) {
    return std::ranges::equal(a.paint, b.paint, [](const auto& x, const auto& y) {
        return x.bounds == y.bounds && x.op == y.op && x.rgb == y.rgb && x.text == y.text;
    }) && std::ranges::equal(a.controls, b.controls, [](const auto& x, const auto& y) {
        return x.hit.bounds == y.hit.bounds && x.hit.id == y.hit.id && x.hit.enabled == y.hit.enabled &&
               x.operation == y.operation && x.label == y.label && x.selected == y.selected;
    });
}
const Control& control(const View& v, Action a) {
    for (const auto& item : v.controls) if (item.hit.id == Id(a)) return item;
    throw std::runtime_error("missing brush action");
}
Result send(Panel& p, Fixture& f, E kind, Id id, int x = 0, int y = 0,
            unsigned pointer = 11, Origin origin = Origin::Human) {
    return p.route(f.ctx, f.tools, {{kind, x, y, pointer}, id, origin, f.ctx.target});
}
Result click(Panel& p, Fixture& f, const Control& c) {
    const auto r = c.hit.bounds;
    const auto down = send(p, f, E::Down, c.hit.id, mid_x(r), mid_y(r));
    CHECK(down.consumed && !down.changed && down.verdict == Verdict::Ready);
    return send(p, f, E::Up, c.hit.id, mid_x(r), mid_y(r));
}

bool inside(Rect outer, Rect r) {
    return r.visible() && outer.contains(r.x, r.y) && outer.contains(right(r) - 1, bottom(r) - 1);
}
bool separate(Rect a, Rect b) {
    return right(a) <= b.x || right(b) <= a.x || bottom(a) <= b.y || bottom(b) <= a.y;
}
Rect label(const View& v, gui::View text) {
    for (const auto& d : v.paint) if (d.op == surface::Op::Text && d.text == text) return d.bounds;
    return {};
}

// Find the sample by its actual paint between the caption and the modes.
Rect paper(const View& v) {
    const int top = bottom(label(v, u8"筆跡見本"));
    const int end = control(v, Action::Vary).hit.bounds.y;
    Bounds extent{};
    for (const auto& d : v.paint) {
        const auto b = d.bounds;
        if (d.op == surface::Op::Fill && b.y >= top && bottom(b) <= end)
            extent.include({b.x, b.y, right(b), bottom(b)});
    }
    return {extent.left, extent.top, extent.right - extent.left, extent.bottom - extent.top};
}

void geometry(const View& v, Rect outer, int dpi) {
    CHECK(v.controls.size() == operations().size() && v.controls.size() == 14);
    CHECK(!v.paint.empty() && v.paint.front().bounds == outer && v.paint.front().rgb == wb::Palette{}.panel);
    CHECK(label(v, u8"原稿には太さのみ").visible());
    CHECK(label(v, u8"手ぶれ補正").visible());
    CHECK(label(v, u8"模擬筆圧（最大）").visible() || label(v, u8"模擬筆圧（一定）").visible());
    CHECK(inside(outer, paper(v)));
    std::set<Id> ids;
    std::set<std::string> names;
    std::set<gui::Text> labels;
    std::vector<Rect> hits, text;
    for (const auto& item : v.controls) {
        const auto hit = item.hit;
        CHECK(hit.id && ids.insert(hit.id).second && hit.enabled);
        CHECK(item.operation.starts_with("brush.") && names.insert(item.operation).second);
        CHECK(!item.label.empty() && labels.insert(item.label).second);
        CHECK(assistant::valid_utf8(gui::bytes(item.label)));
        CHECK(inside(outer, hit.bounds) && separate(paper(v), hit.bounds));
        const int min_width = outer.width * 96 < 220 * dpi ? 24 : 30;
        CHECK(hit.bounds.height >= 19 * dpi / 96 && hit.bounds.width >= min_width * dpi / 96);
        for (auto r : hits) CHECK(separate(r, hit.bounds));
        hits.push_back(hit.bounds);
        CHECK(std::ranges::any_of(v.paint, [=](const auto& d) { return inside(hit.bounds, d.bounds); }));
    }
    for (const auto& op : operations()) CHECK(control(v, op.action).operation == op.id);
    for (const auto& d : v.paint) {
        CHECK(inside(outer, d.bounds) && d.rgb <= 0xffffff);
        if (d.op != surface::Op::Text) continue;
        CHECK(!d.text.empty() && assistant::valid_utf8(gui::bytes(d.text)));
        CHECK(d.bounds.height >= 12 * dpi / 96);
        int units = 0;
        for (char8_t ch : d.text)
            if ((ch & 0xc0) != 0x80) units += ch >= 128 ? 10 : ch == u8' ' ? 3 : ch == u8'%' ? 9 : 6;
        CHECK(units * d.bounds.height <= d.bounds.width * 10);
        for (auto r : text) CHECK(separate(r, d.bounds));
        text.push_back(d.bounds);
    }
}

void rendered_pixels(const View& v, const StrokeSample& s) {
    const auto r = paper(v);
    CHECK(r.visible());
    std::vector<unsigned> display(wb::pixels(r), 0xffffffff);
    for (const auto& d : v.paint) {
        if (!inside(r, d.bounds)) continue;
        CHECK(d.op == surface::Op::Fill);
        for (int y = d.bounds.y; y < bottom(d.bounds); ++y) {
            const auto start = display.begin() + (y - r.y) * r.width + d.bounds.x - r.x;
            std::fill_n(start, d.bounds.width, d.rgb);
        }
    }
    for (int y = 0; y < r.height; ++y) {
        for (int x = 0; x < r.width; ++x) {
            const int u = ((x + 1) * s.width - 1) / r.width;
            const int z = ((y + 1) * s.height - 1) / r.height;
            CHECK(display[std::size_t(y * r.width + x)] == s.rgb[std::size_t(z * s.width + u)]);
        }
    }
}

void responsive_sample() {
    Fixture f;
    BrushPanel p;
    for (int dpi : {72, 96, 110, 120, 144, 168, 192, 240, 288, 384, 768}) {
        const auto px = [=](int dip) { return (dip * dpi + 48) / 96; };
        const Rect narrow{74, 381, px(240), px(360)}, tall{120, 57, px(320), px(600)};
        auto a = p.render(f.ctx, f.tools, narrow, dpi);
        auto b = p.render(f.ctx, f.tools, tall, dpi);
        geometry(a, narrow, dpi);
        geometry(b, tall, dpi);
        CHECK(paper(a).width >= px(206) && paper(a).height >= px(63));
        CHECK(wb::pixels(paper(b)) > wb::pixels(paper(a)) * 3 / 2);
        for (const auto* v : {&a, &b}) {
            const auto patch = paper(*v);
            const auto modes = control(*v, Action::Vary).hit.bounds;
            const auto grip = control(*v, Action::Pressure).hit.bounds;
            CHECK(modes.y >= bottom(patch) && modes.y - bottom(patch) <= px(16));
            CHECK(grip.y > bottom(modes) && grip.y - bottom(patch) <= px(88));
        }
        CHECK(!label(a, u8"入り").visible() && label(b, u8"入り").visible());
        CHECK(label(b, u8"中央").visible() && label(b, u8"抜き").visible());
        for (const auto& op : operations()) {
            const auto& ca = control(a, op.action);
            const auto& cb = control(b, op.action);
            CHECK(ca.label == cb.label && ca.selected == cb.selected);
        }
        if (dpi <= 240) {
            const auto s = sample(f.tools).value();
            rendered_pixels(a, s);
            rendered_pixels(b, s);
        }
        CHECK(click(p, f, control(b, Action::Wet)).changed);
        f.tools.pickup = 21845;
        f.tools.foreground = color::from_srgb8({224, 150, 50, 207});
    }
    for (int h = 340; h <= 620; ++h) {
        const int dpi = 96 + h % 130;
        const Rect r{-17, 219, ((230 + h % 120) * dpi + 95) / 96, (h * dpi + 95) / 96};
        geometry(p.render(f.ctx, f.tools, r, dpi), r, dpi);
    }
    for (Rect r : {Rect{}, Rect{1, 2, 1, 1}, Rect{4, 5, 80, 180}, Rect{31, 65, 240, 195}}) {
        const auto v = p.render(f.ctx, f.tools, r, 96);
        CHECK(v.controls.empty());
        for (const auto& d : v.paint) CHECK(inside(r, d.bounds));
    }
    CHECK(p.render(f.ctx, f.tools, small, 0).paint.empty());
    CHECK(p.render(f.ctx, f.tools, {INT_MAX, 0, 240, 360}, 96).paint.empty());
}

void workbench_columns() {
    Fixture f;
    auto p = make_brush();
    f.tools.radius_px = 18;
    f.tools.wet = true;
    f.tools.pickup = 16384;
    for (desktop::Viewport vp : {desktop::Viewport{856, 576, 96}, {1080, 710, 96},
            {1200, 780, 96}, {1920, 1080, 96}, {1500, 931, 120}, {2160, 1440, 192}}) {
        f.ui.resize(vp);
        const auto& l = f.ui.layout();
        CHECK(l.brushes.visible() && l.brushes.width <= l.px(212));
        const auto v = p->render(f.ctx, f.tools, l.brushes, l.dpi);
        geometry(v, l.brushes, l.dpi);
        rendered_pixels(v, sample(f.tools).value());
        CHECK(click(*p, f, control(v, Action::Wet)).changed);
    }
    CHECK(f.ui.command(gui::Size8).verdict == Verdict::Ready);
    CHECK(f.ui.key({gui::Key::Tab}).verdict == Verdict::Ready && !f.ui.layout().brushes.visible());
    const auto dock = p->render(f.ctx, f.tools, small, 96);
    CHECK(click(*p, f, control(dock, Action::Size36)).changed);
    CHECK(f.ui.diameter() == 36 && !f.ui.layout().brushes.visible());
}

void input_limits() {
    Fixture f;
    BrushPanel p;
    for (int dpi : {48, 72, 96, 768}) {
        for (const Rect r : {Rect{INT_MIN, INT_MIN, INT_MAX, INT_MAX},
                             Rect{INT_MAX - 3000, INT_MAX - 5100, 3000, 5100},
                             Rect{0, 0, INT_MAX, INT_MAX}}) {
            const auto v = p.render(f.ctx, f.tools, r, dpi);
            for (const auto& d : v.paint) CHECK(inside(r, d.bounds));
            for (const auto& c : v.controls) CHECK(inside(r, c.hit.bounds));
            const auto hit = control(v, Action::Pickup).hit;
            CHECK(send(p, f, E::Down, hit.id, hit.bounds.x, hit.bounds.y).consumed);
            CHECK(send(p, f, E::Up, hit.id, INT_MAX, INT_MAX).verdict == Verdict::Ready);
            CHECK(f.tools.pickup == 65535);
        }
    }
    f.tools.radius_px = INT_MAX;
    f.tools.deposit = INT_MIN;
    f.tools.foreground = {20, 10, 0, 0};
    const auto broken = p.render(f.ctx, f.tools, small, 96);
    CHECK(label(broken, u8"見本の設定を確認してください").visible());
    CHECK(f.tools.radius_px == INT_MAX && f.tools.deposit == INT_MIN);
    f.tools = Tools{};
    CHECK(!label(p.render(f.ctx, f.tools, small, 96), u8"見本の設定を確認してください").visible());
}

void size_commands() {
    Fixture f;
    auto p = make_brush();
    CHECK(p && p->title() == u8"ブラシ");
    f.tools.lasso = true;
    f.tools.foreground = color::from_srgb8({10, 20, 40, 160});
    const auto initial = f.tools;
    const auto target = f.ctx.target;
    const auto first = p->render(f.ctx, f.tools, small, 96);
    CHECK(equal(f.tools, initial) && f.ui.diameter() == 12);
    CHECK(control(first, Action::Size8).selected);
    CHECK(click(*p, f, control(first, Action::Size8)).changed);
    CHECK(f.ui.diameter() == 8 && equal(f.tools, initial));
    CHECK(!send(*p, f, E::Activate, Id(Action::Size8)).changed);
    for (unsigned i = 0; i < 6; ++i) {
        const auto action = Action(Id(Action::Size2) + i);
        auto v = p->render(f.ctx, f.tools, small, 96);
        const auto reply = click(*p, f, control(v, action));
        CHECK(reply.consumed && reply.changed && reply.verdict == Verdict::Ready);
        CHECK(f.ui.diameter() == gui::sizes[i] && f.tools.radius_px * 2 == gui::sizes[i]);
        CHECK(control(p->render(f.ctx, f.tools, small, 96), action).selected);
        CHECK(f.tools.foreground == initial.foreground && f.tools.lasso);
    }
    CHECK(f.session.document().target() == target && !f.session.document().undo_depth());
    CHECK(!f.ui.unsaved() && !f.ui.captured() && !f.ui.counters().ink_packets);
}

void catalogue_replay() {
    Fixture human, direct;
    auto ui = make_brush();
    BrushPanel program;
    const auto guide = assistant::parse(catalogue());
    const auto& examples = guide.at("examples");
    const auto& specs = guide.at("operations").list();
    const auto& initial = examples.at("fixture");
    const auto& target = initial.at("expected");
    const Target expected{target.at("document").u64(), target.at("revision").u64(),
                          target.at("layer").u64()};
    CHECK(expected == direct.ctx.target && initial.at("origin").str() == "Assistant");
    CHECK(specs.size() == operations().size());
    // Audit the prior 13 public IDs independently of catalogue generation
    // and account for the shared operation in both presentations.
    constexpr std::string_view expected_ids[]{
        "brush.size.px2", "brush.size.px4", "brush.size.px8", "brush.size.px12",
        "brush.size.px20", "brush.size.px36", "brush.preview.vary", "brush.preview.opacity",
        "brush.preview.constant", "brush.preview.pressure", "brush.wet", "brush.pickup",
        "brush.deposit", "brush.stabilization"
    };
    CHECK(std::ranges::equal(operations(), expected_ids, {}, &Operation::id));
    CHECK(guide.at("state").at("toolsDefaults").at("stabilization").as_int() == 0);
    const auto& range = guide.at("types").at("strength").at("value");
    CHECK(range.at("type").str() == "integer" && range.at("minimum").as_int() == 0);
    CHECK(range.at("maximum").as_int() == 100 && range.at("unit").str() == "%");
    int pinned = 0;
    for (const auto& item : human.ui.items()) {
        if (!item.panel_route) continue;
        ++pinned;
        CHECK(item.area == wb::Area::Brushes && item.action.id == item.panel_route->button);
        CHECK(std::ranges::count(operations(),item.panel_route->operation,&Operation::id) == 1);
    }
    CHECK(pinned == 1);
    const auto version = unsigned(initial.at("version").u64());
    CHECK(guide.at("version").u64() == version);
    for (auto k : {"host", "cli", "mcpList", "mcpCall"}) CHECK(!guide.at("bindings").at(k).flag());
    auto view = ui->render(human.ctx, human.tools, small, 96);
    std::set<std::string> seen;
    for (const auto& step : examples.at("steps").list()) {
        const auto& name = step.at("operation").str();
        const auto op = std::ranges::find(operations(), name, &Operation::id);
        CHECK(op != operations().end() && op->version == version);
        const auto& spec = specs.at(std::size_t(op - operations().begin()));
        CHECK(seen.insert(name).second && spec.at("id").str() == name);
        CHECK(!spec.at("purpose_ja").str().empty());
        const auto& c = control(view, op->action);
        CHECK(c.operation == name);
        if (op->action == Action::Stabilization) {
            const auto* pin = human.ui.find(wb::Stabilization);
            CHECK(c.hit.id == 23 && pin && pin->panel_route && pin->panel_route->operation == name);
            CHECK(pin->panel_route->button == pin->action.id);
            CHECK(pin->panel_route->access == gui::Access::Bound && pin->panel_route->path == "value");
            CHECK(pin->panel_route->source == "studio.stabilization");
            CHECK(spec.at("args").str() == "strength" && spec.at("initial").as_int() == 0);
            const auto& binding = spec.at("integration");
            CHECK(binding.at("operation").str() == name && binding.at("argument").str() == "value");
            CHECK(binding.at("panelId").u64() == c.hit.id && binding.at("guiSource").str() == pin->panel_route->source);
            CHECK(binding.at("access").str() == gui::access_name(pin->panel_route->access));
            CHECK(binding.at("ifTarget").str() == "expected");
            for (auto key : {"cli", "mcpList", "mcpCall"}) CHECK(binding.at(key).flag());
        }
        std::optional<int> value;
        if (step.has("value")) value = step.at("value").as_int();
        const Command cmd{name, expected, Origin::Assistant, value, version};
        const auto applied = program.execute(direct.ctx, direct.tools, cmd);
        CHECK(applied.consumed && applied.changed && applied.verdict == Verdict::Ready);
        CHECK(!applied.message.empty() && assistant::valid_utf8(gui::bytes(applied.message)));
        const auto again = program.execute(direct.ctx, direct.tools, cmd);
        CHECK(again.verdict == Verdict::Ready && !again.changed);
        if (spec.has("diameter_px")) {
            CHECK(spec.at("diameter_px").as_int() == direct.ui.diameter());
            CHECK(click(*ui, human, c).changed);
        } else if (spec.at("args").str() == "level") {
            // Exercise every keyboard stop through the same control ID.
            const int taps = op->action == Action::Pressure ? 3 : op->action == Action::Pickup ? 1 : 4;
            for (int i = 0; i < taps; ++i) CHECK(send(*ui, human, E::Activate, c.hit.id).changed);
        } else {
            CHECK(send(*ui, human, E::Activate, c.hit.id).changed);
        }
        CHECK(equal(human.tools, direct.tools) && human.ui.diameter() == direct.ui.diameter());
        CHECK(human.ui.stabilization() == human.tools.stabilization);
        CHECK(direct.ui.stabilization() == direct.tools.stabilization);
        view = ui->render(human.ctx, human.tools, small, 96);
        CHECK(equal(view, program.render(direct.ctx, direct.tools, small, 96)));
        CHECK(human.session.document().target() == expected && direct.session.document().target() == expected);
    }
    CHECK(seen.size() == operations().size());
    const auto& end = examples.at("final");
    CHECK(human.ui.diameter() == end.at("diameter_px").as_int());
    CHECK(human.tools.radius_px == end.at("radius_px").as_int());
    CHECK(human.tools.pickup == end.at("pickup").as_int());
    CHECK(human.tools.deposit == end.at("deposit").as_int());
    CHECK(human.tools.wet == end.at("wet").flag());
    CHECK(human.tools.stabilization == end.at("stabilization").as_int());
    CHECK(program.preview().pressure == end.at("pressure").as_int());
    CHECK(program.preview().profile == Action::Vary && end.at("profile").str() == "Vary");
    CHECK(!human.session.document().undo_depth() && !direct.session.document().undo_depth());
    rendered_pixels(view, sample(direct.tools, program.preview()).value());
}

void pressure_drag() {
    Fixture f, direct;
    BrushPanel p;
    const auto initial = f.tools;
    for (const auto [box, dpi] : {std::pair{small, 96}, std::pair{large, 192}}) {
        auto view = p.render(f.ctx, f.tools, box, dpi);
        const auto r = control(view, Action::Pressure).hit.bounds;
        const auto read = p.preview();
        const Id id = Id(Action::Pressure);
        CHECK(!send(p, f, E::Move, id, r.x, r.y).changed);
        CHECK(!send(p, f, E::Up, id, r.x, r.y).changed);
        CHECK(equal(view, p.render(f.ctx, f.tools, box, dpi)));
        CHECK(send(p, f, E::Down, id, right(r), mid_y(r)).verdict == Verdict::Invalid);
        CHECK(send(p, f, E::Down, id, r.x, bottom(r)).verdict == Verdict::Invalid);
        CHECK(send(p, f, E::Down, id, r.x, r.y).verdict == Verdict::Ready);
        const auto empty = p.render(f.ctx, f.tools, box, dpi);
        rendered_pixels(empty, sample(f.tools, {Action::Vary, 0}).value());
        CHECK(!equal(view, empty) && p.preview() == read);
        CHECK(send(p, f, E::Move, id, mid_x(r), r.y).consumed);
        const auto interim = p.render(f.ctx, f.tools, box, dpi);
        CHECK(!equal(empty, interim) && p.preview() == read);
        CHECK(equal(f.tools, initial));
        CHECK(send(p, f, E::Cancel, 0).consumed);
        CHECK(equal(view, p.render(f.ctx, f.tools, box, dpi)));
        CHECK(!send(p, f, E::Up, id, mid_x(r), r.y).changed);
        CHECK(send(p, f, E::Down, id, r.x, r.y).consumed);
        CHECK(send(p, f, E::Move, id, mid_x(r), r.y).consumed);
        CHECK(send(p, f, E::Up, id, mid_x(r), r.y).changed);
        const auto committed = p.render(f.ctx, f.tools, box, dpi);
        // Releasing the grip changes its highlight, never the sample pixels.
        const auto expected = sample(f.tools, p.preview()).value();
        rendered_pixels(interim, expected);
        rendered_pixels(committed, expected);
        CHECK(p.preview().pressure == 32768);
        BrushPanel program;
        CHECK(program.execute(direct.ctx, direct.tools, {"brush.preview.pressure", direct.ctx.target,
                                 Origin::Automation, 32768}).changed);
        CHECK(equal(committed, program.render(direct.ctx, direct.tools, box, dpi)));
        CHECK(p.execute(f.ctx, f.tools, {"brush.preview.pressure", f.ctx.target, Origin::Human, 65535}).changed);
        CHECK(f.ui.diameter() == 12 && equal(initial, f.tools));
        CHECK(!f.ui.unsaved() && !f.session.document().undo_depth());
    }
}

void exact_stops() {
    Fixture f;
    BrushPanel p;
    for (int dpi : {96, 110, 120, 144, 192, 240}) {
        const Rect box{78, 97, (253 * dpi + 48) / 96, (378 * dpi + 48) / 96};
        const auto view = p.render(f.ctx, f.tools, box, dpi);
        const auto c = control(view, Action::Deposit);
        const auto r = c.hit.bounds;
        const int radius = (5 * dpi + 48) / 96;
        const auto tap = [&](int value) {
            const int x = r.x + radius + ((r.width - 2 * radius - 1) * value + 32767) / 65535;
            CHECK(send(p, f, E::Down, c.hit.id, x, mid_y(r)).consumed);
            return send(p, f, E::Up, c.hit.id, x, mid_y(r));
        };
        for (int value : {0, 16384, 32768, 49151, 65535}) {
            CHECK(tap(value).changed && f.tools.deposit == value);
            CHECK(!tap(value).changed && f.tools.deposit == value);
        }
        for (int value : {1, 15293, 22331, 65534}) {
            CHECK(p.execute(f.ctx, f.tools, {c.operation, f.ctx.target, Origin::Assistant, value}).changed);
            CHECK(!tap(value).changed && f.tools.deposit == value);
        }
    }
}

void stabilization_track() {
    Fixture f;
    BrushPanel panel;
    const auto initial = f.ctx.target;
    const Id id = Id(Action::Stabilization);
    const auto apply = [&](int value) {
        return panel.execute(f.ctx, f.tools, {"brush.stabilization", initial, Origin::Automation, value});
    };
    CHECK(f.tools.stabilization == 0 && f.ui.stabilization() == 0);
    const auto track = control(panel.render(f.ctx, f.tools, small, 96), Action::Stabilization).hit.bounds;
    const auto input = [&](E event, int x, unsigned owner = 42) {
        return send(panel, f, event, id, x, mid_y(track), owner);
    };
    const auto x = [&](int value) { return track.x + 5 + ((track.width - 11)*value + 50)/100; };
    CHECK(input(E::Down, x(51)).consumed);
    CHECK(input(E::Move, x(86)).consumed);
    CHECK(control(panel.render(f.ctx, f.tools, small, 96), Action::Stabilization).label == u8"手ぶれ補正 86%");
    CHECK(apply(60).verdict == Verdict::Busy);
    CHECK(input(E::Up, x(86), 41).verdict == Verdict::Busy);
    CHECK(input(E::Cancel, x(86)).consumed);
    CHECK(!f.tools.stabilization && !f.ui.stabilization());
    for (int value = 1; value <= 100; ++value) {
        CHECK(input(E::Down, x(value)).consumed);
        CHECK(input(E::Up, x(value)).changed);
        CHECK(f.tools.stabilization == value && f.ui.stabilization() == value);
        CHECK(!apply(value).changed);
    }
    for (int value : {0, 25, 50, 75, 100, 0}) {
        CHECK(send(panel, f, E::Activate, id).changed);
        CHECK(f.tools.stabilization == value && f.ui.stabilization() == value);
    }
    CHECK(input(E::Down, x(95)).consumed);
    f.tools.stabilization = 23;
    CHECK(input(E::Up, x(95)).verdict == Verdict::Stale);
    CHECK(!f.ui.stabilization() && f.tools.stabilization == 23);
    CHECK(apply(23).changed && f.ui.stabilization() == 23);
    CHECK(input(E::Down, x(80)).consumed);
    CHECK(f.ui.set_stabilization(initial, 37) == Verdict::Ready);
    CHECK(input(E::Up, x(80)).verdict == Verdict::Stale);
    CHECK(f.ui.stabilization() == 37 && f.tools.stabilization == 23);
    CHECK(apply(0).changed);
    CHECK(f.session.document().target() == initial && !f.session.document().undo_depth());
    CHECK(!f.ui.unsaved() && !f.ui.counters().ink_packets);
}

void capture_and_rates() {
    Fixture f;
    BrushPanel p;
    auto view = p.render(f.ctx, f.tools, large, 192);
    const auto button = control(view, Action::Wet).hit;
    const int x = mid_x(button.bounds), y = mid_y(button.bounds);
    const auto pickup = control(view, Action::Pickup).hit;
    const auto deposit = control(view, Action::Deposit).hit;
    const auto down = [&] { return send(p, f, E::Down, button.id, x, y); };
    CHECK(down().consumed && !f.tools.wet);
    CHECK(send(p, f, E::Down, pickup.id, pickup.bounds.x, pickup.bounds.y, 19).verdict == Verdict::Busy);
    CHECK(send(p, f, E::Activate, button.id).verdict == Verdict::Busy);
    CHECK(send(p, f, E::Move, button.id, x, y, 11, Origin::Assistant).verdict == Verdict::Busy);
    CHECK(send(p, f, E::Up, button.id, x, y, 19).verdict == Verdict::Busy);
    CHECK(send(p, f, E::Cancel, 0, 0, 0, 19).verdict == Verdict::Busy);
    CHECK(p.execute(f.ctx, f.tools, {"brush.wet", f.ctx.target, Origin::Automation, 1}).verdict == Verdict::Busy);
    CHECK(send(p, f, E::Up, button.id, x, y).changed && f.tools.wet);
    CHECK(down().consumed);
    CHECK(!send(p, f, E::Up, button.id, right(button.bounds), y).changed && f.tools.wet);
    CHECK(down().consumed);
    CHECK(!send(p, f, E::Up, deposit.id, x, y).changed && f.tools.wet);
    for (auto hit : {pickup, deposit}) {
        const auto initial = f.tools;
        const auto r = hit.bounds;
        auto begin = [&] { return send(p, f, E::Down, hit.id, mid_x(r), mid_y(r)); };
        CHECK(begin().consumed);
        CHECK(send(p, f, E::Move, 0, INT_MAX, r.y).consumed && equal(f.tools, initial));
        CHECK(send(p, f, E::Escape, 0).consumed && equal(f.tools, initial));
        CHECK(begin().consumed);
        CHECK(send(p, f, E::Cancel, 0, 0, 0, 0).consumed);
        CHECK(!send(p, f, E::Up, hit.id, mid_x(r), r.y).changed && equal(f.tools, initial));
        CHECK(begin().consumed);
        p.render(f.ctx, f.tools, small, 96);
        CHECK(!send(p, f, E::Up, hit.id, mid_x(r), r.y).changed && equal(f.tools, initial));
        p.render(f.ctx, f.tools, large, 192);
        int& value = hit.id == pickup.id ? f.tools.pickup : f.tools.deposit;
        for (int endpoint : {0, 65535}) {
            CHECK(begin().consumed);
            const int drag = endpoint ? INT_MAX : INT_MIN;
            CHECK(send(p, f, E::Move, 0, drag, r.y).consumed);
            const auto pending = p.render(f.ctx, f.tools, large, 192);
            const auto result = send(p, f, E::Up, 0, drag, r.y);
            CHECK(result.consumed && result.verdict == Verdict::Ready && value == endpoint);
            rendered_pixels(pending, sample(f.tools).value());
        }
        CHECK(begin().consumed);
        CHECK(send(p, f, E::Up, hit.id, r.x + r.width / 3, r.y).changed);
        CHECK(value > 20000 && value < 23000);
        if (hit.id == pickup.id) CHECK(f.tools.deposit == initial.deposit);
        else CHECK(f.tools.pickup == initial.pickup);
    }
    const auto wet = f.tools;
    CHECK(send(p, f, E::Activate, button.id).changed && !f.tools.wet);
    CHECK(send(p, f, E::Activate, button.id).changed && equal(f.tools, wet));
    CHECK(!f.session.document().undo_depth() && f.ui.diameter() == 12);
}

void guard_commands() {
    Fixture f;
    BrushPanel p;
    const auto original = f.tools;
    const auto live = f.ctx.target;
    const Command size{"brush.size.px36", live, Origin::Assistant};
    const auto rejected = [&](Command cmd, Verdict expected = Verdict::Invalid) {
        const auto r = p.execute(f.ctx, f.tools, cmd);
        CHECK(r.consumed && !r.changed && r.verdict == expected && !r.message.empty());
        CHECK(equal(f.tools, original) && f.ui.diameter() == 12 && p.preview() == Preview{});
    };
    rejected({"brush.unknown", live, Origin::Assistant});
    rejected({"brush.pickup", live, Origin::Automation, {}, 2});
    rejected({"brush.wet", live, Origin::Automation, 2});
    rejected({"brush.wet", live, Origin::Automation});
    rejected({"brush.size.px12", live, Origin::Human, 0});
    rejected({"brush.preview.opacity", live, Origin::Assistant, 1});
    rejected({"brush.preview.vary", {}, Origin::Assistant});
    rejected({"brush.preview.constant", live, static_cast<Origin>(-1)});
    rejected({"brush.stabilization", live, Origin::Assistant});
    rejected({"brush.stabilization", live, Origin::Automation, 80, 2});
    for (int value : {-1, 101, 65535, INT_MIN, INT_MAX})
        rejected({"brush.stabilization", live, Origin::Assistant, value});
    CHECK(!f.ui.stabilization());
    for (const auto name : {"brush.pickup", "brush.deposit", "brush.preview.pressure"}) {
        rejected({name, live, Origin::Automation});
        for (int value : {-1, 65536, INT_MIN, INT_MAX}) rejected({name, live, Origin::Assistant, value});
    }
    for (const auto wrong : {Target{2,0,1}, Target{1,1,1}, Target{1,0,2}}) {
        rejected({"brush.stabilization", wrong, Origin::Assistant, 80}, Verdict::Stale);
        rejected({"brush.pickup", wrong, Origin::Assistant, 50}, Verdict::Stale);
        f.ctx.target = wrong;
        rejected(size, Verdict::Stale);
        f.ctx.target = live;
    }
    CHECK(send(p, f, E::Activate, Id(Action::Wet)).verdict == Verdict::Stale);
    const auto view = p.render(f.ctx, f.tools, small, 96);
    CHECK(send(p, f, E::Activate, 0).verdict == Verdict::Invalid);
    CHECK(send(p, f, E::Activate, 999).verdict == Verdict::Invalid);
    for (auto origin : {Origin::Human, Origin::Assistant, Origin::Automation}) {
        const auto id = Id(Action::Wet);
        CHECK(p.route(f.ctx, f.tools, {{E::Activate}, id, origin, {2,0,1}}).verdict == Verdict::Stale);
        CHECK(p.route(f.ctx, f.tools, {{E::Activate}, id, origin, {}}).verdict == Verdict::Invalid);
    }
    const auto button = control(view, Action::Size36).hit;
    const auto packet = [&](E event) {
        return send(p, f, event, button.id, mid_x(button.bounds), mid_y(button.bounds));
    };
    CHECK(packet(E::Down).consumed);
    f.ctx.busy = true;
    CHECK(packet(E::Up).verdict == Verdict::Busy);
    rejected(size, Verdict::Busy);
    const auto busy = p.render(f.ctx, f.tools, small, 96);
    for (auto& c : busy.controls) CHECK(!c.hit.enabled);
    f.ctx.busy = false;
    CHECK(!packet(E::Up).changed);
    p.render(f.ctx, f.tools, small, 96);
    CHECK(packet(E::Down).consumed);
    f.tools.deposit = 3;
    CHECK(packet(E::Up).verdict == Verdict::Stale && f.tools.deposit == 3);
    f.tools = original;
    CHECK(packet(E::Down).consumed);
    CHECK(f.session.create_layer(live) == Verdict::Ready);
    CHECK(packet(E::Up).verdict == Verdict::Stale);
    rejected(size, Verdict::Stale);
    f.ctx.target = f.session.document().target();
    const Command fresh{"brush.size.px36", f.ctx.target, Origin::Automation};
    // The workspace itself still has the old model. Its rejection must
    // leave Tools untouched even if the UI already has the requested diameter.
    rejected({"brush.size.px12", f.ctx.target, Origin::Automation}, Verdict::Stale);
    CHECK(packet(E::Activate).verdict == Verdict::Stale);
    CHECK(p.execute(f.ctx, f.tools, fresh).changed && f.tools.radius_px == 18);
    Fixture other;
    Context mismatch{other.session, f.ui, other.ctx.target};
    CHECK(p.execute(mismatch, other.tools, size).verdict == Verdict::Invalid);
}

void modal_gates() {
    integration::Session session(17, 120, 80);
    wb::Services services;
    services.handled = {gui::Save};
    wb::Workspace ui(session, services);
    Context ctx{session, ui, session.document().target()};
    BrushPanel p;
    Tools t;
    const Command command{"brush.wet", ctx.target, Origin::Automation, 1};
    const auto blocked = [&] {
        CHECK(p.execute(ctx, t, command).verdict == Verdict::Busy && !t.wet);
        CHECK(p.execute(ctx, t, {"brush.stabilization", ctx.target, Origin::Assistant, 80}).verdict == Verdict::Busy);
        CHECK(!t.stabilization && !ui.stabilization());
        const auto v = p.render(ctx, t, small, 96);
        CHECK(!control(v, Action::Wet).hit.enabled);
    };
    CHECK(ui.command(gui::FileMenu).verdict == Verdict::Ready && ui.menu());
    blocked();
    CHECK(ui.key({gui::Key::Escape}).event.consumed && !ui.menu());
    CHECK(ui.command(gui::Save).verdict == Verdict::Ready && ui.pending());
    blocked();
    CHECK(ui.complete(ui.pending()->token));
    CHECK(session.mapped_ink({Event::Begin, 91, {40, 30, 60000, true}}, {3}).verdict == Verdict::Ready);
    CHECK(!ui.captured() && session.document().drawing());
    blocked();
    CHECK(session.capture_lost() && !session.document().drawing());
    CHECK(p.execute(ctx, t, command).changed && t.wet && !session.document().undo_depth());
}

void workspace_ink() {
    Fixture f;
    BrushPanel p;
    const auto& doc = f.session.document();
    const auto& layers = doc.layers();
    const auto initial = doc.target();
    const auto r = f.ui.layout().visible;
    const int x = mid_x(r), y = mid_y(r);
    const auto centre = f.ui.layout().pixel_at(x, y).value();
    const auto pen = [&](input::Action kind, std::optional<unsigned> pressure, bool contact) {
        return f.ui.pointer({input::Source::Pen, 33, kind, x, y, true, contact, pressure, true});
    };
    auto v = p.render(f.ctx, f.tools, small, 96);
    CHECK(click(p, f, control(v, Action::Size20)).changed);
    f.tools.foreground = {65535, 0, 0, 65535};
    CHECK(click(p, f, control(v, Action::Wet)).changed);
    CHECK(p.execute(f.ctx, f.tools, {"brush.pickup", initial, Origin::Assistant, 65535}).changed);
    CHECK(p.execute(f.ctx, f.tools, {"brush.deposit", initial, Origin::Assistant, 0}).changed);
    CHECK(p.execute(f.ctx, f.tools, {"brush.preview.pressure", initial, Origin::Automation, 0}).changed);
    v = p.render(f.ctx, f.tools, small, 96);
    const auto controls = f.tools;
    const auto area = paper(v);
    for (int i = 0; i < area.width; ++i)
        CHECK(!send(p, f, E::Move, 0, area.x + i, mid_y(area)).changed);
    CHECK(equal(v, p.render(f.ctx, f.tools, small, 96)));
    CHECK(!f.ui.counters().ink_packets && layers.canvas(initial.layer).tile_count() == 0);
    CHECK(!f.ui.captured() && !doc.drawing() && doc.target() == initial);
    const Command resize{"brush.size.px2", initial, Origin::Assistant};
    const auto blocked = [&] {
        CHECK(p.execute(f.ctx, f.tools, resize).verdict == Verdict::Busy);
        CHECK(p.execute(f.ctx, f.tools, {"brush.stabilization", initial, Origin::Human, 75}).verdict == Verdict::Busy);
        CHECK(send(p, f, E::Activate, Id(Action::Wet)).verdict == Verdict::Busy);
        CHECK(equal(f.tools, controls) && f.ui.diameter() == 20);
    };
    pen(input::Action::Update, 1024, false);
    CHECK(!f.ui.captured() && layers.sample_gray(centre.x, centre.y) == 65535);
    pen(input::Action::Down, {}, true);
    CHECK(f.ui.inking() && !doc.drawing());
    blocked();
    pen(input::Action::Update, 0, true);
    CHECK(f.ui.inking() && !doc.drawing());
    blocked();
    pen(input::Action::Update, 512, true);
    CHECK(doc.drawing() && layers.sample_gray(centre.x, centre.y) == 32767);
    blocked();
    CHECK(f.ui.density() == 100 && f.ui.pressure_enabled());
    f.ui.capture_lost(33);
    CHECK(!doc.drawing() && layers.canvas(initial.layer).tile_count() == 0);
    CHECK(f.ui.idle() && doc.target() == initial);
    pen(input::Action::Down, 1024, true);
    CHECK(pen(input::Action::Up, 0, false).committed);
    CHECK(f.ui.idle() && doc.undo_depth() == 1);
    // Only the nominal diameter crosses to the document. The monochrome
    // live brush paints a 10 px radius even with both sample levels at zero.
    Canvas expected(25, 25);
    Stroke(expected, {10}).append({12, 12, 65535, true});
    CHECK(expected.alpha(22, 12) > 0 && expected.alpha(23, 12) == 0);
    for (int dy = -12; dy <= 12; ++dy)
        for (int dx = -12; dx <= 12; ++dx)
            CHECK(layers.sample_gray(centre.x + dx, centre.y + dy) ==
                  65535 - expected.alpha(dx + 12, dy + 12));
    CHECK(p.execute(f.ctx, f.tools, resize).verdict == Verdict::Stale);
    CHECK(f.ui.command(gui::Undo).committed && doc.redo_depth() == 1);
    CHECK(layers.sample_gray(centre.x, centre.y) == 65535);
    f.ctx.target = doc.target();
    p.render(f.ctx, f.tools, small, 96);
    CHECK(send(p, f, E::Activate, Id(Action::Size4)).changed);
    CHECK(send(p, f, E::Activate, Id(Action::Deposit)).changed);
    CHECK(doc.redo_depth() == 1 && doc.target() == f.ctx.target);
    CHECK(f.ui.command(gui::Redo).committed);
    CHECK(layers.sample_gray(centre.x + 10, centre.y) == 65535 - expected.alpha(22, 12));
    CHECK(doc.undo_depth() == 1);
}
} // namespace

void run() {
    sample_tests();
    size_commands();
    responsive_sample();
    workbench_columns();
    input_limits();
    catalogue_replay();
    pressure_drag();
    exact_stops();
    stabilization_track();
    capture_and_rates();
    guard_commands();
    modal_gates();
    workspace_ink();
}
} // namespace slopigment::studio::dockui::brush_panel::tests

int main() {
    slopigment::studio::dockui::brush_panel::tests::run();
    std::cout << "dock_brush passed\n";
}
