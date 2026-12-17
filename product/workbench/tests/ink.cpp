// SPDX-License-Identifier: Apache-2.0
#include "check.hpp"
#include <chrono>
#include <iomanip>
#include <numeric>

namespace slopigment::studio::workbench::tests {
namespace {
using Clock=std::chrono::steady_clock;
constexpr V small{1080,710,96},large{2880,1822,192};

void no_chrome(Counters old,Counters current) {
    CHECK(old.measurements==current.measurements && old.builds==current.builds);
    CHECK(old.brush_strips==current.brush_strips && old.symbols==current.symbols);
    CHECK(old.thumbnails==current.thumbnails && old.full_frames==current.full_frames);
    CHECK(old.ui_pixels==current.ui_pixels);
}

void pen_hover() {
    Session s(37,320,180,{small});
    Workspace ui(s);
    (void)ui.paint();
    const auto old=ui.counters();
    for (int k=0;k<600;++k) {
        const auto id=gui::Size2+Id(k%6);
        const auto b=ui.bounds(id);
        pen(ui,A::Update,x(b),y(b),0,11,false);
        CHECK(!ui.captured() && ui.hover()==id);
    }
    no_chrome(old,ui.counters());
    CHECK(ui.idle());
    CHECK(ui.counters().builds==old.builds+1 && ui.counters().brush_strips==old.brush_strips);
    (void)ui.paint();
    for (Id id=gui::Size2;id<=gui::Size36;++id) {
        const auto r=ui.bounds(id);
        pen(ui,A::Down,x(r),y(r));
        pen(ui,A::Up,x(r),y(r));
        (void)ui.paint();
        CHECK(ui.diameter()==gui::sizes[id-gui::Size2]);
        CHECK(ui.counters().brush_strips==old.brush_strips);
    }
    const auto track=ui.find(C::Size)->track;
    pen(ui,A::Down,x(track),y(track));
    (void)ui.paint();
    const auto start=ui.counters();
    for (int i=0;i<track.width;++i) pen(ui,A::Update,track.x+i,y(track));
    no_chrome(start,ui.counters());
    (void)ui.paint();
    CHECK(ui.find(C::Size)->value==64 && ui.diameter()==36);
    pen(ui,A::Up,end(track)-1,y(track));
    CHECK(ui.diameter()==64);
    (void)ui.paint();
    const auto b=ui.bounds(gui::Size4),p=ui.layout().visible;
    pen(ui,A::Update,x(b),y(b),0,11,false);
    const auto first=ui.counters();
    pen(ui,A::Down,x(p),y(p));
    (void)ui.paint();
    pen(ui,A::Up,x(p),y(p));
    (void)ui.paint();
    no_chrome(first,ui.counters());
    CHECK(ui.idle() && s.document().undo_depth()==1);
    ui.resize(large);
    CHECK(ui.counters().brush_strips==old.brush_strips && old.brush_strips==6);
}

void ink_input() {
    Session s(3,1920,1080,{small});
    Workspace ui(s);
    const auto& doc=s.document();
    const auto& stack=doc.layers();
    const auto first=ui.layout();
    auto u=x(first.paper),v=y(first.paper);
    const auto pos=*first.pixel_at(u,v);
    (void)ui.paint();
    const auto old=ui.counters();
    pen(ui,A::Update,u,v,512,17,false);
    pen(ui,A::Down,u,v,600,17,false);
    ui.pointer({S::Touch,3,A::Down,u,v,true,true,1024});
    ui.pointer({S::PromotedMouse,3,A::Down,u,v,true,true});
    CHECK(!ui.captured() && !doc.undo_depth() && !doc.drawing());
    pen(ui,A::Down,u,v,0);
    CHECK(ui.captured() && !doc.drawing() && ui.paint().images.empty());
    pen(ui,A::Update,u+10,v,0);
    CHECK(ui.key({Key::F8}).verdict==Verdict::Busy);
    pen(ui,A::Up,u,v);
    CHECK(!ui.captured() && !doc.drawing() && !doc.undo_depth());
    no_chrome(old,ui.counters());
    ui.idle();
    const auto after=ui.counters();
    ui.pointer({S::Pen,17,A::Down,u,v,true,true,{},true});
    CHECK(ui.captured() && !doc.drawing());
    pen(ui,A::Update,u,v,512);
    CHECK(doc.drawing() && stack.sample_gray(pos.x,pos.y)==32767);
    CHECK(ui.key({Key::E}).verdict==Verdict::Busy && s.workspace().tool()==C::Brush);
    CHECK(ui.command(gui::NewLayer).verdict==Verdict::Busy);
    pen(ui,A::Down,u,v,1024,19);
    pen(ui,A::Up,u,v,1024,19);
    ui.route({E::Up,u,v,17});
    CHECK(doc.drawing() && ui.captured());
    pen(ui,A::Update,u+35,v,0);
    pen(ui,A::Update,u+70,v,1024);
    const auto gap=*first.pixel_at(u+35,v);
    CHECK(stack.sample_gray(gap.x,gap.y)==65535);
    const auto eraser=ui.bounds(control(C::Eraser));
    pen(ui,A::Update,x(eraser),y(eraser));
    pen(ui,A::Update,u+100,v);
    CHECK(s.workspace().tool()==C::Brush);
    CHECK(stack.sample_gray(gap.x,gap.y)==65535);
    ui.capture_lost(991);
    CHECK(doc.drawing());
    ui.capture_lost(17);
    CHECK(!doc.drawing() && !doc.undo_depth() && !stack.canvas(1).tile_count() && !ui.unsaved());
    no_chrome(after,ui.counters());
    ui.idle();
    click(ui,Tone+5);
    click(ui,gui::Size20);
    CHECK(ui.density()==50 && ui.diameter()==20);
    pen(ui,A::Down,u,v);
    CHECK(pen(ui,A::Up,u,v).committed);
    ui.idle();
    CHECK(stack.sample_gray(pos.x,pos.y)==32768 && ui.unsaved());
    CHECK(doc.undo_depth()==1 && ui.find(gui::Undo)->action.enabled);
    CHECK(click(ui,C::Undo).committed && stack.sample_gray(pos.x,pos.y)==65535);
    CHECK(click(ui,C::Redo).committed && stack.sample_gray(pos.x,pos.y)==32768);
    click(ui,Tone);
    CHECK(ui.density()==100);
    ui.hold(desktop::Key::Picker,true);
    pen(ui,A::Down,u,v);pen(ui,A::Up,u,v);
    CHECK(ui.density()==50 && doc.undo_depth()==1);
    ui.hold(desktop::Key::Picker,false);
    CHECK(s.workspace().tool()==C::Brush);
    ui.hold(desktop::Key::TemporaryEraser,true);
    pen(ui,A::Down,u,v);
    ui.hold(desktop::Key::TemporaryEraser,false);
    CHECK(s.workspace().tool()==C::Eraser);
    pen(ui,A::Up,u,v);ui.idle();
    CHECK(s.workspace().tool()==C::Brush && stack.sample_gray(pos.x,pos.y)==65535);
    CHECK(ui.key({Key::Z,true}).committed && stack.sample_gray(pos.x,pos.y)==32768);
    click(ui,Pressure);
    CHECK(!ui.pressure_enabled());
    pen(ui,A::Down,u,v,0);
    CHECK(!doc.drawing());
    pen(ui,A::Update,u,v,50);
    CHECK(doc.drawing() && stack.sample_gray(pos.x,pos.y)<17000);
    ui.resize(large);
    CHECK(ui.layout().client==first.client && doc.drawing());
    pen(ui,A::Up,u,v);
    CHECK(ui.idle() && ui.layout().client.width==large.width);
    CHECK(stack.sample_gray(pos.x,pos.y)<17000 && doc.undo_depth()==2);
    const auto p=ui.layout().visible;
    u=x(p);v=y(p);
    pen(ui,A::Down,u,v,700,3,true,{5,7,1});
    pen(ui,A::Update,u+6,v,800,3,true,{5,7,3});
    pen(ui,A::Up,u+6,v,0,3,false,{5,7,2});
    CHECK(doc.drawing());
    pen(ui,A::Disconnect,0,0,0,77,false,{5,0,0});
    CHECK(!ui.captured() && !doc.drawing());
    ui.idle();
    pen(ui,A::Down,u,v,800,3,true,{5,7,1});
    CHECK(!ui.captured() && doc.undo_depth()==2);
}

void equivalence(V screen) {
    Session s(5,1920,1080,{screen});
    Workspace ui(s);
    Retained target(ui.layout().client);
    target.verify(ui);
    for (auto id:{Id(gui::Size2),Id(gui::Size36),Id(Actual)}) {
        click(ui,id);
        if (id==gui::Size36) ui.wheel(4);
        target.verify(ui);
        const auto r=ui.layout().visible;
        const auto before=ui.counters();
        const int a=x(r),b=y(r);
        for (int n=0;n<=29;++n) {
            const A event=n==0?A::Down:n==29?A::Up:A::Update;
            pen(ui,event,a+n*3,b+(n%9)*2,static_cast<unsigned>(n==9?0:470+n*13));
            if (n%2==1 || n==0) {
                const auto partial=ui.paint();
                CHECK(partial.background.empty() && partial.foreground.empty() && partial.images.size()<=1);
                if (!partial.images.empty()) {
                    const auto patch=partial.images.front().bounds;
                    CHECK(inside(r,patch) && area(patch)<area(r)/8);
                    CHECK(ui.damage().size()==1 && ui.damage()[0]==patch);
                    target.apply(partial);
                }
            }
        }
        no_chrome(before,ui.counters());
        target.compare(ui);
        CHECK(ui.idle());
        target.verify(ui);
        const auto preview=ui.paint(true);
        bool map=false,thumbnail=false;
        for (const auto& bmap:preview.images) {
            if (bmap.bounds==ui.layout().map) {
                CHECK(*std::min_element(bmap.pixels.begin(),bmap.pixels.end())<0xffffff);
                map=true;
            }
            if (inside(ui.bounds(gui::Row),bmap.bounds) && bmap.bounds.width>ui.layout().px(30)) {
                CHECK(*std::min_element(bmap.pixels.begin(),bmap.pixels.end())<0xbfbfbf);
                thumbnail=true;
            }
        }
        CHECK(map && thumbnail);
        // Recompose from the authoritative layer pixels, bypassing dirty tracking.
        ui.sync();
        target.compare(ui);
        pen(ui,A::Down,r.x,r.y);
        pen(ui,A::Update,r.x+27,r.y+11);
        target.apply(ui.paint());
        pen(ui,A::Cancel,0,0);
        target.apply(ui.paint());
        ui.idle();
        target.verify(ui);
        ui.sync();
        target.compare(ui);
    }
    for (Id id:{Id(gui::Undo),Id(gui::Redo),Id(gui::LayerMenu),Id(gui::Opacity50),
                Id(gui::NewLayer),Id(Eye+1),Id(Eye+1),Id(FoldNavigator),Id(FoldNavigator),
                Id(FoldBrush),Id(FoldInspector),Id(FoldBrush),Id(FoldInspector),control(C::LeftHand),
                control(C::Assistant),control(C::Panels),control(C::Panels)}) {
        click(ui,id);
        target.verify(ui);
    }
    // Synchronizing an external model also clears transient hover.
    ui.sync();
    target.verify(ui);
}

void pan(V screen) {
    Session s(6,1920,1080,{screen});
    Workspace ui(s);
    Retained out(ui.layout().client);
    out.apply(ui.paint());
    const auto b=ui.layout().visible;
    // Ink crosses both the retained overlap and freshly exposed strips.
    for (int k:{0,2,5,7}) {
        const int u=b.x+k*(b.width-32)/7+1,v=b.y+k*(b.height-32)/7+1;
        pen(ui,A::Down,u,v);
        pen(ui,A::Update,u+28,v+28,620);
        pen(ui,A::Up,u+30,v+30);
    }
    ui.idle();
    out.apply(ui.paint());
    ui.key({Key::Space});
    for (int steps:{0,3,2,-5}) {
        ui.wheel(steps);
        out.verify(ui);
        const auto start=ui.layout().paper;
        const auto r=ui.layout().visible;
        const int u=x(r),v=y(r);
        ui.route({E::Down,u,v,2});
        out.apply(ui.paint());
        const auto before=ui.counters();
        for (int d:{17,105,-54,12,0,-1}) {
            ui.route({E::Move,u+d,v-d*2,2});
            const auto f=ui.paint();
            for (auto& draw:f.foreground) CHECK(draw.op==surface::Op::Outline);
            for (const auto& image:f.images)
                CHECK(image.bounds==ui.layout().visible || image.bounds==ui.layout().map);
            out.apply(f);
        }
        const auto after=ui.counters();
        CHECK(before.builds==after.builds && before.measurements==after.measurements);
        CHECK(before.symbols==after.symbols && before.brush_strips==after.brush_strips);
        CHECK(before.thumbnails==after.thumbnails && before.full_frames==after.full_frames);
        CHECK(after.canvas_pixels-before.canvas_pixels<area(r)*3);
        out.compare(ui);
        ui.route({E::Cancel,u,v,2});
        CHECK(ui.layout().paper==start);
        out.verify(ui);
        const auto map=ui.layout().map;
        ui.route({E::Down,x(map),y(map),1});
        out.apply(ui.paint());
        for (int dx:{1,map.width-2}) for (int dy:{1,map.height-2}) {
            const auto prev=ui.counters();
            ui.route({E::Move,map.x+dx,map.y+dy,1});
            CHECK(ui.counters().builds==prev.builds && inside(map,ui.layout().window));
            out.verify(ui);
        }
        ui.route({E::Up,x(map),y(map),1});
        out.verify(ui);
    }
    ui.key({Key::Space,false,false,false,false});
    CHECK(s.document().undo_depth()==4);
    // Only the last presented menu has to be erased. No paint in between.
    click(ui,gui::LayerMenu);
    out.apply(ui.paint());
    ui.key({Key::Escape});
    click(ui,gui::FileMenu);
    ui.key({Key::Escape});
    click(ui,gui::HelpMenu);
    out.verify(ui);
    ui.key({Key::Escape});
    ui.command(gui::Undo);
    out.verify(ui);
    ui.sync();
    out.compare(ui);
}

void bench(V screen,int stabilization=0) {
    std::size_t measures=0;
    Services services;
    services.measure=[&](View str,int em) {
        ++measures;
        int n=0;
        for (auto c:str) if (c<128 || c>=192) n+=(c<128 ? (em*3+2)/5 : em);
        return n;
    };
    Session s(15,1920,1080,{screen});
    const auto t=Clock::now();
    Workspace ui(s,services);
    Retained out(ui.layout().client);
    out.apply(ui.paint());
    const auto init=std::chrono::duration<double,std::milli>(Clock::now()-t).count();
    if (stabilization) {
        CHECK(ui.set_stabilization(s.document().target(),stabilization)==Verdict::Ready);
        out.apply(ui.paint());
    }
    std::cout<<screen.width<<"x"<<screen.height<<" @ "<<screen.dpi
             <<" dpi, stabilization "<<stabilization<<", cold "<<init<<" ms, ";
    const auto r=ui.layout().visible;
    const int left=x(r)-98, top=y(r)-68;
    std::vector<double> samples,pauses;
    std::size_t count=0;
    std::uint64_t volume=0;
    for (int repeat=0;repeat<18;++repeat) {
        const auto before=ui.counters();
        const auto text_calls=measures;
        for (int i=0;i<=129;++i) {
            const int j=i%64;
            const int u=left+(j<32?j:63-j)*6, v=top+i+repeat;
            const auto start=Clock::now();
            pen(ui,i==0?A::Down:i==129?A::Up:A::Update,u,v,static_cast<unsigned>(450+i*4));
            const auto frame=ui.paint();
            out.apply(frame);
            const auto advance=std::chrono::duration<double,std::micro>(Clock::now()-start).count();
            CHECK(frame.foreground.empty() && frame.background.empty() && frame.images.size()<=1);
            if (repeat>=2 && i>0 && i<129) {
                samples.push_back(advance);
                volume+=frame.images.empty()?0u:area(frame.images[0].bounds);
                ++count;
            }
        }
        no_chrome(before,ui.counters());
        CHECK(text_calls==measures);
        const auto start=Clock::now();
        ui.idle();
        out.apply(ui.paint());
        pauses.push_back(std::chrono::duration<double,std::micro>(Clock::now()-start).count());
    }
    CHECK(s.document().undo_depth()==18);
    std::sort(samples.begin(),samples.end());
    std::sort(pauses.begin(),pauses.end());
    std::cout<<"n="<<samples.size()<<" update p50/p95/max "<<samples[count/2]<<'/'
             <<samples[95*count/100]<<'/'<<samples.back()<<" us, mean "<<volume/count
             <<" px, idle p50 "<<pauses[pauses.size()/2]<<" us, chrome/measure/strip/full 0\n";
    ui.key({Key::Space});
    ui.route({E::Down,x(r),y(r),1});
    out.apply(ui.paint());
    samples.clear();
    const auto before=ui.counters();
    for (int j=0;j<128;++j) {
        const int d=(j<64?j+1:127-j);
        const auto start=Clock::now();
        ui.route({E::Move,x(r)+d*2,y(r)+d,1});
        out.apply(ui.paint());
        samples.push_back(std::chrono::duration<double,std::micro>(Clock::now()-start).count());
    }
    const auto after=ui.counters();
    CHECK(before.builds==after.builds && before.full_frames==after.full_frames);
    std::sort(samples.begin(),samples.end());
    std::cout<<"pan n="<<samples.size()<<" p50/p95 "<<samples[64]<<'/'<<samples[121]
             <<" us, mean "<<(after.canvas_pixels-before.canvas_pixels)/samples.size()
             <<" resampled px, builds/full 0\n";
    ui.route({E::Up,x(r),y(r),1});
    ui.key({Key::Space,false,false,false,false});
    samples.clear();
    for (int i=0;i<11;++i) {
        const auto start=Clock::now();
        out.apply(ui.paint(true));
        samples.push_back(std::chrono::duration<double,std::milli>(Clock::now()-start).count());
    }
    std::sort(samples.begin(),samples.end());
    std::cout<<"forced repaint n=11 p50 "<<samples[5]<<" ms, "
             <<ui.counters().brush_strips<<" brush strips over entire session\n";
}
} // namespace
void ink() { pen_hover(); ink_input(); equivalence(small); equivalence(large); pan(small); pan(large); }
void measure() {
    std::cout<<std::fixed<<std::setprecision(2);
    bench(small);bench(large);
    bench(small,100);bench(large,100);
}
} // namespace slopigment::studio::workbench::tests
