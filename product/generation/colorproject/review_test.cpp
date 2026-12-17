// SPDX-License-Identifier: Apache-2.0
#include "product/generation/api.hpp"
#include "product/gui/probe.hpp"
#include "product/gui/export.hpp"
#include "product/slpj/fixture.hpp"
#include "product/workbench/module.hpp"
#include <chrono>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>

namespace slopigment::studio::colorproject::test {
namespace {
using namespace gui;
using namespace gui::probe;
using AI = aw::Command;
using slpj::test::saved;

void settle(App& app) {
    const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (app.saving() || app.reading()) {
        CHECK(std::chrono::steady_clock::now() < limit);
        app.poll();
        std::this_thread::yield();
    }
}

bool enabled(const App& app, AI command) {
    for (const auto& a : app.assistant().actions())
        if (a.id == Id(command)) return a.enabled;
    return false;
}

// Check the bitmap actually handed to the window as well as the full
// resolution document readback. Both views must show the accepted red mark.
std::uint32_t painted_center(App& app) {
    const auto frame = app.paint(true);
    const auto paper = app.layout().paper;
    const auto u = x(paper), v = y(paper);
    for (const auto& image : frame.images) {
        const auto box = image.bounds;
        if (!box.contains(u,v)) continue;
        const int stride = image.stride ? image.stride : box.width;
        const auto offset = std::size_t(v-box.y)*stride + u-box.x + image.source_x;
        CHECK(offset < image.pixels.size());
        return image.pixels[offset];
    }
    throw std::runtime_error("no canvas bitmap at the document center");
}

void page_sizes(const Path& dir, Presentation mode) {
    // Change aspect ratio on the same host, including a one-pixel edge,
    // the GUI area limit and the final possible layer ID. Only sparse tiles
    // cross the file boundary, even when the display has to scale the page.
    constexpr LayerId last = UINT64_MAX;
    const LayerModel::InitialLayer ink[]{{{last-1,true,62417},"線"}};
    App app({},mode);
    for (auto [w,h] : {std::pair{1,1}, {32768,1}, {1,32768}, {4096,4096}}) {
        core::RasterSnapshot raster(w,h,ink,last-1,last-1,350);
        integration::Session source(19,std::move(raster));
        const auto& original = source.document();
        slpj::test::stroke(source,w/2,h/2,52801);
        CHECK(generation::accept(source,{original.target(),w/2,h/2,
              {1,1,{255,38,127,171}}}).committed);
        CHECK(source.select_layer(original.target(),last)==Verdict::Ready);
        const auto bytes = saved(original);
        const auto prefix = mode==Presentation::Studio ? "studio-" : "solo-";
        const auto path = dir/(prefix+std::to_string(w)+"x"+std::to_string(h)+".slpj");
        CHECK(bytes.size()<1024*1024 && projectui::write_file(path,{},bytes,{}));
        auto load = [&](const slpj::Buffer& expected) {
            const auto before = app.session().document().target().document;
            app.key({Key::O,true});
            CHECK(app.picker()==Format::Open);
            app.picked(path);
            settle(app);
            const auto& current = app.session().document();
            CHECK(!app.unsaved() && app.page()==Page::None && app.project_path()==path);
            CHECK(app.project_id()==71 && current.target().document>before && current.target().layer==last);
            CHECK(current.layers().width()==w && current.layers().height()==h);
            CHECK(!current.undo_depth() && !current.redo_depth() && saved(current)==expected);
            CHECK(current.layer_pixels(last-1).pixel(w/2,h/2).a==52801);
        };
        load(bytes);
        (void)painted_center(app);
        const auto area = app.workbench() ? app.workbench()->layout().visible : app.layout().paper;
        CHECK(area.visible());
        pen(app,A::Down,x(area),y(area),729);
        pen(app,A::Up,x(area),y(area),0,11,false);
        const auto& edited = app.session().document();
        CHECK(app.unsaved() && edited.undo_layer()==last);
        const auto changed = saved(edited);
        CHECK(changed!=bytes && changed.size()<1024*1024);
        app.key({Key::S,true});
        CHECK(app.saving() && !app.picker());
        settle(app);
        CHECK(!app.unsaved() && projectui::read_file(path,changed.size())==changed);
        load(changed);
    }
}

void export_after_open(const Path& dir) {
    // Run both image commands against the reopened session and leave the
    // native binding untouched. Include a partially clipped last tile.
    const auto native = dir/"mixed.slpj", png = dir/"view.png", psd_file = dir/"layers.psd";
    constexpr int w=67, h=65;
    constexpr auto at = 64*w+64;
    integration::Session source(3,w,h);
    const auto& doc = source.document();
    slpj::test::stroke(source,64,64,65535);
    CHECK(generation::accept(source,{doc.target(),64,64,
          {3,1,{255,0,0,128, 255,255,255,0, 0,255,0,64}}}).committed);
    CHECK(source.select_layer(doc.target(),2)==Verdict::Ready);
    const auto bytes = saved(doc);
    CHECK(projectui::write_file(native,{},bytes,{}));
    App app;
    app.key({Key::O,true});
    CHECK(app.picker()==Format::Open);
    app.picked(native);
    settle(app);
    const auto& loaded = app.session().document();
    CHECK(loaded.target().layer==2 && !app.unsaved() && app.project_path()==native);
    CHECK(saved(loaded)==bytes);
    click(app,ux::Id(ux::Part::Select,1));
    CHECK(app.unsaved() && app.workbench()->unsaved() && loaded.target().layer==1);
    const auto key = loaded.target();
    click(app,FileMenu);
    click(app,WritePng);
    CHECK(app.picker()==Format::Png);
    app.picked(png);
    settle(app);
    const auto image = read_linear_rgba_png(projectui::read_file(png,png_byte_limit));
    CHECK(image.width==w && image.height==h && image.pixels.front()==color::Rgba16{});
    CHECK(image.pixels[at]==color::Rgba16{32896,0,0,65535});
    CHECK(image.pixels[at+2]==color::Rgba16{0,16448,0,16448});
    CHECK(app.unsaved() && app.project_path()==native && loaded.target()==key);
    click(app,FileMenu);
    click(app,Export);
    CHECK(app.page()==Page::Export);
    click(app,WritePsd);
    CHECK(app.picker()==Format::Psd);
    app.picked(psd_file);
    settle(app);
    const auto layered = psd::read_psd(projectui::read_file(psd_file,psd::default_byte_limit));
    CHECK(layered.can_rewrite() && layered.layers().size()==2);
    CHECK(layered.layers()[0].file_id==1 && layered.layers()[1].file_id==2);
    CHECK(layered.layers()[0].pixels[at]==psd::Rgba8{0,0,0,255});
    CHECK(layered.layers()[1].pixels[at]==psd::Rgba8{255,0,0,128});
    CHECK(layered.layers()[1].pixels[at+1].a==0 && layered.layers()[1].pixels[at+2].a==64);
    CHECK(app.unsaved() && app.project_path()==native && loaded.target()==key);
    CHECK(projectui::read_file(native,bytes.size())==bytes);
    app.key({Key::S,true});
    settle(app);
    const auto changed = projectui::read_file(native,bytes.size());
    CHECK(!app.unsaved() && changed==saved(loaded) && changed!=bytes);
    app.key({Key::O,true});
    app.picked(native);
    settle(app);
    CHECK(!app.unsaved() && app.session().document().target().layer==1);
    CHECK(saved(app.session().document())==changed);
}

void exercise(Presentation mode) {
    constexpr int w = 97, h = 73, cx = w/2, cy = h/2;
    integration::Session source(62,w,h);
    const auto& base = source.document();
    slpj::test::stroke(source,cx+1,cy,59491);
    CHECK(generation::accept(source,{base.target(),cx,cy,
        {3,1,{255,25,12,128, 0,255,0,0, 5,119,231,72}}}).committed);
    CHECK(source.select_layer(base.target(),2)==Verdict::Ready);
    CHECK(source.set_opacity(base.target(),49751)==Verdict::Ready);
    generation::set_paint(source,{{1,13,45,101}});
    slpj::test::stroke(source,2,2,65535);
    const auto original = saved(base);
    auto file = original;
    Services services;
    services.files.version = [&](const Path&) { return projectui::Stamp{file.size(),{}}; };
    services.files.read = [&](const Path&,std::size_t max) {
        return file.size() <= max ? file : slpj::Buffer{};
    };
    services.files.write = [&](const Path&,auto stamp,slpj::Bytes data,slpj::Bytes previous) {
        if (!stamp || stamp->size!=file.size() || !std::ranges::equal(previous,file)) return false;
        file.assign(data.begin(),data.end());
        return true;
    };
    App app(services,mode);
    const auto open = [&] {
        app.key({Key::O,true});
        CHECK(app.picker()==Format::Open);
        app.picked("local.slpj");
        settle(app);
        CHECK(app.page()==Page::None && !app.unsaved() && app.project_id()==71);
        CHECK(saved(app.session().document())==file);
    };
    open();
    const auto& doc = app.session().document();
    CHECK(doc.target().layer==2 && doc.layer_pixels(2).is_color());
    CHECK(app.set_catalog(offers()));
    const auto before = copy(app);
    const auto displayed = painted_center(app);
    CHECK(((displayed>>16)&255) > ((displayed>>8)&255));
    const auto target = doc.target();
    const bool studio = mode==Presentation::Studio;
    Bounds area{0,0,w,h};
    app.key({Key::F8});
    CHECK(app.editing() && app.text(u8"輪郭を確認"));
    click(app,studio ? AI::Edit : AI::Correct);
    if (studio) {
        // Select a crop over the color layer. The manual stroke shows through
        // the transparent center pixel but is not part of the reviewed layer.
        const auto& layout = app.workbench()->layout();
        const auto paper = layout.visible;
        const int u = x(paper), v = y(paper);
        const int dx = paper.width/4, dy = paper.height/4;
        const auto a = layout.pixel_at(u-dx,v-dy), b = layout.pixel_at(u+dx,v+dy);
        CHECK(a && b);
        area = {a->x,a->y,b->x+1,b->y+1};
        CHECK(area.left>2 && area.top>2 && area.left<cx-4 && area.right>cx+4);
        click(app,AI::SelectArea);
        CHECK(app.assistant().selecting());
        mouse(app,A::Down,u+dx,v+dy);
        mouse(app,A::Up,u-dx,v-dy,false);
        CHECK(!app.assistant().selecting());
    }
    CHECK(enabled(app,AI::Check));
    app.key({Key::Enter,true});
    if (studio) CHECK(app.page()==Page::Consent && app.assistant().studio()->id());
    else CHECK(app.page()==Page::Consent && app.assistant().id());
    CHECK(app.focus()==Back && !app.take_submission() && !app.running());
    for (int i=0; i<10 && enabled(app,AI::Later); ++i) {
        CHECK(!enabled(app,AI::Send));
        click(app,AI::Later);
    }
    CHECK(enabled(app,AI::Send));
    click(app,AI::Send);
    const auto id = app.running();
    CHECK(id);
    std::vector<std::uint16_t> alpha;
    if (studio) {
        const auto packet = app.take_packet();
        CHECK(packet && packet->key.id==id && packet->key.target==target);
        CHECK(packet->region && aw::same(*packet->region,area));
        alpha = packet->alpha;
    } else {
        const auto sent = app.take_submission();
        CHECK(sent && sent->request.id==id && sent->request.scope.target==target);
        CHECK(sent->request.scope.region && aw::same(*sent->request.scope.region,area));
        alpha = sent->request.alpha;
    }
    CHECK(!app.take_submission() && !app.take_packet());
    std::size_t i = 0;
    for (int y=area.top; y<area.bottom; ++y) for (int x=area.left; x<area.right; ++x)
        CHECK(alpha.at(i++)==base.layer_pixels(2).pixel(x,y).a);
    CHECK(i==alpha.size());
    CHECK(base.layer_pixels(1).pixel(cx+1,cy).a && !base.layer_pixels(2).pixel(cx+1,cy).a);
    app.reply(id,target,{{{cx,cy,3,47001},{cx+1,cy,2,40001}}},u8"輪郭案");
    CHECK(!app.running() && app.assistant().id()==id && copy(app)==before && !doc.undo_depth());
    app.key({Key::F8});
    CHECK(app.page()==Page::Results);
    click(app,AI::Compare);
    CHECK(app.assistant().preview_id()==id && copy(app)!=before);
    CHECK(painted_center(app)!=displayed && saved(doc)==original);
    app.key({Key::S,true});
    CHECK(!app.saving() && !app.picker() && saved(doc)==original);
    if (!studio) click(app,AI::Comment); // Standalone puts Reject in the full review.
    CHECK(enabled(app,AI::Reject));
    click(app,AI::Reject);
    CHECK(!app.assistant().active() && !app.assistant().id());
    CHECK(!app.unsaved() && copy(app)==before && doc.target()==target && !doc.undo_depth());
    CHECK(file==original && saved(doc)==file);
    CHECK(painted_center(app)==displayed);
    // Start a save, then draw over the captured color tile before polling.
    // The file must contain the first target and the new target stays dirty.
    app.key({Key::S,true});
    CHECK(app.saving() && !app.picker());
    const auto paper = app.layout().paper;
    pen(app,A::Down,x(paper),y(paper),735);
    pen(app,A::Up,x(paper),y(paper),0,11,false);
    CHECK(doc.undo_depth()==1 && app.unsaved());
    settle(app);
    CHECK(file==original && app.unsaved() && doc.undo_depth()==1);
    CHECK(doc.layer_pixels(2).pixel(cx,cy)!=base.layer_pixels(2).pixel(cx,cy));
    const auto edit = saved(doc);
    CHECK(edit!=original);
    app.key({Key::Z,true});
    CHECK(saved(doc)==original && doc.redo_depth()==1);
    app.key({Key::Y,true});
    CHECK(saved(doc)==edit);
    app.key({Key::S,true});
    settle(app);
    CHECK(!app.unsaved() && file==edit);
    const auto edited_center = painted_center(app);
    CHECK(edited_center!=displayed);
    CHECK(!app.input_text().empty());
    app.key({Key::O,true});
    CHECK(app.picker()==Format::Open);
    app.picked("local.slpj");
    settle(app);
    CHECK(app.page()==Page::Switch && app.focus()==Back);
    click(app,SwitchDocument);
    CHECK(!app.unsaved() && app.input_text().empty() && saved(app.session().document())==edit);
    CHECK(painted_center(app)==edited_center);
    CHECK(!app.session().document().undo_depth() && app.session().document().target().document!=target.document);
}
} // namespace

void review_after_open() {
    exercise(Presentation::Studio);
    exercise(Presentation::Standalone);
    namespace fs = std::filesystem;
    const Path dir = "reopened-project-exports";
    CHECK(fs::create_directory(dir));
    struct Clean {
        Path dir;
        ~Clean() { std::error_code ec; fs::remove_all(dir,ec); }
    } cleanup{dir};
    export_after_open(dir);
    page_sizes(dir,Presentation::Studio);
    page_sizes(dir,Presentation::Standalone);
}
} // namespace slopigment::studio::colorproject::test
