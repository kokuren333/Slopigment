// SPDX-License-Identifier: Apache-2.0
#include "product/gui/probe.hpp"
#include "product/gui/diagnostics.hpp"
#include "product/gui/export.hpp"
#include "product/slpj/fixture.hpp"
#include "product/workbench/module.hpp"
#include <algorithm>
#include <chrono>
#include <iostream>
#include <thread>
#include <utility>

namespace {
using namespace slopigment;
using namespace studio;
using namespace gui;
using namespace probe;
namespace fs = std::filesystem;
using slpj::test::saved;
using projectui::read_file;
using projectui::write_file;
using projectui::inspect;
using projectui::Buffer;
using AI = aw::Command;
Buffer read(const Path& path) { return read_file(path,project::default_byte_limit); }
bool enabled(const App& app, Id id) {
    for (const auto& item : app.actions()) if (item.action.id==id) return item.action.enabled;
    return false;
}

constexpr LayerId bottom = 0x100000025ULL, top = 5, last = bottom+41;

void settle(App& app) {
    const auto end = std::chrono::steady_clock::now()+std::chrono::seconds(15);
    while (app.saving() || app.reading()) {
        CHECK(std::chrono::steady_clock::now()<end);
        app.poll();
        std::this_thread::yield();
    }
}

auto fixture() {
    const LayerModel::InitialLayer layers[] = {
        {{bottom,false,31234},"試験"},{{top,true,65222},"試験"}
    };
    core::RasterSnapshot raster(257,257,layers,top,last,600);
    raster.lock_layer(bottom);
    // All 65,536 alpha values, a hidden locked layer and a clipped edge tile.
    for (int i=0;i<16;++i) {
        Canvas::Tile tile;
        for (std::size_t j=0;j<tile.size();++j) tile[j]=std::uint16_t(i*tile.size()+j);
        raster.insert_tile(bottom,i%4,i/4,tile);
    }
    Canvas::Tile edge{1};
    raster.insert_tile(top,4,4,edge);
    return saved(raster,2);
}

void open(App& app, const Path& path) {
    app.key({Key::O,true});
    CHECK(app.picker()==Format::Open && !app.saving());
    app.picked(path);
    CHECK(app.reading() && app.page()==Page::Reading);
    settle(app);
}

void roundtrip(const Path& dir) {
    const auto source = dir/u8"線.SlPj";
    const auto bytes = fixture();
    CHECK(write_file(source,{},bytes,{}));
    App app;
    open(app,source);
    CHECK(app.page()==Page::None && !app.unsaved() && app.project_id()==2 && app.project_path()==source);
    CHECK(app.workbench() && &app.workbench()->session()==&app.session());
    const auto& doc=app.session().document();
    CHECK(doc.target().document==3 && doc.target().layer==top && doc.dpi()==600);
    CHECK(doc.layers().last_layer_id()==last && doc.locked(bottom) && !doc.layers().layer_at(1).visible);
    CHECK(saved(doc,2)==bytes && !doc.undo_depth());
    CHECK(contains(app.paint(true),u8"試験"));
    CHECK(checked_label("ok")==u8"ok" && checked_label(gui::bytes(u8"名\u202e称")).empty());
    click(app,FileMenu);
    click(app,Export);
    CHECK(app.page()==Page::Export && !enabled(app,WritePsd) && contains(app.paint(true),u8"32 bit"));
    app.key({Key::Escape});
    CHECK(!app.unsaved() && saved(doc,2)==bytes);
    auto r=app.layout().paper;
    pen(app,A::Down,x(r),y(r),0);
    app.key({Key::S,true});
    CHECK(!app.saving() && !app.picker() && !doc.drawing());
    pen(app,A::Update,x(r),y(r),437);
    pen(app,A::Up,x(r),y(r),0,11,false);
    const auto edit = saved(doc,2);
    CHECK(edit!=bytes && app.unsaved() && doc.undo_depth()==1);
    app.key({Key::Z,true});
    CHECK(saved(doc,2)==bytes && doc.redo_depth()==1);
    app.key({Key::Y,true});
    CHECK(saved(doc,2)==edit);
    app.key({Key::S,true});
    CHECK(app.saving() && !app.picker());
    settle(app);
    CHECK(read_file(source,project::default_byte_limit)==edit && !app.unsaved());
    open(app,source);
    const auto& fresh=app.session().document();
    CHECK(fresh.target().document==4 && saved(fresh,app.project_id())==edit);
    CHECK(!fresh.undo_depth() && !fresh.redo_depth());
    app.key({Key::N,true,true});
    CHECK(fresh.target().layer==last+1 && app.unsaved());
}


void preservation(const Path& dir) {
    const auto source=dir/"before.slpj", other=dir/"other.slpj", bad=dir/"bad.slpj";
    const auto bytes=fixture();
    CHECK(write_file(source,{},bytes,{}) && write_file(other,{},bytes,{}));
    bool failing=false;
    Services services;
    services.files.write=[&](const Path& file,auto version,auto buffer,auto previous) {
        return !failing && write_file(file,version,buffer,previous);
    };
    App app(services);
    open(app,source);
    click(app,app.layout().paper);
    const auto* session=&app.session();
    const auto target=session->document().target();
    const auto before=saved(session->document(),2);
    CHECK(before!=bytes);
    auto intact=[&] {
        CHECK(!app.exiting() && app.page()==Page::None && !app.picker() && !app.workbench()->pending());
        CHECK(&app.session()==session && app.project_path()==source && app.project_id()==2 && app.unsaved());
        CHECK(session->document().target()==target && session->document().undo_depth()==1);
        CHECK(saved(session->document(),2)==before && read(source)==bytes);
    };
    app.key({Key::O,true});
    app.picked({});
    intact();
    app.key({Key::S,true,true});
    CHECK(app.picker()==Format::Slpj);
    app.picked({});
    intact();
    app.key({Key::O,true});
    app.picked(other);
    app.key({Key::Escape});
    settle(app);
    intact();
    open(app,other);
    CHECK(app.page()==Page::Switch && app.focus()==Back);
    app.key({Key::Enter});
    intact();
    open(app,dir/"missing.slpj");
    intact();
    auto crc=bytes;
    crc.back()^=1;
    auto future=bytes;
    future[4]=77;
    project::Project color{1,1,72,1,1,88,{{1,true,65535,"hidden RGB",{8,0,0,0}}}};
    Buffer rgba;
    CHECK(project::encode(color,rgba)==project::Error::None);
    const LayerModel::InitialLayer ink[] = {{{1}}};
    const auto too_large=saved(core::RasterSnapshot(4097,4096,ink,1,1));
    const Buffer short_file{1};
    const std::pair<const Buffer*,View> cases[] = {
        {&short_file,u8"途中"}, {&crc,u8"検査値"}, {&future,u8"版には対応"},
        {&too_large,u8"読み込み上限"}, {&rgba,u8"正確に復元"}
    };
    for (const auto& [input,problem] : cases) {
        const auto& rejected = *input;
        CHECK(write_file(bad,inspect(bad),rejected,{}));
        open(app,bad);
        intact();
        app.paint(true);
        CHECK(app.status().find(problem)!=View::npos);
        app.key({Key::S,true,true});
        app.picked(bad);
        CHECK(app.page()==Page::Overwrite && app.focus()==Back);
        click(app,Replace);
        settle(app);
        CHECK(read(bad)==rejected);
        intact();
    }
    failing=true;
    app.key({Key::S,true});
    settle(app);
    intact();
    app.key({Key::S,true,true});
    app.picked(dir/"failed.slpj");
    settle(app);
    CHECK(!fs::exists(dir/"failed.slpj"));
    intact();
    app.close_requested();
    click(app,SaveClose);
    settle(app);
    intact();
    failing=false;
    // Changes between picking, confirmation and publication cannot silently
    // replace a different destination. Even a forged matching stamp on the
    // bound file must fail its byte comparison.
    app.key({Key::S,true,true});
    app.picked(other);
    CHECK(app.page()==Page::Overwrite);
    CHECK(write_file(other,inspect(other),Buffer{7},bytes));
    click(app,Replace);
    settle(app);
    CHECK(read(other)==Buffer{7});
    intact();
    const auto stamp=*inspect(source);
    CHECK(write_file(source,stamp,crc,bytes));
    fs::last_write_time(source,stamp.modified);
    CHECK(inspect(source)==stamp);
    app.key({Key::S,true});
    settle(app);
    CHECK(read(source)==crc && app.unsaved() && &app.session()==session);
    CHECK(write_file(source,inspect(source),bytes,crc));
    intact();

    const auto name=dir/u8"複製";
    const auto copy_path=dir/u8"複製.slpj";
    click(app,FileMenu);
    click(app,SaveAs);
    CHECK(app.picker()==Format::Slpj);
    app.picked(name);
    CHECK(app.saving());
    app.key({Key::O,true});
    CHECK(!app.picker());
    click(app,app.layout().paper);
    CHECK(session->document().target()!=target);
    settle(app);
    CHECK(read(copy_path)==before && read(source)==bytes && app.unsaved() && app.project_path()==copy_path);
    app.key({Key::S,true});
    settle(app);
    CHECK(read(copy_path)==saved(session->document(),2) && !app.unsaved());
    CHECK(!projectui::publish(source,inspect(source),[&](const auto& stage) {
        return write_file(stage,{},before,{}) && write_file(source,inspect(source),Buffer{42},bytes);
    }));
    CHECK(read(source)==Buffer{42});
}

void interchange(const Path& dir) {
    constexpr int w=67,h=65;
    std::vector<std::uint16_t> gray(w*h,65535);
    gray.front()=1;
    gray.back()=23456;
    const auto png=dir/"gray.png", psd_path=dir/"black.psd", color_path=dir/"color.psd";
    const auto png_bytes=encode_png(gray,w,h);
    CHECK(write_file(png,{},png_bytes,{}));
    std::vector<psd::Rgba8> a(w*h), b(w*h);
    a.back().a=137;
    b.front().a=201;
    psd::Layer layers[]={{u8"隠し",0,0,w,h,a,false,73},{u8"線",0,0,w,h,b,true,247}};
    layers[0].id=413;
    layers[1].id=23;
    const auto raw=psd::write_psd({w,h,layers});
    CHECK(write_file(psd_path,{},raw,{}));
    a.front().r=1; // invisible, fully transparent, still not representable
    const auto color=psd::write_psd({w,h,layers});
    CHECK(write_file(color_path,{},color,{}));

    App app;
    open(app,png);
    CHECK(app.page()==Page::Inspect && enabled(app,ImportFile));
    click(app,ImportFile);
    settle(app);
    CHECK(app.page()==Page::None && app.unsaved() && !app.project_id() && app.project_path().empty());
    const auto& image=app.session().document();
    CHECK(image.target()==Target{2,0,1} && !image.undo_depth());
    CHECK(image.layers().canvas(1).alpha(0,0)==65534 && image.layers().canvas(1).alpha(w-1,h-1)==65535-23456);
    CHECK(aw::same(app.canvas_bounds(),{0,0,w,h}) && image.layers().name(1).empty());
    click(app,FileMenu);
    click(app,WritePng);
    app.picked(dir/"view.png");
    settle(app);
    CHECK(read_png(read(dir/"view.png")).gray==gray && app.unsaved() && read(png)==png_bytes);
    open(app,color_path);
    CHECK(app.page()==Page::Inspect && app.opened()->writable() && !enabled(app,ImportFile));
    click(app,ImportFile);
    CHECK(app.page()==Page::Inspect && &image==&app.session().document());
    app.key({Key::Escape});
    open(app,psd_path);
    CHECK(enabled(app,ImportFile));
    click(app,ImportFile);
    settle(app);
    CHECK(app.page()==Page::Switch && app.focus()==Back);
    click(app,SwitchDocument);
    CHECK(app.page()==Page::None && app.unsaved() && !app.project_id() && app.project_path().empty());
    const auto& doc=app.session().document();
    CHECK(doc.target()==Target{3,0,23} && doc.layers().last_layer_id()==413);
    CHECK(!doc.layers().layer_at(1).visible && doc.layers().layer_at(1).opacity==73*257);
    CHECK(doc.layers().name(413)=="隠し" && doc.layers().canvas(413).alpha(w-1,h-1)==137*257);
    CHECK(doc.layers().name(23)=="線" && doc.layers().canvas(23).alpha(0,0)==201*257);
    app.key({Key::S,true});
    CHECK(app.picker()==Format::Slpj);
    const auto native=dir/"from-psd.slpj";
    app.picked(native);
    settle(app);
    CHECK(app.project_id() && app.project_id()!=3 && !app.unsaved());
    const auto data=saved(doc,app.project_id());
    CHECK(read(native)==data && read(psd_path)==raw && read(color_path)==color);
    click(app,FileMenu);
    click(app,Export);
    click(app,WritePsd);
    app.picked(dir/"view.psd");
    settle(app);
    const auto round=psd::read_psd(read(dir/"view.psd"));
    CHECK(round.can_rewrite() && round.width()==w && round.height()==h);
    CHECK(std::ranges::equal(round.layers(),psd::read_psd(raw).layers()));
    open(app,native);
    CHECK(saved(app.session().document(),app.project_id())==data && !app.unsaved());
}

api::RequestId request(App& app) {
    app.key({Key::F8});
    CHECK(app.editing() && app.text(u8"試験"));
    app.key({Key::Enter,true});
    CHECK(app.page()==Page::Consent && app.focus()==Back);
    for (int i=0;i<10 && enabled(app,Next);++i) click(app,Next);
    click(app,AI::Send);
    CHECK(app.running() && app.page()==Page::None);
    return app.running();
}

void stale(const Path& dir) {
    const auto path=dir/"from-psd.slpj";
    App app;
    CHECK(app.set_catalog(offers()));
    const auto initial=app.session().document().target();
    const auto id=request(app);
    std::stop_token stop;
    auto packet=app.take_packet(&stop);
    CHECK(packet && packet->key.id==id && !stop.stop_requested());
    open(app,dir/"bad.slpj");
    CHECK(app.running()==id && !stop.stop_requested());
    open(app,path);
    CHECK(app.page()==Page::Switch && app.focus()==Back);
    app.key({Key::Escape});
    CHECK(app.running()==id && !stop.stop_requested() && app.input_text()==bytes(u8"試験"));
    open(app,path);
    app.resize({1024,620,96});
    click(app,SwitchDocument);
    CHECK(!app.running() && stop.stop_requested() && app.input_text().empty() && app.plan().instruction.empty());
    CHECK(app.assistant().studio()->controller().session()==&app.session());
    CHECK(&app.workbench()->session()==&app.session() && app.layout().client.width==1024);
    const auto current=app.session().document().target();
    CHECK(current!=initial && !app.progress(id,50));
    app.reply(id,initial,{},u8"old");
    app.failed(id);
    CHECK(app.assistant().answer().empty() && !app.unsaved());
    const auto fresh=request(app);
    CHECK(fresh!=id && app.take_packet());
    app.reply(id,initial,{},u8"old");
    app.reply(fresh,initial,{},u8"wrong target");
    app.failed(id);
    CHECK(app.running()==fresh && app.assistant().answer().empty());
    app.reply(fresh,current,{},u8"new");
    CHECK(!app.running() && app.assistant().answer()=="new");

    // A host that finishes *after* cancellation still cannot deliver to the
    // new session. The UI never waits on a provider during the swap.
    std::optional<aw::Reply> delayed, duplicate;
    bool cancelled=false;
    Services services;
    services.launch=[&](aw::Submission job) {
        delayed=aw::Reply{job.request().id,job.request().scope.target,"late",{}};
        return true;
    };
    services.cancel=[&](api::RequestId old) {
        cancelled=delayed && old==delayed->id;
        return cancelled;
    };
    services.poll=[&](aw::Reply& result) {
        if (!cancelled) return 0;
        if (duplicate) {
            result=std::move(*duplicate);
            duplicate.reset();
            return 1;
        }
        CHECK(delayed);
        if (delayed->advice=="late") duplicate=*delayed;
        result=std::move(*delayed);
        delayed.reset();
        return 1;
    };
    App worker(services);
    CHECK(worker.set_catalog(offers()));
    const auto in_flight=request(worker);
    CHECK(worker.poll() && delayed && delayed->id==in_flight);
    open(worker,path);
    CHECK(worker.page()==Page::Switch && !cancelled);
    click(worker,SwitchDocument);
    CHECK(cancelled && !worker.running() && !worker.poll() && !delayed);
    CHECK(worker.assistant().answer().empty() && !worker.unsaved() && !worker.take_packet());
    const auto second=request(worker);
    CHECK(worker.poll() && delayed && delayed->id==second && duplicate);
    delayed->advice="current";
    CHECK(worker.poll() && !duplicate && worker.running()==second && worker.assistant().answer().empty());
    CHECK(!worker.poll() && !worker.running() && worker.assistant().answer()=="current");
}

void rebind(const Path& dir) {
    bool fail=false;
    Services services;
    services.measure=[&](View, int) {
        if (std::exchange(fail,false)) throw std::runtime_error("font service");
        return 0;
    };
    App app(services);
    click(app,Size20);
    click(app,app.layout().paper);
    app.key({Key::F8});
    CHECK(app.editing() && app.text(u8"残す"));
    app.key({Key::Escape});
    const auto* previous=&app.session();
    const auto before=saved(previous->document());
    const auto path=dir/"from-psd.slpj";
    open(app,path);
    CHECK(app.page()==Page::Switch && app.focus()==Back);
    fail=true;
    click(app,SwitchDocument);
    CHECK(!fail && app.page()==Page::None && !app.workbench()->pending());
    CHECK(app.unsaved() && &app.session()==previous && previous->document().undo_depth()==1);
    CHECK(saved(previous->document())==before && app.input_text()==bytes(u8"残す"));
    app.key({Key::O,true});
    const auto token=app.workbench()->pending()->token;
    const auto epoch=app.workbench()->epoch();
    const auto down=[&](unsigned contact) {
        const auto r=app.layout().paper;
        app.pointer({input::Source::Pen,7,A::Down,x(r),y(r),true,true,512,true,{1,contact,1}});
    };
    down(12);
    app.picked(path);
    settle(app);
    click(app,SwitchDocument);
    CHECK(!app.unsaved() && app.diameter()==20 && app.input_text().empty() && app.workbench()->epoch()>epoch);
    down(12); // retransmission of a contact retired during the old picker
    CHECK(!app.session().document().drawing() && !app.workbench()->captured());
    down(13);
    CHECK(app.session().document().drawing());
    app.capture_lost();
    app.key({Key::S,true,true});
    CHECK(app.workbench()->pending() && app.workbench()->pending()->token>token);
    app.picked({});
    CHECK(!app.unsaved() && !app.workbench()->pending());
}

void standalone(const Path& dir) {
    App app({},Presentation::Standalone);
    open(app,dir/"gray.png");
    CHECK(enabled(app,ImportFile));
    click(app,ImportFile);
    settle(app);
    const auto& doc=app.session().document();
    CHECK(!app.workbench() && app.unsaved() && doc.layers().width()==67 && app.pixels().size()==67*65);
    const auto pixels=copy(app);
    app.resize({800,456,96});
    click(app,app.layout().paper);
    CHECK(doc.undo_depth()==1 && pixels!=copy(app));
    app.key({Key::Z,true});
    CHECK(!doc.undo_depth() && pixels==copy(app));
    app.key({Key::S,true,true});
    CHECK(app.picker()==Format::Slpj);
    app.picked(dir/"solo.slpj");
    settle(app);
    CHECK(!app.unsaved() && app.project_id());
    open(app,dir/"solo.slpj");
    CHECK(!app.unsaved() && copy(app)==pixels && !app.session().document().redo_depth());
}

void cancel_and_continue(const Path& dir) {
    for (auto view : {Presentation::Studio,Presentation::Standalone}) {
        App app({},view);
        click(app,app.layout().paper);
        const auto* original=&app.session();
        for (const auto* file : {"before.slpj","gray.png"}) {
            app.key({Key::O,true});
            app.picked(dir/file);
            app.key({Key::Escape});
            CHECK(app.reading() && app.page()==Page::None);
            click(app,FileMenu);
            CHECK(app.page()==Page::File && !enabled(app,OpenFile));
            settle(app);
            app.paint();
            CHECK(app.page()==Page::File && enabled(app,OpenFile) && enabled(app,SaveAs));
            CHECK(&app.session()==original && app.unsaved() && original->document().undo_depth()==1);
            app.key({Key::Escape});
        }
    }
}

// Opt-in timing only. Reuse the public stroke probe with a dense loaded
// project and a real background save. No thresholds depend on the machine.
void benchmark_save(const Path& dir) {
    using Clock = std::chrono::steady_clock;
    const auto ms=[](auto from) {
        return std::chrono::duration<double,std::milli>(Clock::now()-from).count();
    };
    const auto path=dir/"dense.slpj";
    const auto original=[] {
        const LayerModel::InitialLayer ink[] = {{{bottom,false}},{{top,true}}};
        core::RasterSnapshot raster(1920,1080,ink,top,last);
        for (auto id : {bottom,top}) for (int row=0;row<17;++row) {
            Canvas::Tile tile{};
            std::fill_n(tile.begin(),64*(row==16 ? 56 : 64),id==bottom ? 65534 : 8192);
            for (int col=0;col<30;++col) raster.insert_tile(id,col,row,tile);
        }
        return saved(raster);
    }();
    CHECK(write_file(path,{},original,{}));
    App app;
    auto start=Clock::now();
    open(app,path);
    app.paint(true);
    const auto ready=ms(start);
    CHECK(app.project_id()==71);
    start=Clock::now();
    app.key({Key::S,true});
    const auto capture=ms(start);
    CHECK(app.saving());
    const auto report=benchmark(app,[&](const Frame&) { app.poll(); });
    settle(app);
    const auto total=ms(start);
    CHECK(!report.empty() && app.unsaved() && read(path)==original);
    const auto edited=saved(app.session().document());
    CHECK(edited!=original);
    start=Clock::now();
    app.key({Key::S,true});
    settle(app);
    const auto save=ms(start);
    CHECK(!app.unsaved() && read(path)==edited);
    open(app,path);
    CHECK(saved(app.session().document())==edited);
    std::cout<<"bytes="<<original.size()<<" open_first_frame_ms="<<ready
             <<" capture_ms="<<capture<<" save_and_strokes_ms="<<total<<" save_ms="<<save<<'\n'<<report;
}
}

int main(int argc,char** argv) try {
    const Path dir = "slpj-workbench-fixture";
    CHECK(fs::create_directory(dir));
    struct Clean {
        Path dir;
        ~Clean() { std::error_code ec; fs::remove_all(dir,ec); }
    } clean{dir};
    if (argc==2 && std::string_view(argv[1])=="--bench-save") {
        benchmark_save(dir);
        return 0;
    }
    CHECK(argc==1);
    roundtrip(dir);
    preservation(dir);
    interchange(dir);
    standalone(dir);
    cancel_and_continue(dir);
    stale(dir);
    rebind(dir);
} catch (const std::exception& e) { std::cerr<<e.what()<<'\n'; return 1; }
