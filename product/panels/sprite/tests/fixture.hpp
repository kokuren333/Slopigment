// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "product/panels/sprite/sprite.hpp"
#include "product/workbench/detail.hpp"
#include "tools/assistant/json.hpp"
#include "test_support.hpp"
#include <algorithm>
#include <cassert>
#include <iostream>
#include <set>

#ifdef NDEBUG
#error The sprite inspector tests require active assertions.
#endif

namespace sprite_tests {
using namespace slopigment;
using namespace slopigment::studio;
using namespace slopigment::studio::dockui;
using EventType = surface::Event;
using Rect = surface::Rect;
using Id = surface::Id;
using List = std::initializer_list<int>;
using workbench::mid_x;
using workbench::mid_y;
using workbench::right;
using workbench::bottom;
using workbench::intersect;
using namespace std::string_view_literals;

struct Fixture {
    integration::Session session{91,53,35};
    workbench::Workspace workspace{session};
    Context context{session,workspace,session.document().target()};
    Tools tools;
    Ptr panel = make_sprite();
    SpritePanel& sprite = dynamic_cast<SpritePanel&>(*panel);
    Rect area{37,61,240,360};
    int dpi{96};
    Origin origin{Origin::Human};

    View render() { return panel->render(context,tools,area,dpi); }
    SpriteState state() const { return sprite.state(); }
    const sprite::Document& doc() const { CHECK(sprite.document()); return *sprite.document(); }
    sprite::Cell cell(int pos = -1) const {
        return {doc().frames()[static_cast<std::size_t>(pos < 0 ? state().frame : pos)].id,doc().layers()[0].id};
    }
    int pixel(int x, int y, int pos = -1) const { return doc().pixel(cell(pos),x,y); }
    Control control(std::string_view op, int occurrence = 0) {
        for (const auto& item : render().controls)
            if (item.operation == op && !occurrence--) return item;
        throw std::runtime_error("missing control: " + std::string(op));
    }
    Result route(EventType event, Id id, int x = 0, int y = 0, std::uint32_t pointer = 7) {
        return panel->route(context,tools,{{event,x,y,pointer},id,origin,context.target});
    }
    void activate(std::string_view op, int occurrence = 0) {
        const auto item = control(op,occurrence);
        CHECK(item.hit.enabled);
        const auto result = route(EventType::Activate,item.hit.id,-999,-999);
        CHECK(result.consumed && result.verdict == Verdict::Ready);
    }
    void click(std::string_view op, int occurrence = 0) {
        const auto item = control(op,occurrence);
        CHECK(item.hit.enabled);
        const auto bounds = item.hit.bounds;
        const auto down = route(EventType::Down,item.hit.id,mid_x(bounds),mid_y(bounds));
        CHECK(down.consumed && down.verdict == Verdict::Ready && state().captured);
        const auto up = route(EventType::Up,item.hit.id,mid_x(bounds),mid_y(bounds));
        CHECK(up.consumed && up.verdict == Verdict::Ready && !state().captured);
    }
    Result apply(std::string_view op, List args = {}, Origin by = Origin::Assistant) {
        return sprite.apply(context,by,{context.target,state().sequence,std::string(op),args});
    }
    void run(std::string_view op, List args = {}) {
        const auto result = apply(op,args);
        CHECK(result.verdict == Verdict::Ready && result.consumed);
    }
};

void interactions();
void rendering();

inline const Control& find(const View& view, std::string_view op, int occurrence = 0) {
    for (const auto& item : view.controls)
        if (item.operation == op && !occurrence--) return item;
    throw std::runtime_error("missing control: " + std::string(op));
}

inline std::uint32_t rgb(sprite::Rgba p) {
    return (std::uint32_t(p.r) << 16) | (std::uint32_t(p.g) << 8) | p.b;
}

inline bool contains(const View& view, gui::View text) {
    return std::ranges::any_of(view.paint, [&](const auto& draw) {
        return draw.op == surface::Op::Text && draw.text.find(text) != gui::Text::npos;
    });
}

inline std::vector<sprite::Rgba> rendered_frame(const Fixture& f, int pos) {
    return f.doc().preview(f.cell(pos).frame, f.state().width, f.state().height);
}

inline std::vector<sprite::Index> indices(const Fixture& f, int pos = -1) {
    return f.doc().indices(f.cell(pos),{0,0,f.state().width,f.state().height}).indices;
}
} // namespace sprite_tests
