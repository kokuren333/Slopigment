// SPDX-License-Identifier: Apache-2.0
#include "check.hpp"
#include <climits>

namespace slopigment::studio::workbench::tests {
namespace {
constexpr V small{1080,710,96}, large{2880,1822,192};

void screens() {
    // Reproduce fallback fonts wider than the old 89-DIP label.
    for (auto v:{small,V{1440,900,120},V{1920,1200,144},large}) {
        Session doc(11,320,180,{v});
        Services fonts;
        fonts.measure=[](View t,int em){return t==u8"Slopigment" ? em*8 : em;};
        Workspace ui(doc,fonts);
        ui.resize(v);
        const auto frame=ui.paint(true);
        CHECK(has(frame,u8"Slopigment"));
        for(const auto& d:frame.foreground) if(d.text==u8"Slopigment") {
            CHECK(end(d.bounds)<ui.bounds(gui::FileMenu).x);
            CHECK(d.bounds.width==8*d.bounds.height);
        }
    }
    Session s(9,320,180,{small});
    Workspace ui(s);
    int count=0;
    auto check=[&] {
        geometry(ui);
        if (ui.layout().brushes.visible() && !ui.menu()) {
            const auto* stabilizer=ui.find(Stabilization);
            CHECK(stabilizer && stabilizer->area==Area::Brushes && stabilizer->track.visible());
            CHECK(stabilizer->minimum==0 && stabilizer->maximum==100);
            CHECK(stabilizer->label==u8"手ぶれ補正" && has(ui.paint(true),u8"手ぶれ補正"));
        }
        ++count;
    };
    for (V v:{small,large,V{2880,1822,144},V{1080,710,120},V{1080,710,144},
              V{1080,710,192},V{1680,960,120},V{1920,1080,144},V{1920,1080,192},
              V{1280,800,96},V{1440,900,110},V{856,576,96},V{800,440,96},
              V{799,460,192},V{650,380,120},V{611,325,60},V{480,320,96},V{320,280,96},V{1,1,96}}) {
        ui.resize(v);
        check();
        const auto old=ui.layout();
        if (v==small || v==large) {
            CHECK(old.dpi==v.dpi && old.view.width*10>=v.width*6);
            CHECK(old.menu.height+old.context.height<=old.px(73));
            CHECK(old.rail.width<=old.px(46));
            CHECK(old.visible==old.paper && old.window==old.map && old.map.visible());
            for (Id id:{Id(gui::Size2),Id(gui::Size36),Id(Tone),Id(Tone+11),control(C::Color),
                        control(C::Hand),control(C::Picker),Id(Opacity),Id(gui::NewLayer),Id(gui::Row)})
                CHECK(ui.bounds(id).visible());
        }
        if (ui.find(C::LeftHand)) {
            CHECK(click(ui,C::LeftHand).verdict==Verdict::Ready);
            CHECK(s.workspace().left_handed());
            const auto mirror=ui.layout();
            CHECK(mirror.view.x==v.width-end(old.view) && mirror.rail.x==v.width-end(old.rail));
            check();
            click(ui,C::LeftHand);
            CHECK(ui.layout().view==old.view);
        }
        if (ui.find(C::Assistant)) {
            const auto before=s.document().target();
            click(ui,C::Assistant);
            CHECK(ui.layout().view==old.view && ui.layout().paper==old.paper);
            CHECK(s.workspace().phase()==desktop::Phase::Idle && !s.workspace().scope());
            CHECK(s.document().target()==before && !ui.pending());
            check();
            ui.key({Key::F8});
            CHECK(ui.layout().assistant==old.assistant);
        }
        if (ui.find(FoldBrush)) {
            click(ui,FoldBrush);
            CHECK(!ui.bounds(gui::Size2).visible() && ui.layout().view.width>old.view.width);
            check();
            click(ui,FoldInspector);
            CHECK(!ui.layout().inspector.visible());
            check();
            click(ui,FoldBrush);
            click(ui,FoldInspector);
        }
        if (ui.find(FoldNavigator)) {
            click(ui,FoldNavigator);
            CHECK(!ui.layout().map.visible() && !ui.find(C::Navigator));
            check();
            click(ui,FoldNavigator);
        }
        if (ui.find(C::Panels) && ui.find(C::Panels)->action.enabled) {
            ui.key({Key::Tab});
            CHECK(!ui.layout().inspector.visible() && !ui.layout().brushes.visible());
            check();
            ui.key({Key::Tab});
            CHECK(ui.layout().paper==old.paper);
        }
        if (ui.find(gui::FileMenu)) {
            for (Id id:{gui::FileMenu,gui::EditMenu,gui::LayerMenu,gui::ViewMenu,gui::HelpMenu}) {
                click(ui,id);
                CHECK(ui.layout().popup.visible());
                check();
                ui.key({Key::Escape});
                CHECK(!ui.layout().popup.visible() && ui.focus()==id);
            }
        }
    }
    for (int dpi=72;dpi<=192;++dpi) {
        const auto px=[&](int d){return (d*dpi+95)/96;};
        ui.resize({px(856+(dpi%5)*78),px(576+(dpi%7)*41),dpi});
        check();
        if (dpi%4==1) {ui.key({Key::F8});check();ui.key({Key::F8});}
    }
    for (const auto screen:{small,large}) {
        Services config;
        config.high_contrast=true;
        config.handled={gui::Save,gui::Export,gui::Practice,gui::FreeText,gui::Settings,gui::Quit};
        config.title=Text(800,u8'A');
        Session hc(32,1001,1999,{screen});
        Workspace high(hc,config);
        auto verify=[&] {geometry(high);++count;};
        verify();
        for (auto c:{gui::FileMenu,gui::EditMenu,gui::LayerMenu,gui::ViewMenu,gui::HelpMenu}) {
            high.command(c);
            verify();
            high.key({Key::Escape});
        }
        high.key({Key::F8});
        verify();
        click(high,C::LeftHand);
        verify();
        click(high,C::Hand);
        verify();
        click(high,C::Picker);
        verify();
        click(high,C::Eraser);
        verify();
    }
    std::cout<<count<<" layouts, controls, edges, glyphs, contrast and UTF-8 boxes checked\n";
}

void navigation() {
    Session s(7,1920,1080,{small});
    Workspace ui(s);
    const auto first=ui.layout();
    CHECK(first.pixel_at(x(first.paper),y(first.paper)));
    CHECK(!first.pixel_at(end(first.paper),y(first.paper)));
    const int ax=x(first.paper)+100,ay=y(first.paper)+55;
    const auto center=first.pixel_at(ax,ay);
    ui.wheel(4,ax,ay);
    const auto larger=ui.layout();
    const auto after=larger.pixel_at(ax,ay);
    CHECK(after && center && std::abs(center->x-after->x)<=1 && std::abs(center->y-after->y)<=1);
    CHECK(larger.window.width<larger.map.width && larger.window.height<larger.map.height);
    CHECK(inside(larger.map,larger.window));
    const auto map=larger.map;
    click(ui,C::Navigator);
    const auto centered=ui.layout();
    CHECK(std::abs(x(centered.window)-x(map))<=1);
    const int grip_x=centered.window.x+3,grip_y=centered.window.y+3;
    ui.route({E::Down,grip_x,grip_y,9});
    CHECK(ui.layout().paper==centered.paper);
    ui.route({E::Move,grip_x+3,grip_y+4,9});
    CHECK(std::abs(ui.layout().window.x-centered.window.x-3)<=1);
    CHECK(std::abs(ui.layout().window.y-centered.window.y-4)<=1);
    ui.route({E::Cancel,0,0,9});
    CHECK(ui.layout().paper==centered.paper);
    ui.route({E::Down,x(map),y(map),8});
    ui.route({E::Move,map.x+1,base(map)-2,8});
    CHECK(ui.layout().window.x==map.x && base(ui.layout().window)==base(map));
    ui.route({E::Cancel,0,0,8});
    CHECK(ui.layout().paper==centered.paper);
    ui.route({E::Down,map.x+1,map.y+1,8});
    ui.route({E::Up,map.x+1,map.y+1,8});
    CHECK(ui.layout().window.x==map.x && ui.layout().window.y==map.y);
    CHECK(!s.document().undo_depth());
    click(ui,Fit);
    ui.key({Key::E});
    ui.key({Key::Space});
    CHECK(s.workspace().tool()==C::Hand);
    const int a=x(first.paper), b=y(first.paper);
    ui.route({E::Down,a,b,42});
    ui.route({E::Move,a-25,b+30,42});
    ui.key({Key::Space,false,false,false,false});
    ui.route({E::Up,a-33,b+37,42});
    CHECK(s.workspace().tool()==C::Eraser && ui.layout().paper.x==first.paper.x-33);
    CHECK(ui.layout().paper.y==first.paper.y+37 && !s.document().undo_depth());
    click(ui,Actual);
    CHECK(ui.zoom()==1.);
    click(ui,Fit);
    CHECK(ui.layout().paper==first.paper);
    click(ui,C::Hand);
    ui.route({E::Down,a,b,1});
    ui.route({E::Move,INT_MAX,INT_MIN,1});
    CHECK(ui.layout().visible.visible());
    ui.focus_lost();
    CHECK(ui.layout().paper==first.paper && !ui.captured());
}

void layers() {
    Session s(2,240,135,{small});
    Workspace ui(s);
    const auto& doc=s.document();
    const auto& stack=doc.layers();
    CHECK(!ui.find({Part::Eye,0}) && !ui.find({Part::Select,0}));
    const auto old=ui.epoch();
    CHECK(click(ui,Part::Create).committed);
    CHECK(ui.activate(gui::Row,old).verdict==Verdict::Stale);
    const auto two=doc.target().layer;
    CHECK(two==2 && ui.find({Part::Select,two})->checked);
    CHECK(click(ui,{Part::Eye,1}).committed && !stack.layer_at(1).visible && doc.target().layer==two);
    CHECK(click(ui,{Part::Lock,1}).committed && doc.locked(1) && doc.target().layer==two);
    CHECK(ui.activate({Part::Eye,(LayerId{1}<<32)+1}).verdict==Verdict::Invalid);
    click(ui,{Part::Select,1});
    const auto p=ui.layout().paper;
    pen(ui,A::Down,x(p),y(p));pen(ui,A::Up,x(p),y(p));
    CHECK(stack.layer_count()==3 && !doc.drawing() && !doc.undo_depth());
    click(ui,{Part::Eye,1});
    click(ui,{Part::Lock,1});
    const auto before=doc.target();
    const auto b=ui.bounds(Opacity);
    const auto track=ui.find(Opacity)->track;
    ui.route({E::Down,b.x,y(b),1});
    ui.route({E::Move,INT_MAX,y(b),1});
    ui.route({E::Move,INT_MIN,y(b),1});
    CHECK(ui.find(Opacity)->value==0 && doc.target()==before && stack.layer_at(1).opacity==65535);
    ui.route({E::Up,end(b),y(b),1});
    CHECK(doc.target()==before && !ui.captured());
    ui.route({E::Down,end(track)-1,y(b),1});
    CHECK(ui.route({E::Up,track.x,y(b),1}).committed);
    CHECK(stack.layer_at(1).opacity==0 && doc.check(doc.target())==Verdict::Invalid);
    ui.key({Key::Right});
    CHECK(ui.find(Opacity)->value==655 && stack.layer_at(1).opacity==0);
    ui.key({Key::Escape});
    CHECK(ui.find(Opacity)->value==0);
    ui.key({Key::End});
    ui.key({Key::Enter});
    CHECK(stack.layer_at(1).opacity==65535);
    CHECK(click(ui,C::Layers).request==desktop::Action::ChooseLayer);
    click(ui,gui::Opacity50);
    CHECK(stack.layer_at(1).opacity==32768);
    for (int i=0;i<17;++i) ui.key({Key::N,true,true});
    CHECK(stack.selected_id()==19 && stack.layer_count()==20);
    CHECK(ui.find({Part::Select,19}) && ui.find(PageDown));
    geometry(ui);
    CHECK(ui.command(gui::Next).invoked==Part::PageDown);
    CHECK(ui.command(gui::Previous).invoked==Part::PageUp);
    while (ui.find(PageDown)->action.enabled) click(ui,PageDown);
    CHECK(ui.find({Part::Select,1}) && stack.selected_id()==19);
    click(ui,{Part::Lock,1});
    CHECK(stack.selected_id()==19 && doc.locked(1));
    click(ui,{Part::Select,1});
    CHECK(stack.selected_id()==1);
    geometry(ui);
    const auto eye=ui.find({Part::Eye,1})->action.bounds;
    ui.route({E::Down,x(eye),y(eye),2});
    CHECK(ui.activate(gui::NewLayer).verdict==Verdict::Busy);
    CHECK(s.create_layer(doc.target())==Verdict::Ready);
    const auto result=ui.route({E::Up,x(eye),y(eye),2});
    CHECK(result.verdict==Verdict::Stale && !ui.captured() && stack.layer_at(1).visible);
    CHECK(ui.find({Part::Select,20}));
    click(ui,PageDown);
    const auto mid=ui.find(gui::Row)->binding;
    click(ui,PageDown);
    click(ui,PageUp);
    CHECK(ui.find(gui::Row)->binding==mid);
}

void command_ports() {
    Session s(98,1920,1080,{small});
    Workspace ui(s);
    const auto& d=s.document();
    CHECK(&ui.session()==&s && ui.needs_paint());
    Retained out(ui.layout().client);
    out.apply(ui.paint());
    CHECK(!ui.needs_paint());
    const auto expected=d.target();
    CHECK(ui.apply({ux::Edit::Create,expected}).committed);
    CHECK(ui.apply({ux::Edit::Locked,expected,1,1}).verdict==Verdict::Stale);
    CHECK(!d.locked(1));
    const auto edit=ux::Command{ux::Edit::Opacity,d.target(),1,31157};
    CHECK(ui.apply(edit).committed && d.target().layer==2);
    CHECK(d.layers().layer_at(1).opacity==31157);
    CHECK(ui.apply({ux::Edit::Visible,d.target(),1,2}).verdict==Verdict::Invalid);
    CHECK(ui.key(desktop::Key::Eraser).invoked==C::Eraser);
    CHECK(ui.key(desktop::Key::Brush).invoked==C::Brush);
    CHECK(ui.key(desktop::Key::Hand).event.consumed && s.workspace().tool()==C::Hand);
    ui.key(desktop::Key::Hand,false);
    CHECK(s.workspace().tool()==C::Brush);
    const auto p=ui.layout().visible;
    out.apply(ui.paint());
    CHECK(!ui.needs_paint());
    pen(ui,A::Down,x(p),y(p));
    CHECK(ui.needs_paint() && ui.apply(edit).verdict==Verdict::Busy);
    pen(ui,A::Update,x(p)+42,y(p)-29);
    pen(ui,A::Up,x(p)+42,y(p)-29);
    out.apply(ui.paint());
    CHECK(!ui.needs_paint() && ui.idle() && ui.needs_paint());
    out.verify(ui);
    const auto old=ui.counters();
    auto hide=ui.apply({ux::Edit::Visible,d.target(),2,0});
    CHECK(hide.committed && hide.damage.right-hide.damage.left<1920/4);
    CHECK(!ui.find(gui::Undo)->action.enabled && ui.key(desktop::Key::Undo).verdict==Verdict::Invalid);
    out.verify(ui);
    auto show=ui.apply({ux::Edit::Visible,d.target(),2,1});
    CHECK(show.committed && show.damage.bottom-show.damage.top<1080/4);
    out.verify(ui);
    CHECK(ui.counters().source_pixels-old.source_pixels<1920u*1080u/4);
    const auto made=ui.counters().thumbnails;
    ui.key(desktop::Key::Panels);
    out.verify(ui);
    ui.key(desktop::Key::Panels);
    out.verify(ui);
    CHECK(ui.counters().thumbnails==made);
    CHECK(ui.key(desktop::Key::Undo).committed);
    CHECK(ui.key(desktop::Key::Redo).committed);
    ui.key(desktop::Key::Escape);
    ui.key(desktop::Key::Next);
    CHECK(ui.focus()==gui::FileMenu);
    ui.key(desktop::Key::Activate);
    CHECK(ui.layout().popup.visible() && ui.apply(edit).verdict==Verdict::Busy);
    ui.key(desktop::Key::Escape);
    ui.key(desktop::Key::Previous);
    CHECK(ui.focus()==control(C::Canvas));
    CHECK(ui.key(desktop::Key::Compare).verdict==Verdict::Invalid);
    CHECK(ui.command(static_cast<gui::Command>(FoldBrush)).verdict==Verdict::Invalid);
    CHECK(!ui.pending() && !ui.find(gui::Save));
    // An edit done by a different command path may extend the visible ink.
    CHECK(s.mapped_ink({Event::Begin,4,{4,4,65535,true}},{4}).verdict==Verdict::Ready);
    CHECK(s.mapped_ink({Event::End,4,{}},{}).committed);
    ui.sync({Bounds{0,0,9,9}});
    out.verify(ui);
    CHECK(ui.activate({Part::Eye,2}).committed);
    out.verify(ui);
    ui.sync();
    out.compare(ui);
}

void menus() {
    Session s(12,320,180,{small});
    Services services;
    services.handled={gui::Save,gui::Export,gui::Practice,gui::FreeText,gui::Settings};
    Workspace ui(s,services);
    Retained out(ui.layout().client);
    out.verify(ui);
    ui.key({Key::F10});
    CHECK(ui.focus()==gui::FileMenu);
    ui.key({Key::Right});
    ui.key({Key::Down});
    CHECK(ui.focus()==control(C::Brush));
    ui.key({Key::Tab});
    CHECK(ui.focus()==control(C::Eraser));
    out.verify(ui);
    CHECK(ui.key({Key::Enter}).invoked==C::Eraser && s.workspace().tool()==C::Eraser);
    out.verify(ui);
    click(ui,gui::FileMenu);
    CHECK(ui.find(gui::Save) && ui.find(gui::Export));
    const auto before=s.document().target();
    const auto p=ui.layout().paper;
    ui.key({Key::N,true,true});
    ui.wheel(1);
    CHECK(s.document().target()==before && ui.layout().paper==p);
    pen(ui,A::Down,x(p),y(p)); pen(ui,A::Up,x(p),y(p));
    CHECK(ui.focus()==gui::FileMenu && !ui.layout().popup.visible() && !s.document().undo_depth());
    out.verify(ui);
    click(ui,gui::FileMenu);
    out.verify(ui);
    click(ui,DocumentInfo);
    out.verify(ui);
    click(ui,gui::Back);
    CHECK(ui.focus()==gui::FileMenu);
    out.verify(ui);
    ui.key({Key::S,true});
    CHECK(ui.pending() && ui.pending()->command==gui::Save && ui.pending()->target==before && ui.items().empty());
    const auto token=ui.pending()->token;
    CHECK(!ui.complete(token+1) && ui.pending());
    ui.key({Key::B});
    ui.key({Key::Escape});
    pen(ui,A::Down,x(p),y(p));pen(ui,A::Up,x(p),y(p));
    pen(ui,A::Down,x(p),y(p),1024,19,true,{10,1,1});
    CHECK(s.document().target()==before && s.workspace().tool()==C::Eraser && ui.pending());
    CHECK(ui.complete(token) && !ui.pending() && !ui.complete(token));
    pen(ui,A::Down,x(p),y(p),1024,19,true,{10,1,1});
    CHECK(!ui.captured());
    CHECK(ui.command(gui::AiMenu).invoked==C::Assistant);
    CHECK(ui.find(gui::FreeText) && ui.find(gui::Settings));
    click(ui,gui::FreeText);
    CHECK(ui.pending() && ui.pending()->command==gui::FreeText);
    CHECK(!s.workspace().scope() && s.proposals().phase()==integration::Phase::Idle);
    CHECK(ui.complete(ui.pending()->token) && !ui.pending());
    CHECK(ui.command(gui::SendNow).verdict==Verdict::Invalid && !ui.pending());
    CHECK(ui.activate(control(C::Accept)).verdict==Verdict::Invalid);
    ui.key({Key::F8});
    ui.key({Key::P});
    CHECK(ui.pending() && ui.pending()->command==gui::Practice);
    CHECK(ui.complete(ui.pending()->token));
    ui.key({Key::B});
    reach(ui,Tone+4);
    CHECK(ui.key({Key::Enter}).event.invoke==Tone+4 && ui.density()==60);
    ui.key({Key::X});
    CHECK(ui.density()==100);
    reach(ui,control(C::Size));
    ui.key({Key::Right});
    CHECK(ui.find(C::Size)->value==14 && ui.diameter()==12);
    ui.key({Key::Enter});
    CHECK(ui.diameter()==14);
    out.verify(ui);
}
} // namespace

void ink();
void raster();
void measure();
void cases(std::string_view which) {
    CHECK(which.empty() || which=="ink" || which=="raster" || which=="interaction" || which=="geometry" || which=="--measure");
    if (which.empty() || which=="ink") ink();
    if (which=="--measure") measure();
    if (which.empty() || which=="raster") raster();
    if (which.empty() || which=="interaction") { navigation(); layers(); command_ports(); menus(); }
    if (which.empty() || which=="geometry") screens();
}
} // namespace slopigment::studio::workbench::tests

int main(int argc,char** argv) {
    try { slopigment::studio::workbench::tests::cases(argc>1?argv[1]:""); }
    catch (const std::exception& e) { std::cerr<<e.what()<<'\n'; return 1; }
}
