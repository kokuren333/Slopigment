// SPDX-License-Identifier: Apache-2.0
#include "modules/core/module.hpp"
#include "test_support.hpp"
#include <iostream>
#include <vector>

using namespace slopigment;
using namespace slopigment::studio;
using core::BrushPaint;
using core::Document;
using color::Rgba16;
static constexpr Rgba16 red{65535,0,0,65535}, blue{0,0,65535,65535}, black{0,0,0,65535};
static constexpr Brush round_brush{1,1};
static BrushPaint paint(Rgba16 color, bool wet=false, std::uint16_t pickup=0) {
    BrushPaint p;
    p.foreground=color; p.wet=wet; p.pickup=pickup;
    return p;
}
static auto pixel(const Document& doc,int x,int y) {
    return doc.layer_pixels(doc.target().layer).pixel(x,y);
}
static auto capture(const Document& doc) {
    std::vector<Rgba16> out;
    for (int y=0;y<doc.layers().height();++y)
        for(int x=0;x<doc.layers().width();++x) out.push_back(pixel(doc,x,y));
    return out;
}
static void dot(Document& doc,int x,int y, BrushPaint p) {
    const auto t=doc.target();
    CHECK(doc.ink(t,{Event::Begin,1,{x,y,65535,true}}, round_brush,p).verdict==Verdict::Ready);
    CHECK(doc.ink(t,{Event::End,1,{}}).committed);
}
int main() {
    Document doc(1,140,32);
    dot(doc,70,16,paint(red));
    const auto lower=doc.target().layer;
    CHECK(doc.create_layer(doc.target())==Verdict::Ready);
    // Red lower layer cannot contaminate a transparent selected layer.
    const auto wet=paint(blue,true,32768);
    const auto mixed=color::mix_swatches(blue,red,32768);
    dot(doc,70,16,wet);
    CHECK(pixel(doc,70,16)==blue);
    CHECK(doc.layer_pixels(lower).pixel(70,16)==red);
    dot(doc,62,16,paint(red));

    const auto before=capture(doc);
    const auto expected=doc.target();
    const auto history=doc.undo_depth();
    CHECK(doc.ink(expected,{Event::Begin,7,{62,16,65535,true}},round_brush,wet).verdict==Verdict::Ready);
    CHECK(pixel(doc,62,16)==mixed);
    // Carry the picked-up color into a transparent tile, across x=64.
    CHECK(doc.ink(expected,{Event::Move,7,{66,16,65535,true}}).verdict==Verdict::Ready);
    CHECK(pixel(doc,66,16)==mixed);
    const auto cancel=doc.ink(expected,{Event::Cancel,7,{}});
    CHECK(cancel.verdict==Verdict::Ready && !cancel.committed && !cancel.damage.empty());
    CHECK(capture(doc)==before && doc.target()==expected && doc.undo_depth()==history);

    CHECK(doc.ink(expected,{Event::Begin,7,{62,16,65535,true}},round_brush,wet).verdict==Verdict::Ready);
    CHECK(doc.ink(expected,{Event::Move,7,{66,16,65535,true}}).verdict==Verdict::Ready);
    CHECK(doc.ink(expected,{Event::Move,7,{66,16,65535,true}}).verdict==Verdict::Ready);
    CHECK(pixel(doc,66,16)==mixed);
    // A gap replenishes the original brush color rather than carrying hue forever.
    CHECK(doc.ink(expected,{Event::Move,7,{0,0,0,false}}).verdict==Verdict::Ready);
    CHECK(doc.ink(expected,{Event::Move,7,{110,16,65535,true}}).verdict==Verdict::Ready);
    CHECK(pixel(doc,110,16)==blue);
    CHECK(doc.ink(expected,{Event::End,7,{}}).committed);
    CHECK(doc.undo_depth()==history+1);
    const auto after=capture(doc);
    CHECK(doc.undo(doc.target()).committed && capture(doc)==before);
    CHECK(doc.redo(doc.target()).committed && capture(doc)==after);
    CHECK(doc.layer_pixels(lower).pixel(70,16)==red);

    // Mixed hue from original monochrome ink must promote and undo exactly.
    Document mono(2,32,32);
    dot(mono,8,8,paint(black));
    const auto mono_before=capture(mono);
    const auto t=mono.target();
    CHECK(mono.ink(t,{Event::Begin,2,{8,8,65535,true}},round_brush,paint(red,true,65535)).verdict==Verdict::Ready);
    CHECK(mono.ink(t,{Event::Move,2,{12,8,65535,true}}).verdict==Verdict::Ready);
    CHECK(pixel(mono,12,8)==black);
    CHECK(mono.ink(t,{Event::End,2,{}}).committed && mono.layer_pixels(t.layer).is_color());
    CHECK(mono.undo(mono.target()).committed && capture(mono)==mono_before);
    CHECK(!mono.layer_pixels(t.layer).is_color());

    // Unsupported brush variants, malformed wet params, and locks refuse
    // before a contact starts.
    const auto t2=mono.target();
    auto fail=[&](Brush b,BrushPaint p){
        CHECK(mono.ink(t2,{Event::Begin,9,{8,8,65535,true}},b,p).verdict==Verdict::Invalid);
        CHECK(!mono.drawing() && mono.target()==t2 && capture(mono)==mono_before);
    };
    fail(round_brush,paint(blue,true,0));
    fail(round_brush,paint(blue,false,1));
    fail(Brush{1,1,true},wet);
    fail(Brush{1,1,false,TipShape::Soft},wet);
    fail(Brush{1,1,false,TipShape::Round,0,Deposition::Buildup},wet);
    CHECK(mono.set_locked(mono.target(),true)==Verdict::Ready);
    CHECK(mono.ink(mono.target(),{Event::Begin,9,{8,8,65535,true}},round_brush,wet).verdict==Verdict::Invalid);

    Document black_wet(3,32,32);
    dot(black_wet, 8, 8, paint(black,true,32768));
    CHECK(black_wet.layer_pixels(black_wet.target().layer).is_color());

    // A lower/duplicate center sample cannot mix the brush load a second time.
    Document low_high(4,32,32), only_high(5,32,32);
    for(auto* d : {&low_high,&only_high}) {
        dot(*d,8,8,paint(red));
        const auto start=d->target();
        const auto first=static_cast<std::uint16_t>(d==&low_high?16384:65535);
        CHECK(d->ink(start,{Event::Begin,2,{8,8,first,true}},round_brush,wet).verdict==Verdict::Ready);
        if(d==&low_high) {
            CHECK(d->ink(start,{Event::Move,2,{8,8,16384,true}}).verdict==Verdict::Ready);
            CHECK(d->ink(start,{Event::Move,2,{8,8,65535,true}}).verdict==Verdict::Ready);
            CHECK(d->ink(start,{Event::Move,2,{8,8,32768,true}}).verdict==Verdict::Ready);
        }
        CHECK(d->ink(start,{Event::Move,2,{12,8,65535,true}}).verdict==Verdict::Ready);
        CHECK(d->ink(start,{Event::End,2,{}}).committed);
    }
    // Lower pressure at the previous center legitimately changes the
    // coverage ramp on the next segment; compare full-pressure centers.
    CHECK(pixel(low_high,8,8)==pixel(only_high,8,8));
    CHECK(pixel(low_high,12,8)==pixel(only_high,12,8));
    CHECK(pixel(low_high,12,8)==mixed);

    // Force a multi-tile failure after a real provisional edit. Revision and
    // all pixels must restore, and redraw must include the affected tile.
    Document limited(6,140,32,core::HistoryLimits{64,100u*1024});
    const auto limited_start=limited.target();
    const auto limited_before=capture(limited);
    CHECK(limited.ink(limited_start,{Event::Begin,3,{62,16,65535,true}},round_brush,wet).verdict==Verdict::Ready);
    CHECK(pixel(limited,62,16)==blue);
    const auto aborted=limited.ink(limited_start,{Event::Move,3,{66,16,65535,true}});
    CHECK(aborted.verdict==Verdict::Invalid && aborted.history_limit_exceeded);
    CHECK(!limited.drawing() && !aborted.damage.empty() && limited.target()==limited_start);
    CHECK(capture(limited)==limited_before && limited.undo_depth()==0);
    std::cout<<"PASS: wet hue pickup, cross-tile carry, gap reset, isolated layer, exact undo/redo/cancel, unsupported modes\n";
}
