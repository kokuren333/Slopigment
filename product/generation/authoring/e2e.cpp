// SPDX-License-Identifier: Apache-2.0
// Production GUI, MCP assistant, generation services, raster and project IO.
// Only the external CLI is replaced, inside a disposable synthetic package.
#include "platform/codex/process.hpp"
#include "product/codexlive/service.hpp"
#include "product/generation/api.hpp"
#include "product/gui/probe.hpp"
#include "product/slpj/module.hpp"
#include "product/workbench/module.hpp"
#include "tools/assistant/json.hpp"
#include "test_support.hpp"
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>

int offline_peer(int,char**);
int creation_peer(int,char**);
namespace {
using namespace slopigment;
using namespace studio;
using namespace gui;
using namespace gui::probe;
using namespace std::chrono_literals;
using AI=aw::Command;
namespace fs=std::filesystem;
constexpr int width=63,height=47;
constexpr Bounds page{0,0,width,height};
constexpr LayerId person=17,hidden=3;
const auto blue=color::from_srgb8({32,119,237,255});
const auto black=color::from_srgb8({0,0,0,255});
const auto source=Path(u8"合成.slpj");

void write(const Path& file,const slpj::Buffer& bytes) {
    CHECK(std::ofstream(file,std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()),
                                                    std::streamsize(bytes.size())));
}
slpj::Buffer save(const core::Document& doc) {
    slpj::Buffer bytes;
    CHECK(slpj::encode(doc,900,bytes)==slpj::Error::None);
    return bytes;
}
void original() {
    const LayerModel::InitialLayer layers[]{{{person},"人物"},{{hidden,false},"非表示"}};
    core::RasterSnapshot raster(width,height,layers,person,person,600);
    Canvas::Tile ink{};
    ink[0]=65535;
    ink[23*Canvas::side+31]=65535;
    raster.insert_tile(person,0,0,ink);
    Canvas::Tile secret{};
    secret[23*Canvas::side+32]=65535;
    raster.insert_tile(hidden,0,0,secret);
    raster.lock_layer(hidden);
    slpj::Buffer file;
    CHECK(slpj::encode(raster,900,file)==slpj::Error::None);
    write(source,file);
}
Services production() {
    Services result;
    codex::connect(result,codex::local_cli());
    CHECK(!result.creation);
    return result;
}
struct Studio {
    App app{production()};
    const core::Document& doc() const { return app.session().document(); }
    void wait(auto ready) {
        const auto until=std::chrono::steady_clock::now()+12s;
        do {
            (void)app.poll();
            if (fs::exists("fixture-failed")) {
                std::ifstream f("fixture-failed");
                throw std::runtime_error("peer failed "+std::string(std::istreambuf_iterator<char>(f),{}));
            }
            if (ready()) return;
            std::this_thread::sleep_for(2ms);
        } while (std::chrono::steady_clock::now()<until);
        throw std::runtime_error("timeout "+std::to_string(int(app.page()))+" "+bytes(app.status()));
    }
    bool enabled(Id id) const {
        for (const auto& i:app.actions()) if (i.action.id==id) return i.action.enabled;
        return false;
    }
    bool enabled(AI command) const { return enabled(assistant_id(command)); }
    void push(Id id) {
        if (!enabled(id)) throw std::runtime_error("disabled "+std::to_string(id)+" "+bytes(app.status()));
        click(app,id);
    }
    void push(AI command) { push(assistant_id(command)); }
    void open(bool pending_text=false) {
        const auto prior=doc().target();
        app.key({Key::O,true});
        CHECK(app.picker()==Format::Open);
        app.picked(fs::absolute(source));
        wait([&]{return !app.reading();});
        if (pending_text) {
            CHECK(app.page()==Page::Switch && app.focus()==Back && doc().target()==prior);
            CHECK(!app.input_text().empty());
            push(SwitchDocument);
        }
        CHECK(app.page()==Page::None && doc().target().document!=prior.document && app.input_text().empty());
        CHECK(doc().target().layer==person && doc().locked(hidden));
        (void)app.paint(true);
    }
    void menu() {
        push(FileMenu);
        push(McpMenu);
        (void)app.paint(true);
    }
    void connect(Id grant) {
        for (auto file:{"started","assistant","inventory","thread","stopped","assistant-stopped"})
            fs::remove(file);
        CHECK(std::ofstream("mode")<<(grant==McpPropose ? "creation-consult" : "creation"));
        menu();
        push(grant);
        wait([&]{return contains(app.paint(true),u8"MCP 準備完了");});
        CHECK(fs::exists("assistant") && fs::exists("inventory") && !fs::exists("thread"));
        push(Back);
    }
    void drain() {
        wait([&]{return !app.poll();});
        CHECK(fs::exists("stopped") && fs::exists("assistant-stopped") && !app.running());
        CHECK(!enabled(ShareAccept) && !app.take_packet() && !app.take_submission());
    }
    void disconnect() {
        menu();
        push(ShareStop);
        drain();
    }
    void draft(View text,AI command=AI::Consult) {
        std::cout<<"creative_e2e "<<bytes(text)<<std::endl;
        app.key({Key::F8});
        CHECK(app.editing() && contains(app.paint(true),u8"Codex MCP"));
        wait([&]{return app.assistant().offer()!=nullptr;});
        CHECK(app.assistant().offer()->id=="synthetic");
        if (app.assistant().effort()!="high") push(Efforts);
        app.key({Key::A,true});
        CHECK(app.text(text));
        push(command);
        CHECK(app.input_text()==bytes(text));
    }
    Bounds crop() {
        const auto& layout=app.workbench()->layout();
        const auto r=layout.visible;
        const int dx=r.width/6,dy=r.height/6;
        const auto lo=layout.pixel_at(x(r)-dx,y(r)-dy),hi=layout.pixel_at(x(r)+dx,y(r)+dy);
        CHECK(lo && hi);
        push(AI::SelectArea);
        mouse(app,A::Down,x(r)-dx,y(r)-dy);
        mouse(app,A::Up,x(r)+dx,y(r)+dy,false);
        Bounds area{lo->x,lo->y,hi->x+1,hi->y+1};
        CHECK(app.assistant().rectangle() && aw::same(area,*app.assistant().rectangle()));
        CHECK(area.left>0 && area.left<31 && area.right>32 && area.right<width);
        return area;
    }
    void attach(std::uint8_t value,AI remove) {
        const auto path=fs::absolute(Path(u8"添付元.png"));
        write(path,encode_rgba_png(RgbaImage{2,1,{value,35,70,255,21,34,11,0}}));
        push(AI::Attach);
        CHECK(app.picker()==Format::Reference);
        app.picked(path);
        wait([&]{return enabled(remove);});
        CHECK(fs::remove(path)); // no path is needed again, even for consent
    }
    void review(std::string_view kind,Bounds b=page,int images=0) {
        const auto before=save(doc());
        const auto target=doc().target();
        const auto count=fs::exists("turns") ? fs::file_size("turns") : 0;
        const auto size=std::to_string(b.right-b.left)+" x "+std::to_string(b.bottom-b.top);
        CHECK(std::ofstream("scenario")<<assistant::dump(assistant::Object{
            {"kind",kind},{"size",size},{"prompt",app.input_text()},{"images",images}}));
        push(ApplyText);
        CHECK(!enabled(SendNow) && app.page()==Page::Consent);
        wait([&]{return app.bounds(SendNow).visible();});
        do {
            const auto frame=app.paint(true);
            CHECK(frame.images.size()==std::size_t(images) && !contains(frame,u8"添付元"));
            if (!enabled(Next)) break;
            CHECK(!enabled(SendNow));
            push(Next);
        } while (true);
        CHECK((!count && !fs::exists("turns")) || fs::file_size("turns")==count);
        push(SendNow);
        CHECK(app.running() && !app.take_packet() && !app.take_submission());
        wait([&]{return !app.running();});
        if (!contains(app.paint(true),u8"MCP 提案あり"))
            throw std::runtime_error("no preview "+bytes(app.status()));
        CHECK(!fs::exists("thread") && !fs::exists("stopped"));
        CHECK(fs::file_size("turns")==count+1 && fs::file_size("workers")==count+1);
        app.key({Key::F8});
        CHECK(app.page()==Page::Results && !enabled(ShareAccept));
        wait([&]{return app.paint(true).images.size()==2;});
        CHECK(enabled(ShareAccept) && target==doc().target() && save(doc())==before);
    }
    LayerId accept(bool background=false) {
        const auto t=doc().target();
        const auto depth=doc().undo_depth();
        const auto n=doc().layers().layer_count();
        push(ShareAccept);
        CHECK(doc().target()==Target{t.document,t.revision+1,t.layer});
        CHECK(doc().undo_depth()==depth+1 && doc().layers().layer_count()==n+1);
        CHECK(app.unsaved() && contains(app.paint(true),u8"MCP 準備完了"));
        const auto id=doc().layers().layer_at(background?1:n).id;
        CHECK(id==doc().undo_layer());
        const auto encoded=save(doc());
        slpj::Opened loaded;
        CHECK(slpj::open(encoded,500,loaded)==slpj::Error::None);
        CHECK(save(loaded.session->document())==encoded);
        return id;
    }
};

void view_only() {
    Studio w;
    w.push(HelpMenu);
    CHECK(contains(w.app.paint(),u8"ナビゲーター"));
    w.app.key({Key::PageDown});
    CHECK(contains(w.app.paint(),u8"提案へ"));
    bool attachment=false,methods=false;
    while (w.enabled(Next)) {
        w.push(Next);
        const auto guide=w.app.paint();
        attachment|=contains(guide,u8"合成を添付");
        methods|=contains(guide,u8"ブラシ加筆");
    }
    CHECK(attachment && methods);
    w.app.key({Key::Escape});
    const auto v=w.app.workbench()->layout().visible;
    pen(w.app,A::Down,x(v),y(v));
    pen(w.app,A::Up,x(v),y(v),0,11,false);
    const auto initial=save(w.doc());
    const auto target=w.doc().target();
    w.connect(McpView);
    w.draft(u8"合成の相談");
    for (auto mode:{AI::Paint,AI::Retouch,AI::Background,AI::Canvas,AI::Attach}) {
        CHECK(!w.enabled(mode));
        click(w.app,mode);
        CHECK(!w.app.assistant().creating() && !w.app.picker());
    }
    w.push(ApplyText);
    CHECK(contains(w.app.paint(true),u8"MCP 閲覧のみ"));
    while (w.enabled(Next)) w.push(Next);
    w.push(SendNow);
    w.wait([&]{return w.app.assistant().page()==aw::Page::Result;});
    CHECK(w.app.assistant().answer()=="合成の回答" && fs::exists("view-only"));
    w.app.key({Key::F8});
    w.push(AI::Reject);
    w.disconnect();
    CHECK(!fs::exists("turns") && w.doc().target()==target && save(w.doc())==initial);
}

void consent_reflow(Studio& w) {
    const auto initial=save(w.doc());
    Text lines;
    for (int i=0;i<48;++i) lines+=u8"この行も確認する\n";
    w.draft(lines,AI::Canvas);
    w.app.resize(App::minimum);
    w.push(ApplyText);
    CHECK(contains(w.app.paint(),u8"OpenAI") && !w.enabled(SendNow));
    w.push(Next);
    CHECK(!contains(w.app.paint(),u8"OpenAI") && w.enabled(Previous));
    w.app.resize(App::initial);
    CHECK(!w.enabled(SendNow) && !w.enabled(Next));
    CHECK(contains(w.app.paint(),u8"OpenAI") && !w.enabled(Previous) && w.enabled(Next));
    w.push(Back);
    w.app.key({Key::Escape});
    CHECK(!w.app.running() && !fs::exists("turns") && save(w.doc())==initial);
}

void creation() {
    original();
    Studio w;
    w.open();
    w.connect(McpPropose);
    const auto& doc=w.doc();
    consent_reflow(w);
    w.draft(u8"目を少し大きく",AI::Retouch);
    CHECK(!w.enabled(ApplyText));
    const auto area=w.crop();
    CHECK(!w.enabled(ApplyText));
    w.push(AI::Composite);
    RgbaImage crop{area.right-area.left,area.bottom-area.top,{}};
    for (int y=area.top;y<area.bottom;++y) for (int x=area.left;x<area.right;++x) {
        const std::uint8_t v=x==31 && y==23 ? 0 : 255;
        crop.rgba.insert(crop.rgba.end(),{v,v,v,255});
    }
    write("expected1",encode_rgba_png(crop));
    w.review("selected crop",area,1);
    const auto eye=w.accept();
    const auto edit=doc.layer_pixels(eye);
    CHECK(edit.pixel(31,23)==blue && !edit.pixel(area.left-1,area.top).a);
    for (int y=0;y<height;++y) for (int x=0;x<width;++x) {
        const bool inside=x>=area.left && x<area.right && y>=area.top && y<area.bottom;
        CHECK(edit.pixel(x,y)==(inside ? blue : color::Rgba16{}));
    }
    w.draft(u8"人物の後ろに夜空を描いて",AI::Background);
    w.review("background layer");
    const auto sky=w.accept(true);
    CHECK(doc.layers().layer_at(2).id==person && doc.layers().layer_at(3).id==hidden);
    CHECK(doc.layer_pixels(sky).pixel(0,0)==blue && generation::composite(doc,0,0)==black);
    CHECK(generation::composite(doc,1,0)==blue && doc.layers().layer_at(4).id==eye);

    w.draft(u8"赤い線をブラシで引いて",AI::Paint);
    w.attach(12,AI::Remove1);
    w.attach(34,AI::Remove2);
    w.attach(56,AI::Remove3);
    CHECK(!w.enabled(AI::Attach));
    w.push(AI::Remove2);
    w.attach(78,AI::Remove3);
    int index=0;
    for (std::uint8_t v:{12,56,78})
        write("expected"+std::to_string(++index),encode_rgba_png(RgbaImage{2,1,{v,35,70,255,0,0,0,0}}));
    w.review("strokes JSON",page,3);
    const auto line=w.accept();
    const auto red=doc.layer_pixels(line).pixel(6,3);
    CHECK(red.r && red.a && !red.g && !red.b && !doc.layer_pixels(line).pixel(0,0).a);

    w.draft(u8"白紙から海を描いて",AI::Canvas);
    CHECK(!w.enabled(AI::Composite) && !w.enabled(AI::Remove1));
    w.review("blank canvas");
    const auto canvas=w.accept();
    for (int y=0;y<height;++y) for (int x=0;x<width;++x)
        CHECK(doc.layer_pixels(canvas).pixel(x,y)==blue);
    for (int y=0;y<height;++y) for (int x=0;x<width;++x) {
        const bool ink=(!x && !y) || (x==31 && y==23);
        CHECK(doc.layer_pixels(person).pixel(x,y)==(ink ? black : color::Rgba16{}));
        CHECK(doc.layer_pixels(hidden).pixel(x,y)==(x==32 && y==23 ? black : color::Rgba16{}));
    }
    const auto accepted=save(doc);
    w.draft(u8"採用せずに比較",AI::Canvas);
    w.review("blank canvas");
    w.push(ShareReject);
    CHECK(save(doc)==accepted && doc.undo_depth()==4);
    // The original MCP peer must now see the four accepted layers under
    // the same grant, and only after a fresh consultation consent.
    const auto target=doc.target();
    const auto workers=fs::file_size("workers");
    w.draft(u8"合成の相談");
    w.push(ApplyText);
    CHECK(contains(w.app.paint(true),u8"MCP 閲覧と画像提案"));
    while (w.enabled(Next)) w.push(Next);
    CHECK(!fs::exists("thread") && !fs::exists("stopped"));
    w.push(SendNow);
    w.wait([&]{return w.app.assistant().page()==aw::Page::Result;});
    CHECK(w.app.assistant().answer()=="合成の回答" && fs::exists("updated-canvas"));
    w.app.key({Key::F8});
    w.push(AI::Reject);
    CHECK(target==doc.target() && save(doc)==accepted && fs::file_size("workers")==workers);
    CHECK(contains(w.app.paint(true),u8"MCP 準備完了"));
    // Manual edits invalidate the binding. Undo all four insertions and
    // reapply them, checking the original structure and accepted pixels.
    for (int i=0;i<4;++i) {
        w.app.key({Key::Z,true});
        if (!i) w.drain();
        CHECK(doc.layers().layer_count()==std::size_t(6-i));
    }
    CHECK(doc.layers().layer_at(1).id==person && doc.layers().layer_at(2).id==hidden);
    CHECK(!generation::has_color(doc) && doc.locked(hidden) && !doc.undo_depth());
    for (int i=0;i<4;++i) w.app.key({Key::Y,true});
    CHECK(doc.undo_depth()==4 && !doc.redo_depth() && doc.layers().layer_at(2).id==person);
    CHECK(doc.layer_pixels(doc.layers().layer_at(1).id).pixel(0,0)==blue);
    CHECK(generation::composite(doc,width-1,height-1)==blue);
    const auto restored=save(doc);
    w.app.key({Key::S,true});
    CHECK(w.app.saving());
    w.wait([&]{return !w.app.saving();});
    CHECK(!w.app.unsaved());
    w.open(true);
    CHECK(save(w.doc())==restored && !w.doc().undo_depth());

    for (bool disconnect:{true,false}) {
        w.connect(McpPropose);
        w.draft(u8"失効の確認",AI::Canvas);
        w.review("blank canvas");
        w.push(Back);
        if (disconnect) {
            w.disconnect();
            CHECK(save(w.doc())==restored);
        } else {
            w.app.key({Key::N,true,true});
            w.drain();
            CHECK(w.doc().layers().layer_count()==8 && !w.doc().undo_depth());
        }
        CHECK(!w.enabled(ShareAccept));
    }
}
} // namespace

int slopigment_cli(int argc,char** argv) try {
    const std::string_view arg=argc>1?argv[1]:"";
    if (arg=="--version" || arg=="login") return offline_peer(argc,argv);
    if (arg=="app-server") {
        for (int i=2;i<argc;++i)
            if (std::string_view(argv[i]).starts_with("mcp_servers={slopigment=")) return offline_peer(argc,argv);
        return creation_peer(argc,argv);
    }
    CHECK(arg=="--creative");
    const auto self=fs::absolute(Path(std::u8string(argv[0],argv[0]+std::string_view(argv[0]).size())));
    CHECK(codex::native::executable()==self.parent_path()/("codex"+self.extension().string()));
    CHECK(fs::current_path()==self.parent_path().parent_path() && fs::equivalent(fs::temp_directory_path(),"."));
    view_only();
    creation();
    return 0;
} catch (const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
#ifndef SLOPIGMENT_WIDE_ENTRY
int main(int argc,char** argv) { return slopigment_cli(argc,argv); }
#endif
