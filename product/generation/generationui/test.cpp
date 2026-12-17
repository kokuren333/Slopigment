// SPDX-License-Identifier: Apache-2.0
#include "product/generation/generationui/diagnostic.hpp"
#include "product/gui/diagnostics.hpp"
#include "product/gui/export.hpp"
#include "product/panels/host/host.hpp"
#include "product/workbench/tests/check.hpp"
#include "test_support.hpp"
#include <atomic>
#include <chrono>
#include <fstream>
#include <iostream>
#include <set>
#include <thread>

#ifdef NDEBUG
#error image_generationui requires active Release checks
#endif

void color_raster_tests();

namespace {
using namespace slopigment;
using namespace slopigment::studio;
using namespace gui;
using namespace gui::probe;
using AI=aw::Command;
namespace gen=generation;
namespace wb=workbench;
namespace wt=workbench::tests;

bool enabled(const App& app,AI c) {
    const auto id=assistant_id(c);
    for (const auto& item:app.actions()) if (item.action.id==id) {
        CHECK(item.route && item.route->source==panel_routes[Id(c)-1].source);
        CHECK(app.bounds(id)==item.action.bounds && item.action.bounds.visible());
        return item.action.enabled;
    }
    return false;
}

void invoke(App& app,AI c) {
    CHECK(enabled(app,c));
    click(app,c);
}

template<class Predicate>
void until(Predicate done) {
    const auto timeout=std::chrono::steady_clock::now()+std::chrono::seconds(5);
    while (!done()) {
        CHECK(std::chrono::steady_clock::now()<timeout);
        std::this_thread::yield();
    }
}

void drain(App& app) { until([&] { return !app.poll(); }); }

// CTest runs in the build tree. Only remove a directory created by this run.
struct ExportFiles {
    const Path dir="generationui-exports-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    ExportFiles() { CHECK(std::filesystem::create_directory(dir)); }
    ~ExportFiles() { std::error_code ec; std::filesystem::remove_all(dir,ec); }
    ExportFiles(const ExportFiles&)=delete;
    ExportFiles& operator=(const ExportFiles&)=delete;

    std::vector<std::uint8_t> save(App& app,Format format,const Path& name) const {
        const auto& doc=app.session().document();
        const auto target=doc.target();
        const auto history=doc.undo_depth();
        CHECK(app.picker()==format && !app.exiting());
        const auto path=dir/name;
        app.picked(path);
        CHECK(app.saving());
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(30);
        while (app.poll()) {
            CHECK(std::chrono::steady_clock::now()<deadline);
            std::this_thread::yield();
        }
        CHECK(!app.saving() && doc.target()==target && doc.undo_depth()==history);
        std::ifstream stream(path,std::ios::binary);
        CHECK(stream && std::filesystem::is_regular_file(path));
        std::vector<std::uint8_t> data(static_cast<std::size_t>(std::filesystem::file_size(path)));
        CHECK(stream.read(reinterpret_cast<char*>(data.data()),std::streamsize(data.size())));
        return data;
    }
};

std::uint32_t rgb(color::Rgba16 pixel) {
    const auto v=color::to_srgb8(pixel);
    return std::uint32_t(v.r)<<16 | std::uint32_t(v.g)<<8 | v.b;
}

// Read the actual presented bitmap. The diagnostic readback alone cannot
// detect a desaturated raster, clipped damage or a stale retained surface.
std::uint32_t visible(const Frame& frame,const wb::Layout& view,int x,int y) {
    CHECK(view.paper.width==view.document_width && view.paper.height==view.document_height);
    const int u=x+view.paper.x, v=y+view.paper.y;
    CHECK(view.visible.contains(u,v));
    for (const auto& b:frame.images) if (b.bounds.contains(u,v)) {
        CHECK(wt::inside(view.visible,b.bounds) && !b.stride && b.pixels.size()==wt::area(b.bounds));
        return b.pixels[std::size_t(v-b.bounds.y)*b.bounds.width+(u-b.bounds.x)];
    }
    throw std::runtime_error("missing canvas update");
}

void actual(App& app) {
    click(app,wb::Actual);
    CHECK(app.workbench()->layout().paper.width==App::width);
    app.paint();
}

void draft(App& app) {
    app.paint();
    CHECK(app.set_catalog(offers()));
    app.key({Key::F8});
    invoke(app,AI::Generate);
    CHECK(app.text(u8"図形"));
}

void review(App& app) {
    CHECK(app.editing() && enabled(app,AI::Check));
    app.key({Key::Enter,true});
    CHECK(app.page()==Page::Consent && app.focus()==Back && !app.running());
    CHECK(!app.take_packet() && !app.take_submission() && !app.assistant().review());
    CHECK(app.assistant().image_review());
    CHECK(contains(app.paint(),u8"画像生成"));
    while (enabled(app,AI::Later)) {
        CHECK(!enabled(app,AI::Send));
        invoke(app,AI::Later);
    }
    CHECK(enabled(app,AI::Send));
}

void send(App& app) {
    const auto id=app.assistant().id();
    invoke(app,AI::Send);
    CHECK(app.page()==Page::None && app.running()==id && !app.take_packet() && !app.take_submission());
}

void host_diagnostic() {
    Services services;
    services.generate=offline_image;
    App app(std::move(services));
    CHECK(studio_self_test(app)==0);
    app.key({Key::F8});
    CHECK(app.text(u8"線を確認"));
    app.key({Key::Enter,true});
    CHECK(app.editing() && !app.poll() && !app.running());
    app.key({Key::Escape});
    CHECK(image_self_test(app));
    const auto frame=app.paint(true);
    const auto p=app.layout().paper;
    const int u=p.x+(959*p.width+p.width/2)/App::width;
    const int v=p.y+(539*p.height+p.height/2)/App::height;
    const auto found=std::ranges::find_if(frame.images,[&](const auto& b){return b.bounds.contains(u,v);});
    CHECK(found!=frame.images.end());
    const auto r=found->bounds;
    const auto px=found->pixels[std::size_t(v-r.y)*r.width+(u-r.x)];
    CHECK((px>>16)==255 && (px&255)<255 && (px&255)==((px>>8)&255));
}

// Use the same opt-in service as the window, including its real catalog
// and local generator. Keep an ink-only dock open across the format change.
void local_demo() {
    auto service=simulated_generation();
    CHECK(service.images_only && service.generate && service.offers);
    CHECK(!service.models && !service.discover && !service.launch && !service.review &&
          !service.poll && !service.cancel && !service.assistant_error);
    App app(std::move(service));
    const auto& doc=app.session().document();
    const auto target=doc.target();
    app.resize({1500,900,96});
    app.paint();
    constexpr color::Rgba16 red{65535,0,0,65535};
    const auto local=[](const dockui::Item& item){ return item.local!=0; };
#ifdef SLOPIGMENT_LIVEPAINT
    CHECK(app.dock());
#endif
    if (app.dock()) {
        click(app,dockui::Open);
        click(app,dockui::tab(dockui::Kind::Color));
        const auto items=app.dock()->items();
        const auto sv=std::ranges::find(items,"dock.color.sv",&dockui::Item::operation);
        CHECK(sv!=items.end() && sv->action.enabled);
        const auto r=sv->action.bounds;
        mouse(app,A::Down,r.x,r.y);
        mouse(app,A::Update,r.x+r.width-1,r.y);
        mouse(app,A::Up,r.x+r.width-1,r.y,false);
        CHECK(app.dock()->tools().foreground==red);
        click(app,dockui::tab(dockui::Kind::Layers));
        CHECK(app.dock()->state().active==dockui::Kind::Layers &&
              std::ranges::any_of(app.dock()->items(),local));
    }
    actual(app);
    app.key({Key::F8});
    drain(app);
    CHECK(app.editing() && app.assistant().image_mode() && enabled(app,AI::Generate));
    CHECK(!enabled(app,AI::Consult) && !enabled(app,AI::Edit) &&
          !enabled(app,AI::Correct) && !enabled(app,AI::Points));
    CHECK(contains(app.paint(),u8"端末内の模擬処理"));
    CHECK(app.text(u8"端末内で試す"));
    review(app);
    CHECK(app.assistant().image_review()->request.model=="local-sample");
    CHECK(!app.assistant().image_review()->request.transparent);
    CHECK(contains(app.paint(),u8"同意し実行"));
    send(app);
    drain(app);
    app.key({Key::F8});
    const auto opaque=app.paint();
    CHECK(opaque.images.size()==2 && contains(opaque,u8"不透明") &&
          opaque.images[1].pixels.front()==0xf5f5f5);
    invoke(app,AI::ImageReject);
    CHECK(doc.target()==target && !doc.undo_depth() && !app.unsaved());
    app.key({Key::F8});
    invoke(app,AI::Model);
    invoke(app,AI::Transparent);
    review(app);
    CHECK(app.assistant().image_review()->request.model=="local-test");
    send(app);
    drain(app);
    app.key({Key::F8});
    const auto frame=app.paint();
    CHECK(frame.images.size()==2 && contains(frame,u8"市松") && !app.unsaved());
    if (app.dock()) {
        const auto locked=app.dock_json(R"({"version":1,"op":"dock.inspect"})");
        CHECK(locked.find(R"("busy":true)")!=std::string::npos && locked.find(R"("invoke")")==std::string::npos);
        app.key({Key::D,true});
        CHECK(app.dock()->state().open && app.page()==Page::Results);
    }
    CHECK(!app.take_packet() && !app.take_submission() && doc.target()==target);
    app.key({Key::S,true});
    CHECK(!app.picker() && app.page()==Page::Results);
    const auto id=app.assistant().id();
    app.key({Key::Escape});
    app.paint();
    click(app,FileMenu);
    click(app,WritePng);
    {
        const ExportFiles files;
        const auto blank=read_png(files.save(app,Format::Png,"before.png"));
        CHECK(blank.width==App::width && blank.height==App::height && !app.unsaved());
        CHECK(std::ranges::all_of(blank.gray,[](auto v){return v==65535;}));
    }
    app.key({Key::F8});
    CHECK(app.assistant().id()==id && !enabled(app,AI::ImageAccept) && doc.target()==target);
    app.resize({120,110,96});
    app.paint();
    CHECK(!enabled(app,AI::ImageAccept) && !app.unsaved());
    app.resize({1500,900,96});
    CHECK(!enabled(app,AI::ImageAccept) && app.paint().images.size()==2);
    invoke(app,AI::ImageAccept);
    CHECK(doc.undo_depth()==1 && doc.undo_layer() && doc.target().layer==target.layer);
    const auto added=*doc.undo_layer();
    CHECK(gen::layer_pixel(doc,added,912,508)==color::Rgba16{});
    CHECK(rgb(gen::layer_pixel(doc,added,920,516))==0xe46c30);
    CHECK(rgb(gen::layer_pixel(doc,added,999,563))==0x206cc0);
    const auto accepted=app.paint();
    const auto& layout=app.workbench()->layout();
    CHECK(visible(accepted,layout,920,516)==0xe46c30);
    if (app.dock()) {
        CHECK(contains(accepted,u8"カラー層のプレビューは未対応です") &&
              std::ranges::none_of(app.dock()->items(),local));
        app.key({Key::Z,true});
        app.paint();
        CHECK(!gen::has_color(doc) && std::ranges::any_of(app.dock()->items(),local));
        app.key({Key::Y,true});
        app.paint();
        CHECK(gen::has_color(doc) && doc.undo_layer() && *doc.undo_layer()!=added &&
              std::ranges::none_of(app.dock()->items(),local));
        // The original selected layer is still monochrome until this stroke.
        click(app,dockui::tab(dockui::Kind::Selection));
        CHECK(std::ranges::any_of(app.dock()->items(),local) && app.dock()->tools().foreground==red);
        const int x=layout.paper.x+890, y=layout.paper.y+540;
        pen(app,A::Down,x,y);
        pen(app,A::Up,x,y,0,11,false);
        CHECK(visible(app.paint(),layout,890,540)==0xff0000);
        CHECK(doc.undo_depth()==2 && gen::layer_pixel(doc,target.layer,890,540)==red);
        CHECK(std::ranges::none_of(app.dock()->items(),local));
    }
}

// Exercise the actual file picker continuation and layerio writer after F8,
// including a redone layer with a new ID and a hand-drawn mark on that layer.
void verify_exports(App& app,LayerId layer) {
    const ExportFiles files;
    const auto& doc=app.session().document();
    const auto target=doc.target();
    const auto history=doc.undo_depth();
    constexpr auto red=539*App::width+959, mark=525*App::width+935;
    click(app,FileMenu);
    click(app,WritePng);
    const auto exported=files.save(app,Format::Png,"after.png");
    {
        const auto png=read_linear_rgba_png(exported);
        CHECK(app.unsaved() && doc.target()==target && doc.undo_depth()==history);
        CHECK(png.width==App::width && png.height==App::height);
        CHECK(png.pixels[red]==color::Rgba16{65535,0,0,65535});
        CHECK(png.pixels[red+1]==color::Rgba16{} && png.pixels.back()==color::Rgba16{});
        CHECK(png.pixels[mark]==color::Rgba16{0,0,0,65535});
    }
    click(app,FileMenu);
    CHECK(app.page()==Page::File && !contains(app.paint(),u8"単色のみ"));
    const auto list=app.actions();
    for (Id id:{Save,SaveAs,WritePng,Export}) {
        const auto button=std::ranges::find_if(list,[=](const auto& a){return a.action.id==id;});
        CHECK(button!=list.end() && button->action.enabled);
    }
    click(app,Export);
    CHECK(app.page()==Page::Export && contains(app.paint(),u8"カラー原稿"));
    click(app,WritePsd);
    {
        const auto file=psd::read_psd(files.save(app,Format::Psd,"after.psd"));
        CHECK(app.unsaved() && doc.target()==target && doc.undo_depth()==history);
        CHECK(file.can_rewrite() && file.width()==App::width && file.height()==App::height);
        CHECK(file.merged_image()==psd::MergedImage::StraightSrgb && file.layers().size()==2);
        CHECK(file.layers()[0].file_id==1 && file.layers()[1].file_id==layer);
        CHECK(file.layers()[0].pixels[red]==psd::Rgba8{});
        CHECK(file.layers()[1].pixels[red]==psd::Rgba8{255,0,0,255});
        CHECK(file.layers()[1].pixels[red+1]==psd::Rgba8{});
        CHECK(file.layers()[1].pixels[mark]==psd::Rgba8{0,0,0,255});
        CHECK(file.preview()[red]==file.layers()[1].pixels[red] && !file.preview()[red+1].a);
    }
    app.close_requested();
    CHECK(app.page()==Page::Unsaved && contains(app.paint(),u8"SLPJ"));
    click(app,SaveClose);
    CHECK(app.picker()==Format::Slpj && !app.exiting());
    app.picked({});
    CHECK(!app.picker() && !app.exiting() && app.unsaved() && doc.target()==target);
    CHECK(doc.undo_depth()==history && gen::layer_pixel(doc,layer,959,539).r==65535);
    app.close_requested();
    click(app,SaveClose);
    const auto project=files.save(app,Format::Slpj,"closing.slpj");
    CHECK(app.exiting() && !app.unsaved() && doc.target()==target && doc.undo_depth()==history);
    slpj::Opened opened;
    CHECK(slpj::open(project,42,opened)==slpj::Error::None);
    const auto& restored=opened.session->document();
    CHECK(restored.layers().layer_count()==doc.layers().layer_count() && !restored.undo_depth());
    CHECK(gen::layer_pixel(restored,layer,959,539)==color::Rgba16{65535,0,0,65535});
    CHECK(gen::layer_pixel(restored,layer,935,525)==color::Rgba16{0,0,0,65535});
    const auto png=encode_png(restored);
    CHECK(png==exported);
    const auto closed=read_linear_rgba_png(png);
    CHECK(closed.pixels[red]==color::Rgba16{65535,0,0,65535} && closed.pixels[red+1]==color::Rgba16{});
    CHECK(closed.pixels[mark]==color::Rgba16{0,0,0,65535});
}

void workflow() {
    const auto owner=std::this_thread::get_id();
    std::atomic<int> calls{};
    Services services;
    services.discover=[](auto version,std::stop_token) { return offers(version); };
    services.generate=[&](const gen::Request& q,std::stop_token stop) {
        CHECK(std::this_thread::get_id()!=owner && !stop.stop_requested());
        CHECK(q.model=="test-ink" && q.effort=="high" && q.transparent && q.prompt=="青い空");
        CHECK(q.target==Target{1,0,1} && aw::same(q.region,App::whole));
        ++calls;
        return gen::Reply{synthetic_png(),{}};
    };
    App app(std::move(services));
    const auto& doc=app.session().document();
    const auto target=doc.target();
    CHECK(app.workbench() && &app.workbench()->session()==&app.session());
    app.paint();
    actual(app);
    app.key({Key::F8});
    drain(app);
    CHECK(contains(app.paint(),u8"画像生成"));
    invoke(app,AI::Generate);
    CHECK(app.assistant().selected(AI::DocumentArea) && !app.assistant().selected(AI::Transparent));
    CHECK(app.preedit(u8"あお") && app.composing() && app.caret().visible());
    app.key({Key::Enter,true});
    CHECK(!calls && app.input_text().empty());
    CHECK(app.commit(u8"青い") && app.text(u8"海"));
    app.key({Key::Back});
    CHECK(app.text(u8"空"));
    invoke(app,AI::Transparent);
    invoke(app,AI::Effort);
    review(app);
    const auto& offer=app.assistant().image_review()->request;
    CHECK(offer.model=="test-ink" && offer.effort=="high" && offer.transparent && offer.prompt=="青い空");
    CHECK(!calls && doc.target()==target);
    send(app);
    drain(app);
    CHECK(calls==1 && !app.running() && !app.unsaved() && doc.target()==target);
    app.key({Key::F8});
    CHECK(app.page()==Page::Results && !enabled(app,AI::ImageAccept));
    auto frame=app.paint();
    CHECK(contains(frame,u8"新規レイヤーに追加") && contains(frame,u8"却下"));
    CHECK(frame.images.size()==2 && enabled(app,AI::ImageAccept));
    CHECK(contains(frame,u8"市松") && contains(frame,u8"原稿の中央"));
    CHECK(app.focus()==assistant_id(AI::Close));
    CHECK(std::ranges::any_of(frame.images[0].pixels,[](auto c){return c!=0xffffff;}));
    const auto& check=frame.images[1];
    std::set<std::uint32_t> ground;
    for (int j=0;j<check.bounds.height;++j) {
        const auto row=check.pixels.subspan(std::size_t(j)*check.bounds.width,check.bounds.width);
        CHECK(row.front()==0xff0000);
        ground.insert(row.back());
    }
    CHECK(ground==std::set<std::uint32_t>{0xafafaf,0xeaeaea});
    const auto paper=frame.images[0].bounds;
    const auto after=std::vector(frame.images[0].pixels.begin(),frame.images[0].pixels.end());
    invoke(app,AI::ImageOriginal);
    frame=app.paint();
    CHECK(frame.images[0].bounds==paper && std::ranges::all_of(frame.images[0].pixels,[](auto c){return c==0xffffff;}));
    CHECK(!enabled(app,AI::ImageAccept));
    click(app,AI::ImageAccept);
    invoke(app,AI::ImageComposite);
    CHECK(!enabled(app,AI::ImageAccept));
    frame=app.paint();
    CHECK(frame.images[0].bounds==paper && wt::equal(frame.images[0].pixels,after));
    CHECK(doc.target()==target && !doc.undo_depth() && !gen::has_color(doc));
    const auto source_before=app.workbench()->counters().source_pixels;
    invoke(app,AI::ImageAccept);
    CHECK(app.page()==Page::None && app.unsaved() && doc.undo_depth()==1 && doc.layers().layer_count()==3);
    CHECK(gen::has_color(doc) && gen::layer_pixel(doc,*doc.undo_layer(),959,539).r==65535);
    CHECK(gen::layer_pixel(doc,*doc.undo_layer(),960,539)==color::Rgba16{});
    const auto& layout=app.workbench()->layout();
    frame=app.paint();
    CHECK(visible(frame,layout,959,539)==0xff0000 && visible(frame,layout,960,539)==0xffffff);
    CHECK(contains(frame,u8"RGBA 16 bit") && !contains(frame,u8"グレー 16 bit"));
    CHECK(app.workbench()->counters().source_pixels-source_before<=2);
    CHECK(app.pixels()[539*App::width+959]==0xff0000);
    CHECK(app.paint().images.empty());
    app.key({Key::Z,true});
    CHECK(visible(app.paint(),layout,959,539)==0xffffff);
    CHECK(!gen::has_color(doc) && doc.redo_depth()==1 && doc.layers().layer_count()==2);
    app.key({Key::Y,true});
    CHECK(visible(app.paint(),layout,959,539)==0xff0000);
    CHECK(gen::has_color(doc) && app.pixels()[539*App::width+959]==0xff0000);
    const auto layer=*doc.undo_layer();
    click(app,ux::Id{ux::Part::Eye,layer});
    CHECK(visible(app.paint(),layout,959,539)==0xffffff);
    click(app,ux::Id{ux::Part::Eye,layer});
    CHECK(visible(app.paint(),layout,959,539)==0xff0000);
    click(app,ux::Id{ux::Part::Select,layer});
    CHECK(doc.target().layer==layer);
    app.paint();
    pen(app,A::Down,layout.paper.x+935,layout.paper.y+525);
    pen(app,A::Up,layout.paper.x+935,layout.paper.y+525,0,11,false);
    CHECK(visible(app.paint(),layout,935,525)!=0xffffff);
    CHECK(visible(app.paint(true),layout,959,539)==0xff0000);
    app.key({Key::F8});
    CHECK(!enabled(app,AI::Edit) && !enabled(app,AI::Correct) && !enabled(app,AI::Points));
    invoke(app,AI::Consult);
    CHECK(enabled(app,AI::TextOnly) && !enabled(app,AI::Layer) && !enabled(app,AI::SelectArea));
    invoke(app,AI::Check);
    while (enabled(app,AI::Later)) invoke(app,AI::Later);
    invoke(app,AI::Send);
    const auto packet=app.take_packet();
    CHECK(packet && calls==1 && !packet->region && packet->alpha.empty());
    app.reply(packet->key.id,doc.target(),{},u8"文章の回答");
    app.key({Key::F8});
    CHECK(contains(app.paint(),u8"文章の回答"));
    invoke(app,AI::Reject);
    const auto saved=doc.target();
    // Optional production dock. These previews use black-ink canvases.
    // The Workbench inspector remains available to manage the new layer.
    if (app.dock()) {
        app.key({Key::D,true});
        CHECK(app.dock()->state().open && app.dock_json(R"({"version":1,"op":"dock.inspect"})")
              .find(R"("ink_format":"rgba16")")!=std::string::npos);
        for (auto k:{dockui::Kind::Layers,dockui::Kind::Selection}) {
            const auto tab=dockui::tab(k);
            CHECK(app.bounds(tab).visible());
            click(app,tab);
            CHECK(app.dock()->state().active==k && contains(app.paint(),u8"カラー層のプレビューは未対応です"));
            CHECK(std::ranges::none_of(app.dock()->items(),[](const auto& item){return item.local;}));
        }
        // The timeline stays navigable. Only the unsupported capture is refused.
        click(app,dockui::tab(dockui::Kind::Timeline));
        CHECK(app.dock()->state().active==dockui::Kind::Timeline);
        const auto items=app.dock()->items();
        const auto capture=std::ranges::find(items,"timeline.create",&dockui::Item::operation);
        CHECK(capture!=items.end() && capture->action.enabled);
        click(app,capture->action.bounds);
        CHECK(contains(app.paint(),u8"カラー層のコマ記録は未対応です"));
        app.key({Key::D,true});
        CHECK(!app.dock()->state().open && doc.target()==saved);
        CHECK(visible(app.paint(true),layout,959,539)==0xff0000);
    }
    verify_exports(app,layer);
}

void area(App& app,Bounds b,bool reverse) {
    invoke(app,AI::PlacementArea);
    CHECK(app.assistant().selecting() && contains(app.paint(),u8"配置先"));
    const auto& layout=app.workbench()->layout();
    int x0=layout.paper.x+b.left, y0=layout.paper.y+b.top;
    int x1=layout.paper.x+b.right-1, y1=layout.paper.y+b.bottom-1;
    if (reverse) { std::swap(x0,x1); std::swap(y0,y1); }
    CHECK(layout.visible.contains(x0,y0) && layout.visible.contains(x1,y1));
    mouse(app,A::Down,x0,y0);
    mouse(app,A::Update,x1,y1);
    CHECK(app.mouse_captured());
    const auto frame=app.paint();
    CHECK(std::ranges::any_of(frame.foreground,[&](const auto& op) {
        return op.op==surface::Op::Outline && op.bounds==Rect{
            layout.paper.x+b.left,layout.paper.y+b.top,b.right-b.left,b.bottom-b.top};
    }));
    mouse(app,A::Up,x1,y1,false);
    CHECK(!app.assistant().selecting() && app.assistant().selected(AI::PlacementArea));
    CHECK(!app.assistant().selected(AI::DocumentArea) && !app.mouse_captured() && app.editing());
}

void placement_boundaries() {
    std::atomic<int> calls{};
    Services services;
    services.generate=[&](const gen::Request& q,auto) {
        CHECK(q.prompt=="図形" && q.model=="test-text" && q.effort=="low" && q.transparent);
        ++calls;
        if (q.target.layer!=1) return gen::Reply{{1,1,{0,0,255,128}},{}};
        return gen::Reply{synthetic_png(),{}};
    };
    App app(std::move(services));
    actual(app);
    draft(app);
    const auto& doc=app.session().document();
    const auto target=doc.target();
    invoke(app,AI::Model);
    CHECK(!enabled(app,AI::Effort));
    invoke(app,AI::Transparent);
    invoke(app,AI::PlacementArea);
    const auto& layout=app.workbench()->layout();
    mouse(app,A::Down,x(layout.visible),y(layout.visible));
    mouse(app,A::Up,-1,-1,false);
    CHECK(app.assistant().selecting());
    app.key({Key::Escape});
    CHECK(!app.assistant().selecting() && app.assistant().selected(AI::DocumentArea));
    // Reversing the drag keeps the same inside. A symmetric expansion
    // leaves the centre fixed. Odd spare pixels stay on the right/bottom.
    constexpr Bounds inner{989,496,1000,502}, outer{972,479,1017,519};
    for (const auto b:{inner,outer}) {
        area(app,b,b.left==inner.left);
        review(app);
        CHECK(contains(app.paint(),u8"配置枠・端末内"));
        CHECK(aw::same(app.assistant().image_review()->request.region,b));
        CHECK(doc.target()==target && !doc.undo_depth());
        send(app);
        drain(app);
        app.key({Key::F8});
        const auto frame=app.paint();
        CHECK(frame.images.size()==2 && contains(frame,u8"左 993") && contains(frame,u8"上 498"));
        CHECK(contains(frame,u8"枠内の中央") && frame.foreground.size()>2);
        for (int i=0;i<2;++i) {
            const auto& edge=frame.foreground[std::size_t(i)];
            CHECK(edge.op==surface::Op::Outline && wt::inside(frame.images[0].bounds,edge.bounds));
        }
        CHECK(wt::inside(frame.foreground[0].bounds,frame.foreground[1].bounds));
        // A red change in the fit preview must be confined to the marked area.
        const auto paper=frame.images[0].bounds;
        int changed=0;
        for (std::size_t i=0;i<frame.images[0].pixels.size();++i) {
            if (frame.images[0].pixels[i]==0xffffff) continue;
            CHECK(frame.foreground[1].bounds.contains(paper.x+int(i%paper.width),paper.y+int(i/paper.width)));
            ++changed;
        }
        CHECK(changed>0);
        invoke(app,AI::ImageReject);
        CHECK(doc.target()==target && !doc.undo_depth() && !doc.redo_depth() && !app.unsaved());
        CHECK(!app.assistant().image_review() && !app.running() && !gen::has_color(doc));
        app.key({Key::F8});
    }
    invoke(app,AI::DocumentArea);
    CHECK(app.assistant().selected(AI::DocumentArea));
    area(app,{988,505,989,506},true);
    review(app);
    CHECK(aw::same(app.assistant().image_review()->request.region,{988,505,989,506}));
    send(app);
    drain(app);
    CHECK(calls==3 && doc.target()==target);
    app.key({Key::F8});
    auto frame=app.paint();
    CHECK(contains(frame,u8"1×1 px") && frame.images.size()==2);
    const auto half=color::from_srgb8({255,0,0,128});
    const auto& sample=frame.images[1];
    std::set<std::uint32_t> tones(sample.pixels.begin(),sample.pixels.end());
    CHECK(tones.size()==2);
    for (std::uint8_t g:{175,234})
        CHECK(tones.contains(rgb(color::source_over(half,color::from_srgb8({g,g,g,255})))));
    invoke(app,AI::ImageAccept);
    const auto layer=*doc.undo_layer();
    CHECK(gen::layer_pixel(doc,layer,988,505)==half);
    CHECK(doc.layers().canvas(target.layer).tile_count()==0);
    const auto expected=rgb(color::source_over(half,{65535,65535,65535,65535}));
    CHECK(expected==0xffbbbb && rgb(gen::composite(doc,988,505))==expected);
    frame=app.paint();
    CHECK(visible(frame,layout,988,505)==expected);
    for (int v=503;v<=507;++v) for (int u=986;u<=990;++u) if (u!=988 || v!=505) {
        CHECK(gen::layer_pixel(doc,layer,u,v)==color::Rgba16{});
        CHECK(visible(frame,layout,u,v)==0xffffff);
    }
    app.key({Key::Z,true});
    CHECK(visible(app.paint(),layout,988,505)==0xffffff);
    app.key({Key::Y,true});
    CHECK(visible(app.paint(),layout,988,505)==expected);
    CHECK(gen::layer_pixel(doc,*doc.undo_layer(),988,505)==half);
    app.key({Key::F8});
    CHECK(!enabled(app,AI::Check) && contains(app.paint(),u8"配置範囲を選び直"));
    invoke(app,AI::DocumentArea);
    CHECK(enabled(app,AI::Check));
    invoke(app,AI::Close);
    // Re-enter from an already colored selection. The second translucent
    // placement must not flatten the first or replace the selected layer.
    const auto earlier=*doc.undo_layer();
    click(app,ux::Id{ux::Part::Select,earlier});
    CHECK(doc.target().layer==earlier && doc.undo_depth()==1);
    app.paint();
    app.key({Key::F8});
    CHECK(enabled(app,AI::Generate) && !enabled(app,AI::Edit));
    area(app,{988,505,989,506},false);
    review(app);
    CHECK(app.assistant().image_review()->request.target==doc.target());
    send(app);
    drain(app);
    CHECK(calls==4 && doc.undo_depth()==1 && gen::layer_pixel(doc,earlier,988,505)==half);
    app.key({Key::F8});
    CHECK(app.paint().images.size()==2);
    const auto blue=color::from_srgb8({0,0,255,128});
    const auto mixed=color::source_over(blue,gen::composite(doc,988,505));
    invoke(app,AI::ImageAccept);
    CHECK(doc.undo_depth()==2 && doc.layers().layer_count()==4 && doc.target().layer==earlier);
    CHECK(gen::layer_pixel(doc,*doc.undo_layer(),988,505)==blue);
    CHECK(gen::layer_pixel(doc,earlier,988,505)==half && gen::composite(doc,988,505)==mixed);
    CHECK(visible(app.paint(),layout,988,505)==rgb(mixed));
    app.key({Key::Z,true});
    CHECK(visible(app.paint(),layout,988,505)==expected);
    CHECK(doc.undo_depth()==1 && doc.redo_depth()==1 && doc.layers().layer_count()==3);
    CHECK(doc.target().layer==earlier && gen::layer_pixel(doc,earlier,988,505)==half);
}

// Simulate an uncooperative transport that can return the complete PNG
// despite cancellation. Neither the tests nor the worker contact a provider.
struct Delayed {
    std::atomic<int> entered{}, released{}, stopped{}, returned{};
    gen::Reply operator()(const gen::Request&,std::stop_token token) {
        std::stop_callback stop(token,[this]{++stopped;});
        const int serial=++entered;
        until([&]{return released.load()>=serial;});
        ++returned;
        return {synthetic_png(),{}};
    }
};

void cancel_and_late_reply() {
    Delayed service;
    Services services;
    services.generate=std::ref(service);
    App app(std::move(services));
    draft(app);
    const auto& doc=app.session().document();
    const auto target=doc.target();
    review(app);
    const auto first=app.assistant().id();
    invoke(app,AI::Back);
    CHECK(!service.entered && !app.assistant().image_review());
    review(app);
    CHECK(first!=app.assistant().id());
    send(app);
    const auto pending=app.running();
    until([&]{return service.entered==1;});
    CHECK(!app.progress(pending,90));
    app.reply(pending,target,{},u8"遅延した相談");
    app.failed(pending);
    CHECK(app.running()==pending && app.poll());
    app.key({Key::F8});
    CHECK(app.page()==Page::Running && enabled(app,AI::ImageStop) && !enabled(app,AI::Stop));
    invoke(app,AI::ImageStop);
    CHECK(service.stopped==1 && !app.running() && doc.target()==target && app.poll());
    CHECK(app.assistant().last_outcome()->request==pending);
    CHECK(app.assistant().last_outcome()->decision==aw::Decision::Cancelled);
    app.key({Key::F8});
    CHECK(!enabled(app,AI::Check) && contains(app.paint(),u8"中止しています"));
    app.key({Key::Enter,true});
    CHECK(service.entered==1 && !app.running());
    service.released=1;
    drain(app);
    CHECK(service.returned==1 && app.editing() && enabled(app,AI::Check));
    CHECK(doc.target()==target && !doc.undo_depth() && !app.unsaved());
    // Launch the very same prompt, then hold Stop while the PNG arrives.
    review(app);
    send(app);
    const auto fresh=app.running();
    CHECK(fresh && fresh!=pending && fresh!=first);
    until([&]{return service.entered==2;});
    app.key({Key::F8});
    const auto stop=app.bounds(assistant_id(AI::ImageStop));
    mouse(app,A::Down,x(stop),y(stop));
    service.released=2;
    until([&]{return service.returned==2;});
    CHECK(app.poll() && app.page()==Page::Running && app.running()==fresh);
    mouse(app,A::Up,x(stop),y(stop),false);
    drain(app);
    CHECK(!app.running() && app.page()==Page::None && !app.assistant().image_review());
    CHECK(doc.target()==target && !app.unsaved() && service.entered==2);
    // An independent consultation still uses the original text-only route.
    app.key({Key::F8});
    invoke(app,AI::Consult);
    invoke(app,AI::Check);
    while (enabled(app,AI::Later)) invoke(app,AI::Later);
    invoke(app,AI::Send);
    auto packet=app.take_packet();
    CHECK(packet && app.running()==packet->key.id && service.entered==2);
    app.reply(packet->key.id,target,{},u8"相談への回答");
    app.key({Key::F8});
    CHECK(contains(app.paint(),u8"相談への回答") && !enabled(app,AI::ImageAccept));
    invoke(app,AI::Reject);
}

void stale_revision() {
    Delayed service;
    Services services;
    services.generate=std::ref(service);
    App app(std::move(services));
    draft(app);
    const auto& doc=app.session().document();
    const auto original=doc.target();
    review(app);
    const auto dispatch=app.bounds(assistant_id(AI::Send));
    mouse(app,A::Down,x(dispatch),y(dispatch));
    CHECK(app.set_catalog(offers(2)));
    mouse(app,A::Up,x(dispatch),y(dispatch),false);
    CHECK(app.editing() && !app.running() && !service.entered);
    CHECK(app.assistant().last_outcome()->reason==aw::Reason::CatalogChanged);
    review(app);
    send(app);
    until([&]{return service.entered==1;});
    const auto area=app.workbench()->layout().visible;
    auto stroke=[&] {
        pen(app,A::Down,x(area),y(area));
        CHECK(doc.drawing() && doc.target().layer==original.layer);
        pen(app,A::Up,x(area),y(area),0,11,false);
        CHECK(doc.undo_depth()==1);
        app.key({Key::Z,true});
        CHECK(doc.target()!=original && doc.target().layer==original.layer);
        CHECK(doc.redo_depth()==1 && doc.layers().layer_count()==2);
    };
    stroke();
    CHECK(app.poll() && !app.running() && service.stopped==1);
    service.released=1;
    drain(app);
    app.key({Key::F8});
    CHECK(app.editing() && !enabled(app,AI::ImageAccept) && !app.assistant().image_review());
    CHECK(app.assistant().last_outcome()->reason==aw::Reason::DocumentChanged);
    review(app);
    send(app);
    until([&]{return service.entered==2;});
    CHECK(app.set_catalog(offers(3)));
    CHECK(service.stopped==2 && !app.running());
    service.released=2;
    drain(app);
    app.key({Key::F8});
    CHECK(app.assistant().last_outcome()->reason==aw::Reason::CatalogChanged);
    review(app);
    send(app);
    service.released=3;
    drain(app);
    app.key({Key::F8});
    app.paint();
    CHECK(enabled(app,AI::ImageAccept));
    const auto button=app.bounds(assistant_id(AI::ImageAccept));
    mouse(app,A::Down,x(button),y(button));
    CHECK(app.set_catalog(offers(4)));
    mouse(app,A::Up,x(button),y(button),false);
    CHECK(app.editing() && !enabled(app,AI::ImageAccept));
    CHECK(!doc.undo_depth() && doc.redo_depth()==1 && !gen::has_color(doc));
    review(app);
    send(app);
    service.released=4;
    drain(app);
    app.key({Key::F8});
    app.paint();
    CHECK(enabled(app,AI::ImageAccept));
    app.key({Key::Escape});
    stroke();
    // Even without a timer poll, reopening must invalidate the old grant.
    app.key({Key::F8});
    CHECK(app.editing() && !app.assistant().image_review() && !enabled(app,AI::ImageAccept));
    CHECK(!gen::has_color(doc) && !doc.undo_depth() && doc.redo_depth()==1);
    CHECK(service.entered==4 && service.returned==4);
}

void preserve_drawing() {
    Delayed transport;
    Services services;
    services.generate=std::ref(transport);
    App app(std::move(services));
    actual(app);
    const auto& doc=app.session().document();
    const auto view=app.workbench()->layout().visible;
    const int u=x(view),v=y(view);
    for (int dx:{0,27}) {
        pen(app,A::Down,u+dx,v,512);
        pen(app,A::Up,u+dx,v,0,11,false);
    }
    app.key({Key::Z,true});
    const auto baseline=doc.target();
    const auto pixels=copy(app);
    CHECK(doc.undo_depth()==1 && doc.redo_depth()==1 && app.unsaved());
    auto unchanged=[&] {
        CHECK(doc.target()==baseline && doc.layers().layer_count()==2);
        CHECK(doc.undo_depth()==1 && doc.redo_depth()==1 && app.unsaved() && !gen::has_color(doc));
        CHECK(copy(app)==pixels);
    };
    draft(app);
    review(app);
    unchanged();
    send(app);
    until([&]{return transport.entered==1;});
    // A dry press reserves the canvas but leaves the revision intact.
    pen(app,A::Down,u,v,0);
    CHECK(app.workbench()->inking() && !doc.drawing());
    transport.released=1;
    until([&]{return transport.returned==1;});
    CHECK(app.poll() && app.running());
    pen(app,A::Up,u,v,0,11,false);
    drain(app);
    app.key({Key::F8});
    CHECK(app.page()==Page::Results && app.paint().images.size()==2);
    unchanged();
    invoke(app,AI::ImageReject);
    unchanged();
    app.key({Key::F8});
    review(app);
    send(app);
    app.key({Key::F8});
    CHECK(app.page()==Page::Running);
    transport.released=2;
    drain(app);
    CHECK(app.page()==Page::Results && !enabled(app,AI::ImageAccept));
    app.paint();
    unchanged();
    invoke(app,AI::ImageAccept);
    CHECK(doc.target()!=baseline && doc.undo_depth()==2 && !doc.redo_depth() && gen::has_color(doc));
    CHECK(doc.layers().canvas(1).alpha(960,540)==32768);
    app.key({Key::Z,true});
    CHECK(copy(app)==pixels && doc.undo_depth()==1 && doc.redo_depth()==1);
}

void switch_during_generation() {
    Delayed service;
    slpj::Buffer project;
    Services services;
    services.generate=std::ref(service);
    services.files.read=[&](const Path&,std::size_t limit) {
        CHECK(project.size()<=limit);
        return project;
    };
    App app(std::move(services));
    const auto first=app.session().document().target();
    CHECK(slpj::encode(app.session().document(),71,project)==slpj::Error::None);
    draft(app);
    review(app);
    send(app);
    const auto previous=app.running();
    until([&]{return service.entered==1;});
    const auto open=[&] {
        app.key({Key::O,true});
        CHECK(app.picker()==Format::Open);
        app.picked("synthetic.slpj");
        until([&]{(void)app.poll(); return !app.reading();});
        CHECK(app.page()==Page::Switch && app.focus()==Back);
    };
    open();
    click(app,Back);
    CHECK(app.running()==previous && !service.stopped && app.session().document().target()==first);
    open();
    click(app,SwitchDocument);
    const auto& doc=app.session().document();
    const auto fresh=doc.target();
    CHECK(first.document!=fresh.document && !app.running() && service.stopped==1);
    CHECK(app.input_text().empty() && !app.assistant().image_review() && !app.unsaved());
    // Match both the former dimensions and the prompt. The previous job
    // can finish, but cannot be mistaken for this document's candidate.
    app.key({Key::F8});
    invoke(app,AI::Generate);
    CHECK(app.text(u8"図形") && !enabled(app,AI::Check));
    CHECK(contains(app.paint(),u8"中止しています"));
    service.released=1;
    drain(app);
    CHECK(service.returned==1 && app.editing() && !app.assistant().image_review());
    CHECK(doc.target()==fresh && !gen::has_color(doc) && !doc.undo_depth());
    review(app);
    CHECK(app.assistant().id()>previous);
    send(app);
    service.released=2;
    drain(app);
    app.key({Key::F8});
    CHECK(app.page()==Page::Results && !enabled(app,AI::ImageAccept));
    CHECK(app.paint().images.size()==2 && doc.target()==fresh);
    invoke(app,AI::ImageAccept);
    CHECK(doc.undo_depth()==1 && gen::has_color(doc) && service.returned==2);
}

void shutdown() {
    std::atomic<bool> entered{},stopped{};
    {
        Services services;
        services.generate=[&](const gen::Request&,std::stop_token token) {
            entered=true;
            until([&]{return token.stop_requested();});
            stopped=true;
            return gen::Reply{synthetic_png(),{}};
        };
        App app(std::move(services));
        draft(app);
        review(app);
        send(app);
        until([&]{return entered.load();});
    }
    CHECK(stopped);
}

void key_activate(App& app,AI command) {
    const auto destination=assistant_id(command);
    CHECK(enabled(app,command));
    for (std::size_t i=0;i<panel_routes.size() && app.focus()!=destination;++i)
        app.key({Key::Tab});
    CHECK(app.focus()==destination);
    app.key({Key::Enter});
}

void prompt_review() {
    std::atomic<int> calls{};
    Services services;
    services.generate=[&](const gen::Request& q,auto) {
        ++calls;
        CHECK(q.prompt=="雲と波\n"+std::string(960,'x')+"日本語の末尾" && !q.transparent);
        CHECK(aw::same(q.region,App::whole) && q.effort=="high" && q.model=="test-ink");
        return gen::Reply{synthetic_png(),{}};
    };
    App app(std::move(services));
    app.resize({320,310,192});
    app.paint();
    CHECK(app.set_catalog(offers()));
    app.key({Key::F8});
    CHECK(contains(app.paint(),u8"画像生成"));
    app.resize(App::minimum);
    // Start from an attachment, then switch to generation using Tab/Enter.
    key_activate(app,AI::Layer);
    key_activate(app,AI::Generate);
    CHECK(!enabled(app,AI::Layer) && !enabled(app,AI::SelectArea));
    key_activate(app,AI::Effort);
    CHECK(app.preedit(u8"くも") && app.commit(u8"雲") && app.text(u8"波"));
    app.key({Key::Left});
    CHECK(app.text(u8"と"));
    app.key({Key::End});
    app.key({Key::Enter});
    CHECK(app.text(Text(960,u8'x')) && app.text(u8"日本語の末尾"));
    app.key({Key::Enter,true});
    CHECK(app.page()==Page::Consent && !app.editing() && !enabled(app,AI::Send));
    CHECK(!app.text(u8"追記") && !app.preedit(u8"みかくてい"));
    const auto held=app.assistant().id();
    CHECK(app.focus()==Back);
    app.key({Key::Enter});
    CHECK(app.editing() && !app.running() && !calls);
    app.key({Key::Enter,true});
    CHECK(app.assistant().id()!=held);
    auto frame=app.paint();
    CHECK(contains(frame,u8"送信先") && contains(frame,u8"消費") && contains(frame,u8"test-ink"));
    CHECK(contains(frame,u8"文章のみ") && contains(frame,u8"high") && !contains(frame,u8"送信画像"));
    Text shown;
    int pages=0;
    for (;;) {
        frame=app.paint();
        for (const auto& d:frame.foreground)
            if (d.op==surface::Op::Text && d.bounds.height==app.assistant().text_px()) shown+=d.text;
        if (!enabled(app,AI::Later)) break;
        CHECK(++pages<40 && !enabled(app,AI::Send) && !calls);
        click(app,AI::Send);
        CHECK(!app.running() && !app.take_packet());
        app.key({Key::PageDown});
    }
    CHECK(pages && !calls && shown.find(u8"端末内の模擬処理")!=Text::npos);
    CHECK(shown.find(u8"外部送信なし")!=Text::npos && shown.find(u8"利用枠を消費しません")!=Text::npos);
    CHECK(shown.find(u8"雲と波"+Text(960,u8'x')+u8"日本語の末尾")!=Text::npos);
    app.key({Key::PageUp});
    CHECK(!enabled(app,AI::Send));
    app.key({Key::PageDown});
    key_activate(app,AI::Send);
    CHECK(app.running() && !app.take_submission());
    drain(app);
    CHECK(calls==1);
    app.key({Key::F8});
    CHECK(app.paint().images.size()==2);
    app.resize({750,450,192});
    CHECK(!enabled(app,AI::ImageAccept));
    CHECK(contains(app.paint(),u8"新規レイヤーに追加"));
    CHECK(enabled(app,AI::ImageAccept));
    app.key({Key::Enter}); // the initial focus is Close
    CHECK(app.page()==Page::None && !app.unsaved());
    app.key({Key::F8});
    CHECK(!enabled(app,AI::ImageAccept));
    app.paint();
    key_activate(app,AI::ImageReject);
    CHECK(app.page()==Page::None && !app.unsaved() && !app.running() && calls==1);
}

void unavailable_and_errors() {
    {
        App offline;
        CHECK(offline.set_catalog(offers()));
        offline.key({Key::F8});
        CHECK(contains(offline.paint(),u8"画像生成") && !enabled(offline,AI::Generate));
        click(offline,AI::Generate);
        CHECK(!offline.assistant().image_mode() && enabled(offline,AI::Consult));
    }
    {
        // One unrenderable prompt character must keep the consent disabled
        // even on the final page. No text channel is an implicit fallback.
        std::atomic<int> attempts{};
        Services services;
        services.measure=[](View text,int em) { return text==u8"霧" ? 10000 : text.size()==1 ? em/2 : 0; };
        services.generate=[&](const gen::Request&,auto) {
            ++attempts;
            return gen::Reply{synthetic_png(),{}};
        };
        App app(std::move(services));
        draft(app);
        CHECK(app.text(u8"霧"));
        app.key({Key::Enter,true});
        CHECK(app.page()==Page::Consent);
        while (enabled(app,AI::Later)) invoke(app,AI::Later);
        CHECK(!enabled(app,AI::Send) && contains(app.paint(),u8"全文を表示できません"));
        click(app,AI::Send);
        CHECK(!app.running() && !app.poll() && !attempts && !app.take_packet() && !app.take_submission());
        app.key({Key::Escape});
        CHECK(!app.assistant().image_review() && !app.unsaved());
    }
    std::atomic<int> calls{};
    Services services;
    services.generate=[&](const gen::Request& q,auto)->gen::Reply {
        const auto n=++calls;
        CHECK(q.transparent==(n<7));
        if (n==1) throw std::runtime_error("private transport detail");
        if (n==2) return {{1,1,{1,2,3}},{}};
        if (n==3) return {synthetic_png(),"private transport detail"};
        if (n==4) return {synthetic_png(),std::string(513,'x')};
        if (n==5) return {{1,1,{178,22,1,0}},{}};
        return {{1,1,{32,99,254,255}},{}};
    };
    App app(std::move(services));
    app.paint();
    app.key({Key::F8});
    invoke(app,AI::Generate);
    CHECK(app.text(u8"試験") && !enabled(app,AI::Check));
    auto invalid=offers();
    for (auto& row:invalid.models) row.usage=aiprompt::Usage::Paid;
    CHECK(!app.set_catalog(invalid) && !enabled(app,AI::Check));
    CHECK(app.set_catalog(offers(2)) && enabled(app,AI::Check));
    invoke(app,AI::Close);
    for (auto part:{ux::Part::Lock,ux::Part::Eye}) {
        click(app,ux::Id{part,1});
        app.key({Key::F8});
        CHECK(!enabled(app,AI::Check) && contains(app.paint(),u8"ロック"));
        app.key({Key::Enter,true});
        CHECK(app.editing() && !app.running() && !calls);
        invoke(app,AI::Close);
        click(app,ux::Id{part,1});
    }
    app.key({Key::F8});
    invoke(app,AI::Transparent);
    const auto target=app.session().document().target();
    int issued=0;
    for (auto label:{u8"PNG",u8"PNG",u8"このモデル",u8"失敗",u8"全透明",u8"透過背景を確認できません"}) {
        review(app);
        send(app);
        drain(app);
        CHECK(calls==++issued && !app.running() && !app.assistant().image_review());
        CHECK(app.assistant().last_outcome()->decision==aw::Decision::Failed);
        CHECK(app.session().document().target()==target && !gen::has_color(app.session().document()));
        app.key({Key::F8});
        const auto frame=app.paint();
        CHECK(app.editing() && contains(frame,label) && !contains(frame,u8"private transport detail"));
        CHECK(!enabled(app,AI::ImageAccept) && app.input_text()=="試験");
    }
    invoke(app,AI::Transparent);
    review(app);
    send(app);
    drain(app);
    app.key({Key::F8});
    const auto frame=app.paint();
    CHECK(calls==7 && contains(frame,u8"不透明") && !contains(frame,u8"市松"));
    CHECK(frame.images.size()==2 && std::ranges::all_of(frame.images[1].pixels,[](auto c){return c==0x2063fe;}));
    invoke(app,AI::ImageReject);
    CHECK(app.session().document().target()==target);
}
} // namespace

int main() {
    try {
        host_diagnostic();
        local_demo();
        workflow();
        placement_boundaries();
        cancel_and_late_reply();
        stale_revision();
        preserve_drawing();
        switch_during_generation();
        shutdown();
        prompt_review();
        unavailable_and_errors();
        color_raster_tests();
    }
    catch (const std::exception& e) { std::cerr<<e.what()<<'\n'; return 1; }
}
