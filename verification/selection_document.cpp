// SPDX-License-Identifier: Apache-2.0
#include "modules/core/module.hpp"
#include <array>
#include <cstdlib>
#include <iostream>
#include <vector>

using namespace slopigment;
using namespace slopigment::studio;
using namespace slopigment::studio::core;

void require(bool v, const char* message) {
    if (!v) { std::cerr << message << '\n'; std::exit(1); }
}
void stroke(Document& doc,int x,int y,color::Rgba16 c={0,0,0,65535}) {
    const auto t=doc.target();
    BrushPaint paint; paint.foreground=c;
    require(doc.ink(t,{Event::Begin,1,{x,y,65535,true}},Brush{},paint).verdict==Verdict::Ready,"begin");
    require(doc.ink(t,{Event::End,1,{x,y,65535,true}}).committed,"end");
}
std::vector<color::Rgba16> pixels(const Document& d,LayerId id) {
    std::vector<color::Rgba16> out;
    for (int y=0;y<d.layers().height();++y) for (int x=0;x<d.layers().width();++x)
        out.push_back(d.layer_pixels(id).pixel(x,y));
    return out;
}
int main() {
    Document d(1,140,130);
    const auto lower=d.target().layer;
    stroke(d,30,30);
    const auto protected_pixels=pixels(d,lower);
    require(d.set_locked(d.target(),true)==Verdict::Ready,"lock");
    require(d.create_layer(d.target())==Verdict::Ready,"create");
    const auto active=d.target().layer;
    stroke(d,63,63);
    stroke(d,65,63);
    const auto before=pixels(d,active);
    const auto stale=d.target();
    const auto hist=d.undo_depth();
    require(d.apply_selection({d.target(),{61,61,68,66},{},SelectionAction::Move,
                                SelectionTransform::Identity,2,2}).committed,"gray move");
    require(!d.layer_pixels(active).is_color(),"gray should stay gray");
    const auto after=pixels(d,active);
    require(after!=before && d.undo_depth()==hist+1,"single undo");
    require(d.layer_pixels(active).pixel(67,65)==before[63*140+65],"overlap read original");
    require(d.apply_selection({stale,{1,1,3,3}}).verdict==Verdict::Stale,"stale target");
    require(d.undo(d.target()).committed && pixels(d,active)==before,"undo exact gray");
    require(d.redo(d.target()).committed && pixels(d,active)==after,"redo exact gray");
    require(d.undo(d.target()).committed,"undo before stroke history");
    require(d.undo(d.target()).committed,"prior stroke undo");
    require(d.redo(d.target()).committed && pixels(d,active)==before,"prior stroke redo");
    require(d.redo(d.target()).committed && pixels(d,active)==after,"selection redo after stroke");
    require(pixels(d,lower)==protected_pixels,"protected unchanged");

    // Color on a mixed layer: an erased fallback tile must stay erased.
    stroke(d,80,80,{65535,0,0,65535});
    const auto mixed=pixels(d,active);
    require(d.apply_selection({d.target(),{61,61,69,69},{},SelectionAction::Erase}).committed,"erase");
    require(d.layer_pixels(active).pixel(65,65).a==0,"no fallback resurrection");
    require(d.layer_pixels(active).pixel(80,80)==mixed[80*140+80],"color preserved");
    const auto erased=pixels(d,active);
    require(d.undo(d.target()).committed && pixels(d,active)==mixed,"undo exact color");
    require(d.redo(d.target()).committed && pixels(d,active)==erased,"redo exact color");

    const std::array<std::uint16_t,1> half{32768};
    const auto old=d.layer_pixels(active).pixel(80,80);
    require(d.apply_selection({d.target(),{80,80,81,81},half,SelectionAction::Copy,
                                SelectionTransform::Identity,20,0}).committed,"copy mask");
    require(d.layer_pixels(active).pixel(80,80)==old,"copy keeps original");
    require(d.layer_pixels(active).pixel(100,80)==color::mix_swatches({},old,32768),"soft copy exact");
    require(d.apply_selection({d.target(),{78,78,83,81},{},SelectionAction::Copy,
                                SelectionTransform::Rotate90CW,20,20}).committed,"rotate color");
    require(d.layer_pixels(active).pixel(98,100)==old,"rotation coordinates");
    // A soft-mask point on the flip axis must remain unchanged.
    const auto fixed=d.layer_pixels(active).pixel(100,80);
    const auto no_change=d.apply_selection({d.target(),{99,80,102,81},
        std::array<std::uint16_t,3>{0,32768,0},SelectionAction::Move,
        SelectionTransform::FlipHorizontal});
    require(no_change.verdict==Verdict::Ready && !no_change.committed &&
        d.layer_pixels(active).pixel(100,80)==fixed,"soft fixed point");
    const auto inv=pixels(d,active);
    require(d.apply_selection({d.target(),{1,1,3,3},half}).verdict==Verdict::Invalid,"bad mask");
    require(d.apply_selection({d.target(),{1,1,3,3},{},static_cast<SelectionAction>(-1)})
        .verdict==Verdict::Invalid,"bad action");
    require(d.apply_selection({d.target(),{1,1,3,3},{},SelectionAction::Move,
                              static_cast<SelectionTransform>(-1)})
        .verdict==Verdict::Invalid,"bad transform");
    require(pixels(d,active)==inv,"invalid no writes");
    require(d.set_locked(d.target(),true)==Verdict::Ready,"lock selection");
    require(d.apply_selection({d.target(),{1,1,3,3},{},SelectionAction::Erase}).verdict==Verdict::Invalid,"locked");
    require(d.set_locked(d.target(),false)==Verdict::Ready,"unlock selection");
    const auto t=d.target();
    require(d.ink(t,{Event::Begin,4,{5,5,65535,true}}).verdict==Verdict::Ready,"active");
    require(d.apply_selection({t,{1,1,3,3},{},SelectionAction::Erase}).verdict==Verdict::Busy,"busy");
    require(d.ink(t,{Event::Cancel,4,{}}).verdict==Verdict::Ready,"cancel");

    // Selection redo after re-creating the accepted layer must not use
    // addresses from the deleted canvas.
    Document proposal_doc(3,140,130);
    const std::array<Dab,1> dabs{{{1,1,1,65535}}};
    auto proposal=proposal_doc.validate_proposal(proposal_doc.target(),{0,0,3,3},dabs);
    require(proposal && proposal_doc.accept(*proposal).committed,"accept before selection");
    const auto created=proposal_doc.layers().layer_at(2).id;
    require(proposal_doc.select_layer(proposal_doc.target(),created)==Verdict::Ready,"select accepted");
    const auto created_before=pixels(proposal_doc,created);
    require(proposal_doc.apply_selection({proposal_doc.target(),{0,0,3,3},{},SelectionAction::Move,
                                       SelectionTransform::Identity,66,66}).committed,"move accepted");
    const auto created_after=pixels(proposal_doc,created);
    require(proposal_doc.undo(proposal_doc.target()).committed,"undo accepted move");
    require(proposal_doc.undo(proposal_doc.target()).committed,"undo accepted layer");
    require(proposal_doc.redo(proposal_doc.target()).committed,"redo accepted layer");
    const auto fresh=proposal_doc.layers().layer_at(2).id;
    require(fresh!=created && pixels(proposal_doc,fresh)==created_before,"fresh accepted raster");
    require(proposal_doc.redo(proposal_doc.target()).committed &&
            pixels(proposal_doc,fresh)==created_after,"redo move on fresh canvas");
    require(proposal_doc.undo(proposal_doc.target()).committed &&
            pixels(proposal_doc,fresh)==created_before,"undo fresh canvas exact");

    Document small(2,140,130,HistoryLimits{64,40000});
    stroke(small,63,63);
    const auto sb=pixels(small,small.target().layer);
    const auto st=small.target();
    const auto reject=small.apply_selection({st,{60,60,67,67},{},SelectionAction::Move,
                                    SelectionTransform::Identity,64,64});
    require(reject.verdict==Verdict::Invalid && reject.history_limit_exceeded,"budget reject");
    require(small.target()==st && pixels(small,st.layer)==sb,"budget atomic");
}
