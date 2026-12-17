// SPDX-License-Identifier: Apache-2.0
#include "product/generation/api.hpp"
#include "product/workbench/tests/check.hpp"

#ifdef NDEBUG
#error image_generationui requires active Release checks
#endif

namespace {
using namespace slopigment;
using namespace slopigment::studio;
using namespace workbench;
using namespace workbench::tests;
namespace gen=generation;
constexpr V display{1080,710,96};
constexpr color::Rgba16 cyan{0,65535,65535,65535};

std::uint32_t canvas(const gui::Frame& frame,const Layout& l,int u,int v) {
    for (const auto& item:frame.images) if (item.bounds.contains(u,v)) {
        CHECK(inside(l.visible,item.bounds));
        return item.pixels[std::size_t(v-item.bounds.y)*item.bounds.width+(u-item.bounds.x)];
    }
    throw std::runtime_error("missing paint patch");
}

void painted(int width,int height) {
    integration::Session session(72,width,height,{display});
    Workspace ui(session);
    const auto& doc=session.document();
    click(ui,Actual);
    Retained out(ui.layout().client);
    out.apply(ui.paint());
    const auto& l=ui.layout();
    const int u=x(l.visible), v=y(l.visible);
    const auto at=*l.pixel_at(u,v);
    const auto baseline=ui.counters();
    CHECK(!gen::has_color(doc) && !baseline.source_pixels);
    gen::set_paint(session,{cyan});
    for (bool cancel:{true,false}) {
        pen(ui,A::Down,u,v);
        CHECK(doc.drawing() && gen::has_color(doc));
        const auto patch=ui.paint();
        CHECK(patch.images.size()==1 && canvas(patch,l,u,v)==0x00ffff);
        CHECK(area(patch.images.front().bounds)<1024);
        CHECK(gen::layer_pixel(doc,1,at.x,at.y)==cyan);
        out.apply(patch);
        if (cancel) {
            ui.capture_lost();
            ui.idle();
            const auto cleared=ui.paint();
            CHECK(canvas(cleared,l,u,v)==0xffffff && !gen::has_color(doc));
            CHECK(!doc.undo_depth() && !ui.unsaved());
            out.apply(cleared);
            out.compare(ui);
        } else {
            CHECK(pen(ui,A::Up,u,v).committed);
            ui.idle();
            out.verify(ui);
        }
    }
    CHECK(doc.undo_depth()==1 && gen::has_color(doc));
    bool refused=false;
    try { (void)ui.composite(); }
    catch (const std::invalid_argument&) { refused=true; }
    CHECK(refused); // Never expose stale gray backing as a file snapshot.
    const auto retained=ui.counters();
    gen::set_paint(session,{{65535,0,0,65535}});
    for (int i=0;i<20;++i) {
        const int x=u+38+i*2;
        const auto before=ui.counters();
        pen(ui,i ? A::Update : A::Down,x,v);
        const auto frame=ui.paint();
        CHECK(frame.images.size()==1 && frame.foreground.empty() && frame.background.empty());
        CHECK(canvas(frame,l,x,v)==0xff0000 && area(frame.images.front().bounds)<1024);
        const auto delta=ui.counters().source_pixels-before.source_pixels;
        CHECK(delta && delta<1024);
        CHECK(ui.counters().full_frames==retained.full_frames && ui.counters().builds==retained.builds);
        CHECK(ui.counters().thumbnails==retained.thumbnails);
        out.apply(frame);
    }
    CHECK(pen(ui,A::Up,u+76,v).committed);
    ui.idle();
    out.verify(ui);
    const auto full=ui.paint(true);
    CHECK(canvas(full,l,u,v)==0x00ffff && canvas(full,l,u+76,v)==0xff0000);
    CHECK(std::ranges::any_of(full.images,[&](const auto& item) {
        return item.bounds==l.map && std::ranges::any_of(item.pixels,[](auto c){return (c>>16)!=(c&255);});
    }));
    CHECK(click(ui,C::Undo).committed);
    out.verify(ui);
    CHECK(gen::has_color(doc) && gen::layer_pixel(doc,1,at.x,at.y)==cyan);
    CHECK(click(ui,C::Redo).committed);
    out.verify(ui);
    if (width<1024) {
        for (int steps:{-4,7,-2}) {
            ui.wheel(steps);
            out.verify(ui);
            const auto where=l.visible;
            pen(ui,A::Down,x(where),y(where)-25,735);
            out.apply(ui.paint());
            ui.capture_lost();
            ui.idle();
            out.verify(ui);
        }
        click(ui,Actual);
        out.verify(ui);
        CHECK(click(ui,C::Undo).committed && click(ui,C::Undo).committed);
        out.verify(ui);
        CHECK(!gen::has_color(doc) && ui.composite().size()==std::size_t(width)*height);
        CHECK(click(ui,C::Redo).committed);
        out.verify(ui);
        CHECK(canvas(ui.paint(true),l,u,v)==0x00ffff);
    }
}

void mixed_ink() {
    constexpr int w=145,h=97;
    integration::Session session(83,w,h,{display});
    Workspace ui(session);
    click(ui,Actual);
    const auto& doc=session.document();
    const auto& l=ui.layout();
    CHECK(l.paper==l.visible && l.paper.width==w && l.paper.height==h);
    Retained out(l.client);
    out.apply(ui.paint());
    auto verify=[&] {
        out.verify(ui);
        const auto frame=ui.paint(true);
        for (int y=0;y<h;++y) for (int x=0;x<w;++x) {
            const auto actual=canvas(frame,l,l.paper.x+x,l.paper.y+y);
            if (gen::has_color(doc)) {
                const auto expected=color::to_srgb8(gen::composite(doc,x,y));
                CHECK(expected.a==255 && (actual>>16)==expected.r);
                CHECK(((actual>>8)&255)==expected.g && (actual&255)==expected.b);
            } else CHECK(actual==((doc.layers().sample_gray(x,y)+128u)/257u)*0x010101u);
        }
    };
    const int u=l.paper.x+64,v=l.paper.y+38;
    pen(ui,A::Down,u-26,v,512);
    pen(ui,A::Update,u+16,v,512);
    CHECK(pen(ui,A::Up,u+16,v,512).committed);
    ui.idle();
    verify();
    const auto base=doc.target();
    const auto outside=gen::composite(doc,42,38);
    const auto raw=gen::layer_pixel(doc,1,64,38);
    CHECK(raw.a==32768 && outside.r==32767);
    const auto add=[&](gui::RgbaImage p) {
        const auto t=doc.target();
        const auto accepted=gen::accept(session,{t,64,38,std::move(p)});
        CHECK(accepted.committed && doc.target().layer==base.layer);
        ui.sync(accepted.damage);
        CHECK(gen::composite(doc,42,38)==outside && gen::layer_pixel(doc,1,64,38)==raw);
        verify();
        return *doc.undo_layer();
    };
    const auto first=add({3,2,{247,10,13,255, 0,0,255,0, 128,128,128,255,
                               2,200,90,64, 20,30,40,255, 0,30,255,210}});
    const auto second=add({2,1,{0,0,255,138, 0,255,0,178}});
    CHECK(first!=second);
    for (int opacity:{31029,65535}) {
        CHECK(ui.apply({ux::Edit::Opacity,doc.target(),first,opacity}).committed);
        verify();
    }
    for (int shown:{0,1}) {
        CHECK(ui.apply({ux::Edit::Visible,doc.target(),second,shown}).committed);
        verify();
    }
    const auto before=doc.target();
    ui.hold(desktop::Key::Picker,true);
    pen(ui,A::Down,u,v);
    pen(ui,A::Up,u,v);
    ui.hold(desktop::Key::Picker,false);
    ui.idle();
    CHECK(doc.target()==before && ui.density()>0 && ui.density()<100);
    verify();
    CHECK(ui.apply({ux::Edit::Select,doc.target(),second}).committed);
    ui.hold(desktop::Key::TemporaryEraser,true);
    pen(ui,A::Down,u,v);
    CHECK(pen(ui,A::Up,u,v).committed);
    ui.hold(desktop::Key::TemporaryEraser,false);
    ui.idle();
    verify();
    CHECK(gen::layer_pixel(doc,second,64,38).a<138*257);
    CHECK(click(ui,C::Undo).committed);
    verify();
    CHECK(gen::layer_pixel(doc,second,64,38)==color::from_srgb8({0,0,255,138}));
    CHECK(gen::layer_pixel(doc,1,64,38)==raw && gen::composite(doc,42,38)==outside);
}
} // namespace

void color_raster_tests() {
    mixed_ink();
    painted(513,297);
    // Just beyond the 32 MiB color backing. Only pen marks are populated.
    painted(4097,1024);
}
