// SPDX-License-Identifier: Apache-2.0
#include "product/generation/authoring/offline.hpp"
#include "product/generation/livepaint/ink.hpp"
#include "product/gui/probe.hpp"
#include "product/workbench/module.hpp"
#include "test_support.hpp"
#include <algorithm>
#include <chrono>
#include <fstream>
#include <iostream>
#include <set>
#include <thread>

int offline_peer(int,char**);
namespace {
using namespace slopigment;
using namespace studio;
using namespace gui;
using namespace gui::probe;
using namespace std::chrono_literals;
using AI=aw::Command;
using offline::Fault;
using creative::Mode;
namespace fs=std::filesystem;
auto& calls=offline::log;

void mark(const char* name) { CHECK(std::ofstream(name).put('1')); }
void scenario(std::string_view name) {
    CHECK(!fs::exists("fixture-failed"));
    for (auto event:{"version","started","assistant","inventory","models","thread","verified","turn1",
                    "proposed","assistant-stopped","stopped","exit","running","running-blocked",
                    "review","review-blocked"}) fs::remove(event);
    CHECK(std::ofstream("mode")<<name);
    std::cout<<"creative_ui "<<name<<std::endl;
}
std::set<AI> pressed;
struct Window {
    std::atomic<int> unrelated{};
    Services services(bool injected) {
        Services s;
        s.discover=[this](std::uint64_t id,std::stop_token) { ++unrelated; return offers(id); };
        s.launch=[this](aw::Submission) { ++unrelated; return false; };
        if (injected) s.creation=offline::backend();
        return s;
    }
    App app;
    const core::Document& doc;
    Window(bool injected=true) : app(services(injected)),doc(app.session().document()) {
        CHECK(app.workbench() && app.assistant().studio());
        (void)app.paint(true);
        CHECK(!app.poll());
    }
    void wait(auto ready) {
        const auto until=std::chrono::steady_clock::now()+8s;
        do {
            (void)app.poll();
            CHECK(!unrelated && !calls.wrong_thread && !fs::exists("fixture-failed"));
            if (ready()) return;
            std::this_thread::sleep_for(2ms);
        } while (std::chrono::steady_clock::now()<until);
        throw std::runtime_error("timeout at page "+std::to_string(int(app.page()))+" "+bytes(app.status()));
    }
    bool enabled(Id id) const {
        std::set<Id> found;
        bool enabled=false;
        for (const auto& item:app.actions()) {
            const auto& a=item.action;
            CHECK(a.id && item.route && found.insert(a.id).second);
            CHECK(a.bounds.visible() && app.bounds(a.id)==a.bounds);
            if (a.id==id) enabled=a.enabled;
        }
        return enabled;
    }
    bool enabled(AI c) const { return enabled(assistant_id(c)); }
    void push(Id id) {
        if (!enabled(id)) std::cerr<<"disabled "<<id<<" page "<<int(app.page())<<" "<<bytes(app.status())<<'\n';
        CHECK(enabled(id));
        click(app,id);
    }
    void push(AI c) {
        if (c>=AI::Paint && c<=AI::Remove3)
            CHECK(panel_routes[Id(c)-1].access==Access::Local);
        push(assistant_id(c));
        pressed.insert(c);
    }
    bool shows(View text) {
        const auto frame=app.paint(true);
        for (const auto& d:frame.foreground) {
            CHECK(d.text.find(u8"private-")==Text::npos && d.text.find(u8"非公開の名前")==Text::npos);
            CHECK(d.text.find(u8"--session")==Text::npos);
        }
        return contains(frame,text);
    }
    void menu() {
        push(FileMenu);
        push(McpMenu);
        CHECK(app.page()==Page::Mcp);
        (void)app.paint(true);
    }
    void connect(std::string_view mode="creation",Id grant=McpPropose) {
        scenario(mode);
        menu();
        push(grant);
        wait([&]{return shows(u8"MCP 準備完了");});
        CHECK(!fs::exists("thread") && !fs::exists("models"));
        push(Back);
    }
    void drain() {
        wait([&]{return !app.poll();});
        CHECK(!app.running() && !app.take_submission() && !app.take_packet());
        CHECK(fs::exists("stopped") && fs::exists("assistant-stopped"));
    }
    void disconnect() {
        menu();
        push(ShareStop);
        drain();
    }
    void draft(View text=u8"目を少し大きく") {
        app.key({Key::F8});
        CHECK(app.editing() && app.page()==Page::Prompt && shows(u8"Codex MCP"));
        wait([&]{return app.assistant().offer()!=nullptr;});
        CHECK(app.assistant().offer()->id=="synthetic");
        if (app.assistant().effort()!="high") push(Efforts);
        app.key({Key::A,true});
        CHECK(app.text(text));
        CHECK(!enabled(Full) && !enabled(Center));
    }
    Bounds area(int radius=12) {
        const auto& layout=app.workbench()->layout();
        const auto v=layout.visible;
        const int u=x(v),j=y(v);
        const auto first=layout.pixel_at(u-radius,j-radius);
        const auto last=layout.pixel_at(u+radius,j+radius);
        CHECK(first && last);
        push(AI::SelectArea);
        CHECK(app.assistant().selecting());
        mouse(app,A::Down,u+radius,j+radius);
        mouse(app,A::Update,u,j);
        mouse(app,A::Up,u-radius,j-radius,false);
        CHECK(!app.assistant().selecting());
        const Bounds b{first->x,first->y,last->x+1,last->y+1};
        CHECK(app.assistant().rectangle() && aw::same(b,*app.assistant().rectangle()));
        return b;
    }
    void stroke(unsigned pressure=1024) {
        const auto v=app.workbench()->layout().visible;
        pen(app,A::Down,x(v),y(v),pressure);
        CHECK(doc.drawing());
        pen(app,A::Up,x(v),y(v),0,11,false);
        CHECK(!doc.drawing());
    }
    void attach(Path path) {
        push(AI::Attach);
        CHECK(app.picker()==Format::Reference && app.actions().empty());
        app.picked(std::move(path));
    }
    void check(View label,int images=0) {
        const int n=calls.calls();
        push(ApplyText);
        CHECK(app.page()==Page::Consent && app.focus()==Back && !enabled(SendNow));
        wait([&]{return app.bounds(SendNow).visible();});
        CHECK(!enabled(SendNow));
        click(app,SendNow);
        CHECK(!app.running() && app.page()==Page::Consent);
        bool model{},provider{},quota{},cost{},region{},order{},effort{},prompt{};
        do {
            const auto frame=app.paint(true);
            CHECK(contains(frame,label) && frame.images.size()==std::size_t(images));
            for (const auto& image:frame.images) {
                CHECK(image.bounds.visible());
                CHECK(image.pixels.size()==std::size_t(image.bounds.width)*image.bounds.height);
            }
            CHECK(!contains(frame,u8"非公開の名前") && !contains(frame,u8"private-"));
            model|=contains(frame,u8"synthetic");
            provider|=contains(frame,u8"OpenAI");
            quota|=contains(frame,u8"利用枠");
            cost|=contains(frame,u8"費用");
            region|=contains(frame,u8"左 ");
            order|=contains(frame,label==u8"背景" ? u8"全レイヤーの下" : u8"全レイヤーの上");
            effort|=contains(frame,u8"high");
            prompt|=contains(frame,u8"目を少し大きく");
            if (!enabled(Next)) break;
            CHECK(!enabled(SendNow));
            push(Next);
            CHECK(!enabled(Next) && !enabled(SendNow));
        } while (true);
        CHECK(model && provider && quota && cost && region && order && effort && prompt);
        CHECK(calls.calls()==n && !app.running() && enabled(SendNow));
        CHECK(!app.take_submission() && !app.take_packet());
    }
    void send() {
        const auto before=calls.calls();
        push(SendNow);
        CHECK(app.page()==Page::None && app.running() && !app.take_packet() && !app.take_submission());
        const auto id=app.running();
        app.reply(id,doc.target(),{},u8"別経路の応答");
        app.failed(id);
        CHECK(!app.set_catalog(offers(999)) && !app.progress(id,50) && app.running()==id);
        wait([&]{return calls.calls()==before+1;});
        CHECK(calls.sent.request.prompt=="目を少し大きく" && calls.sent.request.model=="synthetic");
        CHECK(calls.sent.request.effort=="high" && calls.sent.request.target==doc.target());
        CHECK(calls.sent.width==doc.layers().width() && calls.sent.height==doc.layers().height());
        CHECK(!fs::exists("thread"));
    }
    void wait_reply() {
        wait([&]{return !app.running();});
        CHECK(!calls.active && !fs::exists("stopped") && !app.take_submission());
    }
    Frame compare() {
        wait_reply();
        CHECK(app.page()==Page::None && shows(u8"MCP 提案あり"));
        app.key({Key::F8});
        CHECK(app.page()==Page::Results && !enabled(ShareAccept) && !enabled(ApplyText));
        const auto r=app.bounds(ShareAccept);
        CHECK(r.visible());
        const auto before=doc.target();
        mouse(app,A::Down,x(r),y(r));
        CHECK(!app.mouse_captured());
        wait([&]{return app.paint().images.size()==2;});
        mouse(app,A::Up,x(r),y(r),false);
        CHECK(enabled(ShareAccept) && doc.target()==before);
        return app.paint(true);
    }
};

Path reference(std::u8string_view name,std::uint8_t red) {
    const auto file=fs::absolute(Path(name));
    const auto png=encode_rgba_png(RgbaImage{2,1,{red,48,59,255,23,45,67,0}});
    CHECK(std::ofstream(file,std::ios::binary).write(reinterpret_cast<const char*>(png.data()),png.size()));
    return file;
}

void grants_and_switching() {
    {
        CHECK(authoring::linked_backend() && authoring::linked_backend()->available());
        Window production(false);
        production.connect();
        production.draft();
        CHECK(!production.shows(u8"未統合") && production.enabled(AI::Paint) && production.enabled(ApplyText));
        production.app.key({Key::Escape});
        production.disconnect();
    }
    Window w;
    w.connect("creation",McpView);
    w.draft();
    CHECK(w.shows(u8"閲覧のみ") && w.enabled(AI::Consult));
    for (auto c:{AI::Paint,AI::Retouch,AI::Background,AI::Canvas}) {
        CHECK(!w.enabled(c));
        click(w.app,c);
        CHECK(!w.app.assistant().creating());
    }
    CHECK(!w.enabled(AI::Attach));
    w.push(ApplyText);
    CHECK(w.app.page()==Page::Consent && w.shows(u8"MCP 閲覧のみ"));
    w.push(Back);
    w.app.key({Key::Escape});
    w.disconnect();

    w.stroke();
    w.connect("propose");
    w.draft(u8"合成の相談");
    w.push(AI::Paint);
    CHECK(w.app.input_text()=="合成の相談");
    w.push(AI::Composite);
    w.attach(reference(u8"非公開の名前1.png",202));
    w.wait([&]{return w.enabled(AI::Remove1);});
    CHECK(w.shows(u8"参考 1 を外す"));
    w.push(AI::Consult);
    CHECK(!w.app.assistant().creating() && !w.enabled(AI::Attach));
    w.push(AI::Paint);
    CHECK(!w.enabled(AI::Remove1) && !w.app.assistant().include_composite());
    w.push(AI::Consult);
    w.push(ApplyText);
    CHECK(w.shows(u8"Codex MCP 相談"));
    while (w.enabled(Next)) w.push(Next);
    w.push(SendNow);
    w.wait([&]{return w.app.assistant().page()==aw::Page::Result;});
    CHECK(w.app.assistant().answer()=="合成の回答" && fs::exists("proposed"));
    w.app.key({Key::F8});
    w.push(AI::Reject);
    w.app.key({Key::F8});
    CHECK(w.app.page()==Page::None && !w.enabled(AI::Canvas));
    w.menu();
    w.push(ShareReview);
    w.push(ShareReject);
    w.disconnect();
    CHECK(calls.calls()==0 && !calls.adopted);
}

void file_errors(Window& w) {
    const auto decode=calls.decode.load();
    w.attach({});
    CHECK(!w.app.picker() && w.enabled(AI::Attach));
    w.attach(fs::absolute("ignored.psd"));
    w.wait([&]{return w.enabled(AI::Attach);});
    CHECK(w.shows(u8"PNG または JPEG") && calls.decode==decode);
    mark("large.png");
    fs::resize_file("large.png",authoring::file_limit+1);
    w.attach(fs::absolute("large.png"));
    w.wait([&]{return w.enabled(AI::Attach);});
    CHECK(w.shows(u8"16 MiB") && calls.decode==decode);
    mark("bad.JpEg");
    w.attach(fs::absolute("bad.JpEg"));
    w.wait([&]{return w.enabled(AI::Attach);});
    CHECK(w.shows(u8"画像を開けません") && calls.decode==decode+1);
    auto path=reference(u8"非公開の名前2.PNG",18);
    calls.fault=Fault::Thumbnail;
    w.attach(path);
    w.wait([&]{return w.enabled(AI::Attach);});
    CHECK(w.shows(u8"画像を開けません") && !w.enabled(AI::Remove1));
    calls.fault=Fault::None;
    calls.hold_file=true;
    w.attach(path);
    CHECK(!w.enabled(ApplyText) && !w.enabled(AI::Attach));
    w.push(AI::Consult);
    calls.hold_file=false;
    w.wait([&]{return w.enabled(ApplyText);});
    w.push(AI::Paint);
    CHECK(!w.enabled(AI::Remove1));
}

void references_and_paint() {
    Window w;
    w.stroke(720);
    w.connect("creation-write");
    w.draft();
    w.push(AI::Paint);
    file_errors(w);
    const auto first=reference(u8"非公開の名前1.png",192);
    const auto second=reference(u8"非公開の名前2.PNG",18);
    const auto third=reference(u8"非公開の名前3.png",30);
    const auto attach=[&](Path path,AI remove) {
        w.attach(std::move(path));
        w.wait([&]{return w.enabled(remove);});
        CHECK(!w.shows(u8"非公開の名前"));
    };
    attach(first,AI::Remove1);
    attach(second,AI::Remove2);
    attach(third,AI::Remove3);
    CHECK(!w.enabled(AI::Attach));
    click(w.app,AI::Attach);
    CHECK(!w.app.picker());
    w.push(AI::Remove2);
    CHECK(w.enabled(AI::Remove2) && !w.enabled(AI::Remove3));
    attach(second,AI::Remove3);
    w.push(AI::Remove3);
    w.push(AI::Remove1);
    attach(first,AI::Remove2);
    attach(second,AI::Remove3);
    CHECK(calls.calls()==0 && !fs::exists("thread"));
    fs::remove(first);
    fs::remove(second);
    fs::remove(third);
    const auto before=w.doc.target();
    const auto crop=w.area();
    w.push(AI::Composite);
    w.app.resize(App::minimum);
    w.check(u8"ブラシ加筆",4);
    CHECK(calls.confirmed.context && calls.confirmed.references.size()==3);
    w.push(Back);
    CHECK(w.app.editing() && w.app.input_text()=="目を少し大きく");
    w.push(AI::Document);
    CHECK(!w.app.assistant().rectangle());
    w.app.resize(App::initial);
    CHECK(aw::same(crop,w.area()));
    w.check(u8"ブラシ加筆",4);
    const auto thumbnails=w.app.paint(true);
    CHECK(thumbnails.images.size()==4);
    CHECK(thumbnails.images[1].pixels.front()==0x1e303b);
    CHECK(thumbnails.images[2].pixels.front()==0xc0303b);
    CHECK(thumbnails.images[3].pixels.front()==0x12303b);
    calls.hold=true;
    w.send();
    CHECK(calls.paint==1 && calls.generate==0 && calls.sent.mode==Mode::Paint && calls.sent.request.transparent);
    CHECK(calls.sent.context && calls.sent.references.size()==3 && aw::same(calls.sent.request.region,crop));
    CHECK(calls.sent.references[0].rgba[0]==30 && calls.sent.references[1].rgba[0]==192 &&
          calls.sent.references[2].rgba[0]==18);
    const auto& image=*calls.sent.context;
    CHECK(image.width==crop.right-crop.left && image.height==crop.bottom-crop.top);
    bool ink{};
    for (int y=0;y<image.height;++y) for (int x=0;x<image.width;++x) {
        const auto v=w.doc.layers().sample_gray(crop.left+x,crop.top+y);
        const auto p=image.rgba.data()+4*(y*image.width+x);
        CHECK(p[0]==(v+128)/257 && p[1]==p[0] && p[2]==p[0] && p[3]==255);
        ink|=v<65535;
    }
    CHECK(ink && w.doc.target()==before && w.doc.undo_depth()==1);
    mark("running");
    w.wait([&]{return fs::exists("running-blocked");});
    w.app.key({Key::F8});
    CHECK(w.app.page()==Page::Running && !w.enabled(SendNow) && w.enabled(control(C::Cancel)));
    w.push(Back);
    calls.hold=false;
    w.wait_reply();
    mark("review");
    w.wait([&]{return fs::exists("review-blocked");});
    const auto compared=w.compare();
    CHECK(compared.images.size()==2 && contains(compared,u8"最上段"));
    CHECK(compared.images[0].pixels.front()==0xffffff && compared.images[1].pixels.front()==0x2077ed);
    CHECK(calls.previewed && !calls.adopted && w.doc.target()==before);
    w.app.resize({1600,900,144});
    CHECK(!w.enabled(ShareAccept));
    w.wait([&]{return w.app.paint().images.size()==2;});
    w.push(ShareAccept);
    CHECK(calls.adopted==1 && w.app.unsaved() && w.doc.undo_depth()==2 && w.doc.layers().layer_count()==3);
    CHECK(w.doc.target()==Target{before.document,before.revision+1,before.layer});
    CHECK(w.doc.undo_layer()==w.doc.layers().layer_at(2).id && w.doc.undo_layer()!=before.layer);
    CHECK(generation::composite(w.doc,crop.left,crop.top)==color::from_srgb8({32,119,237,255}));
    CHECK(generation::composite(w.doc,crop.left-1,crop.top)==color::from_srgb8({255,255,255,255}));
    CHECK(w.shows(u8"MCP 準備完了"));
    w.draft();
    CHECK(!w.enabled(AI::Remove1));
    w.app.key({Key::Escape});
    w.app.key({Key::Z,true});
    CHECK(w.doc.undo_depth()==1 && w.doc.layers().layer_count()==2);
    w.drain();
    w.app.key({Key::Y,true});
    CHECK(w.doc.undo_depth()==2 && w.doc.layers().layer_count()==3);
}

void image_modes() {
    Window w;
    const auto adopted=calls.adopted;
    w.connect();
    w.draft();
    w.push(AI::Canvas);
    CHECK(!w.enabled(AI::SelectArea) && w.app.assistant().selected(AI::Document));
    w.check(u8"全体作画");
    w.app.poll(false);
    CHECK(!w.enabled(SendNow));
    click(w.app,SendNow);
    CHECK(!w.app.running());
    (void)w.app.poll();
    CHECK(!w.enabled(SendNow) && w.shows(u8"原稿画像　送信なし"));
    w.send();
    CHECK(!calls.sent.context && calls.sent.references.empty() && calls.sent.mode==Mode::Canvas);
    CHECK(aw::same(calls.sent.request.region,App::whole) && !w.doc.undo_depth());
    w.compare();
    w.push(ShareReject);
    CHECK(!w.doc.undo_depth() && w.doc.layers().layer_count()==2);
    w.disconnect();

    w.stroke();
    const auto before=w.doc.target();
    w.connect();
    w.draft();
    w.push(AI::Background);
    const auto b=w.area(20);
    w.check(u8"背景");
    w.send();
    CHECK(calls.sent.mode==Mode::Background && !calls.sent.context && aw::same(calls.sent.request.region,b));
    const auto frame=w.compare();
    CHECK(contains(frame,u8"全レイヤーの下"));
    const auto after=frame.images.at(1).pixels, prior=frame.images.at(0).pixels;
    CHECK(after.front()==0x2077ed && prior.front()==0xffffff);
    CHECK(std::ranges::find(after,0u)!=after.end() && std::ranges::find(prior,0u)!=prior.end());
    w.push(Back);
    w.menu();
    w.push(ShareReview);
    CHECK(w.app.page()==Page::Results && !w.enabled(ShareAccept));
    w.push(ShareReject);
    CHECK(w.doc.target()==before && w.doc.undo_depth()==1 && calls.adopted==adopted);

    w.draft();
    w.push(AI::Retouch);
    CHECK(!w.enabled(ApplyText) && !w.enabled(AI::Document));
    const auto area=w.area(5);
    w.push(AI::Composite);
    w.check(u8"範囲修正",1);
    w.app.key({Key::Escape});
    CHECK(w.app.editing() && !w.app.running());
    w.app.key({Key::Enter,true});
    CHECK(w.app.page()==Page::Consent);
    w.wait([&]{return w.shows(u8"範囲修正") && w.enabled(SendNow);});
    w.send();
    CHECK(calls.sent.mode==Mode::Retouch && calls.sent.context && aw::same(calls.sent.request.region,area));
    w.compare();
    w.push(ShareAccept);
    CHECK(calls.adopted==adopted+1 && w.doc.undo_depth()==2);
    w.draft();
    w.push(AI::Paint);
    const auto color_crop=w.area(16);
    w.push(AI::Composite);
    w.check(u8"ブラシ加筆",1);
    CHECK(calls.confirmed.context);
    const auto& color_image=*calls.confirmed.context;
    bool blue{};
    for (int y=0;y<color_image.height;++y) for (int x=0;x<color_image.width;++x) {
        const int u=x+color_crop.left,v=y+color_crop.top;
        const auto c=generation::composite(w.doc,u,v);
        const auto rgb=livepaint::display_rgb(c,livepaint::ink_only(w.doc,c,u,v));
        const auto p=color_image.rgba.data()+4*(y*color_image.width+x);
        CHECK(p[0]==(rgb>>16) && p[1]==((rgb>>8)&255) && p[2]==(rgb&255) && p[3]==255);
        blue|=rgb==0x2077ed;
    }
    CHECK(blue);
    w.push(Back);
    w.app.key({Key::Escape});
    w.disconnect();
}

void faults_and_stop() {
    Window w;
    w.connect();
    w.draft();
    w.push(AI::Paint);
    w.area();
    const auto t=w.doc.target();
    const auto initial=calls.calls();
    calls.fault=Fault::Validate;
    w.push(ApplyText);
    CHECK(w.app.editing() && calls.calls()==initial && !w.enabled(SendNow) && !w.shows(u8"private-"));
    w.app.key({Key::Escape});
    for (auto fault:{Fault::Target,Fault::Transparent,Fault::Provider,Fault::Throw,Fault::Preview,Fault::Adopt}) {
        calls.fault=fault;
        w.draft();
        w.push(AI::Paint);
        w.area(3);
        w.check(u8"ブラシ加筆");
        w.send();
        w.wait_reply();
        CHECK(!w.shows(u8"private-") && w.doc.target()==t && !w.doc.undo_depth());
        if (fault==Fault::Preview) {
            w.app.key({Key::F8});
            CHECK(w.shows(u8"表示を確認できません") && !w.enabled(ShareAccept));
            w.push(ShareReject);
        } else if (fault==Fault::Adopt) {
            w.compare();
            w.push(ShareAccept);
            CHECK(w.doc.target()==t && !w.doc.undo_depth() && w.shows(u8"MCP 準備完了"));
        } else CHECK(w.shows(u8"MCP 準備完了") && !w.shows(u8"MCP 提案あり"));
    }
    calls.fault=Fault::None;
    const auto stopped=calls.stop.load();
    const auto placed=calls.place.load();
    calls.hold=true;
    w.draft();
    w.push(AI::Paint);
    w.check(u8"ブラシ加筆");
    w.send();
    w.app.key({Key::F8});
    w.push(control(C::Cancel));
    CHECK(!w.app.running() && !w.doc.undo_depth());
    w.wait([&]{return calls.stop==stopped+1 && !calls.active;});
    calls.hold=false;
    w.wait([&]{return w.shows(u8"MCP 準備完了");});
    CHECK(calls.place==placed && calls.calls()==initial+7);
    w.disconnect();
}

void stale_and_disconnect() {
    for (std::string_view scenario:{"disconnect","stroke","layer","creation-fault","close"}) {
        Window w;
        w.connect(scenario);
        w.draft();
        w.push(AI::Paint);
        w.check(u8"ブラシ加筆");
        const auto stopped=calls.stop.load();
        calls.hold=true;
        w.send();
        if (scenario=="disconnect") w.disconnect();
        else {
            if (scenario=="stroke") {
                const auto v=w.app.workbench()->layout().visible;
                pen(w.app,A::Down,x(v),y(v));
                CHECK(w.doc.drawing() && w.app.running() && w.app.poll());
                CHECK(w.app.workbench()->inking());
                pen(w.app,A::Update,x(v)+5,y(v)+2,800);
                pen(w.app,A::Up,x(v)+5,y(v)+2,0,11,false);
                CHECK(w.doc.undo_depth()==1);
            } else if (scenario=="layer") w.app.key({Key::N,true,true});
            else if (scenario=="creation-fault") mark("exit");
            else w.app.close_requested();
            w.drain();
        }
        calls.hold=false;
        CHECK(calls.stop==stopped+1 && w.doc.undo_depth()==(scenario=="stroke"?1u:0u));
        CHECK(w.doc.layers().layer_count()==(scenario=="layer"?3u:2u));
        CHECK(!w.enabled(ShareAccept) && !w.app.running());
    }
    Window w;
    w.connect();
    w.draft();
    w.push(AI::Paint);
    w.area(4);
    w.check(u8"ブラシ加筆");
    w.send();
    w.compare();
    w.push(Back);
    w.disconnect();
    const auto original=w.doc.target();
    w.connect();
    w.draft();
    CHECK(w.doc.target()==original && !w.enabled(ShareAccept) && !w.app.assistant().creating());
    w.push(AI::Canvas);
    w.check(u8"全体作画");
    w.app.close_requested();
    w.drain();
    CHECK(w.doc.target()==original && !w.doc.undo_depth());
}

void bounds_and_permissions() {
    integration::Session s(8,12,7);
    const auto& doc=s.document();
    const auto t=doc.target();
    const creative::Scope grant{t,72,true};
    const auto model=offers().models.front();
    const Bounds area{3,2,8,7};
    authoring::State state(*offline::backend());
    auto begin=[&](creative::Scope target,Bounds crop,Bounds visible) {
        try {
            state.begin({Mode::Retouch,"crop",crop,true},doc,target,visible,model,"low",1);
            return true;
        } catch (const authoring::Error&) { return false; }
    };
    CHECK(!begin({t,0,true},area,area) && !begin({t,72,false},area,area));
    for (auto stale:{Target{7,0,1},Target{8,1,1},Target{8,0,2}})
        CHECK(!begin({stale,72,true},area,area));
    for (auto invalid:{Bounds{},Bounds{-1,0,7,6},Bounds{0,0,13,6},Bounds{0,0,12,8},Bounds{3,1,8,7}})
        CHECK(!begin(grant,invalid,area));
    CHECK(begin(grant,area,area) && !begin(grant,area,area));
    CHECK(state.collect(doc,area) && !state.send(grant));
    state.displayed=true;
    CHECK(!state.send({t,73,true}) && state.flow.phase()==creative::Phase::Idle);
    state.reset();
    CHECK(begin(grant,area,area));
    bool refused=false;
    try { (void)state.collect(doc,{4,2,8,7}); }
    catch (const authoring::Error&) { refused=true; }
    CHECK(refused && !state.flow.confirmation());
    state.reset();
    CHECK(s.set_locked(t,true)==Verdict::Ready);
    CHECK(!begin({doc.target(),74,true},area,area));
}

} // namespace

int slopigment_cli(int argc,char** argv) try {
    const std::string_view mode=argc>1 ? argv[1] : "";
    if (mode=="--version" || mode=="login" || mode=="app-server") return offline_peer(argc,argv);
    CHECK(mode=="--creative");
    bounds_and_permissions();
    grants_and_switching();
    references_and_paint();
    image_modes();
    faults_and_stop();
    stale_and_disconnect();
    for (auto i=Id(AI::Paint);i<=Id(AI::Remove3);++i) CHECK(pressed.contains(AI(i)));
    CHECK(!calls.wrong_thread && calls.generate==3 && calls.paint>0);
    return 0;
} catch (const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
#ifndef SLOPIGMENT_WIDE_ENTRY
int main(int argc,char** argv) { return slopigment_cli(argc,argv); }
#endif
