// SPDX-License-Identifier: Apache-2.0
#include "modules/animation/render.hpp"
#include "modules/animation/checkpoint.hpp"
#include "test_support.hpp"
#include <array>
#include <iostream>
#include <vector>
using namespace slopigment;
using namespace slopigment::studio;
using namespace slopigment::studio::animation;
constexpr int x=10,y=10;
static auto pixel(const Timeline& t,CelId cel) {
    const auto& d=*t.document(cel);
    return d.layer_pixels(d.target().layer).pixel(x,y);
}
static void draw(Timeline& t,TrackId track,Frame frame,color::Rgba16 color) {
    const auto target=*t.target_at(track,frame);
    Brush brush{3,1,false,TipShape::Round};
    core::BrushPaint paint;
    paint.foreground=color;
    CHECK(t.ink(target,{Event::Begin,1,{x,y,65535,true}},brush,paint).verdict==Verdict::Ready);
    CHECK(t.ink(target,{Event::End,1,{}},brush,paint).committed);
}
static color::Rgba16 half(color::Rgba16 p) {
    auto f=[](std::uint16_t v){return static_cast<std::uint16_t>((std::uint32_t(v)*32768+32767)/65535);};
    return {f(p.r),f(p.g),f(p.b),f(p.a)};
}
int main() {
    Timeline t(5,32,32,8);
    CHECK(t.add_track(t.revision(),99,TrackRole::Background)==Verdict::Ready);
    CHECK(t.add_track(t.revision(),50,TrackRole::Character)==Verdict::Ready);
    CHECK(t.add_track(t.revision(),40,TrackRole::Character)==Verdict::Ready);
    CHECK(t.add_track(t.revision(),1,TrackRole::Effects)==Verdict::Ready);
    for (auto id:{10,11,12,13})
        CHECK(t.create_cel(t.revision(),id)==Verdict::Ready);
    CHECK(t.expose(t.revision(),99,{0,6},10)==Verdict::Ready);
    CHECK(t.expose(t.revision(),50,{1,4},11)==Verdict::Ready);
    CHECK(t.expose(t.revision(),40,{2,5},12)==Verdict::Ready);
    CHECK(t.expose(t.revision(),1,{3,4},13)==Verdict::Ready);
    draw(t,99,0,{40000,0,0,65535});
    draw(t,50,1,{0,50000,0,65535});
    draw(t,40,2,{0,0,30000,65535});
    draw(t,1,3,{0,0,0,65535}); // black uses Gray16 path
    CHECK(t.set_opacity(*t.target_at(50,1),32768)==Verdict::Ready);
    CHECK(t.set_opacity(*t.target_at(1,3),32768)==Verdict::Ready);
    const auto bg=pixel(t,10), later=pixel(t,11), earlier=pixel(t,12), fx=pixel(t,13);
    CHECK(bg.r>0 && later.g>0 && earlier.b>0 && fx.a>0);
    CHECK(t.create_layer(*t.target_at(50,1))==Verdict::Ready);
    draw(t,50,1,{60000,60000,0,65535});
    CHECK(t.set_visible(*t.target_at(50,1),false)==Verdict::Ready);
    CHECK(t.add_reference(t.revision(),{{0,8},ReferenceKind::Draft3D,"ignored"})==Verdict::Ready);
    CHECK(t.protect(t.revision(),10,true)==Verdict::Ready);
    const auto before=TimelineCheckpoint::encode(t);
    CHECK(t.exposed_cels(3)==std::vector<CelId>({10,12,11,13}));
    CHECK(frame_pixel(t,0,x,y)==bg);
    CHECK(frame_pixel(t,1,x,y)==color::source_over(half(later),bg));
    const auto on2=color::source_over(half(later),color::source_over(earlier,bg));
    CHECK(frame_pixel(t,2,x,y)==on2);
    CHECK(frame_pixel(t,3,x,y)==color::source_over(half(fx),on2));
    CHECK(frame_pixel(t,4,x,y)==color::source_over(earlier,bg));
    CHECK(frame_pixel(t,5,x,y)==bg); // hold spans to frame 5
    CHECK(frame_pixel(t,7,x,y)==color::Rgba16{});
    CHECK(frame_pixel(t,3,31,31)==color::Rgba16{}); // no implicit paper
    constexpr color::Rgba16 sentinel{1,2,3,4};
    std::array<color::Rgba16,5> region;
    region.fill(sentinel);
    render_frame(t,3,{x,y,x+2,y+2},region,3);
    CHECK(region[0]==frame_pixel(t,3,x,y));
    CHECK(region[1]==frame_pixel(t,3,x+1,y));
    CHECK(region[2]==sentinel);
    CHECK(region[3]==frame_pixel(t,3,x,y+1));
    CHECK(region[4]==frame_pixel(t,3,x+1,y+1));
    auto unchanged=region;
    CHECK(rejects([&]{render_frame(t,3,{x,y,x+2,y+2},region,4);}));
    CHECK(rejects([&]{render_frame(t,8,{x,y,x+2,y+2},region,3);}));
    CHECK(rejects([&]{render_frame(t,3,{-1,y,x+2,y+2},region,3);}));
    CHECK(region==unchanged);
    CHECK(TimelineCheckpoint::encode(t)==before);
    // Provisional ink is visible to a read, cancellation restores transparent pixels.
    const auto target=*t.target_at(50,1);
    CHECK(t.set_visible(target,true)==Verdict::Ready);
    const auto live=*t.target_at(50,1);
    CHECK(t.ink(live,{Event::Begin,7,{28,28,65535,true}}).verdict==Verdict::Ready);
    CHECK(frame_pixel(t,1,28,28).a!=0);
    CHECK(t.ink(live,{Event::Cancel,7,{}}).verdict==Verdict::Ready);
    CHECK(frame_pixel(t,1,28,28)==color::Rgba16{});
    std::cout<<"PASS: role/track order, held cels, hidden/opacity layers, transparent empty frame, strided region, invalid requests and no mutation\n";
}
