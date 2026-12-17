// SPDX-License-Identifier: Apache-2.0
// Fixed synthetic GUI gestures for the foreground stdio integration test.
// Only the test executable links this driver. It never accepts a file name.
#include "product/generation/sharedsession/fixture.hpp"
#include "product/generation/api.hpp"
#include "product/gui/export.hpp"
#include "product/panels/host/host.hpp"
#include <fstream>
#include <thread>

namespace exercise {
namespace {
using AI = aw::Command;
constexpr int ink_x=820, ink_y=510, red_x=850, red_y=545;
constexpr auto ink_index=ink_y*App::width+ink_x;
constexpr auto red_index=red_y*App::width+red_x;
constexpr auto center=539*App::width+959;

void settle(App& app) {
    const auto end=std::chrono::steady_clock::now()+30s;
    // Sharing intentionally keeps the UI poll timer running while idle.
    while (app.reading() || app.saving() || app.running()) {
        CHECK(std::chrono::steady_clock::now()<end);
        (void)app.poll();
        std::this_thread::yield();
    }
}

std::uint32_t visible(App& app,int x,int y) {
    const auto& view=app.workbench()->layout();
    CHECK(view.paper.width==App::width && view.paper.height==App::height);
    const int u=x+view.paper.x,v=y+view.paper.y;
    CHECK(view.visible.contains(u,v));
    const auto frame=app.paint(true);
    for (const auto& b:frame.images) if (b.bounds.contains(u,v)) {
        const auto i=std::size_t(v-b.bounds.y)*(b.stride ? b.stride : b.bounds.width)+u-b.bounds.x+b.source_x;
        CHECK(i<b.pixels.size());
        return b.pixels[i];
    }
    throw std::runtime_error("missing Studio canvas");
}

void draw_ink(App& app) {
    click(app,workbench::Actual);
    click(app,Size2);
    const auto& w=*app.workbench();
    const auto* control=w.find(workbench::Stabilization);
    CHECK(control && control->action.enabled);
    const auto t=control->track;
    CHECK(t.visible() && w.stabilization()==0);
    mouse(app,A::Down,t.x,y(t));
    mouse(app,A::Up,t.x+t.width-1,y(t),false);
    CHECK(w.stabilization()==100 && !app.unsaved());
    const auto p=w.layout().paper;
    pen(app,A::Down,p.x+ink_x,p.y+ink_y,512);
    pen(app,A::Up,p.x+ink_x,p.y+ink_y,0,11,false);
    CHECK(visible(app,ink_x,ink_y)==0x7f7f7f);
}

void begin_color(App& app) {
    click(app,dockui::Open);
    click(app,dockui::tab(dockui::Kind::Color));
    const auto items=app.dock()->items();
    const auto sv=std::ranges::find(items,"dock.color.sv",&dockui::Item::operation);
    CHECK(sv!=items.end() && sv->action.enabled);
    const auto r=sv->action.bounds;
    mouse(app,A::Down,r.x,r.y);
    mouse(app,A::Update,r.x+r.width-1,r.y);
    mouse(app,A::Up,r.x+r.width-1,r.y,false);
    CHECK(app.dock()->tools().foreground==color::Rgba16{65535,0,0,65535});
    click(app,dockui::Close);
    const auto& w=*app.workbench();
    CHECK(w.stabilization()==100 && app.diameter()==2);
    const auto p=w.layout().paper;
    const int u=p.x+red_x,v=p.y+red_y;
    pen(app,A::Down,u-4,v+1,512);
    CHECK(app.session().document().drawing());
    // A half-pressure red dab must already be on the actual Studio
    // surface, while the stroke can still be cancelled without history.
    CHECK(visible(app,red_x-4,red_y+1)==0xffbcbc);
}

void finish_color(App& app) {
    const auto p=app.workbench()->layout().paper;
    const int u=p.x+red_x,v=p.y+red_y;
    pen(app,A::Update,u-2,v+3,1024);
    pen(app,A::Update,u,v,1024);
    // The last raw tip is ahead of the corrected position until release.
    const auto& doc=app.session().document();
    CHECK(doc.drawing() && generation::layer_pixel(doc,1,red_x,red_y).a==0);
    pen(app,A::Up,u,v,0,11,false);
    CHECK(doc.undo_depth()==2 && visible(app,red_x,red_y)==0xff0000);
    CHECK(visible(app,ink_x,ink_y)==0xbcbcbc);
}

void preview(App& app) {
    const auto& doc=app.session().document();
    const auto before=doc.target();
    app.key({Key::F8});
    CHECK(app.editing() && app.assistant().image_mode());
    const auto deadline=std::chrono::steady_clock::now()+5s;
    while (!app.assistant().offer()) {
        CHECK(std::chrono::steady_clock::now()<deadline);
        (void)app.poll();
        std::this_thread::yield();
    }
    CHECK(app.text(u8"合成見本"));
    click(app,AI::Transparent);
    app.key({Key::Enter,true});
    CHECK(app.page()==Page::Consent && app.focus()==Back && !app.running());
    CHECK(app.assistant().image_review() && app.assistant().image_review()->request.transparent);
    CHECK(!app.take_packet() && !app.take_submission() && !app.assistant().review());
    const auto enabled=[&](AI command) {
        for (const auto& a:app.assistant().actions()) if (a.id==Id(command)) return a.enabled;
        return false;
    };
    for (int page=0;enabled(AI::Later);++page) {
        CHECK(page<100 && !enabled(AI::Send));
        click(app,AI::Later);
    }
    CHECK(enabled(AI::Send));
    click(app,AI::Send);
    CHECK(app.running() && !app.take_packet() && !app.take_submission());
    settle(app);
    CHECK(doc.target()==before && app.page()==Page::None);
    app.key({Key::F8});
    CHECK(app.page()==Page::Results && !enabled(AI::ImageAccept));
    CHECK(app.paint().images.size()==2 && enabled(AI::ImageAccept));
    CHECK(doc.target()==before);
}

slpj::Buffer read_file(const Path& path) {
    std::ifstream in(path,std::ios::binary);
    CHECK(in && std::filesystem::is_regular_file(path));
    slpj::Buffer bytes(std::filesystem::file_size(path));
    CHECK(!bytes.empty() && in.read(reinterpret_cast<char*>(bytes.data()),std::streamsize(bytes.size())));
    return bytes;
}

void save(App& app,Format requested,const Path& file) {
    CHECK(!std::filesystem::exists(file) && app.picker()==requested);
    app.picked(file);
    CHECK(app.saving());
    settle(app);
    CHECK(std::filesystem::is_regular_file(file) && app.page()==Page::None);
}

void files(Studio& s) {
    auto& app=s.app;
    const auto target=s.doc().target();
    const auto history=s.doc().undo_depth();
    s.push(FileMenu);
    CHECK(!s.app.bounds(McpMenu).visible() && s.app.bounds(ShareMenu).visible());
    s.push(WritePng);
    save(app,Format::Png,"sheet.png");
    {
        const auto png=read_linear_rgba_png(read_file("sheet.png"));
        CHECK(png.width==App::width && png.height==App::height);
        CHECK(png.pixels.front()==color::Rgba16{} && png.pixels[ink_index].a==32768);
        CHECK(png.pixels[red_index]==color::Rgba16{65535,0,0,65535});
        CHECK(png.pixels[center]==color::from_srgb8({11,188,79,255}));
        CHECK(png.pixels[center+1]==color::from_srgb8({32,108,192,255}));
    }
    CHECK(app.unsaved());
    s.push(FileMenu);
    s.push(Export);
    s.push(WritePsd);
    save(app,Format::Psd,"sheet.psd");
    {
        const auto layered=psd::read_psd(read_file("sheet.psd"));
        CHECK(layered.can_rewrite() && layered.layers().size()==3);
        CHECK(layered.layers()[0].pixels[red_index]==psd::Rgba8{255,0,0,255});
        CHECK(layered.layers()[1].pixels[center]==psd::Rgba8{228,108,48,255});
        CHECK(layered.layers()[2].pixels[center]==psd::Rgba8{11,188,79,255});
        CHECK(layered.layers()[2].pixels[center+1].a==0);
        CHECK(layered.preview()[center]==layered.layers()[2].pixels[center]);
    }
    CHECK(app.unsaved());
    app.key({Key::S,true});
    save(app,Format::Slpj,"sheet.slpj");
    CHECK(!app.unsaved() && s.doc().target()==target && s.doc().undo_depth()==history);
}

void reload(Studio& s,std::string_view action) {
    auto& app=s.app;
    const auto old=s.doc().target();
    app.key({Key::O,true});
    CHECK(app.picker()==Format::Open);
    app.picked(action=="broken" ? "broken.slpj" : "sheet.slpj");
    settle(app);
    if (action=="broken") {
        CHECK(app.page()==Page::None && s.doc().target()==old);
        return;
    }
    // A pending proposal needs an explicit decision even on a clean
    // document without an F8 draft.
    CHECK(app.page()==Page::Switch && app.focus()==Back);
    CHECK(contains(app.paint(),u8"ローカル共有を解除"));
    if (action=="keep") {
        s.push(Back);
        CHECK(app.page()==Page::None && s.doc().target()==old);
        return;
    }
    s.push(SwitchDocument);
    CHECK(!app.poll() && app.input_text().empty() && !app.unsaved());
    const auto& fresh=s.doc();
    CHECK(fresh.target().document!=old.document && fresh.layers().layer_count()==4);
    CHECK(!fresh.undo_depth() && !fresh.redo_depth() && app.workbench()->stabilization()==100);
    const auto& brush=app.dock()->tools();
    CHECK(brush.stabilization==100 && brush.radius_px==1);
    CHECK(brush.foreground==color::Rgba16{65535,0,0,65535});
    CHECK(encode_png(fresh)==read_file("sheet.png"));
    click(app,workbench::Actual);
    CHECK(visible(app,red_x,red_y)==0xff0000 && visible(app,959,539)==0x0bbc4f);
}

void edit_copy(Studio& s) {
    auto& app=s.app;
    const auto p=app.workbench()->layout().paper;
    const int u=p.x+900,v=p.y+500;
    const auto at=[&]{return generation::layer_pixel(s.doc(),s.doc().target().layer,900,500);};
    CHECK(!at().a);
    pen(app,A::Down,u,v);
    pen(app,A::Up,u,v,0,11,false);
    const auto sample=at();
    CHECK(sample==color::Rgba16{65535,0,0,65535} && app.unsaved() && s.doc().undo_depth()==1);
    app.key({Key::Z,true});
    CHECK(!at().a && s.doc().redo_depth()==1);
    app.key({Key::Y,true});
    CHECK(at()==sample);
    app.key({Key::S,true,true});
    save(app,Format::Slpj,"edited.slpj");
    slpj::Opened restored;
    CHECK(slpj::open(read_file("edited.slpj"),211,restored)==slpj::Error::None);
    const auto& after=restored.session->document();
    CHECK(after.layers().layer_count()==4 && generation::layer_pixel(after,after.target().layer,900,500)==sample);
}

} // namespace

void workflow_action(Studio& s,std::string_view command) {
    if (command=="ink") draw_ink(s.app);
    else if (command=="color-down") begin_color(s.app);
    else if (command=="color-up") finish_color(s.app);
    else if (command=="preview") preview(s.app);
    else if (command=="place") click(s.app,AI::ImageAccept);
    else if (command=="discard") click(s.app,AI::ImageReject);
    else if (command=="files") files(s);
    else if (command=="broken" || command=="keep" || command=="reload") reload(s,command);
    else if (command=="edit-copy") edit_copy(s);
    else s.action(command);
}
} // namespace exercise
