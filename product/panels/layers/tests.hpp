// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "product/panels/layers/detail.hpp"
#include "test_support.hpp"
#include <algorithm>
#include <iostream>

namespace slopigment::studio::dockui::layers::tests {
using E = surface::Event;
inline int x(Rect r) { return r.x+r.width/2; }
inline int y(Rect r) { return r.y+r.height/2; }
inline int right(Rect r) { return r.x+r.width; }
inline int bottom(Rect r) { return r.y+r.height; }
inline bool intersects(Rect a, Rect b) {
    return a.x < right(b) && b.x < right(a) && a.y < bottom(b) && b.y < bottom(a);
}
inline bool inside(Rect a, Rect b) {
    return b.visible() && a.contains(b.x,b.y) && a.contains(right(b)-1,bottom(b)-1);
}
inline Rect text_box(const View& view, gui::View text) {
    for (const auto& d : view.paint) if (d.op == surface::Op::Text && d.text == text) return d.bounds;
    return {};
}

struct Rig {
    integration::Session session;
    workbench::Workspace workspace{session};
    Context context{session,workspace,session.document().target()};
    const core::Document& doc = session.document();
    const LayerModel& stack = doc.layers();
    Tools tools;
    LayerPanel panel;
    Rect area{17,23,240,360};
    int dpi{96};
    View view;
    explicit Rig(std::uint64_t id = 41, int w = 32, int h = 20) : session(id,w,h) {}

    void draw() { view = panel.render(context,tools,area,dpi); }
    void sync() {
        context.target = doc.target();
        workspace.sync();
        draw();
    }
    Control find(std::string_view op_name, LayerId id = 0, int value = -1) const {
        for (const auto& item : view.controls) {
            const auto b = panel.binding(item.hit.id);
            CHECK(b);
            if (b->operation == op_name && b->layer == id && (value == -1 || b->value == value))
                return item;
        }
        throw std::runtime_error("missing control: "+std::string(op_name)+" #"+std::to_string(id));
    }
    Control track() const {
        for (const auto& c : view.controls)
            if (c.operation == op::opacity && c.label.find(u8"調整") != Text::npos) return c;
        throw std::runtime_error("missing opacity track");
    }
    Result send(E kind, Id id, int px, int py, std::uint32_t pointer = 7,
                Origin origin = Origin::Human, std::optional<Target> expected = {}) {
        return panel.route(context,tools,{{kind,px,py,pointer},id,origin,expected.value_or(context.target)});
    }
    Result key(const Control& item, E kind = E::Activate, Origin origin = Origin::Human) {
        return send(kind,item.hit.id,0,0,0,origin);
    }
    Result click(Control item, std::optional<int> px = {}) {
        const auto b = item.hit.bounds;
        const auto t = doc.target();
        const auto id = item.hit.id;
        CHECK(item.hit.enabled);
        const auto down = send(E::Down,id,px.value_or(x(b)),y(b));
        CHECK(down.consumed && down.verdict == Verdict::Ready && doc.target() == t);
        draw(); // Hosts may repaint while the pointer is held.
        const auto up = send(E::Up,id,px.value_or(x(b)),y(b));
        CHECK(up.consumed && up.verdict == Verdict::Ready);
        draw();
        return up;
    }
    Result run(std::string_view operation, LayerId row = 0, int value = 0) {
        return panel.execute(context,{operation,doc.target(),row,value,Origin::Assistant});
    }
    void apply(std::string_view operation, LayerId row = 0, int value = 0) {
        const auto result = run(operation,row,value);
        CHECK(result.consumed && result.verdict == Verdict::Ready);
        CHECK(context.target == doc.target());
    }
    void dab(int px, int py, int radius, std::uint16_t pressure = 65535) {
        const auto begin = session.mapped_ink({Event::Begin,9,{px,py,pressure,true}}, {radius,0,false});
        CHECK(begin.verdict == Verdict::Ready && doc.drawing());
        CHECK(session.mapped_ink({Event::End,9,{}},{}).committed);
        sync();
    }
};
} // namespace slopigment::studio::dockui::layers::tests
