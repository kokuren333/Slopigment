// SPDX-License-Identifier: Apache-2.0
#ifdef NDEBUG
#error "dock_host requires active assertions"
#endif
#include "product/panels/host/host.hpp"
#include "product/gui/probe.hpp"
#include "product/workbench/tests/check.hpp"
#include "tools/assistant/json.hpp"
#include <cassert>
#include <iostream>
#include <limits>
#include <set>

namespace {
using namespace slopigment::studio;
using namespace gui;
using namespace gui::probe;
namespace dock=dockui;
namespace geometry=workbench::tests;
using assistant::Json;
using assistant::Object;
using E=surface::Event;
using S=input::Source;

// The only substitute panels in this target. They use the same catalog,
// paint, hit test, capture and effect paths as compiled-in features.
constexpr Id primary=std::numeric_limits<Id>::max(), visibility=5, disabled=6;
constexpr std::uint32_t backing=0x24282b, highlight=0x6a4128;
struct Recorded {
    dock::Kind kind;
    dock::Input input;
    Target live;
    bool busy;
};
struct Trace {
    std::vector<Recorded> events;
    integration::Session* session{};
    workbench::Workspace* workspace{};
    const dock::Tools* tools{};
    dock::Tools observed;
    Rect body;
    int dpi{}, renders{}, radius{9};
    std::optional<E> refuse;
};
struct TestPanel final : dock::Panel {
    Trace& trace;
    dock::Kind kind;
    Rect first,second;
    TestPanel(Trace& t,dock::Kind k) : trace(t),kind(k) {}
    Text title() const override {
        constexpr View titles[]={u8"ブラシ",u8"色",u8"レイヤー",u8"選択",u8"ドット",u8"コマ割り",u8"時間軸"};
        return Text(titles[static_cast<std::size_t>(kind)]);
    }
    dock::View render(const dock::Context& c,const dock::Tools& tools,Rect b,int dpi) override {
        using Op=surface::Op;
        CHECK(c.target==c.session.document().target() && &c.session==&c.workspace.session());
        if (trace.session) {
            CHECK(trace.session==&c.session && trace.workspace==&c.workspace && trace.tools==&tools);
        }
        trace.session=&c.session;
        trace.workspace=&c.workspace;
        trace.tools=&tools;
        trace.observed=tools;
        trace.body=b;
        trace.dpi=dpi;
        ++trace.renders;
        const auto px=[&](int dip){return (dip*dpi+48)/96;};
        first={b.x-px(8),b.y+px(10),b.width+px(18),px(36)};
        second={b.x+px(10),b.y+px(54),b.width-2*px(10),px(36)};
        const Rect off{b.x+px(10),b.y+px(98),b.width-2*px(10),px(36)};
        const auto label=title()+u8"の操作";
        const Rect outside{std::numeric_limits<int>::max()-10,b.y,400,100};
        dock::View v;
        v.paint={{Op::Fill,{b.x-40,b.y-40,b.width+100,b.height+100},backing},
                 {Op::Fill,first,highlight},{Op::Text,first,0xffffff,label},
                 {Op::Text,second,0xffffff,u8"表示切替"},{Op::Text,off,0xbbbbbb,u8"無効な操作"},
                 {Op::Outline,{b.x-10,b.y-10,b.width+20,b.height+20},0x887766},
                 {Op::Text,outside,0xff0000,u8"領域外"}};
        v.controls={{{primary,first},label,"test.choose",tools.wet},
                    {{visibility,second},u8"表示切替","test.visibility"},
                    {{disabled,off,false},u8"無効な操作","test.disabled"},
                    {{7,outside},u8"領域外","test.outside"},{{0,b},u8"予約","test.zero"},
                    {{8,first},u8"重複一","test.one"},{{8,second},u8"重複二","test.two"},
                    {{9,second},u8"改行","test.\ninvalid"},{{10,first},Text(1,char8_t(0xff)),"test.bad"}};
        return v;
    }
    dock::Result route(dock::Context& c,dock::Tools& tools,const dock::Input& in) override {
        CHECK(&c.workspace==trace.workspace && &c.session==trace.session && &tools==trace.tools);
        CHECK(c.target==c.session.document().target());
        CHECK(in.id==primary || in.id==visibility);
        trace.events.push_back({kind,in,c.target,c.busy});
        if (in.event.kind==E::Cancel) return {true,false,Verdict::Ready,{}};
        CHECK(c.target==in.expected && !c.busy);
        if (trace.refuse==in.event.kind) {
            tools.radius_px=11;
            if (in.event.kind==E::Activate || in.event.kind==E::Up) return {};
            return {true,false,Verdict::Busy,u8"操作を中止しました"};
        }
        if (in.event.kind==E::Down || in.event.kind==E::Move) {
            if (kind==dock::Kind::Brush && in.id==primary) tools.radius_px=8;
            return {true,false,Verdict::Ready,{}};
        }
        CHECK(in.event.kind==E::Up || in.event.kind==E::Activate);
        auto& doc=c.session.document();
        if (in.id==visibility) {
            const bool visible=doc.layers().layer_at(1).visible;
            return {true,true,c.session.set_visible(c.target,!visible),u8"表示を変更しました"};
        }
        if (kind==dock::Kind::Brush) tools.radius_px=trace.radius;
        else if (kind==dock::Kind::Color) {
            tools.foreground={50000,13000,300,65535};
            tools.pickup=800;
            tools.deposit=51000;
            tools.wet=true;
        } else if (kind==dock::Kind::Layers) {
            const auto r=c.workspace.apply({ux::Edit::Create,in.expected});
            return {true,r.committed,r.verdict,u8"レイヤーを追加しました"};
        } else tools.lasso=!tools.lasso;
        return {true,true,Verdict::Ready,u8"操作を反映しました"};
    }
};

Services with_panels(Trace& t,std::size_t count=dock::names.size()) {
    Services s;
    s.panels=[&t,count](dock::Catalog& catalog) {
        for (std::size_t i=0;i<count;++i) {
            const auto k=static_cast<dock::Kind>(i);
            catalog[k]=std::make_unique<TestPanel>(t,k);
        }
    };
    return s;
}

Id local_key(const App& app,Id local) {
    for (const auto& i:app.dock()->items()) if (i.local==local) return i.action.id;
    return 0;
}

Json inspect(App& app) {
    return assistant::parse(app.dock_json(R"({"version":1,"op":"dock.inspect"})"));
}

Json live_invoke(App& app,Id local=primary) {
    const auto snapshot=inspect(app);
    for (const auto& c:snapshot.at("controls").list())
        if (c.has("id") && c.at("id").u64()==local) return c.at("invoke");
    throw std::runtime_error("missing dock operation");
}

Json command(const App& app,std::string_view name) {
    const auto t=app.session().document().target();
    return Object{{"version",1},{"op",name},
                  {"expected",Object{{"document",t.document},{"revision",t.revision},{"layer",t.layer}}}};
}

Json send(App& app,const Json& request,std::string_view expected="ready",Origin origin=Origin::Assistant) {
    auto out=assistant::parse(app.dock_json(assistant::dump(request),origin));
    CHECK(out.at("verdict").str()==expected);
    if (expected!="ready") CHECK(!out.at("changed").flag());
    return out;
}

void click_action(App& app,Id id) {
    const auto buttons=app.actions();
    const auto it=std::ranges::find_if(buttons,[&](const auto& i){return i.action.id==id;});
    CHECK(it!=buttons.end() && it->route && it->action.enabled && it->action.bounds==app.bounds(id));
    const auto r=it->action.bounds;
    CHECK(geometry::inside(app.layout().client,r));
    mouse(app,A::Down,x(r),y(r));
    CHECK(app.mouse_captured());
    mouse(app,A::Up,x(r),y(r),false);
    CHECK(!app.mouse_captured());
}

void default_app() {
    App app;
    const auto* host=app.dock();
    assert(host && app.workbench());
    const auto& doc=app.session().document();
    const auto original=doc.target();
    const auto client=app.layout().client;
    CHECK(host && !host->state().open && &app.workbench()->session()==&app.session());
    auto frame=app.paint();
    CHECK(contains(frame,u8"制作パネル") && contains(frame,u8"Ctrl+D"));
    CHECK(frame.measured==frame.foreground.size());
    geometry::Retained screen(client);
    screen.apply(frame);
    const auto catalog=inspect(app).at("panels");
    std::string linked;
    for (const auto& k:catalog.list()) linked+=k.str()+",";
    CHECK(linked==DOCK_LINKED_PANELS);
    click_action(app,dock::Open);
    CHECK(host->state().open && app.layout().client==client);
    CHECK(!app.bounds(dock::Open).visible() && app.bounds(dock::Close).visible());
    CHECK(geometry::separate(app.workbench()->layout().client,host->layout().strip));
    frame=app.paint();
    CHECK(contains(frame,u8"閉じる"));
    if (catalog.list().empty()) {
        CHECK(contains(frame,u8"未登録") && contains(frame,u8"ブラシ半径"));
        CHECK(host->state().active==dock::Kind::None);
    }
    screen.apply(frame);
    screen.compare(app);
    click_action(app,dock::Close);
    CHECK(!host->state().open && app.workbench()->layout().client==client);
    screen.apply(app.paint());
    screen.compare(app);
    CHECK(doc.target()==original && !doc.undo_depth() && !app.unsaved());
    App standalone({},Presentation::Standalone);
    CHECK(!standalone.dock() && !standalone.bounds(dock::Open).visible());
    CHECK(inspect(standalone).at("verdict").str()=="unavailable");
}

void check_geometry(App& app,const Frame& frame) {
    const auto& dock=*app.dock();
    const auto& l=dock.layout();
    std::set<Id> ids;
    CHECK(app.layout().client==l.client && frame.measured==frame.foreground.size());
    for (const auto& item:app.actions()) {
        const auto a=item.action;
        CHECK(a.id && ids.insert(a.id).second && a.bounds==app.bounds(a.id));
        CHECK(item.route && geometry::inside(l.client,a.bounds));
        if (a.id<dock::Open) CHECK(geometry::separate(l.strip,a.bounds));
    }
    for (const auto& i:dock.items()) {
        CHECK(!i.label.empty() && !i.operation.empty() && i.action.id && ids.contains(i.action.id));
        CHECK(geometry::inside(i.local ? l.body : l.strip,i.action.bounds));
        for (const auto& other:dock.items()) {
            if (&i==&other) break;
            CHECK(geometry::separate(i.action.bounds,other.action.bounds));
        }
    }
    for (const auto& d:frame.foreground) {
        CHECK(geometry::inside(l.client,d.bounds));
        CHECK(d.text!=u8"領域外");
        if (d.rgb==backing || d.rgb==highlight || d.rgb==0x887766)
            CHECK(geometry::inside(l.body,d.bounds));
    }
    if (l.exclusive) {
        CHECK(frame.images.empty() && !app.bounds(control(C::Canvas)).visible());
        CHECK(!app.bounds(ux::Id{C::Canvas}).visible());
    } else for (const auto& b:frame.images) CHECK(geometry::separate(l.strip,b.bounds));
}

void narrow_geometry_and_tabs() {
    for (auto [w,h]:{std::pair{240,360},std::pair{320,600},std::pair{1200,780}}) {
        for (int dpi:{96,120,144,192}) {
            const auto px=[&](int dip){return (dip*dpi+48)/96;};
            Trace t;
            App app(with_panels(t));
            app.resize({px(w),px(h),dpi});
            const auto& host=*app.dock();
            const auto& layout=host.layout();
            const auto initial=app.session().document().target();
            auto frame=app.paint();
            check_geometry(app,frame);
            CHECK(contains(frame,u8"制作パネル") && !t.renders);
            const auto opener=app.bounds(dock::Open);
            CHECK(opener.height>=px(32) && opener.width>=px(130));
            click_action(app,dock::Open);
            frame=app.paint();
            check_geometry(app,frame);
            CHECK(t.body==layout.body && t.dpi==dpi && t.renders==1);
            CHECK(t.body.width>=px(240) && t.body.height>px(200));
            CHECK(layout.exclusive==(w<=320));
            CHECK(app.bounds(dock::Close).height>=px(36));
            if (layout.exclusive) {
                const auto close=app.bounds(dock::Close);
                CHECK(geometry::inside(opener,close) && geometry::separate(close,layout.body));
                CHECK(close.y+close.height==layout.client.height);
            }
            CHECK(t.session==&app.session() && t.workspace==app.workbench());
            const auto binding=local_key(app,primary);
            CHECK(binding>=dock::FirstControl && !local_key(app,7) && !local_key(app,8) &&
                  !local_key(app,9) && !local_key(app,10));
            const auto first=app.bounds(binding);
            CHECK(first.x==t.body.x && first.width==t.body.width && first.height==px(36));
            CHECK(std::ranges::any_of(frame.foreground,[&](const auto& d) {
                return d.rgb==highlight && d.bounds==first;
            }));
            CHECK(contains(frame,u8"ブラシの操作") && contains(frame,u8"時間軸"));
            std::set<Id> keys;
            for (std::size_t i=0;i<dock::names.size();++i) {
                const auto k=static_cast<dock::Kind>(i);
                const auto r=app.bounds(dock::tab(k));
                CHECK(r.width>=px(56) && r.height>=px(32));
                click_action(app,dock::tab(k));
                CHECK(host.state().active==k && keys.insert(local_key(app,primary)).second);
                CHECK(std::ranges::count_if(host.items(),[](const dock::Item& item) {
                    return !item.local && item.selected;
                })==1);
                app.paint();
            }
            app.key({Key::Right});
            CHECK(host.state().active==dock::Kind::Brush && local_key(app,primary)==binding);
            app.key({Key::PageDown});
            CHECK(host.state().active==dock::Kind::Color);
            app.key({Key::Escape});
            CHECK(!host.state().open && app.bounds(dock::Open)==opener);
            CHECK(contains(app.paint(),u8"制作パネル"));
            app.key({Key::D,true});
            CHECK(host.state().open && host.state().active==dock::Kind::Color);
            CHECK(app.focus()==dock::tab(dock::Kind::Color));
            app.key({Key::PageUp});
            click_action(app,local_key(app,primary));
            CHECK(t.events.size()==2 && t.events[0].input.event.kind==E::Down &&
                  t.events[1].input.event.kind==E::Up);
            for (const auto& event:t.events) {
                CHECK(event.kind==dock::Kind::Brush && event.input.id==primary);
                CHECK(event.input.event.x==x(first) && event.input.event.y==y(first));
                CHECK(event.input.expected==initial && event.input.origin==Origin::Human);
            }
            CHECK(app.session().document().target()==initial && !app.unsaved());
        }
    }
}

void opener_boundary() {
    for (bool wide_brand:{false,true}) {
        Trace t;
        auto service=with_panels(t,0);
        if (wide_brand) service.measure=[](View s,int em) { return s==u8"Slopigment" ? em*14 : 0; };
        App app(service);
        for (int dpi:{48,96,120,144,192}) {
            const auto px=[&](int dip){return (dip*dpi+48)/96;};
            for (auto [w,h]:{std::pair{871,576},std::pair{872,575},std::pair{872,576},
                             std::pair{873,576},std::pair{1100,670}}) {
                app.resize({px(w),px(h),dpi});
                const auto f=app.paint();
                check_geometry(app,f);
                const auto b=app.bounds(dock::Open);
                CHECK(std::ranges::any_of(f.foreground,[&](const auto& d){
                    return d.op==surface::Op::Text && geometry::inside(b,d.bounds) &&
                           d.text.find(u8"パネル")!=Text::npos;
                }));
                if (b.y==0) {
                    const auto help=app.bounds(HelpMenu);
                    CHECK(help.visible() && geometry::end(help)<b.x && b.height==help.height);
                } else CHECK(geometry::base(app.workbench()->layout().client)==b.y);
            }
        }
    }
}

void retained_updates() {
    Trace t;
    App app(with_panels(t));
    geometry::Retained display(app.layout().client);
    const auto verify=[&]() {
        const auto dirty=app.damage();
        CHECK(std::ranges::any_of(dirty,&Rect::visible));
        display.apply(app.paint());
        display.compare(app);
        CHECK(std::ranges::none_of(app.damage(),&Rect::visible));
    };
    verify();
    const auto opener=app.bounds(dock::Open);
    mouse(app,A::Down,x(opener),y(opener));
    verify();
    mouse(app,A::Up,x(opener),y(opener),false);
    verify();
    app.key({Key::Tab});
    verify();
    const auto tab=app.bounds(dock::tab(dock::Kind::Color));
    mouse(app,A::Down,x(tab),y(tab));
    verify();
    mouse(app,A::Up,x(tab),y(tab),false);
    verify();
    app.wheel(1,x(tab),y(tab));
    CHECK(app.dock()->state().active==dock::Kind::Brush);
    verify();
    const auto grip=app.bounds(dock::Grip);
    mouse(app,A::Down,x(grip),y(grip));
    mouse(app,A::Update,x(grip)-54,y(grip));
    verify();
    app.capture_lost(0);
    verify();
    app.key({Key::Left});
    verify();
    app.key({Key::F10});
    verify();
    app.key({Key::Escape});
    verify();
    app.key({Key::D,true});
    verify();
    app.key({Key::N,true,true});
    verify();
}

void constrained_width() {
    Trace trace;
    App app(with_panels(trace,2));
    const auto& host=*app.dock();
    auto set=command(app,"dock.width");
    set["width_dip"]=416;
    send(app,set);
    click_action(app,dock::Open);
    click_action(app,dock::tab(dock::Kind::Color));
    const auto preferred=host.state();
    auto restore=command(app,"dock.restore");
    restore["state"]=inspect(app).at("state");
    for (int dpi:{96,120,144,192}) {
        const auto px=[&](int dip){return (dip*dpi+48)/96;};
        for (int w:{667,668,700,810}) {
            app.resize({px(w),px(600),dpi});
            check_geometry(app,app.paint());
            const auto grip=app.bounds(dock::Grip);
            CHECK(host.layout().exclusive==(w<668));
            if (host.layout().exclusive) {
                CHECK(!grip.visible() && host.layout().body.width==px(w));
                continue;
            }
            CHECK(grip.visible() && host.layout().body.width==px(w-428));
            mouse(app,A::Down,x(grip),y(grip));
            mouse(app,A::Update,x(grip)-px(32),y(grip));
            mouse(app,A::Up,x(grip)-px(32),y(grip),false);
            app.key({Key::Left});
            CHECK(host.state()==preferred && !host.captured());
        }
        app.resize({px(1200),px(740),dpi});
        CHECK(host.state()==preferred && host.layout().body.width==px(416));
        const auto grip=app.bounds(dock::Grip);
        mouse(app,A::Down,x(grip),y(grip));
        mouse(app,A::Up,x(grip)+px(6),y(grip),false);
        CHECK(host.state().width_dip==410 && host.layout().body.width==px(410));
        app.key({Key::D,true,true});
        CHECK(!host.state().open && host.state().active==dock::Kind::Brush);
        send(app,restore);
        CHECK(host.state()==preferred && app.focus()==dock::tab(dock::Kind::Color));
    }
    CHECK(!app.unsaved() && !app.session().document().undo_depth() && trace.events.empty());
}

void shared_tools_and_routes() {
    Trace human,agent;
    App a(with_panels(human,3)), b(with_panels(agent,3));
    click_action(a,dock::Open);
    send(b,command(b,"dock.open"));
    CHECK(human.observed.radius_px==6 && agent.observed.radius_px==6);
    const auto operation=live_invoke(b);
    click_action(a,local_key(a,primary));
    const auto reply=send(b,operation);
    CHECK(reply.at("changed").flag());
    CHECK(agent.events.size()==1 && agent.events.front().input.origin==Origin::Assistant);
    const auto& in=agent.events.front().input;
    const auto r=b.bounds(local_key(b,primary));
    CHECK(in.event.kind==E::Activate && in.id==primary && in.event.x==x(r) && in.event.y==y(r));
    CHECK(a.diameter()==18 && b.diameter()==a.diameter() && a.dock()->tools().radius_px==9);
    send(b,operation,"stale");
    CHECK(agent.events.size()==1);
    // Exercise the original ink path before committing a color selection.
    CHECK(a.workbench()->density()==100 && inspect(a).at("ink_format").str()=="gray16");
    const auto mark=[&](App& app) {
        const auto& l=app.workbench()->layout();
        const auto point=l.pixel_at(x(l.visible),y(l.visible));
        CHECK(point);
        click(app,l.visible);
        const auto& doc=app.session().document();
        const auto& canvas=doc.layers().canvas(1);
        CHECK(doc.undo_depth()==1 && app.unsaved());
        CHECK(canvas.alpha(point->x,point->y)==65535);
        CHECK(canvas.alpha(point->x+8,point->y)>0 && !canvas.alpha(point->x+10,point->y));
        app.paint();
    };
    mark(a);
    mark(b);
    const auto ink=copy(a);
    CHECK(copy(b)==ink);
    CHECK(std::ranges::find(ink,0u)!=ink.end());
    click_action(a,local_key(a,visibility));
    send(b,live_invoke(b,visibility));
    CHECK(copy(a)==copy(b) && copy(a)!=ink && a.unsaved() && b.unsaved());
    click_action(a,local_key(a,visibility));
    send(b,live_invoke(b,visibility));
    CHECK(copy(a)==ink && copy(b)==ink);
    for (App* app:{&a,&b}) {
        app->key({Key::Z,true});
        CHECK(app->session().document().undo_depth()==0 && app->session().document().redo_depth()==1);
        app->paint();
    }
    click_action(a,dock::tab(dock::Kind::Color));
    auto select=command(b,"dock.select");
    select["panel"]="color";
    send(b,select);
    CHECK(agent.observed.radius_px==9 && human.observed.radius_px==9);
    a.key({Key::Tab});
    CHECK(a.focus()==dock::tab(dock::Kind::Layers));
    a.key({Key::F6});
    CHECK(a.focus()==local_key(a,primary));
    a.key({Key::Enter});
    CHECK(human.events.back().input.event.kind==E::Activate);
    send(b,live_invoke(b),"ready",Origin::Automation);
    CHECK(agent.events.back().input.origin==Origin::Automation);
    CHECK(contains(a.paint(),u8"次の一筆から選択色で描画") && contains(b.paint(),u8"次の一筆から選択色で描画"));
    CHECK(inspect(a).at("tools")==inspect(b).at("tools"));
    CHECK(a.dock()->tools().wet && a.dock()->tools().pickup==800 && a.dock()->tools().deposit==51000);
    const auto color_mark=[](App& app) {
        const auto& l=app.workbench()->layout();
        const auto point=l.pixel_at(x(l.visible),y(l.visible)).value();
        const auto& doc=app.session().document();
        const auto paint=app.dock()->tools();
        CHECK(!generation::has_color(doc) && doc.redo_depth()==1);
        click(app,l.visible);
        CHECK(doc.undo_depth()==1 && !doc.redo_depth() && app.unsaved());
        const auto expected=color::mix_swatches({},paint.foreground,paint.deposit);
        CHECK(generation::layer_pixel(doc,1,point.x,point.y)==expected);
        CHECK(generation::layer_pixel(doc,1,point.x+8,point.y)==expected);
        CHECK(generation::layer_pixel(doc,1,point.x+10,point.y)==color::Rgba16{});
        CHECK(inspect(app).at("ink_format").str()=="rgba16");
        app.paint();
        return generation::composite(doc,point.x,point.y);
    };
    const auto painted=color_mark(a);
    CHECK(color_mark(b)==painted && painted.r>painted.g && painted.g>painted.b);
    const auto before=a.session().document().target();
    click_action(a,dock::tab(dock::Kind::Layers));
    select=command(b,"dock.select");
    select["panel"]="layers";
    send(b,select);
    CHECK(human.observed.foreground==agent.observed.foreground && human.observed.wet);
    CHECK(human.observed.foreground.r==50000 && agent.observed.pickup==800);
    click_action(a,local_key(a,primary));
    send(b,live_invoke(b));
    const auto after=a.session().document().target();
    CHECK(after==b.session().document().target() && after.revision==before.revision+1 && after.layer==2);
    CHECK(a.session().document().layers().layer_count()==3 && human.events.back().live==before);
    send(b,operation,"stale");
    CHECK(a.session().document().undo_depth()==1 && b.session().document().undo_depth()==1);
    click_action(a,Size20);
    a.paint();
    CHECK(a.dock()->tools().radius_px==10 && human.observed.radius_px==10);
}

void layout_recovery() {
    Trace trace;
    App app(with_panels(trace,0));
    const auto& host=*app.dock();
    const auto& work=*app.workbench();
    const auto& doc=app.session().document();
    const auto guide=assistant::parse(app.dock_json(R"({"version":1,"op":"dock.describe"})"));
    CHECK(guide.at("examples").list().size()==6);
    for (const auto& example:guide.at("examples").list()) send(app,example);
    CHECK(host.state()==dock::State{} && !trace.renders);
    click_action(app,Size20);
    click_action(app,workbench::Tone+3);
    click_action(app,workbench::Pressure);
    click(app,work.layout().visible);
    app.key({Key::Z,true});
    app.paint();
    const auto target=doc.target();
    const auto check_untouched=[&]() {
        CHECK(doc.target()==target && doc.redo_depth()==1 && !doc.undo_depth());
        CHECK(!doc.layers().canvas(1).tile_count() && app.diameter()==20);
        CHECK(host.tools().radius_px==10 && work.density()==70 && !work.pressure_enabled());
    };
    check_untouched();
    auto set=command(app,"dock.width");
    set["width_dip"]=282;
    send(app,set);
    const auto saved=inspect(app).at("state");
    CHECK(!saved.at("open").flag() && saved.at("width_dip").as_int()==282);
    app.key({Key::D,true});
    CHECK(host.state().open && host.layout().body.width==282);
    const auto open=host.state();
    const auto view=work.layout().view;
    auto restore=command(app,"dock.restore");
    restore["state"]=saved;
    for (const auto& invalid:{"null","true","-15","1.25","239","481","18446744073709551616","{}"}) {
        auto bad=restore;
        bad["state"]["width_dip"]=assistant::parse(invalid);
        send(app,bad,"invalid");
        CHECK(host.state()==open && work.layout().view==view);
        check_untouched();
    }
    auto bad=restore;
    bad["state"]["panel"]="brush";
    send(app,bad,"invalid");
    bad["state"]["panel"]="other";
    send(app,bad,"invalid");
    bad=restore;
    bad["state"]["open"]=1;
    send(app,bad,"invalid");
    bad=restore;
    bad["origin"]="human";
    send(app,bad,"invalid");
    bad=restore;
    bad["expected"]["revision"]=0;
    send(app,bad,"stale");
    bad=restore;
    bad["expected"]["layer"]=3;
    send(app,bad,"stale");
    for (auto text:{R"({"version":1,"op":"dock.restore")",R"({"op":"dock.close","op":"dock.open"})",
                    R"({"version":1,"op":"dock.reset"})",R"({"version":2,"op":"dock.inspect"})"})
        CHECK(assistant::parse(app.dock_json(text)).at("verdict").str()=="invalid");
    CHECK(host.state()==open && work.layout().view==view);
    check_untouched();
    for (bool first_dry:{true,false}) {
        const auto paper=work.layout().visible;
        const auto p=x(paper), q=y(paper);
        app.pointer({S::Pen,11,A::Down,p,q,true,true,
                     first_dry ? std::optional<unsigned>{} : std::optional<unsigned>{650},true});
        CHECK(work.inking() && doc.drawing()!=first_dry);
        pen(app,A::Update,p,q,0);
        CHECK(work.inking() && host.busy() && inspect(app).at("busy").flag());
        app.key({Key::D,true,true});
        app.key({Key::D,true});
        send(app,command(app,"dock.reset"),"busy");
        send(app,restore,"busy");
        CHECK(work.inking() && host.state()==open);
        if (first_dry) pen(app,A::Up,p,q,0,11,false);
        else app.capture_lost(11);
        app.paint();
        CHECK(!work.captured() && !host.busy() && host.state()==open);
        check_untouched();
    }
    send(app,restore);
    CHECK(!host.state().open && host.state().width_dip==282 && app.bounds(dock::Open).visible());
    app.key({Key::Tab});
    CHECK(!work.layout().brushes.visible() && !work.layout().inspector.visible());
    app.key({Key::D,true,true});
    CHECK(host.state()==dock::State{} && inspect(app).at("state")!=saved);
    CHECK(!work.layout().brushes.visible() && !work.layout().inspector.visible());
    check_untouched();
    send(app,restore);
    CHECK(inspect(app).at("state")==saved);
    check_untouched();
}

void capture_and_cancellation() {
    Trace trace;
    App app(with_panels(trace,2));
    const auto& host=*app.dock();
    const auto& work=*app.workbench();
    const auto& doc=app.session().document();
    click_action(app,dock::Open);
    app.paint();
    const auto button=app.bounds(local_key(app,primary));
    const auto p=x(button), q=y(button);
    const auto canvas=work.layout().visible;
    const auto old=doc.target();
    const auto initial=host.state();
    const auto token=live_invoke(app);
    const auto count=trace.renders;
    for (int i=0;i<40;++i) {
        pen(app,A::Update,p+i,q,512,11,false);
        mouse(app,A::Update,p,q,false);
    }
    pen(app,A::Down,p,q,512,11,false);
    app.pointer({S::Pen,11,A::Down,p,q,false,true,1024});
    app.pointer({S::PromotedMouse,0,A::Down,p,q,true,true});
    app.pointer({S::Touch,3,A::Down,p,q,true,true});
    CHECK(trace.events.empty() && trace.renders==count && !host.captured());
    CHECK(std::ranges::none_of(app.damage(),&Rect::visible));
    CHECK(app.paint().foreground.empty());
    click(app,app.bounds(local_key(app,disabled)));
    CHECK(trace.events.empty() && host.state()==initial);
    mouse(app,A::Down,p,q);
    CHECK(host.captured() && app.mouse_captured() && !work.captured());
    CHECK(host.tools().radius_px==8 && app.diameter()==12);
    const auto actions=app.actions();
    CHECK(!actions.empty() && std::ranges::none_of(actions,[](const auto& a){return a.action.enabled;}));
    app.key({Key::D,true});
    app.key({Key::O,true});
    app.key({Key::PageDown});
    app.key({Key::F8});
    app.key({Key::Enter});
    app.wheel(-1,p,10);
    send(app,token,"busy");
    send(app,command(app,"dock.close"),"busy");
    pen(app,A::Down,x(canvas),y(canvas),800,0);
    pen(app,A::Up,x(canvas),y(canvas),0,0,false);
    app.capture_lost(33);
    CHECK(!app.picker() && !app.editing() && host.state()==initial && host.captured());
    CHECK(trace.events.size()==1 && !doc.drawing());
    mouse(app,A::Update,-175,1000);
    CHECK(trace.events.back().input.event.kind==E::Move);
    CHECK(trace.events.back().input.event.x==-175 && trace.events.back().input.event.y==1000);
    mouse(app,A::Up,x(canvas),y(canvas),false);
    CHECK(!host.captured() && !app.mouse_captured() && !work.captured());
    CHECK(trace.events.size()==3 && trace.events.back().input.event.kind==E::Up);
    CHECK(trace.events.back().input.event.x==x(canvas) && trace.events.back().input.event.y==y(canvas));
    for (const auto& r:trace.events) CHECK(r.input.id==primary && r.input.expected==old);
    CHECK(app.diameter()==18 && host.tools().radius_px==9 && doc.target()==old && !doc.undo_depth());
    send(app,token,"stale");

    mouse(app,A::Down,p,q);
    mouse(app,A::Update,-20,q+11);
    app.capture_lost();
    const auto end=trace.events.back().input.event;
    CHECK(end.kind==E::Cancel && end.x==-20 && end.y==q+11);
    CHECK(host.tools().radius_px==9 && !host.captured());

    for (int mode=0;mode<6;++mode) {
        const auto n=trace.events.size();
        pen(app,A::Down,p,q,800);
        CHECK(host.captured() && !app.mouse_captured() && host.tools().radius_px==8);
        pen(app,A::Up,p,q,0,12,false);
        app.pointer({S::Pen,11,A::Up,p,q,true,false},{9,1});
        CHECK(host.captured() && trace.events.size()==n+1);
        if (mode==0) app.capture_lost(11);
        if (mode==1) app.focus_lost();
        if (mode==2) app.key({Key::Escape});
        if (mode==3) pen(app,A::Cancel,0,0,0,11,false);
        if (mode==4) app.pointer({S::Pen,11,A::Update,p,q,false,true,100});
        if (mode==5) app.resize({640,1200,192});
        CHECK(!host.captured() && !work.captured() && host.state()==initial);
        CHECK(trace.events.size()==n+2 && trace.events.back().input.event.kind==E::Cancel);
        CHECK(trace.events.back().input.id==primary && trace.events.back().input.event.pointer==11);
        pen(app,A::Up,p,q,0,11,false);
        CHECK(trace.events.size()==n+2 && host.tools().radius_px==9 && app.diameter()==18);
        CHECK(doc.target()==old && !doc.drawing() && !doc.undo_depth());
    }
    CHECK(host.layout().exclusive && trace.dpi==192 && trace.body==host.layout().body);
}

void refused_route() {
    Trace trace;
    App app(with_panels(trace,1));
    click_action(app,dock::Open);
    const auto& host=*app.dock();
    const auto button=app.bounds(local_key(app,primary));
    const auto paper=app.workbench()->layout().visible;
    const auto initial=app.session().document().target();
    for (auto rejection:{E::Down,E::Move,E::Up}) {
        trace.refuse=rejection;
        trace.events.clear();
        mouse(app,A::Down,x(button),y(button));
        mouse(app,A::Update,x(button),y(button)+1);
        CHECK(app.mouse_captured() && host.captured());
        if (rejection!=E::Up) {
            CHECK(host.tools().radius_px==6 && trace.events.back().input.event.kind==E::Cancel);
            CHECK(contains(app.paint(),u8"操作を中止しました"));
        }
        pen(app,A::Down,x(paper),y(paper),800);
        CHECK(!app.workbench()->captured());
        mouse(app,A::Up,x(paper),y(paper),false);
        CHECK(!app.mouse_captured() && !host.captured() && host.tools().radius_px==6);
        CHECK(trace.events.size()==(rejection==E::Down ? 2u : 3u));
        CHECK(trace.events.back().input.event.kind==(rejection==E::Up ? E::Up : E::Cancel));
    }
    trace.refuse=E::Activate;
    send(app,live_invoke(app),"invalid");
    trace.refuse.reset();
    trace.radius=0;
    send(app,live_invoke(app),"invalid");
    CHECK(app.diameter()==12 && host.tools().radius_px==6);
    CHECK(app.session().document().target()==initial && !app.unsaved());
}

void closed_opener_during_stroke() {
    App app;
    const auto& work=*app.workbench();
    geometry::Retained display(app.layout().client);
    display.apply(app.paint());
    const auto menu=app.bounds(HelpMenu);
    const auto opener=app.bounds(dock::Open);
    CHECK(menu.visible() && opener.y==0);
    // A UI refresh may still be queued when a pen jumps straight to paper.
    mouse(app,A::Update,x(menu),y(menu),false);
    const auto paper=work.layout().visible;
    pen(app,A::Down,x(paper),y(paper),650);
    CHECK(work.inking());
    display.apply(app.paint());
    display.compare(app);
    const auto before=work.counters();
    for (int i=1;i<32;++i) {
        pen(app,A::Update,x(paper)+i,y(paper),900);
        const auto f=app.paint();
        CHECK(f.foreground.empty() && f.background.empty() && f.images.size()==1);
        display.apply(f);
    }
    CHECK(before.builds==work.counters().builds && before.measurements==work.counters().measurements);
    pen(app,A::Up,x(paper)+32,y(paper),0,11,false);
    display.apply(app.paint());
    display.compare(app);
    CHECK(!app.dock()->state().open && app.session().document().undo_depth()==1);
}

void pen_fast_path_and_edges() {
    for (int dpi:{96,192}) {
        Trace trace;
        auto services=with_panels(trace,2);
        int measurements=0;
        services.measure=[&](View s,int em) {
            ++measurements;
            int w=0;
            for (auto c:s) if ((c&192)!=128) w+=c<128 ? (em+1)/2 : em;
            return w;
        };
        App app(services);
        const int scale=dpi/96;
        app.resize({1200*scale,780*scale,dpi});
        const auto& host=*app.dock();
        const auto& work=*app.workbench();
        const auto& doc=app.session().document();
        app.key({Key::D,true});
        geometry::Retained display(app.layout().client);
        display.apply(app.paint());
        const auto state=host.state();
        const auto button=app.bounds(local_key(app,primary));
        const auto paper=work.layout().visible;
        const auto px=x(paper)-56, py=y(paper);
        const auto before=work.counters();
        const auto renders=trace.renders;
        const auto metrics=measurements;
        pen(app,A::Down,px,py,0);
        CHECK(work.inking() && !doc.drawing() && !host.captured());
        CHECK(std::ranges::none_of(app.damage(),&Rect::visible));
        mouse(app,A::Down,x(button),y(button));
        app.key({Key::D,true});
        CHECK(work.inking() && state==host.state() && !host.captured());
        for (int i=0;i<96;++i) {
            pen(app,A::Update,px+i,py+i%5,512+i*4);
            CHECK(doc.drawing() && work.inking() && !app.poll());
            const auto damage=app.damage();
            const auto patch=app.paint();
            CHECK(patch.foreground.empty() && patch.background.empty() && patch.images.size()==1);
            CHECK(damage[0]==patch.images[0].bounds && damage[0].width<64 && damage[0].height<64);
            for (std::size_t j=1;j<damage.size();++j) CHECK(!damage[j].visible());
            display.apply(patch);
        }
        const auto after=work.counters();
        CHECK(after.ink_packets==before.ink_packets+97 && before.builds==after.builds);
        CHECK(before.full_frames==after.full_frames && before.ui_pixels==after.ui_pixels);
        CHECK(before.thumbnails==after.thumbnails && before.symbols==after.symbols);
        CHECK(renders==trace.renders && measurements==metrics && trace.events.empty());
        pen(app,A::Up,x(button),y(button),0,11,false);
        CHECK(doc.undo_depth()==1 && state==host.state() && !work.captured());
        const auto release=app.damage();
        CHECK(std::ranges::any_of(release,[&](const auto& b){return b==host.layout().strip;}));
        display.apply(app.paint());
        CHECK(trace.renders==renders+1 && work.counters().full_frames==before.full_frames);
        display.compare(app);
        const auto saved=copy(app);

        // Crossing either edge of the grip from the canvas cannot initiate a
        // resize. Thirty independent contacts for each physical offset.
        const auto grip=host.layout().grip;
        CHECK(grip.width==8*scale);
        for (const int dx:{-1,0,1,7,10}) {
            for (int i=0;i<30;++i) {
                pen(app,A::Down,px,py,0);
                pen(app,A::Update,grip.x+dx*scale,grip.y+25*scale+i,512);
                pen(app,A::Update,x(button),y(button),512);
                pen(app,A::Cancel,x(button),y(button),0,11,false);
                CHECK(host.state()==state && !host.captured() && !work.captured());
            }
        }
        CHECK(trace.events.empty() && doc.undo_depth()==1 && copy(app)==saved);

        const auto drag=[&](int delta,bool cancel) {
            mouse(app,A::Down,x(grip),y(grip));
            CHECK(host.mouse_captured() && !work.captured());
            mouse(app,A::Update,x(grip)+delta,y(grip));
            CHECK(host.state()==state && work.layout().visible==paper);
            if (cancel) app.key({Key::Escape});
            mouse(app,A::Up,x(grip)+delta,y(grip),false);
            CHECK(!app.mouse_captured() && !doc.drawing());
        };
        for (int j=0;j<30;++j) {
            drag((j%2 ? 5 : -5)*scale,false);
            CHECK(host.state()==state);
        }
        drag(-40*scale,true);
        drag(-1800*scale,false);
        CHECK(host.state()==state);
        drag(-40*scale,false);
        CHECK(host.state().width_dip==360 && host.layout().body.width==360*scale);
        CHECK(app.focus()==dock::Grip && app.layout().paper==work.layout().paper);
        app.key({Key::Right});
        CHECK(host.state().width_dip==352);
        app.key({Key::Enter});
        CHECK(host.state()==state && trace.events.empty());
        CHECK(copy(app)==saved && doc.undo_depth()==1 && !doc.redo_depth());

        // A host resize during a dry contact is deferred until its real end.
        const auto prev=app.layout().client;
        pen(app,A::Down,px,py,0);
        app.resize({320*scale,600*scale,dpi});
        CHECK(app.layout().client==prev && !host.layout().exclusive && work.inking());
        pen(app,A::Up,px,py,0,11,false);
        CHECK(!work.inking() && host.layout().exclusive && host.state()==state);
        CHECK(app.layout().client.width==320*scale && doc.undo_depth()==1);
    }
}

void numbered_and_stale() {
    Trace t;
    App app(with_panels(t,2));
    const auto& host=*app.dock();
    const auto& work=*app.workbench();
    const auto& doc=app.session().document();
    click_action(app,dock::Open);
    app.paint();
    auto op=live_invoke(app);
    for (auto id:{std::uint64_t{0},std::uint64_t{6},std::uint64_t{47},std::uint64_t{4294967296}}) {
        auto bad=op;
        bad["id"]=id;
        send(app,bad,"invalid");
    }
    auto bad=op;
    bad["operation"]="test.visibility";
    send(app,bad,"invalid");
    bad=op;
    bad["panel"]="color";
    send(app,bad,"stale");
    CHECK(t.events.empty());
    const auto button=app.bounds(local_key(app,primary));
    const auto paper=work.layout().visible;
    const auto packet=[&](A edge,Rect rect,unsigned contact,unsigned sequence=1,
                          unsigned pointer=11,unsigned connection=3) {
        app.pointer({S::Pen,pointer,edge,x(rect),y(rect),true,edge!=A::Up,650,true,
                     {connection,contact,sequence}},{99,1});
    };
    packet(A::Down,button,1);
    packet(A::Down,paper,2,1,12);
    packet(A::Up,button,1,1);
    CHECK(host.captured() && t.events.size()==1);
    packet(A::Up,button,1,2);
    CHECK(!host.captured() && t.events.size()==2);
    packet(A::Down,paper,1);
    packet(A::Down,paper,2,1,12);
    CHECK(!work.captured() && !doc.drawing());
    packet(A::Down,paper,3);
    packet(A::Down,button,4);
    CHECK(work.inking() && !host.captured());
    packet(A::Cancel,paper,3,2);
    packet(A::Down,button,4);
    packet(A::Down,button,3);
    CHECK(!host.captured() && !work.captured() && !doc.drawing() && !doc.undo_depth());
    packet(A::Down,button,5);
    CHECK(host.captured());
    packet(A::Disconnect,button,0,0,15,2);
    CHECK(host.captured());
    packet(A::Disconnect,button,0,0,15);
    CHECK(!host.captured() && t.events.back().input.event.kind==E::Cancel);
    CHECK(t.events.back().input.event.pointer==11);

    const auto prior=doc.target();
    op=live_invoke(app);
    packet(A::Down,button,1,1,11,4);
    CHECK(host.captured() && t.workspace->apply({ux::Edit::Create,prior}).committed);
    const auto live=doc.target();
    CHECK(live!=prior);
    packet(A::Up,button,1,2,11,4);
    CHECK(!host.captured() && t.events.back().input.event.kind==E::Cancel);
    CHECK(t.events.back().input.expected==prior && t.events.back().live==live);
    CHECK(doc.target()==live && app.diameter()==18 && host.tools().radius_px==9);
    send(app,op,"stale");
    CHECK(app.unsaved() && doc.layers().layer_count()==3);
    const auto count=t.events.size();
    CHECK(t.workspace->apply({ux::Edit::Select,live,1}).committed);
    packet(A::Down,button,2,1,11,4);
    packet(A::Up,button,2,2,11,4);
    CHECK(!host.captured() && t.events.size()==count);
    send(app,live_invoke(app));
    CHECK(t.events.size()==count+1 && t.events.back().input.expected==doc.target());
}

void focus_and_modal_planes() {
    Trace trace;
    App app(with_panels(trace,1));
    const auto& host=*app.dock();
    const auto& doc=app.session().document();
    const auto initial=doc.target();
    const auto opener=app.bounds(dock::Open);
    const auto focus=app.focus();
    mouse(app,A::Down,x(opener),y(opener));
    mouse(app,A::Up,0,0,false);
    CHECK(!host.state().open && app.focus()==focus && !host.captured());
    app.key({Key::D,true});
    app.key({Key::D,true,false,true});
    app.key({Key::D,true,false,false,false});
    CHECK(host.state().open && host.focus()==dock::tab(dock::Kind::Brush));
    app.key({Key::Tab});
    CHECK(app.focus()==local_key(app,primary));
    app.key({Key::Tab});
    CHECK(app.focus()==local_key(app,visibility));
    app.key({Key::Tab});
    CHECK(app.focus()==dock::Grip);
    app.key({Key::Tab,false,true});
    CHECK(app.focus()==local_key(app,visibility));
    app.key({Key::F6,false,true});
    app.key({Key::Space});
    app.key({Key::Space,false,false,true});
    app.key({Key::Space,false,false,false,false});
    CHECK(trace.events.size()==1 && trace.events.front().input.event.kind==E::Activate);
    CHECK(trace.events.front().input.id==primary && app.diameter()==18);
    CHECK(app.session().workspace().tool()==C::Brush && doc.target()==initial);
    const auto token=live_invoke(app);
    app.key({Key::F10});
    CHECK(app.focus()==FileMenu);
    app.key({Key::Enter});
    CHECK(app.page()==Page::File && !app.bounds(dock::Close).visible());
    send(app,token,"busy");
    app.key({Key::D,true});
    CHECK(app.page()==Page::File && host.state().open);
    app.key({Key::Escape});
    app.key({Key::S,true});
    CHECK(app.picker()==Format::Slpj && app.actions().empty());
    send(app,command(app,"dock.reset"),"busy");
    app.picked({});
    app.key({Key::F8});
    CHECK(app.editing() && !app.bounds(dock::Close).visible());
    send(app,token,"busy");
    app.key({Key::Escape});
    CHECK(!app.editing() && host.state().open);
    app.key({Key::P});
    CHECK(app.practicing() && !app.bounds(dock::Close).visible());
    send(app,command(app,"dock.reset"),"busy");
    app.key({Key::Escape});
    CHECK(!app.practicing() && trace.events.size()==1 && doc.target()==initial);
    app.key({Key::F6,true});
    CHECK(app.focus()==dock::tab(dock::Kind::Brush));
    app.key({Key::F6,true});
    CHECK(!host.focus() && app.focus()==app.workbench()->focus());
    app.key({Key::D,true});
    CHECK(!host.state().open && app.focus()==app.workbench()->focus());
}

void reopening_and_size_limits() {
    Trace trace;
    App app(with_panels(trace));
    const auto& host=*app.dock();
    const auto guide=assistant::parse(app.dock_json(R"({"version":1,"op":"dock.describe"})"));
    send(app,command(app,"dock.open"));
    for (const auto& example:guide.at("when_brush_is_available_and_open").list()) send(app,example);
    const auto opener=[&]() {
        const auto frame=app.paint();
        const auto r=app.bounds(dock::Open);
        for (const auto& d:frame.foreground)
            if (d.op==surface::Op::Text && geometry::inside(r,d.bounds)) return d.text;
        return Text{};
    };
    click_action(app,dock::tab(dock::Kind::Layers));
    const auto area=app.bounds(dock::tab(dock::Kind::Layers));
    for (int i=0;i<10;++i) {
        click_action(app,dock::Close);
        CHECK(opener().find(u8"レイヤー")!=Text::npos);
        click_action(app,dock::Open);
        CHECK(host.state().active==dock::Kind::Layers && app.bounds(dock::tab(dock::Kind::Layers))==area);
    }
    click_action(app,dock::tab(dock::Kind::Brush));
    CHECK(app.workbench()->find(C::Size));
    app.key({Key::F10});
    CHECK(app.focus()==FileMenu);
    click_action(app,local_key(app,primary));
    CHECK(app.diameter()==18 && app.page()==Page::None && !app.workbench()->pending());
    for (int i=1;i<=32;++i) {
        trace.radius=i;
        send(app,live_invoke(app));
        CHECK(app.diameter()==i*2 && host.tools().radius_px==i);
        CHECK(app.workbench()->find(C::Size)->value==i*2);
    }
    trace.radius=36;
    const auto unsupported=send(app,live_invoke(app));
    CHECK(!unsupported.at("message").str().empty() && host.tools().radius_px==36);
    CHECK(!unsupported.at("radius_applied").flag() && unsupported.at("ink_radius_px").as_int()==32);
    CHECK(app.diameter()==64 && contains(app.paint(),u8"原稿の半径"));
    click_action(app,workbench::FoldBrush);
    CHECK(!app.workbench()->find(C::Size));
    trace.radius=18;
    click_action(app,local_key(app,primary));
    CHECK(app.diameter()==36);
    trace.radius=9;
    send(app,live_invoke(app));
    CHECK(app.diameter()==36 && host.tools().radius_px==9);
    CHECK(!app.unsaved() && app.session().document().target()==Target{1,0,1});
    app.resize({320,600,96});
    CHECK(host.layout().exclusive && !app.layout().paper.visible());
    trace.radius=10;
    const auto applied=send(app,live_invoke(app));
    CHECK(applied.at("radius_applied").flag() && applied.at("ink_radius_px").as_int()==10);
    CHECK(app.diameter()==20 && host.tools().radius_px==10);
}

void live_empty_state() {
    Trace trace;
    App app(with_panels(trace,0));
    const auto& host=*app.dock();
    click_action(app,dock::Open);
    CHECK(contains(app.paint(),u8"レイヤー 1"));
    app.key({Key::N,true,true});
    CHECK(contains(app.paint(),u8"レイヤー 2"));
    click_action(app,Size8);
    CHECK(contains(app.paint(),u8"ブラシ半径 4 px"));
    click_action(app,workbench::Tone+5);
    const auto frame=app.paint();
    CHECK(contains(frame,u8"濃度 50%"));
    const auto model=inspect(app);
    CHECK(model.at("target").at("layer").u64()==2 && model.at("panels").list().empty());
    CHECK(!trace.renders && trace.events.empty());
    auto select=command(app,"dock.select");
    select["panel"]="brush";
    send(app,select,"invalid");
    click_action(app,dock::Reset);
    CHECK(!host.state().open && host.tools().radius_px==4 && app.workbench()->density()==50);
}
} // namespace

int main() {
    try {
        default_app();
        narrow_geometry_and_tabs();
        opener_boundary();
        retained_updates();
        constrained_width();
        shared_tools_and_routes();
        layout_recovery();
        capture_and_cancellation();
        refused_route();
        closed_opener_during_stroke();
        pen_fast_path_and_edges();
        numbered_and_stale();
        focus_and_modal_planes();
        reopening_and_size_limits();
        live_empty_state();
    } catch (const std::exception& e) {
        std::cerr<<e.what()<<'\n';
        return 1;
    } catch (const assistant::Failure& error) {
        std::cerr<<error.message<<'\n';
        return 1;
    }
}
