// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "product/gui/gui.hpp"
#include <algorithm>

namespace slopigment::studio::gui::probe {
using A = input::Action;
inline int x(Rect r) { return r.x+r.width/2; }
inline int y(Rect r) { return r.y+r.height/2; }
inline void mouse(App& app, A a, int u, int v, bool contact = true) {
    app.pointer({input::Source::Mouse,0,a,u,v,true,contact});
}
inline void pen(App& app, A a, int u, int v, unsigned pressure = 1024,
                std::uint32_t id = 11, bool contact = true) {
    app.pointer({input::Source::Pen,id,a,u,v,true,contact,pressure,true});
}
inline aiprompt::Catalog offers(std::uint64_t revision = 1) {
    return {"Codex CLI",revision,{
        {aiprompt::Path::CodexDirect,"test-ink","試験用",aiprompt::Usage::Quota,true,
            {"low","high"},"low",{},"消費量未確定"},
        {aiprompt::Path::CodexDirect,"test-text","文章用",aiprompt::Usage::Quota,false,{"low"},{},{}}}};
}
inline void click(App& app, Rect r) {
    if (!r.visible()) return;
    mouse(app,A::Down,x(r),y(r));
    mouse(app,A::Up,x(r),y(r),false);
}
inline void click(App& app, Id id) { click(app,app.bounds(id)); }
inline void click(App& app, ux::Id id) { click(app,app.bounds(id)); }
inline void click(App& app, aw::Command c) { click(app,assistant_id(c)); }
inline bool contains(const Frame& frame, View text) {
    return std::any_of(frame.foreground.begin(),frame.foreground.end(),[&](const auto& d){
        return d.op == surface::Op::Text && d.text.find(text) != d.text.npos;
    });
}
inline std::vector<std::uint32_t> copy(const App& app) {
    const auto image = app.pixels();
    return {image.begin(),image.end()};
}
} // namespace slopigment::studio::gui::probe
