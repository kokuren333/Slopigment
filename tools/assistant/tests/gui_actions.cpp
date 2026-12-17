// SPDX-License-Identifier: Apache-2.0
#include "product/gui/probe.hpp"
#include "product/gui/png.hpp"
#include "product/gui/studio_actions.hpp"
#include "product/generation/sharedsession/tools.hpp"
#include "test_support.hpp"
#include <array>
#include <chrono>
#include <future>
#include <set>
#include <thread>

namespace {
using namespace slopigment::studio;
using namespace gui;
using namespace gui::probe;
namespace wb = workbench;
using AI = aw::Command;
using E = surface::Event;
std::set<Id> seen;
std::set<AI> invoked;

ActionInfo inspect(const App& app, Id wanted) {
    const auto items=app.actions();
    std::set<Id> ids;
    ActionInfo result{};
    if (app.assistant().active()) CHECK(items.size()==app.assistant().actions().size());
    for (const auto& item:items) {
        const auto& a=item.action;
        CHECK(a.id && ids.insert(a.id).second && a.bounds.visible());
        CHECK(item.route && item.route->access!=Access::Reserved);
        CHECK(a.bounds==app.bounds(a.id));
        if (app.assistant().active()) {
            const auto& panel=app.assistant().actions();
            const auto it=std::ranges::find(panel,a.id,[](auto b){ return assistant_id(AI(b.id)); });
            CHECK(it!=panel.end() && it->bounds==a.bounds && item.route==&panel_routes[it->id-1]);
            CHECK(a.enabled==(it->enabled && !app.composing()));
        }
        if (item.binding.part==ux::Part::Select || item.binding.part==ux::Part::Eye ||
            item.binding.part==ux::Part::Lock) CHECK(item.binding.layer);
        seen.insert(a.id);
        if (a.id==wanted) result=item;
    }
    CHECK(result.route);
    return result;
}

void press(App& app,Id id) {
    const auto item=inspect(app,id);
    CHECK(item.action.enabled);
    click(app,item.action.bounds);
}

void press(App& app,AI command) {
    CHECK(app.assistant().active());
    press(app,assistant_id(command));
    invoked.insert(command);
}

void surfaces() {
    integration::Session session(1,128,80);
    wb::Workspace w(session);
    const auto tool=w.bounds(control(C::Eraser));
    CHECK(tool.visible());
    const auto x0=x(tool), y0=y(tool);
    auto route=[&](E kind, unsigned pointer=0) {
        const auto result=w.route({kind,x0,y0,pointer}).event;
        CHECK(result.consumed);
        return result;
    };
    const auto origin=w.focus();
    CHECK(!route(E::Next).invoke && w.focus()!=origin);
    CHECK(!route(E::Previous).invoke && w.focus()==origin);
    CHECK(!route(E::Down,12).invoke && w.captured());
    CHECK(!route(E::Up,13).invoke && w.captured());
    CHECK(!route(E::Move,12).invoke && !route(E::Activate).invoke);
    CHECK(!route(E::Cancel,12).invoke && !w.captured() && !route(E::Up,12).invoke);
    CHECK(session.workspace().tool()==C::Brush);
    CHECK(!route(E::Down,12).invoke && route(E::Up,12).invoke==control(C::Eraser));
    CHECK(session.workspace().tool()==C::Eraser);
    w.key({Key::F10});
    CHECK(route(E::Activate).invoke==FileMenu && w.menu()==FileMenu);
    CHECK(route(E::Escape).dismissed && !w.menu());
    CHECK(session.document().target()==Target{1,0,1});
}

void menus(Presentation mode) {
    Services services;
    services.models=[] { return std::vector<Model>{}; };
    App app(services,mode);
    const auto& doc=app.session().document();
    app.paint();
    const auto initial=doc.target();
    CHECK(!inspect(app,Undo).action.enabled && !inspect(app,Redo).action.enabled);
    app.key({Key::F10});
    CHECK(app.focus()==FileMenu);
    app.key({Key::Enter});
    CHECK(app.page()==Page::File);
    CHECK(inspect(app,OpenFile).route->source=="preview.openFile");
    CHECK(inspect(app,Save).route->source=="preview.save");
    CHECK(inspect(app,SaveAs).route->source=="preview.saveAs");
    CHECK(inspect(app,WritePng).route->source=="preview.png");
    app.key({Key::N,true,true});
    app.key({Key::O,true});
    CHECK(!app.picker() && doc.target()==initial);
    press(app,Export);
    CHECK(app.page()==Page::Export && app.focus()==Back);
    const auto button=inspect(app,WritePsd).action.bounds;
    pen(app,A::Down,x(button),y(button),600,12);
    pen(app,A::Up,x(button),y(button),0,13,false);
    app.key({Key::Enter});
    CHECK(!app.picker());
    app.capture_lost(12);
    pen(app,A::Up,x(button),y(button),0,12,false);
    CHECK(!app.picker() && app.focus()==Back);
    press(app,WritePsd);
    CHECK(app.picker()==Format::Psd && app.actions().empty());
    app.key({Key::N,true,true});
    click(app,app.layout().paper);
    app.picked({});
    CHECK(app.page()==Page::None && doc.target()==initial && !doc.undo_depth());
    for (Id id:{EditMenu,ViewMenu,HelpMenu}) {
        press(app,id);
        CHECK(app.page()!=Page::None);
        inspect(app,id==EditMenu ? Id(Undo) : id==ViewMenu ? control(C::Panels) : Id(Back));
        app.key({Key::Escape});
        CHECK(app.page()==Page::None);
    }
    if (mode==Presentation::Standalone) {
        press(app,AiMenu);
        CHECK(app.page()==Page::AI && inspect(app,ReloadModels).route->access==Access::Unsupported);
        app.key({Key::Escape});
    } else {
        press(app,control(C::Assistant));
        CHECK(inspect(app,Settings).route->access==Access::Unsupported);
        press(app,control(C::Assistant));
        press(app,FileMenu);
        press(app,wb::DocumentInfo);
        CHECK(app.page()==Page::Help);
        press(app,Back);
        CHECK(app.page()==Page::None);
    }
    app.key({Key::P});
    CHECK(app.practicing() && inspect(app,Practice).route->text=="cancel");
    CHECK(!inspect(app,ApplyTrial).action.enabled);
    app.key({Key::D});
    CHECK(inspect(app,ApplyTrial).action.enabled);
    app.key({Key::R});
    CHECK(!inspect(app,ApplyTrial).action.enabled);
    press(app,Practice);
    CHECK(!app.practicing());
    for (int i=0; i<10; ++i) app.key({Key::N,true,true});
    CHECK(doc.target()==Target{1,10,11} && !doc.undo_depth());
    if (mode==Presentation::Standalone) press(app,LayerMenu);
    const auto before=inspect(app,Row);
    CHECK(before.binding.layer==11 && before.route->operation=="layer.select");
    press(app,Next);
    const auto after=inspect(app,Row);
    CHECK(after.binding.layer && after.binding.layer!=before.binding.layer && before.binding.layer==11);
    press(app,Row);
    CHECK(doc.target().layer==after.binding.layer && doc.target().revision==11);
    app.close_requested();
    CHECK(app.page()==Page::Unsaved && inspect(app,Discard).route->access==Access::Local);
    CHECK(inspect(app,SaveClose).action.enabled && app.focus()==Back);
    app.key({Key::Enter});
    CHECK(!app.exiting() && app.unsaved());
}

void history_gate(Presentation mode) {
    App app({},mode);
    app.paint();
    const auto& doc=app.session().document();
    const int px=x(app.layout().paper), py=y(app.layout().paper);
    pen(app,A::Down,px,py);
    const auto held=app.actions();
    CHECK(doc.drawing() && !held.empty());
    CHECK(std::ranges::none_of(held,[](const auto& i){ return i.action.enabled; }));
    app.key({Key::N,true,true});
    CHECK(doc.drawing() && doc.target()==Target{1,0,1});
    pen(app,A::Up,px,py,0,11,false);
    CHECK(inspect(app,Undo).action.enabled && !inspect(app,Redo).action.enabled);
    app.key({Key::N,true,true});
    CHECK(doc.undo_layer()==1 && doc.target()==Target{1,2,2});
    const auto check_button=[&](Id id,bool enabled) {
        const auto item=inspect(app,id);
        CHECK(item.action.enabled==enabled);
        if (!enabled) {
            click(app,item.action.bounds);
            CHECK(!app.mouse_captured());
        }
    };
    for (auto part:{ux::Part::Eye,ux::Part::Lock}) {
        const ux::Id row{part,1};
        const auto before=doc.target();
        click(app,row);
        const auto hidden=doc.target();
        CHECK(hidden.layer==2 && hidden.revision==before.revision+3);
        check_button(Undo,false);
        if (mode==Presentation::Standalone) check_button(control(C::Undo),false);
        app.key({Key::Z,true});
        CHECK(doc.target()==hidden && doc.undo_layer()==1 && !doc.redo_depth());
        click(app,row);
        check_button(Undo,true);
        if (mode==Presentation::Standalone) check_button(control(C::Undo),true);

        // The reverse case matters too. Protecting the selected empty
        // layer must not strand the stroke in a different, editable layer.
        const ux::Id selected{part,2};
        const auto protected_row=[&] { return part==ux::Part::Eye ?
            !doc.layers().layer_at(2).visible : doc.locked(2); };
        CHECK(app.bounds(selected).visible() && !protected_row());
        click(app,selected);
        CHECK(protected_row());
        check_button(Undo,true);
        app.key({Key::Z,true});
        CHECK(!doc.undo_depth() && doc.redo_depth()==1 && doc.target().layer==2);
        app.key({Key::Y,true});
        CHECK(doc.undo_layer()==1 && doc.target().layer==2 && protected_row());
        click(app,selected);
        CHECK(!protected_row());
    }
    const auto ready=doc.target();
    app.key({Key::Z,true,false,false,false});
    CHECK(doc.target()==ready);
    app.key({Key::Z,true});
    CHECK(!doc.undo_depth() && doc.redo_depth()==1 && doc.target().layer==2);
    app.key({Key::Z,true,true});
    CHECK(doc.undo_layer()==1 && !doc.redo_depth() && doc.target().layer==2);
    app.key({Key::Z,true});
    CHECK(inspect(app,Redo).action.enabled);
    pen(app,A::Down,px,py);
    pen(app,A::Up,px,py,0,11,false);
    CHECK(doc.undo_layer()==2 && doc.redo_depth()==0);
    CHECK(inspect(app,Undo).action.enabled && !inspect(app,Redo).action.enabled);
}

void swatch_and_sliders() {
    App app;
    const auto& w=*app.workbench();
    constexpr int values[]{100,90,80,70,60,50,40,32,24,16,8,1};
    static_assert(std::size(values)==std::size(wb::tones));
    for (Id i=0; i<std::size(values); ++i) {
        const auto item=inspect(app,wb::Tone+i);
        CHECK(item.route->number==values[i] && item.route->operation=="color.density");
        press(app,wb::Tone+i);
        CHECK(w.density()==values[i]);
    }
    app.key({Key::X});
    CHECK(w.density()==8);
    for (auto c:{C::Size,C::Color}) {
        const auto route=inspect(app,control(c)).route;
        CHECK(route->source==(c==C::Size ? "studio.size" : "studio.density"));
        const auto track=w.find(c)->track;
        mouse(app,A::Down,track.x,y(track));
        mouse(app,A::Update,track.x+track.width-1,y(track));
        CHECK(w.diameter()==12 && w.density()==8);
        app.key({Key::Escape});
        mouse(app,A::Up,track.x+track.width-1,y(track),false);
        CHECK(w.diameter()==12 && w.density()==8);
    }
    const auto* stabilization=inspect(app,wb::Stabilization).route;
    CHECK(stabilization->operation=="brush.stabilization" && stabilization->path=="value");
    CHECK(stabilization->access==Access::Bound && stabilization->source=="studio.stabilization");
    const auto track=w.find(wb::Stabilization)->track;
    mouse(app,A::Down,track.x,y(track));
    mouse(app,A::Up,track.x+track.width-1,y(track),false);
    CHECK(w.stabilization()==100 && !app.unsaved() && !app.session().document().undo_depth());
    CHECK(inspect(app,control(C::Navigator)).route->source=="studio.navigator");
    const auto zoom=app.zoom();
    press(app,wb::ZoomOut);
    CHECK(app.zoom()<zoom);
    press(app,wb::ZoomIn);
    CHECK(app.zoom()==zoom);
}

void file_actions() {
    Services services;
    services.files.read=[](const Path&,std::size_t) {
        return encode_png(std::array<std::uint16_t,2>{1,65535},2,1);
    };
    services.files.version=[](const Path&) { return projectui::Stamp{17,{}}; };
    App app(services);
    auto wait=[&] {
        const auto end=std::chrono::steady_clock::now()+std::chrono::seconds(5);
        while (app.reading()) {
            CHECK(std::chrono::steady_clock::now()<end);
            app.poll();
            std::this_thread::yield();
        }
    };
    press(app,FileMenu);
    press(app,WritePng);
    CHECK(app.picker()==Format::Png);
    app.picked("existing.png");
    CHECK(app.page()==Page::Overwrite && inspect(app,Replace).action.enabled);
    press(app,Back);
    click(app,app.layout().paper);
    CHECK(app.unsaved());
    press(app,FileMenu);
    press(app,OpenFile);
    app.picked("small.png");
    wait();
    CHECK(app.page()==Page::Inspect && inspect(app,SaveCopy).action.enabled);
    CHECK(!inspect(app,ApplyInk).action.enabled);
    press(app,ImportFile);
    wait();
    CHECK(app.page()==Page::Switch && app.focus()==Back);
    press(app,SwitchDocument);
    CHECK(app.unsaved() && app.session().document().target()==Target{2,0,1});
    press(app,FileMenu);
    press(app,SaveAs);
    CHECK(app.picker()==Format::Slpj);
    app.picked({});
}

void image_actions() {
    Services services;
    services.generate=[](const generation::Request& q, std::stop_token) {
        CHECK(q.transparent && q.prompt=="図形");
        return generation::Reply{{2,1,{255,0,0,255,0,0,0,0}},{}};
    };
    App app(std::move(services));
    app.paint();
    CHECK(app.set_catalog(offers()));
    app.key({Key::F8});
    press(app,AI::Generate);
    press(app,AI::PlacementArea);
    press(app,AI::CancelArea);
    press(app,AI::DocumentArea);
    press(app,AI::Transparent);
    CHECK(app.text(u8"図形"));
    auto dispatch=[&] {
        press(app,AI::Check);
        while (inspect(app,Next).action.enabled) press(app,AI::Later);
        press(app,AI::Send);
        CHECK(app.running() && !app.take_packet());
    };
    auto finish=[&] {
        const auto limit=std::chrono::steady_clock::now()+std::chrono::seconds(5);
        while (app.poll()) {
            CHECK(std::chrono::steady_clock::now()<limit);
            std::this_thread::yield();
        }
    };
    dispatch();
    app.key({Key::F8});
    press(app,AI::ImageStop);
    finish();
    CHECK(!app.running() && !app.unsaved());
    for (bool adopt:{false,true}) {
        app.key({Key::F8});
        dispatch();
        finish();
        app.key({Key::F8});
        CHECK(app.page()==Page::Results);
        CHECK(!inspect(app,assistant_id(AI::ImageAccept)).action.enabled);
        app.paint();
        press(app,AI::ImageOriginal);
        app.paint();
        CHECK(!inspect(app,assistant_id(AI::ImageAccept)).action.enabled);
        press(app,AI::ImageComposite);
        app.paint();
        press(app,adopt ? AI::ImageAccept : AI::ImageReject);
        CHECK(app.unsaved()==adopt && app.session().document().undo_depth()==unsigned(adopt));
    }
}

void sharing() {
    using namespace std::chrono_literals;
    namespace live=slopigment::studio::sharedsession;
    Services services;
    std::string id;
    services.copy=[&](View value) { id=bytes(value); return true; };
    App app(services);
    app.paint();
    press(app,FileMenu);
    press(app,McpMenu);
    CHECK(app.page()==Page::Mcp && app.focus()==Back);
    CHECK(!inspect(app,McpView).action.enabled && !inspect(app,McpPropose).action.enabled);
    CHECK(contains(app.paint(),u8"OpenAI"));
    for (Id id:{McpView,McpPropose}) {
        const auto action=inspect(app,id);
        CHECK(action.action.enabled && action.route->access==Access::Local);
    }
    press(app,Back);
    CHECK(!app.poll() && id.empty());
    press(app,FileMenu);
    press(app,ShareMenu);
    CHECK(app.page()==Page::Sharing && app.focus()==Back);
    CHECK(contains(app.paint(),u8"ローカルで共有"));
    press(app,ShareStart);
    CHECK(contains(app.paint(),u8"接続 ID"));
    press(app,ShareCopy);
    CHECK(id.size()==32 && !inspect(app,ShareReview).action.enabled);
    press(app,Back);
    auto call=[&](std::string_view name,const live::Json& args) {
        auto task=std::async(std::launch::async,[&]{ return live::call(id,name,args); });
        while (task.wait_for(1ms)!=std::future_status::ready) CHECK(app.poll());
        return task.get();
    };
    const auto state=call("live.state",live::Object{});
    auto args=live::lookup("live.propose")->example;
    args["ifTarget"]=state.at("target");
    for (Id action:{ShareReject,ShareAccept}) {
        CHECK(call("live.propose",args).get_str("status")=="pending");
        CHECK(!call("live.state",live::Object{}).at("pending").null());
        press(app,FileMenu);
        press(app,ShareMenu);
        press(app,ShareReview);
        CHECK(app.page()==Page::ShareReview && app.focus()==Back && app.paint().images.size()==2);
        CHECK(inspect(app,action).route->access==Access::Local);
        press(app,action);
        CHECK(app.page()==Page::None && app.session().document().undo_depth()==unsigned(action==ShareAccept));
    }
    press(app,FileMenu);
    press(app,ShareMenu);
    press(app,ShareStop);
    CHECK(!app.poll() && app.unsaved());
}

void creation_controls() {
    // Exercise the additional input plane with the same overlay router and
    // measured controls. creative_ui also drives them through a connected App.
    integration::Session session(7,128,80);
    aw::Panel editor(session,{},true);
    editor.set_mcp(aw::McpScope{{0,0,128,80},true},true);
    CHECK(editor.catalog(offers()) && editor.open(App::initial));
    auto invoke=[&](AI c) {
        const auto& actions=editor.actions();
        const auto it=std::ranges::find(actions,Id(c),&surface::Action::id);
        CHECK(it!=actions.end() && it->enabled && it->bounds.visible());
        CHECK(!editor.label(c).empty() && panel_routes[Id(c)-1].access==Access::Local);
        const auto r=it->bounds;
        CHECK(!editor.route({E::Down,x(r),y(r),1}).event.invoke);
        auto result=editor.route({E::Up,x(r),y(r),1});
        CHECK(result.event.invoke==Id(c) && !result.send);
        invoked.insert(c);
    };
    for (auto c:{AI::Paint,AI::Retouch,AI::Background,AI::Canvas}) {
        invoke(c);
        CHECK(editor.creating() && editor.selected(c));
    }
    invoke(AI::Paint);
    invoke(AI::Document);
    invoke(AI::Composite);
    CHECK(editor.include_composite());
    invoke(AI::Attach);
    editor.reference_status(3,false);
    for (auto c:{AI::Remove3,AI::Remove2,AI::Remove1}) invoke(c);
    CHECK(session.document().target()==Target{7,0,1} && !session.document().undo_depth());
}

void panel() {
    App app;
    const auto& doc=app.session().document();
    const auto original=doc.target();
    app.key({Key::F8});
    CHECK(app.editing() && !inspect(app,ApplyText).action.enabled);
    CHECK(app.set_catalog(offers()));
    CHECK(app.preedit(u8"へんかん"));
    CHECK(!inspect(app,ApplyText).action.enabled);
    app.key({Key::Enter,true});
    CHECK(app.composing() && app.input_text().empty() && !app.running());
    app.key({Key::Escape});
    CHECK(app.editing() && !app.composing());
    press(app,AI::Text);
    CHECK(app.text(Text(1800,u8'x')));
    press(app,AI::Model);
    press(app,AI::Layer);
    CHECK(!inspect(app,ApplyText).action.enabled);
    press(app,AI::TextOnly);
    CHECK(inspect(app,ApplyText).action.enabled);
    press(app,AI::Model);
    press(app,AI::Effort);
    press(app,AI::Correct);
    CHECK(!inspect(app,assistant_id(AI::TextOnly)).action.enabled);
    press(app,AI::Points);
    press(app,AI::Consult);
    press(app,AI::Center);
    press(app,AI::SelectArea);
    CHECK(app.assistant().selecting() && app.actions().size()==1);
    press(app,AI::CancelArea);
    press(app,AI::TextOnly);
    press(app,AI::Check);
    CHECK(app.page()==Page::Consent && app.focus()==Back && !inspect(app,SendNow).action.enabled);
    click(app,SendNow);
    CHECK(!app.running() && !app.take_packet());
    press(app,AI::Later);
    press(app,AI::Earlier);
    press(app,AI::Back);
    CHECK(app.editing() && !app.take_packet());
    app.key({Key::A,true});
    CHECK(app.text(u8"余白は十分？"));
    press(app,AI::Close);
    auto send=[&](bool edit) {
        app.key({Key::F8});
        if (edit) press(app,AI::Edit);
        press(app,AI::Check);
        CHECK(app.page()==Page::Consent && !app.take_packet());
        while (inspect(app,Next).action.enabled) press(app,AI::Later);
        press(app,AI::Send);
        const auto packet=app.take_packet();
        CHECK(packet && app.running() && !app.take_packet());
        return packet->key.id;
    };
    const auto stopped=send(false);
    app.key({Key::F8});
    press(app,AI::Stop);
    app.reply(stopped,original,{},u8"遅延");
    CHECK(!app.running() && app.page()==Page::None);
    for (bool adopt:{false,true}) {
        const auto id=send(true);
        app.reply(id,original,{{{400,300,3,37000}}},u8"合成の候補");
        app.key({Key::F8});
        CHECK(app.page()==Page::Results && !inspect(app,control(C::Accept)).action.enabled);
        click(app,control(C::Accept));
        CHECK(doc.target()==original && app.page()==Page::Results);
        press(app,AI::Comment);
        press(app,AI::Comment);
        press(app,AI::Compare);
        CHECK(app.assistant().preview_id()==id && doc.target()==original);
        press(app,adopt ? AI::Accept : AI::Reject);
        CHECK(doc.undo_depth()==unsigned(adopt) && doc.layers().layer_count()==2u+unsigned(adopt));
    }
    CHECK(doc.layers().sample_gray(400,300)==28535);
    app.key({Key::Z,true});
    CHECK(doc.layers().layer_count()==2 && doc.layers().sample_gray(400,300)==65535);
    CHECK(invoked.size()==23);
    static_assert(Id(AI::CancelArea)==23 && Id(AI::Generate)==24);
    for (Id id=1; id<=23; ++id) CHECK(invoked.contains(AI(id)));
    image_actions();
    CHECK(invoked.size()==32);
    for (Id id=24; id<=32; ++id) CHECK(invoked.contains(AI(id)));
    static_assert(Id(AI::ImageAccept)==32 && Id(AI::Paint)==33 && Id(AI::Remove3)==42);
    creation_controls();
    CHECK(invoked.size()==42 && invoked.size()==panel_routes.size());
    for (Id id=33; id<=42; ++id) CHECK(invoked.contains(AI(id)));
}
} // namespace

void action_tests() {
    surfaces();
    menus(Presentation::Studio);
    menus(Presentation::Standalone);
    history_gate(Presentation::Studio);
    history_gate(Presentation::Standalone);
    swatch_and_sliders();
    file_actions();
    panel();
    sharing();
    for (Id id=FileMenu; id<CommandEnd; ++id) {
        if (button_route(id)->access==Access::Reserved) continue;
        CHECK(seen.contains(id));
    }
    for (const auto& r:studio_routes) CHECK(seen.contains(r.button));
}
