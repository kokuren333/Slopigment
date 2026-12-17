// SPDX-License-Identifier: Apache-2.0
#include "product/panels/layers/tests.hpp"
#include "product/workbench/detail.hpp"
#include <climits>

namespace slopigment::studio::dockui::layers::tests {
namespace {
void factory() {
    integration::Session session(12,32,20);
    workbench::Workspace workspace(session);
    Context context{session,workspace,session.document().target()};
    Tools tools;
    auto panel = make_layers();
    CHECK(panel && panel->title() == u8"レイヤー");
    const auto view = panel->render(context,tools,{703,141,480,720},192);
    const auto it = std::ranges::find(view.controls,op::create,&Control::operation);
    CHECK(it != view.controls.end());
    const auto start = context.target;
    const auto invoke = [&](Target t) {
        return panel->route(context,tools,{{E::Activate},it->hit.id,Origin::Human,t});
    };
    CHECK(invoke(start).changed && session.document().target() == Target{12,1,2});
    CHECK(invoke(start).verdict == Verdict::Stale);
    CHECK(session.document().layers().layer_count() == 3 && workspace.unsaved());
}

void pointer() {
    Rig r;
    r.draw();
    const auto t = r.doc.target();
    const auto epoch = r.workspace.epoch();
    const auto slider = r.track();
    const auto b = slider.hit.bounds;
    const auto id = slider.hit.id;
    const auto eye = r.find(op::visible,1);
    const auto lock = r.find(op::lock,1);
    const auto l = lock.hit.bounds;
    for (const auto& c : r.view.controls) {
        const auto hover = r.send(E::Move,c.hit.id,x(c.hit.bounds),y(c.hit.bounds));
        CHECK(hover.consumed && !hover.changed);
    }
    CHECK(!r.send(E::Up,id,b.x,y(b)).changed && r.workspace.epoch() == epoch);
    CHECK(!r.doc.drawing() && r.stack.canvas(1).tile_count() == 0);
    CHECK(r.send(E::Down,id,right(b),y(b)).verdict == Verdict::Invalid);
    CHECK(r.send(E::Down,id,x(b),bottom(b)).verdict == Verdict::Invalid);
    CHECK(r.send(E::Down,id,x(b)-r.area.x,y(b)-r.area.y).verdict == Verdict::Invalid);
    CHECK(r.send(E::Down,eye.hit.id,x(l),y(l)).verdict == Verdict::Invalid);
    CHECK(r.send(E::Down,999999,x(l),y(l)).verdict == Verdict::Invalid);
    CHECK(r.send(E::Down,lock.hit.id,x(l),y(l)).consumed);
    CHECK(r.send(E::Up,eye.hit.id,x(l),y(l)).consumed);
    CHECK(r.doc.target() == t && !r.doc.locked(1));

    const auto paper = text_box(r.view,u8"白紙　固定");
    CHECK(r.send(E::Down,0,x(paper),y(paper)).consumed);
    CHECK(r.key(lock).verdict == Verdict::Busy);
    CHECK(r.send(E::Up,lock.hit.id,x(l),y(l)).consumed && !r.doc.locked(1));

    CHECK(r.send(E::Down,id,b.x,y(b)).changed);
    CHECK(r.send(E::Down,id,x(b),y(b)).verdict == Verdict::Busy);
    CHECK(r.send(E::Move,id,x(b),y(b),8).verdict == Verdict::Busy);
    CHECK(r.send(E::Up,id,x(b),y(b),8).verdict == Verdict::Busy);
    CHECK(r.send(E::Cancel,0,0,0,8).verdict == Verdict::Busy);
    CHECK(r.send(E::Up,id,x(b),y(b),7,Origin::Assistant).verdict == Verdict::Busy);
    CHECK(r.run(op::create).verdict == Verdict::Busy && r.key(eye).verdict == Verdict::Busy);
    CHECK(r.send(E::Move,0,INT_MAX,INT_MIN).changed);
    r.draw();
    CHECK(r.panel.binding(id)->value == 65535);
    CHECK(r.send(E::Move,0,INT_MIN,INT_MAX).changed);
    r.draw();
    CHECK(r.panel.binding(id)->value == 0 && text_box(r.view,u8"0%").visible());
    CHECK(r.doc.target() == t && r.stack.layer_at(1).opacity == 65535);
    CHECK(r.send(E::Up,id,b.x-1,y(b)).consumed && r.doc.target() == t);
    r.draw();
    CHECK(r.panel.binding(id)->value == 65535);
    CHECK(r.send(E::Down,id,b.x,y(b)).changed);
    CHECK(r.send(E::Cancel,0,0,0,0,Origin::Human,Target{}).changed);
    CHECK(!r.send(E::Up,id,b.x,y(b)).changed && r.doc.target() == t);
    CHECK(r.send(E::Down,id,b.x,y(b)).changed);
    r.area.x += 1;
    r.draw();
    CHECK(!r.send(E::Up,id,x(b),y(b)).changed && r.doc.target() == t);
    CHECK(r.send(E::Down,id,x(b),y(b),0).changed);
    CHECK(r.send(E::Move,id,b.x+1,y(b),0).changed);
    CHECK(r.send(E::Up,id,b.x+1,y(b),0).changed);
    CHECK(r.stack.layer_at(1).opacity == 0 && r.doc.target().revision == t.revision+1);
    CHECK(r.workspace.epoch() > epoch && r.doc.undo_depth() == 0);
}

void keyboard() {
    Rig r;
    r.draw();
    const auto t = r.doc.target();
    const auto track = r.track();
    const auto id = track.hit.id;
    CHECK(r.key(track).changed);
    CHECK(r.key(track,E::Previous).changed);
    CHECK(r.key(track,E::Previous,Origin::Automation).verdict == Verdict::Busy);
    r.draw();
    CHECK(r.panel.binding(id)->value == workbench::alpha(99) && r.doc.target() == t);
    CHECK(r.key(track,E::Escape).changed && r.doc.target() == t);
    r.draw();
    CHECK(r.panel.binding(id)->value == 65535);
    CHECK(r.key(track).changed && !r.key(track,E::Next).changed);
    CHECK(r.key(track,E::Previous).changed && r.key(track,E::Previous).changed);
    CHECK(r.key(track,E::Next).changed && r.key(track).changed);
    CHECK(r.doc.target().revision == t.revision+1 && r.stack.layer_at(1).opacity == workbench::alpha(99));
    r.draw();
    CHECK(r.key(r.find(op::opacity,1,workbench::alpha(94))).changed);
    r.draw();
    CHECK(r.key(r.find(op::opacity,1,workbench::alpha(99))).changed);
    r.draw();
    CHECK(r.key(r.find(op::opacity,1,65535)).changed);
    r.draw();
    const auto more = std::ranges::find_if(r.view.controls,[](const auto& c) {
        return c.operation == op::opacity && !c.hit.enabled;
    });
    CHECK(more != r.view.controls.end() && r.key(*more).verdict == Verdict::Invalid);
    CHECK(r.key(r.find(op::lock,1),E::Activate,Origin::Automation).changed && r.doc.locked(1));
}

void busy() {
    Rig r;
    r.draw();
    const auto initial = r.doc.target();
    const auto button = r.find(op::create);
    const auto b = button.hit.bounds;
    const auto blocked = [&] {
        CHECK(r.key(button).verdict == Verdict::Busy);
        CHECK(r.run(op::create).verdict == Verdict::Busy);
        CHECK(r.run(op::mask,0,2).verdict == Verdict::Busy);
        r.draw();
        CHECK(std::ranges::none_of(r.view.controls,[](const auto& c) { return c.hit.enabled; }));
        CHECK(r.doc.target() == initial && r.panel.preview() == Preview{});
    };
    CHECK(r.send(E::Down,button.hit.id,x(b),y(b)).changed);
    r.context.busy = true;
    CHECK(r.send(E::Up,button.hit.id,x(b),y(b)).verdict == Verdict::Busy);
    blocked();
    r.context.busy = false;
    r.draw();
    CHECK(!r.send(E::Up,button.hit.id,x(b),y(b)).changed);
    CHECK(r.workspace.command(gui::FileMenu).verdict == Verdict::Ready && r.workspace.menu());
    blocked();
    r.workspace.key({gui::Key::Escape});
    CHECK(!r.workspace.menu());

    const auto page = r.workspace.layout().visible;
    CHECK(r.workspace.route({E::Down,x(page),y(page),25}).event.consumed);
    CHECK(r.workspace.inking() && r.doc.drawing());
    blocked();
    CHECK(r.send(E::Cancel,0,0,0,0).consumed && r.workspace.inking() && r.doc.drawing());
    CHECK(r.stack.canvas(1).tile_count());
    r.workspace.capture_lost(25);
    CHECK(!r.doc.drawing() && !r.workspace.captured() && !r.stack.canvas(1).tile_count());
    CHECK(r.doc.target() == initial);
    const auto begin = r.session.mapped_ink({Event::Begin,5,{1,1,0,true}},{1,0,false});
    CHECK(begin.verdict == Verdict::Ready && r.doc.drawing() && !r.workspace.captured());
    blocked();
    (void)r.session.capture_lost();
    CHECK(!r.doc.drawing() && r.doc.target() == initial);

    integration::Session other(68,32,20);
    workbench::Services services;
    services.handled = {gui::Save};
    workbench::Workspace workspace(other,services);
    Context different{other,workspace,other.document().target()};
    CHECK(workspace.command(gui::Save).verdict == Verdict::Ready && workspace.pending());
    CHECK(r.panel.execute(different,{op::create,different.target}).verdict == Verdict::Busy);
    CHECK(workspace.complete(workspace.pending()->token));
    Context mismatch{r.session,workspace,initial};
    CHECK(r.panel.execute(mismatch,{op::create,initial}).verdict == Verdict::Invalid);
    CHECK(other.document().target() == different.target && r.doc.target() == initial);
}

void stale() {
    Rig r;
    r.draw();
    const auto t = r.doc.target();
    const auto item = r.find(op::lock,1);
    const auto b = item.hit.bounds;
    CHECK(r.send(E::Down,item.hit.id,x(b),y(b)).changed);
    CHECK(r.workspace.apply({ux::Edit::Create,t}).committed);
    const auto live = r.doc.target();
    CHECK(r.send(E::Up,item.hit.id,x(b),y(b)).verdict == Verdict::Stale);
    CHECK(r.panel.execute(r.context,{op::lock,live,1,1}).verdict == Verdict::Stale);
    r.context.target = live;
    CHECK(r.key(item).verdict == Verdict::Stale); // New target with an old view.
    r.draw();
    CHECK(r.send(E::Activate,item.hit.id,0,0,0,Origin::Human,t).verdict == Verdict::Stale);
    CHECK(r.send(E::Activate,item.hit.id,0,0,0,Origin::Human,Target{}).verdict == Verdict::Invalid);
    CHECK(!r.doc.locked(1) && !r.doc.locked(2) && r.doc.target() == live);
    for (auto target : {Target{live.document+1,live.revision,2},
                        Target{live.document,live.revision+1,2},
                        Target{live.document,live.revision,1}}) {
        CHECK(r.panel.execute(r.context,{op::lock,target,1,1}).verdict == Verdict::Stale);
        CHECK(r.panel.execute(r.context,{op::mode,target,0,1}).verdict == Verdict::Stale);
    }
    CHECK(r.session.set_opacity(live,30000) == Verdict::Ready);
    r.context.target = r.doc.target();
    r.draw();
    // A live document and context can still be newer than the workbench.
    CHECK(r.key(r.find(op::create)).verdict == Verdict::Stale);
    CHECK(r.stack.layer_count() == 3 && !r.doc.locked(1));
    r.draw();
    CHECK(r.key(r.find(op::create)).changed && r.stack.layer_count() == 4);
}

void invalid() {
    Rig r;
    r.draw();
    const auto t = r.doc.target();
    const auto invalid = [&](Command c) {
        const auto result = r.panel.execute(r.context,c);
        CHECK(result.consumed && result.verdict == Verdict::Invalid && !result.changed);
        CHECK(r.doc.target() == t && !r.workspace.unsaved() && r.panel.preview() == Preview{});
    };
    for (auto name : {op::select,op::lock,op::visible,op::opacity}) {
        invalid({name,t,LayerModel::paper_id});
        invalid({name,t,(LayerId{1}<<32)+1});
    }
    invalid({"layer.unknown",t});
    invalid({op::create,t,1});
    invalid({op::create,t,0,1});
    invalid({op::create,t,0,0,Origin::Human,2});
    invalid({op::create,t,0,0,static_cast<Origin>(-1)});
    invalid({op::lock,t,1,-1});
    invalid({op::visible,t,1,2});
    invalid({op::select,t,1,1});
    invalid({op::opacity,t,1,65536});
    invalid({op::opacity,t,1,-1});
    invalid({op::page,t,0,INT_MAX});
    invalid({op::mode,t,1,0});
    invalid({op::mode,t,0,3});
    invalid({op::mask,t,0,5});
    invalid({op::source,t,0,-1});
    invalid({op::clip,t,0,2});
    CHECK(r.stack.layer_at(0).visible && r.stack.layer_at(0).opacity == 65535);
    CHECK(r.stack.sample_gray(0,0) == 65535 && !r.doc.locked(0));
    CHECK(!r.panel.binding(0) && !r.panel.binding(UINT32_MAX));
    CHECK(r.send(E::Activate,0,0,0).verdict == Verdict::Invalid);
    CHECK(r.send(E::Activate,UINT32_MAX,0,0).verdict == Verdict::Invalid);
}
} // namespace

void input_checks() {
    factory();
    pointer();
    keyboard();
    busy();
    stale();
    invalid();
    std::cout << "Factory, capture, keyboard, inking, busy, stale and invalid commands checked\n";
}
} // namespace slopigment::studio::dockui::layers::tests
