// SPDX-License-Identifier: Apache-2.0
#include "product/gui/probe.hpp"
#include "product/workbench/module.hpp"
#include "test_support.hpp"
#include <iostream>

// The GUI and the two executable transports run independently. Emit actual
// document observations, never commands generated from the binding table.
void workflow_trace() {
    using namespace slopigment::studio;
    using namespace gui;
    using namespace gui::probe;
    using AI = aw::Command;
    App app;
    app.paint();
    const auto& w=*app.workbench();
    const auto& doc=app.session().document();
    const auto& layers=doc.layers();
    const auto paper=w.layout().visible;
    const int u=x(paper), v=y(paper);
    const auto point=w.layout().pixel_at(u,v);
    CHECK(point);
    const auto [cx,cy]=*point;
    std::cout<<cx<<' '<<cy<<'\n';
    auto observe=[&](std::string_view name) {
        app.paint();
        const auto t=doc.target();
        std::cout<<name<<' '<<t.document<<' '<<t.revision<<' '<<t.layer<<' '
                 <<doc.undo_depth()<<' '<<doc.redo_depth()<<' '<<doc.undo_layer().value_or(0)<<' '
                 <<doc.drawing()<<' '<<int(app.session().workspace().tool())<<' '
                 <<w.diameter()<<' '<<w.density()<<' '<<layers.layer_count()-1;
        for (std::size_t i=1; i<layers.layer_count(); ++i) {
            const auto l=layers.layer_at(i);
            std::cout<<' '<<l.id<<' '<<l.visible<<' '<<doc.locked(l.id)<<' '<<l.opacity;
        }
        for (int y=cy-8; y<=cy+8; ++y)
            for (int x=cx-8; x<=cx+8; ++x) std::cout<<' '<<layers.sample_gray(x,y);
        std::cout<<'\n';
    };
    auto dot=[&](unsigned pressure) {
        pen(app,A::Down,u,v,pressure);
        pen(app,A::Up,u,v,0,11,false);
    };
    observe("initial");
    app.key({Key::E});
    observe("eraser");
    app.key({Key::Space});
    observe("held");
    app.key({Key::Space,false,false,false,false});
    observe("released");
    app.key({Key::B});
    click(app,Size4);
    dot(512);
    observe("stroke");
    app.key({Key::N,true,true});
    observe("add");
    click(app,ux::Id{ux::Part::Eye,1});
    observe("hidden");
    app.key({Key::Z,true});
    observe("hidden_undo");
    click(app,ux::Id{ux::Part::Eye,1});
    click(app,ux::Id{ux::Part::Lock,1});
    observe("locked");
    app.key({Key::Z,true});
    observe("locked_undo");
    click(app,ux::Id{ux::Part::Lock,1});
    click(app,ux::Id{ux::Part::Select,1});
    observe("selected");
    for (Id id=Opacity25; id<=Opacity100; ++id) {
        click(app,LayerMenu);
        click(app,id);
        observe("opacity"+std::to_string(25*(id-Opacity25+1)));
    }
    click(app,ux::Id{ux::Part::Select,2});
    app.key({Key::Z,true});
    observe("key_undo");
    app.key({Key::Z,true,true});
    observe("shift_redo");
    pen(app,A::Down,u,v,0);
    CHECK(w.inking() && !doc.drawing());
    app.key({Key::N,true,true});
    app.key({Key::Z,true});
    pen(app,A::Update,u,v,700);
    pen(app,A::Cancel,u,v,0,12,false);
    app.key({Key::E});
    observe("drawing");
    app.capture_lost(11);
    observe("cancelled");
    click(app,workbench::Tone+5);
    dot(1024);
    observe("second");
    app.key({Key::E});
    dot(1024);
    observe("erased");
    click(app,Undo);
    observe("toolbar_undo");
    click(app,EditMenu);
    click(app,Redo);
    observe("menu_redo");
    app.key({Key::B});

    // The app receives a synthetic bounded edit after an explicit review.
    // A local detached packet is consumed here and never leaves this process.
    CHECK(app.set_catalog(offers()));
    app.key({Key::F8});
    CHECK(app.text(u8"右の余白だけに加筆"));
    click(app,AI::Edit);
    click(app,AI::SelectArea);
    mouse(app,A::Down,u-12,v-12);
    mouse(app,A::Up,u+12,v+12,false);
    app.key({Key::Enter,true});
    CHECK(app.page()==Page::Consent && !app.take_packet());
    click(app,AI::Send);
    const auto packet=app.take_packet();
    CHECK(packet && packet->region && packet->key.target==doc.target());
    const auto area=*packet->region;
    CHECK(area.left<=cx-8 && area.right>cx+8 && area.top<=cy-8 && area.bottom>cy+8);
    std::cout<<"region "<<area.left<<' '<<area.top<<' '<<area.right<<' '<<area.bottom<<'\n';
    // A soft eraser clears the centre and leaves a partially covered edge.
    CHECK(!layers.canvas(2).alpha(cx,cy) && layers.canvas(1).alpha(cx,cy));
    CHECK(std::ranges::any_of(packet->alpha,[](auto a){ return a; }));
    std::cout<<"alpha";
    std::size_t index=0;
    for (int y=area.top; y<area.bottom; ++y)
        for (int x=area.left; x<area.right; ++x) {
            CHECK(packet->alpha.at(index)==layers.canvas(2).alpha(x,y));
            std::cout<<' '<<packet->alpha[index++];
        }
    CHECK(index==packet->alpha.size());
    std::cout<<'\n';
    app.reply(packet->key.id,doc.target(),{{{cx+4,cy,2,46000}}},u8"候補");
    app.key({Key::F8});
    CHECK(app.page()==Page::Results);
    click(app,AI::Accept);
    observe("unreviewed");
    click(app,AI::Compare);
    CHECK(app.assistant().preview_id()==packet->key.id);
    const auto preview=app.pixels();
    std::cout<<"preview";
    for (int y=cy-8; y<=cy+8; ++y)
        for (int x=cx-8; x<=cx+8; ++x) std::cout<<' '<<(preview[y*App::width+x]&255);
    std::cout<<'\n';
    observe("reviewed");
    click(app,AI::Accept);
    observe("adopted");
    app.key({Key::Z,true});
    observe("adopt_undo");
    app.key({Key::Y,true});
    observe("adopt_redo");

    // Commit the actual GUI tracks at their endpoints. A captured preview
    // must not expose another enabled command or allocate a history entry.
    auto drag=[&](Id id, bool high) {
        const auto* item=w.find(id);
        CHECK(item && item->track.visible());
        const auto track=item->track;
        const int end=high ? track.x+track.width-1 : track.x;
        const auto before=doc.target();
        mouse(app,A::Down,x(track),y(track));
        mouse(app,A::Update,end,y(track));
        const auto held=app.actions();
        CHECK(!held.empty() && std::ranges::none_of(held,[](const auto& i){return i.action.enabled;}));
        CHECK(doc.target()==before && app.mouse_captured());
        mouse(app,A::Up,end,y(track),false);
        CHECK(!app.mouse_captured());
    };
    drag(control(C::Size),true);
    drag(control(C::Color),false);
    drag(workbench::Opacity,false);
    CHECK(w.diameter()==64 && w.density()==1);
    observe("tracks");
    drag(workbench::Opacity,true);
    dot(1024);
    observe("pale");
    app.key({Key::Z,true});
    observe("pale_undo");
}
