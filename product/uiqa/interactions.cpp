// SPDX-License-Identifier: Apache-2.0
#include "fixture.hpp"
#include "modules/transform/module.hpp"
#include <limits>

namespace uiqa {
namespace {
void surface_events() {
    surface::Overlay modal;
    const std::vector<surface::Action> items{
        {1, {0, 0, 30, 20}}, {2, {10, 0, 15, 20}, false}, {3, {20, 0, 10, 20}}};
    CHECK(!modal.route({Modal::Activate}).consumed);
    CHECK(!modal.open({}) && !modal.open({{0, {0, 0, 1, 1}}}));
    CHECK(!modal.open({{1, {0, 0, 0, 1}}}) && !modal.open({items[0], items[0]}));
    CHECK(modal.open(items, 73) && modal.focus() == 1);
    CHECK(modal.route({Modal::Previous}).consumed && modal.focus() == 3);
    CHECK(modal.route({Modal::Next}).consumed && modal.focus() == 1);

    // The disabled middle item occludes the first. The last item is on top.
    struct Hit { int x, y; surface::Id id; };
    constexpr Hit hits[]{{-1, 0, 0}, {0, 0, 1}, {9, 19, 1}, {10, 0, 0},
                         {19, 1, 0}, {20, 0, 3}, {29, 19, 3}, {30, 1, 0}, {0, 20, 0}};
    for (auto start : hits) for (auto end : hits) {
        const auto press = modal.route({Modal::Down, start.x, start.y, 0});
        CHECK(press.consumed && !press.invoke && !press.dismissed);
        const auto focus = modal.focus();
        for (surface::Input event : {surface::Input{Modal::Down, 0, 0, 9},
                 {Modal::Up, 0, 0, 9}, {Modal::Move, end.x, end.y, 0},
                 {Modal::Next}, {Modal::Previous}, {Modal::Activate}}) {
            const auto blocked = modal.route(event);
            CHECK(blocked.consumed && !blocked.invoke && !blocked.dismissed && modal.focus() == focus);
        }
        const surface::Input up{Modal::Up, end.x, end.y, 0};
        const auto r = modal.route(up);
        CHECK(r.consumed && r.invoke == (start.id == end.id ? start.id : 0));
        CHECK(!modal.route(up).invoke);
    }

    CHECK(modal.route({Modal::Down, 20, 0, 7}).consumed && modal.focus() == 3);
    CHECK(!modal.open({items[1], items[1]}) && modal.focus() == 3);
    CHECK(modal.open(items, 99) && modal.focus() == 1);
    CHECK(!modal.route({Modal::Up, 20, 0, 7}).invoke); // Rebuild releases capture.
    CHECK(modal.open({items[1]}) && !modal.focus());
    CHECK(!modal.route({Modal::Next}).invoke && !modal.route({Modal::Activate}).invoke);
    const auto escape = modal.route({Modal::Escape});
    CHECK(escape.consumed && escape.dismissed && !escape.invoke);
    CHECK(!modal.active() && modal.focus() == 73 && !modal.route({Modal::Move}).consumed);
}

void desktop_path() {
    Page p;
    p.dot(8);
    for (const auto view : {desktop::Viewport{1280, 800, 96}, {1600, 1000, 120}, {1200, 900, 192}}) {
        p.session.resize(view);
        const auto initial = p.ui.layout();
        for (bool left : {false, true}) {
            const auto layout = p.ui.layout();
            CHECK(p.ui.left_handed() == left && !layout.assistant.visible());
            CHECK(p.click(Control::Assistant) == Command::Handled);
            CHECK(p.ui.layout().assistant.visible() && p.ui.layout().canvas().width < layout.canvas().width);
            CHECK(p.click(Control::Prompt) == Command::Handled && p.ui.focus() == Control::Prompt);
            for (auto key : {Key::Eraser, Key::Panels, Key::Undo, Key::Activate})
                CHECK(p.session.key(key) == Command::Ignored);
            CHECK(p.session.key(Key::Escape) == Command::Handled && p.ui.focus() == Control::Canvas);
            CHECK(p.click(Control::Assistant) == Command::Handled && p.ui.layout() == layout);
            CHECK(p.session.key(Key::Panels) == Command::Handled && !p.ui.item(Control::Layers));
            CHECK(p.click(Control::Panels) == Command::Handled && p.ui.layout() == layout);
            CHECK(p.click(Control::LeftHand) == Command::Handled);
            const auto b = layout.bounds(Control::Layers);
            CHECK(p.ui.layout().bounds(Control::Layers).x == view.width - b.x - b.width);
        }
        CHECK(p.ui.layout() == initial);
    }
    p.session.resize({640, 480, 96});
    const auto canvas = p.ui.layout().canvas();
    constexpr std::uint32_t mark = 0x123456;
    std::vector<std::uint32_t> pixels(640 * 480, mark);
    CHECK(p.ui.render(pixels, desktop::Paper::Preserve));
    for (int y = 0; y < 480; ++y) for (int x = 0; x < 640; ++x)
        CHECK((pixels[static_cast<std::size_t>(640 * y + x)] == mark) == canvas.contains(x, y));
    p.session.resize({216, 300, 96});
    CHECK(!p.ui.item(Control::Brush) && p.ui.focus() == Control::Canvas);
    CHECK(p.ui.layout().hit_test(215, 299) == Control::Canvas && !p.ui.layout().hit_test(216, 299));
    p.dot(42);
    CHECK(p.doc.undo_depth() == 2);
}

void pen() {
    Page p;
    auto& s = p.session;
    const auto blank = p.state();
    for (auto edge : {Edge::Down, Edge::Update, Edge::Up}) {
        auto hover = p.packet(edge, 9, 1024);
        hover.contact = false;
        CHECK(!s.pointer(hover));
    }
    CHECK(!s.pointer(p.packet(Edge::Down, -1)) && !s.pointer(p.packet(Edge::Down, Page::width)));
    CHECK(p.state() == blank && !p.ui.owner());
    CHECK(p.point(Edge::Down, 4, {}).damage.empty());
    CHECK(p.point(Edge::Up, 4).damage.empty() && p.state() == blank);
    integration::SessionOptions fixed;
    fixed.pressure.fixed = true; // Explicitly selected pen without a pressure axis.
    integration::Session no_axis(92, Page::width, Page::height, fixed);
    CHECK(no_axis.pointer(p.packet(Edge::Down, 4, 0)).value().damage.empty());
    CHECK(!no_axis.pointer(p.packet(Edge::Up, 4)).value().committed);
    CHECK(!no_axis.pointer(p.packet(Edge::Down, 4, {})).value().damage.empty());
    CHECK(no_axis.pointer(p.packet(Edge::Up, 4)).value().committed && p.state() == blank);

    for (bool lost : {false, true}) {
        const auto before = p.state();
        const auto layout = p.ui.layout();
        CHECK(p.point(Edge::Down, 4, 0).damage.empty());
        CHECK(p.ui.owner() == 7 && p.doc.drawing() && p.state() == before);
        CHECK(s.key(Key::Undo) == Command::Ignored && s.undo().verdict == Verdict::Busy);
        CHECK(s.create_layer(before.target) == Verdict::Busy);
        CHECK(p.point(Edge::Update, 6, {}).damage.empty());
        CHECK(!p.point(Edge::Update, 10).damage.empty());
        const auto& ink = p.doc.layers().canvas(before.target.layer);
        CHECK(!ink.alpha(4, 16) && ink.alpha(10, 16) == 32768);
        const auto live = p.state();
        for (auto edge : {Edge::Down, Edge::Update, Edge::Up, Edge::Cancel}) {
            CHECK(!s.pointer(p.packet(edge, 40, 0, std::numeric_limits<std::uint32_t>::max())));
            for (auto source : {Source::Mouse, Source::PromotedMouse, Source::Touch})
                CHECK(!s.pointer(p.packet(edge, 40, 1024, 7, source)));
        }
        CHECK(s.mapped_ink({Event::Cancel, 7, {}}, {}).verdict == Verdict::Busy);
        CHECK(p.ui.owner() == 7 && p.state() == live);
        s.resize({1024, 768, 96});
        const desktop::Viewport next{layout.viewport.width + 1, 800, 96};
        s.resize(next);
        CHECK(p.ui.layout() == layout && p.click(Control::Eraser) == Command::Ignored);
        CHECK(!p.point(Edge::Update, 30).damage.empty() && ink.alpha(20, 16));
        CHECK(p.point(Edge::Update, 50, 0).damage.empty() && p.ui.owner() == 7);
        CHECK(!p.point(Edge::Update, 90).damage.empty() && !ink.alpha(60, 16));
        auto display = p.state().gray;
        const auto rollback = lost ? s.capture_lost().value() : p.point(Edge::Cancel, 90);
        CHECK(!rollback.committed && rollback.damage.left <= 10 && rollback.damage.right > 90);
        CHECK(!s.render({Page::sheet, display, Page::width}, rollback.damage, Page::sheet).empty());
        CHECK(display == before.gray);
        CHECK(p.ui.layout().viewport == next && !p.ui.owner() && !p.doc.pending_bytes());
        CHECK(!s.capture_lost() && !s.pointer(p.packet(Edge::Up, 90)) && p.state() == before);
        p.dot(14); // The second rollback must restore an existing tile too.
    }
    CHECK(p.doc.undo_depth() == 2 && p.doc.target().revision == 2);
    auto painted = p.state();
    CHECK(s.key(Key::TemporaryEraser) == Command::Handled && p.ui.tool() == Control::Eraser);
    CHECK(!s.mapped_ink({Event::Begin, 0, {14, 16, 65535, true}}, {2, 1, true}).damage.empty());
    CHECK(s.key(Key::TemporaryEraser, false) == Command::Handled && p.ui.tool() == Control::Eraser);
    CHECK(s.mapped_ink({Event::End, 0, {}}, {}).committed && p.ui.tool() == Control::Brush);
    CHECK(!p.doc.layers().canvas(painted.target.layer).alpha(14, 16));
    CHECK(p.click(Control::Undo) == Command::Undo && s.undo().committed);
    painted.target.revision += 2;
    CHECK(p.state() == painted && p.doc.redo_depth() == 1);
    CHECK(!p.point(Edge::Down, 100).damage.empty() && !p.point(Edge::Cancel, 100).committed);
    CHECK(p.state() == painted && p.doc.redo_depth() == 1);
    CHECK(s.key(Key::Redo) == Command::Redo && s.redo().committed);
    CHECK(!p.doc.layers().canvas(painted.target.layer).alpha(14, 16));
}

void selection() {
    Page p;
    p.dot(24);
    const auto original = p.state();
    const auto b = p.ui.layout().canvas();
    const transform::View view{2, 144, {double(b.x), double(b.y)}};
    const transform::Placement area{{8, 4, 40, 28}, {}};
    const auto map = transform::Mapping::make(area, view).value();
    const auto start = map.to_device({24, 16});
    const auto end = map.to_device({31, 18});
    CHECK(map.pixel_at(start) == transform::Pixel{24, 16});
    CHECK(!map.pixel_at(map.to_device({40, 16})));
    for (bool cancel : {true, false}) {
        transform::Session drag(original.target, area);
        CHECK(drag.begin_drag(12, start, view) == transform::Handle::Move);
        CHECK(!drag.update_drag(13, end) && !drag.end_drag(13, end));
        CHECK(drag.update_drag(12, end) && drag.preview().value().transform.tx == 7);
        if (cancel) {
            CHECK(drag.cancel() && !drag.open() && drag.preview().value().transform == area.transform);
        } else {
            CHECK(drag.end_drag(12, end));
            const auto edit = drag.commit(p.doc.target(), p.doc.drawing(), false);
            CHECK(edit.verdict == Verdict::Ready && edit.edit && edit.edit->after.transform.ty == 2);
        }
        CHECK(p.state() == original); // Placement metadata only.
    }
    CHECK(p.click(Control::Layers) == Command::ChooseLayer);
    CHECK(p.session.create_layer(original.target) == Verdict::Ready);
    const auto current = p.doc.target();
    CHECK(current.layer != original.target.layer && p.ui.target() == current);
    CHECK(p.session.select_layer(original.target, original.target.layer) == Verdict::Stale);
    CHECK(p.session.select_layer(current, LayerModel::paper_id) == Verdict::Invalid);
    CHECK(p.session.select_layer(current, original.target.layer) == Verdict::Ready);
    CHECK(p.session.set_locked(p.doc.target(), true) == Verdict::Ready);
    CHECK(!p.session.pointer(p.packet(Edge::Down, 24)) && !p.doc.drawing());
    CHECK(p.session.key(Key::Undo) == Command::Ignored && p.session.undo().verdict == Verdict::Invalid);
    CHECK(p.state().layers[1] == original.layers[1]);
}
} // namespace

std::span<const qa::Case> memory_cases() {
    static constexpr qa::Case cases[]{{"surface", surface_events}, {"desktop", desktop_path},
        {"pen", pen}, {"selection", selection}, {"prompt", prompt}, {"consent", consent}, {"review", review},
        {"workbench", workbench_path}, {"f8", f8}};
    return cases;
}
} // namespace uiqa
