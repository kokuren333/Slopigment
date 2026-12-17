// SPDX-License-Identifier: Apache-2.0
#include "product/gui/probe.hpp"
#include "product/gui/studio_actions.hpp"
#include "test_support.hpp"
#include "product/slpj/fixture.hpp"
#include "product/generation/api.hpp"
#include "product/gui/export.hpp"
#include <chrono>
#include <thread>
#include <iostream>
#include <set>
using namespace slopigment::studio;
using namespace gui;
using namespace gui::probe;
namespace {
constexpr Route bad[]{{"a","one","",Undo},{"a","two","",Redo}};
constexpr Route duplicate[]{{"a","one","",Undo},{"b","two","",Undo}};
constexpr Route wrong[]{{"a","brush.set","radius",Size2,0}};
static_assert(!valid_routes(bad) && !valid_routes(duplicate) && !valid_routes(wrong));
static_assert(std::to_array(sizes) == std::array{2,4,8,12,20,36});
static_assert(!valid_routes(std::array{Route{"a","layer.opacity","opacity",Opacity50,65536}}));
static_assert(!valid_routes(std::array{Route{"a","one","key",0,1,"brush"}}));
static_assert(!valid_routes(std::array{Route{"a","one","",0,1}}));
static_assert(!valid_routes(std::array{Route{"a","one","",0,{}, {}, Access::Unsupported}}));
static_assert(!valid_routes(std::array{Route{"a","","",0}}));
static_assert(!valid_routes(std::array{local("")}));
static_assert(!complete_commands(std::array{local("one",FileMenu)}));
static_assert(!button_route(0) && !button_route(CommandEnd) && !button_route(Row+1));
static_assert(!studio_route(0,{ux::Part::Select,1}) && !studio_route(Row,{ux::Part::Select,0}));
static_assert(!assistant_id(aw::Command{}) && !assistant_id(aw::Command(999)));
static_assert(history_shortcut({Key::Z,true})==Undo && history_shortcut({Key::Z,true,true})==Redo);
static_assert(history_shortcut({Key::Y,true})==Redo && !history_shortcut({Key::Z}));
static_assert(!history_shortcut({Key::Z,true,false,false,false}));

void contracts(bool print) {
    // The stable names and public button aliases are part of the interface.
    constexpr std::string_view names[]{
        "fileMenu","editMenu","layerMenu","viewMenu","aiMenu","helpMenu",
        "size2","size4","size8","size12","size20","size36","trialStart","draft","undo","redo",
        "save","export","close","pixelPanels","layerNew","visibility","lock","opacity25","opacity50",
        "opacity75","opacity100","previous","next","back","settings","model","effort","fullLayer",
        "center","topic1","topic2","topic3","applySettings","field","line","applyText","confirm",
        "discard","saveClose","writePsd","replace","trialReset","trialDefault","trialAccept",
        "reloadModels","openFile","saveCopy","applyInk","saveAs","png","importFile","switchDocument",
        "shareMenu","shareStart","shareCopy","shareStop","shareReview","shareReject","shareAccept",
        "mcpMenu","mcpView","mcpPropose"
    };
    static_assert(std::size(names)==CommandEnd-FileMenu);
    CHECK(valid_routes(routes) && complete_commands(routes));
    auto altered=std::to_array(routes);
    for (auto& r:altered) if (r.button) {
        const auto saved=r;
        r.button=0;
        CHECK(!complete_commands(altered));
        r=saved;
    }
    for (Id id=FileMenu; id<CommandEnd; ++id) {
        CHECK(button_route(id)->source=="preview."+std::string(names[id-FileMenu]));
        CHECK(source_route(button_route(id)->source)==button_route(id));
    }
    CHECK(button_route(Row)->source=="preview.layerSelect");
    constexpr int opacity[]{16384,32768,49151,65535};
    for (Id i=0; i<4; ++i) CHECK(opacity_value(Opacity25+i)==opacity[i]);
    CHECK(opacity_value(Lock)==-1 && opacity_value(Previous)==-1);
    constexpr Id panel[]{Field,202,Line,204,Full,Center,Models,Efforts,ApplyText,Back,SendNow,212,
        control(C::Cancel),Previous,Next,control(C::Compare),control(C::Reject),control(C::Accept),
        219,220,221,222,223,224,225,226,227,228,229,230,231,232,233,234,235,236,237,238,239,240,241,242};
    static_assert(std::size(panel)==panel_routes.size());
    for (Id i=0; i<std::size(panel); ++i) CHECK(assistant_id(aw::Command(i+1))==panel[i]);
    for (auto name:{"","layers","prompt","scope","send","progress","cancel","accept","reject",
                    "compare","recover","results","unknown"}) CHECK(!direct_control(name));
    for (auto name:{"","compare","reject","recover","send","accept","unknown"}) CHECK(!logical_key(name));
    std::set<std::string_view> sources;
    visit_routes([&](const Route& r) {
        CHECK(sources.insert(r.source).second);
        if (!print) return;
        std::cout<<r.source<<'\t'<<access_name(r.access)<<'\t'<<r.operation<<'\t'<<r.path<<'\t';
        if (r.number) std::cout<<*r.number;
        else if (!r.text.empty()) std::cout<<'"'<<r.text<<'"';
        else std::cout<<"null";
        std::cout<<'\n';
    });
}
// No image files or provider. Freeze a real accepted layer, including a hole
// over a manual stroke, and a sub-8-bit color at the lower right edge.
slpj::Buffer color_source() {
    integration::Session s(91,41,33);
    const auto& doc = s.document();
    slpj::test::stroke(s,20,16,50123);
    CHECK(generation::accept(s,{doc.target(),19,16,
        {3,1,{255,0,0,128, 0,0,255,0, 51,153,204,87}}}).committed);
    CHECK(s.set_locked(doc.target(),true)==Verdict::Ready);
    CHECK(s.select_layer(doc.target(),2)==Verdict::Ready);
    CHECK(s.set_opacity(doc.target(),53515)==Verdict::Ready);
    generation::set_paint(s,{{1,19,37,41}});
    slpj::test::stroke(s,40,32,65535);
    CHECK(generation::layer_pixel(doc,2,40,32)==color::Rgba16{1,19,37,41});
    CHECK(generation::layer_pixel(doc,2,20,16)==color::Rgba16{});
    CHECK(generation::layer_pixel(doc,1,20,16).a==50123);
    return slpj::test::saved(doc);
}
void hex(slpj::Bytes bytes) {
    constexpr auto digits="0123456789abcdef";
    for (const auto b:bytes) std::cout<<digits[b>>4]<<digits[b&15];
}

// Cross the actual picker/worker boundary without granting paths to the RPC process.
void project_trace(bool color) {
    slpj::Buffer input;
    if (color) input = color_source();
    else {
        std::string line;
        CHECK(std::getline(std::cin,line) && line.size()<=65536);
        input = slpj::test::unhex(line);
    }
    slpj::Buffer output;
    Services services;
    services.files.read=[&](const auto&,std::size_t) { return input; };
    services.files.version=[&](const auto&) { return projectui::Stamp{input.size(),{}}; };
    services.files.write=[&](const auto&,auto version,auto data,auto previous) {
        if (!version || !std::ranges::equal(input,previous)) return false;
        output.assign(data.begin(),data.end());
        return true;
    };
    App app(services);
    const auto wait=[&] {
        const auto end=std::chrono::steady_clock::now()+std::chrono::seconds(5);
        while (app.poll()) {
            CHECK(std::chrono::steady_clock::now()<end);
            std::this_thread::yield();
        }
    };
    app.key({Key::O,true});
    app.picked("sample.slpj");
    wait();
    const auto& doc=app.session().document();
    CHECK(app.project_id()==71 && slpj::test::saved(doc)==input && doc.locked(1));
    const auto& layout=app.workbench()->layout();
    const int u=x(layout.visible), v=y(layout.visible);
    const auto point=layout.pixel_at(u,v);
    CHECK(point);
    pen(app,A::Down,u,v,437);
    pen(app,A::Up,u,v,0,11,false);
    app.key({Key::Z,true});
    CHECK(slpj::test::saved(doc)==input);
    app.key({Key::Y,true});
    app.key({Key::S,true});
    wait();
    CHECK(!app.unsaved() && output!=input && slpj::test::saved(doc)==output);
    std::cout<<point->x<<' '<<point->y<<' ';
    hex(output);
    if (color) {
        std::cout << ' ';
        hex(input);
        std::cout << ' ';
        hex(encode_png(doc));
        for (int y=0; y<doc.layers().height(); ++y) for (int x=0; x<doc.layers().width(); ++x) {
            const auto p = generation::composite(doc,x,y);
            std::cout << ' ' << p.r << ' ' << p.g << ' ' << p.b << ' ' << p.a;
        }
    }
    std::cout<<'\n';
}

void sample(int diameter, Id button) {
    App app;
    app.paint();
    const auto& doc=app.session().document();
    const auto& layout=app.workbench()->layout();
    CHECK(app.bounds(button).visible());
    click(app,button);
    CHECK(app.diameter()==diameter);
    const int u=x(layout.visible), v=y(layout.visible);
    const auto pos=layout.pixel_at(u,v);
    CHECK(pos);
    pen(app,A::Down,u,v,1024);
    pen(app,A::Up,u,v,0,11,false);
    CHECK(doc.undo_depth()==1);
    const auto pixels=[&] {
        std::array<int,41*41> out{};
        int i=0;
        for(int dy=-20;dy<=20;++dy)
            for(int dx=-20;dx<=20;++dx)
                out[i++]=doc.layers().sample_gray(pos->x+dx,pos->y+dy);
        return out;
    };
    const auto ink=pixels();
    CHECK(ink[840] < 65535);
    app.key({Key::Z,true});
    for(auto px:pixels()) CHECK(px==65535);
    app.key({Key::Y,true});
    CHECK(pixels()==ink);
    std::cout<<diameter;
    for(auto px:ink) std::cout<<' '<<px;
    std::cout<<'\n';
}

void stabilized_line(int strength) {
    App app;
    app.paint();
    click(app,workbench::Actual);
    click(app,Size2);
    const auto& w=*app.workbench();
    const auto track=w.find(workbench::Stabilization)->track;
    CHECK(track.width>100);
    const int knob=track.x+((track.width-1)*strength+50)/100;
    mouse(app,A::Down,track.x,y(track));
    mouse(app,A::Up,knob,y(track),false);
    const auto& doc=app.session().document();
    CHECK(w.stabilization()==strength && !app.unsaved() && !doc.undo_depth());
    const auto& layout=w.layout();
    CHECK(layout.paper.width==App::width && layout.paper.height==App::height);
    const int u=x(layout.visible)-16, v=y(layout.visible)-8;
    const auto origin=layout.pixel_at(u,v);
    CHECK(origin);
    // Slow alternating tips, a lift in pressure, a second segment, and
    // an end point which needs the last full-pressure sample.
    pen(app,A::Down,u+3,v+8,512);
    for (int i=0;i<12;++i)
        pen(app,A::Update,u+5+2*i,v+(i%2 ? 5 : 10),i==6 ? 0 : i==11 ? 1024 : 600);
    pen(app,A::Up,u+27,v+5,0,11,false);
    CHECK(doc.undo_depth()==1 && w.stabilization()==strength);
    std::cout<<strength;
    for(int dy=0;dy<16;++dy)
        for(int dx=0;dx<32;++dx)
            std::cout<<' '<<doc.layers().sample_gray(origin->x+dx,origin->y+dy);
    std::cout<<'\n';
}
}
void action_tests();
void workflow_trace();
int main(int argc,char** argv) {
    try {
        const std::string_view mode=argc==2 ? argv[1] : "";
        if (argc==1 || mode=="--routes") contracts(argc==2);
        else if (mode=="--project" || mode=="--project-color") project_trace(mode=="--project-color");
        else if (mode=="--actions") action_tests();
        else if (mode=="--workflow") workflow_trace();
        else if (mode=="--stabilization")
            for (int amount:{0,50,100}) stabilized_line(amount);
        else if (mode=="--samples")
            for (auto id:{Size2,Size4,Size8,Size12,Size20,Size36}) sample(sizes[id-Size2],id);
        else return 2;
    } catch (const std::exception& e) {
        std::cerr<<e.what()<<'\n';
        return 1;
    }
}
