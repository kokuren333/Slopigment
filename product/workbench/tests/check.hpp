// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "product/workbench/module.hpp"
#include "test_support.hpp"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <set>
#include <string>

namespace slopigment::studio::workbench::tests {
using Part=ux::Part;
using E=surface::Event;
using A=input::Action;
using S=input::Source;
using V=desktop::Viewport;

inline int x(Rect r) { return r.x+r.width/2; }
inline int y(Rect r) { return r.y+r.height/2; }
inline int end(Rect r) { return r.x+r.width; }
inline int base(Rect r) { return r.y+r.height; }
inline bool inside(Rect a,Rect b) {
    return b.visible() && a.contains(b.x,b.y) && a.contains(end(b)-1,base(b)-1);
}
inline bool separate(Rect a,Rect b) {
    return !a.visible() || !b.visible() || end(a)<=b.x || end(b)<=a.x || base(a)<=b.y || base(b)<=a.y;
}
inline bool equal(std::span<const std::uint32_t> a,std::span<const std::uint32_t> b) {
    return std::equal(a.begin(),a.end(),b.begin(),b.end());
}
inline std::size_t area(Rect r) {
    return r.visible()?std::size_t(r.width)*std::size_t(r.height):0;
}
inline Result pen(Workspace& ui,A a,int u,int v,unsigned force=1024,std::uint32_t pointer=17,
                  bool contact=true,input::PacketStamp stamp={}) {
    return ui.pointer({S::Pen,pointer,a,u,v,true,contact,force,true,stamp});
}
inline Result click(Workspace& ui,Id id) {
    const auto b=ui.bounds(id);
    CHECK(b.visible() && ui.hit_test(x(b),y(b))==id);
    CHECK(ui.route({E::Down,x(b),y(b),1}).event.consumed && ui.mouse_captured());
    const auto result=ui.route({E::Up,x(b),y(b),1});
    CHECK(!ui.captured() && result.event.consumed);
    return result;
}
inline Result click(Workspace& ui,ux::Id binding) {
    const auto* item=ui.find(binding);
    CHECK(item && item->action.enabled);
    const auto result=click(ui,item->action.id);
    CHECK(result.invoked==binding);
    return result;
}

inline void reach(Workspace& ui,Id id) {
    const auto count=ui.items().size();
    for (std::size_t n=0;ui.focus()!=id && n<count;++n) ui.route({E::Next});
    CHECK(ui.focus()==id);
}

// Runs the portable commands on a retained target. A unique text-box pattern
// checks invalidation separately from native font shaping. Artwork pixels
// and all opaque image layers are copied exactly, without any surrogate.
class Retained {
    Rect bounds;
    std::vector<std::uint32_t> rgb;
    void draw(const surface::Draw& d) {
        auto color=d.rgb;
        if (d.op==surface::Op::Text) {
            for (auto b:d.text) color=16777619u*(color^b);
            color|=0xff000000;
        }
        const auto r=d.bounds;
        CHECK(inside(bounds,r));
        for (int j=r.y;j<base(r);++j) {
            auto row=rgb.data()+j*bounds.width+r.x;
            if (d.op==surface::Op::Outline && j!=r.y && j!=base(r)-1)
                row[0]=row[r.width-1]=color;
            else std::fill_n(row,r.width,color);
        }
    }
public:
    explicit Retained(Rect r) : bounds(r),rgb(area(r),0x80000000) {}
    void apply(const gui::Frame& frame) {
        for (const auto& d:frame.background) draw(d);
        for (const auto& b:frame.images) {
            const auto r=b.bounds;
            CHECK(inside(bounds,r) && b.pixels.size()==area(r));
            for (int j=0;j<r.height;++j)
                std::copy_n(b.pixels.data()+j*r.width,r.width,rgb.data()+(j+r.y)*bounds.width+r.x);
        }
        for (const auto& d:frame.foreground) draw(d);
    }
    void compare(auto& ui) const {
        Retained proof(bounds);
        proof.apply(ui.paint(true));
        const auto mismatch=std::mismatch(rgb.begin(),rgb.end(),proof.rgb.begin());
        if (mismatch.first!=rgb.end()) {
            const auto i=mismatch.first-rgb.begin();
            std::cerr<<"delta at "<<i%bounds.width<<','<<i/bounds.width
                     <<" partial="<<std::hex<<*mismatch.first<<" full="<<*mismatch.second<<std::dec<<'\n';
            CHECK(false);
        }
    }
    void verify(Workspace& ui) {
        const auto before=rgb;
        const auto frame=ui.paint();
        apply(frame);
        for (std::size_t i=0;i<rgb.size();++i) if (before[i]!=rgb[i]) {
            const auto width=std::size_t(bounds.width);
            CHECK(std::any_of(ui.damage().begin(),ui.damage().end(),
                [&](Rect r){return r.contains(int(i%width),int(i/width));}));
        }
        compare(ui);
        CHECK(ui.paint().images.empty() && ui.damage().empty());
    }
};

inline bool has(const gui::Frame& f,View value) {
    return std::any_of(f.foreground.begin(),f.foreground.end(),[&](const auto& d) {
        return d.op==surface::Op::Text && d.text==value;
    });
}
inline double relative_luminance(std::uint32_t code) {
    const auto linear=[&](int shift) {
        const double c=((code>>shift)&255u)/255.;
        return c<=.04045 ? c/12.92 : std::pow((c+.055)/1.055,2.4);
    };
    return .2126*linear(16)+.7152*linear(8)+.0722*linear(0);
}

inline void geometry(Workspace& ui) {
    const auto& layout=ui.layout();
    const auto client=layout.client;
    const bool modal=layout.popup.visible();
    const auto actions=ui.items();
    if (const auto* current=ui.find(ui.focus());!current || !current->action.enabled) {
        std::cerr<<"focus missing "<<ui.focus()<<" at "<<client.width<<'x'<<client.height<<'\n';
        CHECK(false);
    }
    CHECK(inside(client,layout.view));
    CHECK(inside(layout.view,layout.visible) && inside(layout.paper,layout.visible));
    if (layout.map.visible()) CHECK(inside(layout.map,layout.window));
    std::set<Id> ids;
    for (const auto& i:actions) {
        const auto [id,b,en]=i.action;
        CHECK(id && ids.insert(id).second && !i.label.empty() && !i.hint.empty());
        CHECK(inside(modal?layout.popup:client,b));
        CHECK(ui.bounds(id)==b && ui.find(id)==&i);
        if (i.binding!=ux::Id{}) CHECK(ui.find(i.binding)==&i);
        if (i.edit) CHECK(i.edit->layer==i.binding.layer && i.edit->expected.layer!=0);
        CHECK(i.binding.part==Part::Desktop || i.binding.layer || i.binding.part==Part::Create ||
              i.binding.part==Part::PageDown || i.binding.part==Part::PageUp);
        if (!modal && i.area!=Area::Artwork) {
            CHECK(separate(layout.view,b));
            CHECK(separate(layout.fixed_paper,b));
        }
        if (i.track.visible()) {
            CHECK(inside(b,i.track));
            CHECK(i.minimum<=i.value && i.value<=i.maximum);
        }
        for (const auto& j:actions) {
            if (&j==&i) break;
            if (!separate(b,j.action.bounds)) {
                std::cerr<<"overlap "<<id<<" with "<<j.action.id<<" on "<<client.width<<'x'<<client.height<<'\n';
                CHECK(false);
            }
        }
        for (int sx:{b.x,x(b),end(b)-1}) for (int sy:{b.y,y(b),base(b)-1})
            CHECK(ui.hit_test(sx,sy)==(en?id:0));
        CHECK(ui.hit_test(end(b),b.y)!=id && ui.hit_test(b.x,base(b))!=id);
        CHECK(ui.hit_test(b.x-1,b.y)!=id && ui.hit_test(b.x,b.y-1)!=id);
    }
    if (layout.fixed_paper.visible() && !modal) CHECK(!ui.hit_test(x(layout.fixed_paper),y(layout.fixed_paper)));
    CHECK(!ui.hit_test(std::numeric_limits<int>::min(),std::numeric_limits<int>::max()));
    const auto frame=ui.paint(true);
    std::vector<Rect> occupied;
    for (const auto& image:frame.images) {
        CHECK(inside(client,image.bounds));
        CHECK(area(image.bounds)==image.pixels.size());
        for (auto r:occupied) CHECK(separate(r,image.bounds));
        occupied.push_back(image.bounds);
    }
    std::vector<const surface::Draw*> fills;
    bool overlay=false;
    for (const auto* list:{&frame.background,&frame.foreground}) for (const auto& d:*list) {
        if (modal && list==&frame.foreground && d.op==surface::Op::Fill && d.bounds==layout.popup) {
            // The overlay occludes lower planes, but its own rows must not collide.
            occupied.clear();
            overlay=true;
        }
        CHECK(d.rgb<=0xffffff && inside(client,d.bounds));
        if (d.op==surface::Op::Fill) fills.push_back(&d);
        if (d.op==surface::Op::Text) {
            CHECK(!d.text.empty());
            const auto bg=std::find_if(fills.rbegin(),fills.rend(),[&](auto layer){
                return layer->bounds.contains(x(d.bounds),y(d.bounds));
            });
            CHECK(bg!=fills.rend());
            const double a=relative_luminance((*bg)->rgb)+.05,b=relative_luminance(d.rgb)+.05;
            if (std::max(a,b)/std::min(a,b)<4.5) {
                std::cerr<<"text contrast "<<gui::bytes(d.text)<<' '<<std::max(a,b)/std::min(a,b)<<'\n';
                CHECK(false);
            }
            if (overlay) CHECK(inside(layout.popup,d.bounds));
            for (auto r:occupied) if (!separate(r,d.bounds)) {
                std::cerr<<"label overlap "<<gui::bytes(d.text)<<" at "<<client.width<<'x'<<client.height
                         <<" dpi "<<layout.dpi<<'\n';
                CHECK(false);
            }
            occupied.push_back(d.bounds);
        } else CHECK(d.text.empty());
    }
    CHECK(overlay==modal);
    for (const auto& i:actions) {
        const auto r=i.action.bounds;
        if (i.area==Area::Artwork) continue;
        bool seen=false;
        if (!modal) for (const auto& b:frame.images) seen|=inside(r,b.bounds);
        bool visible=!modal;
        for (const auto& d:frame.foreground) {
            if (d.op==surface::Op::Fill && d.bounds==layout.popup) visible=true;
            if (visible) seen|=d.op==surface::Op::Text && inside(r,d.bounds);
        }
        if (!modal) for (const auto& d:frame.background)
            seen|=inside(r,d.bounds) && d.bounds.width>=r.width/2;
        if (!seen) {
            std::cerr<<"missing visual "<<i.action.id<<' '<<gui::bytes(i.label)<<" at "
                     <<client.width<<'x'<<client.height<<" dpi "<<layout.dpi<<'\n';
            CHECK(false);
        }
    }
}
} // namespace slopigment::studio::workbench::tests
