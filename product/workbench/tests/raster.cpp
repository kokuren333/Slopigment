// SPDX-License-Identifier: Apache-2.0
#include "check.hpp"
#include <climits>
#include <cmath>

namespace slopigment::studio::workbench::tests {
namespace {
using Gray=std::uint16_t;
constexpr V small{1080,710,96};

// Slow, independent oracle. Integrate the intersection of each source
// pixel with the output footprint. At >100% interpolate between centres.
template<class Sample>
double integrate(int pos,int input,int output,Sample sample) {
    const double d=double(input)/output;
    if (d<=1.) {
        const double q=std::clamp((pos+.5)*d-.5,0.,double(input-1));
        const int i=int(q);
        return (1.+i-q)*sample(i)+(q-i)*sample(std::min(i+1,input-1));
    }
    const double start=pos*d, stop=std::min((pos+1)*d,double(input));
    double sum=0.;
    for (int i=int(start);i<stop;++i)
        sum+=sample(i)*(std::min(stop,i+1.)-std::max(start,double(i)));
    return sum/d;
}

void check_bitmap(const LayerModel& stack,const gui::Bitmap& bitmap,Rect page,int step) {
    const auto r=bitmap.bounds;
    int marks=0;
    for (int j=0;j<r.height;j+=step) for (int i=0;i<r.width;i+=step) {
        const auto expected=integrate(r.y-page.y+j,stack.height(),page.height,[&](int sy) {
            return integrate(r.x-page.x+i,stack.width(),page.width,[&](int sx) {
                return stack.sample_gray(sx,sy);
            });
        });
        const auto code=bitmap.pixels[std::size_t(j*r.width+i)];
        const auto gray=code&255u;
        CHECK(code==gray*0x10101u);
        // Linear 16-bit, with one possible 8-bit rounding step.
        CHECK(std::abs(int(gray)-int(std::lround(expected/257.)))<=1);
        if (r==page && page.width==stack.width() && page.height==stack.height())
            CHECK(gray==unsigned(std::lround(expected/257.)));
        if (gray<240) ++marks;
    }
    CHECK(marks>0);
}

void scales() {
    Session s(38,703,397,{small});
    const auto& stack=s.document().layers();
    Workspace ui(s);
    for (int i=0;i<10;++i) {
        const int row=i*44;
        const Gray level=static_cast<Gray>(65535-i*1837);
        CHECK(s.mapped_ink({Event::Begin,1,{0,row,level,true}},{7}).verdict==Verdict::Ready);
        CHECK(s.mapped_ink({Event::Move,1,{702,396-row,level,true}},{7}).verdict==Verdict::Ready);
        CHECK(s.mapped_ink({Event::End,1,{}},{}).committed);
    }
    ui.sync({Bounds{INT_MIN,INT_MIN,INT_MAX,INT_MAX}});
    for (int zoom:{-12,-4,-2,-1,0,1,2,3,5,8,12,99}) {
        click(ui,Fit);
        if (zoom==99) click(ui,Actual);
        else if (zoom) ui.wheel(zoom);
        int checked=0;
        const auto& l=ui.layout();
        const auto f=ui.paint(true);
        for (const auto& b:f.images) {
            if (b.bounds==l.visible) {
                check_bitmap(stack,b,l.paper,std::clamp(b.bounds.width/80,1,8));
                ++checked;
            }
            if (b.bounds==l.map) {
                check_bitmap(stack,b,l.map,3);
                ++checked;
            }
        }
        CHECK(checked==2);
        if (l.map.visible()) {
            // Compare the exact clipped page intervals with the navigator.
            const auto a=l.window,b=l.visible,m=l.map,p=l.paper;
            CHECK(a.x==m.x+int(std::floor(double(b.x-p.x)*m.width/p.width)));
            CHECK(a.y==m.y+int(std::floor(double(b.y-p.y)*m.height/p.height)));
            CHECK(end(a)==m.x+int(std::ceil(double(end(b)-p.x)*m.width/p.width)));
            CHECK(base(a)==m.y+int(std::ceil(double(base(b)-p.y)*m.height/p.height)));
        }
    }
    ui.sync({Bounds{INT_MIN,INT_MIN,-1,-1}});
    geometry(ui);
}

void streamed() {
    // Cross the 16 Mi-pixel backing limit. Only the visible rows are
    // requested, including at a magnification and after capture loss.
    Session s(40,4097,4096,{small});
    Workspace ui(s);
    click(ui,Actual);
    Retained out(ui.layout().client);
    out.apply(ui.paint());
    const int u=x(ui.layout().visible),v=y(ui.layout().visible);
    pen(ui,A::Down,u-40,v);
    pen(ui,A::Update,u+40,v);
    pen(ui,A::Up,u+40,v);
    ui.idle();
    out.verify(ui);
    ui.wheel(3);
    out.verify(ui);
    pen(ui,A::Down,u,v-40);
    pen(ui,A::Update,u,v+40);
    out.apply(ui.paint());
    ui.capture_lost();
    ui.idle();
    out.verify(ui);
    const auto f=ui.paint(true);
    for (const auto& b:f.images) if (b.bounds==ui.layout().visible)
        check_bitmap(s.document().layers(),b,ui.layout().paper,5);
    CHECK(ui.counters().source_pixels<4097u*4096u);
}

void extremes() {
    for (auto [w,h]:{std::pair{1,1},std::pair{32768,1},std::pair{1,32768},std::pair{29,1001}}) {
        Session s(13,w,h,{small});
        Workspace ui(s);
        geometry(ui);
        click(ui,Actual);
        geometry(ui);
        const auto r=ui.layout().visible;
        click(ui,C::Hand);
        ui.route({E::Down,x(r),y(r),1});
        ui.route({E::Move,INT_MAX,INT_MIN,1});
        geometry(ui);
        ui.route({E::Up,INT_MIN,INT_MAX,1});
        geometry(ui);
        ui.wheel(12);
        geometry(ui);
        ui.wheel(-12);
        geometry(ui);
    }
}
} // namespace

void raster() { scales(); streamed(); extremes(); }
} // namespace slopigment::studio::workbench::tests
