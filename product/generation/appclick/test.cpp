// SPDX-License-Identifier: Apache-2.0
#include "product/gui/probe.hpp"
#include "product/workbench/module.hpp"
#include "platform/codex/process.hpp"
#include "product/generation/sharedsession/transport.hpp"
#include "test_support.hpp"
#include <atomic>
#include <fstream>
#include <iostream>
#include <thread>

int offline_peer(int,char**);
namespace {
using namespace slopigment::studio;
using namespace gui;
using namespace gui::probe;
using namespace std::chrono_literals;
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

bool marked(const std::string& event) { return fs::is_regular_file(event); }
void scenario(std::string_view name) {
    CHECK(!marked("fixture-failed"));
    for (auto event:{"version","started","assistant","inventory","models","thread","verified","turn1",
                    "turn2","proposed","view-only","interrupted","assistant-stopped","stopped","exit","blocked",
                    "revoked","revoked-ok"})
        fs::remove(event);
    CHECK(std::ofstream("mode")<<name);
    std::cout << "scenario " << name << std::endl;
}

struct Window {
    std::atomic<unsigned> copied{},unrelated{};
    Services setup() {
        Services services;
        services.copy=[this](View) { ++copied; return true; };
        services.discover=[this](std::uint64_t revision,std::stop_token) {
            ++unrelated;
            return offers(revision);
        };
        services.launch=[this](aw::Submission) { ++unrelated; return false; };
        return services;
    }
    App app{setup()};
    const core::Document& doc() const { return app.session().document(); }

    Window() {
        (void)app.paint(true);
        CHECK(!app.poll() && !marked("version"));
    }
    bool enabled(Id id) const {
        for (const auto& item:app.actions()) if (item.action.id==id) {
            CHECK(item.route && item.action.bounds==app.bounds(id) && item.action.bounds.visible());
            return item.action.enabled;
        }
        return false;
    }
    void push(Id id) {
        if (!enabled(id)) std::cerr<<"disabled action "<<id<<'\n';
        CHECK(enabled(id));
        click(app,id);
    }
    bool shows(View label) {
        const auto frame=app.paint(true);
        for (const auto& op:frame.foreground) {
            CHECK(op.text.find(u8"private-child")==Text::npos);
            CHECK(op.text.find(u8"--session")==Text::npos);
            CHECK(op.text.find(u8"接続 ID")==Text::npos);
        }
        return contains(frame,label);
    }
    void wait(auto predicate) {
        const auto until=Clock::now()+6s;
        for (;;) {
            (void)app.poll();
            CHECK(!marked("fixture-failed") && !copied && !unrelated);
            if (predicate()) return;
            CHECK(Clock::now()<until);
            std::this_thread::sleep_for(3ms);
        }
    }
    void menu() {
        push(FileMenu);
        CHECK(shows(u8"Codex MCP"));
        push(McpMenu);
        CHECK(app.page()==Page::Mcp && app.focus()==Back);
    }
    void stroke() {
        const auto visible=app.workbench()->layout().visible;
        pen(app,A::Down,x(visible),y(visible));
        pen(app,A::Up,x(visible),y(visible),0,11,false);
        CHECK(!doc().drawing());
    }
    void start(Id action=McpView) {
        menu();
        CHECK(!enabled(McpView) && !enabled(McpPropose));
        const auto button=app.bounds(action);
        mouse(app,A::Down,x(button),y(button));
        CHECK(!app.mouse_captured());
        CHECK(shows(u8"ローカル") && shows(u8"OpenAI") && shows(u8"256 px"));
        mouse(app,A::Up,x(button),y(button),false);
        CHECK(!app.poll() && !marked("version"));
        CHECK(enabled(McpView) && enabled(McpPropose));
        push(action);
        CHECK(shows(u8"MCP 接続中") && enabled(ShareStop) && !enabled(ShareCopy));
    }
    void connect(Id action=McpView) {
        start(action);
        wait([&]{return shows(u8"MCP 準備完了");});
        CHECK(shows(u8"4 操作を照合") && shows(u8"AI からの回答"));
        CHECK(marked("inventory") && marked("assistant") && !marked("models") && !marked("thread"));
        push(Back);
        CHECK(shows(u8"MCP 準備完了") && app.page()==Page::None);
        push(FileMenu);
        CHECK(!enabled(ShareMenu));
        app.key({Key::Escape});
    }
    void draft() {
        app.key({Key::F8});
        CHECK(app.editing() && shows(u8"Codex MCP"));
        wait([&]{return app.assistant().offer()!=nullptr;});
        CHECK(marked("models") && !enabled(Full) && !enabled(Center));
        if (app.assistant().effort()!="high") push(Efforts);
        CHECK(app.assistant().effort()=="high");
        app.key({Key::A,true});
        CHECK(app.text(u8"合成の相談"));
    }
    void confirm(bool proposal=false) {
        push(ApplyText);
        CHECK(app.page()==Page::Consent && app.focus()==Back);
        bool destination{},scope{},prompt{},range{},usage{};
        do {
            (void)app.poll();
            destination|=shows(u8"OpenAI");
            scope|=shows(proposal ? u8"MCP 閲覧と画像提案" : u8"MCP 閲覧のみ");
            prompt|=shows(u8"合成の相談");
            range|=shows(u8"可視層");
            usage|=shows(u8"利用枠");
            if (!enabled(Next)) break;
            CHECK(!enabled(SendNow));
            push(Next);
        } while (true);
        CHECK(destination && scope && prompt && range && usage && enabled(SendNow));
        CHECK(!app.running());
    }
    void send(bool proposal=false) {
        draft();
        confirm(proposal);
        push(SendNow);
        CHECK(app.page()==Page::None && app.running() && !app.take_packet() && !app.take_submission());
        const auto id = app.running();
        CHECK(!app.set_catalog(offers(100)) && !app.progress(id,50));
        app.reply(id,doc().target(),{},u8"別経路の応答");
        app.failed(id);
        CHECK(app.running()==id && app.assistant().answer().empty());
    }
    void answer() {
        wait([&]{return app.assistant().page()==aw::Page::Result;});
        CHECK(app.assistant().answer()=="合成の回答" && !app.running() && marked("verified"));
    }
    void drained(bool clean=true) {
        wait([&]{return !app.poll();});
        CHECK(!app.running() && !app.take_packet() && !app.take_submission());
        CHECK(!marked("fixture-failed"));
        if (clean) CHECK(marked("assistant-stopped") && marked("stopped"));
        for (auto& file:fs::directory_iterator(fs::current_path())) {
            auto name=file.path().filename().u8string();
            CHECK(!name.starts_with(u8".slopigment-") && !name.starts_with(u8"slopigment-"));
        }
    }
    void disconnect() {
        if (app.page()!=Page::Mcp) menu();
        push(ShareStop);
        CHECK(std::ofstream("revoked").put('1'));
        CHECK(app.page()==Page::None);
        drained();
        CHECK(!shows(u8"MCP 準備完了") && !shows(u8"MCP 接続中"));
    }
    void error() {
        wait([&]{return shows(u8"MCP エラー") || shows(u8"接続エラー");});
        drained(marked("assistant"));
        CHECK(!enabled(ShareStop) && !enabled(ShareCopy));
    }
};

void missing(bool cli) {
    scenario(cli?"missing-cli":"missing-assistant");
    Window w;
    w.start();
    w.error();
    CHECK(w.shows(cli ? u8"Codex CLI" : u8"slopigment_assistant"));
    CHECK(!marked("version") && !marked("started"));
}

void normal() {
    scenario("view");
    Window w;
    auto& app=w.app;
    w.menu();
    CHECK(w.shows(u8"接続だけで依頼や原稿は送りません"));
    w.push(Back);
    CHECK(!app.poll() && !marked("version"));
    w.stroke();
    const auto before=w.doc().target();
    w.connect();
    {
        App other;
        CHECK(!other.poll() && !contains(other.paint(true),u8"MCP 準備完了"));
        click(other,FileMenu);
        click(other,McpMenu);
        CHECK(contains(other.paint(true),u8"ローカルで共有しますか"));
        other.close_requested();
        CHECK(!other.poll() && !marked("stopped"));
    }
    w.draft();
    w.confirm();
    w.push(Back);
    CHECK(!marked("thread") && !marked("turn1"));
    w.confirm();
    w.push(SendNow);
    w.answer();
    CHECK(marked("view-only") && marked("turn1") && !marked("turn2"));
    CHECK(w.doc().target()==before && w.doc().undo_depth()==1);
    app.key({Key::F8});
    CHECK(w.shows(u8"合成の回答"));
    w.push(control(C::Reject));
    w.send();
    w.answer();
    CHECK(marked("turn2") && w.doc().target()==before);
    app.key({Key::F8});
    w.push(control(C::Reject));
    w.disconnect();
    CHECK(marked("revoked-ok"));

    scenario("propose");
    w.connect(McpPropose);
    w.send(true);
    w.answer();
    w.wait([&]{return w.shows(u8"MCP 提案あり");});
    CHECK(marked("proposed") && w.doc().target()==before && w.doc().undo_depth()==1);
    w.menu();
    w.push(ShareReview);
    CHECK(!w.enabled(ShareAccept));
    CHECK(app.paint().images.size()==2 && w.enabled(ShareAccept));
    w.push(ShareAccept);
    w.drained();
    CHECK(w.doc().target()!=before && w.doc().undo_depth()==2 && w.doc().layers().layer_count()==3);
    app.key({Key::Z,true});
    CHECK(w.doc().undo_depth()==1 && w.doc().layers().layer_count()==2);
    app.key({Key::Y,true});
    CHECK(w.doc().undo_depth()==2 && w.doc().layers().layer_count()==3);
}

void switch_project() {
    scenario("propose");
    Window w;
    auto& app=w.app;
    w.stroke();
    const auto old=w.doc().target();
    app.key({Key::S,true});
    CHECK(app.picker()==Format::Slpj);
    app.picked("original.slpj");
    w.wait([&]{return !app.saving();});
    CHECK(!app.unsaved() && marked("original.slpj"));
    w.connect(McpPropose);
    w.send(true);
    w.answer();
    w.wait([&]{return w.shows(u8"MCP 提案あり");});
    auto reopen=[&] {
        app.key({Key::O,true});
        CHECK(app.picker()==Format::Open);
        app.picked("original.slpj");
        w.wait([&]{return !app.reading();});
        CHECK(app.page()==Page::Switch && w.shows(u8"ローカル共有を解除"));
    };
    reopen();
    w.push(Back);
    CHECK(w.doc().target()==old && w.shows(u8"MCP 提案あり") && !marked("stopped"));
    reopen();
    w.push(SwitchDocument);
    w.drained();
    const auto& fresh=app.session().document();
    CHECK(fresh.target().document!=old.document && fresh.layers().layer_count()==2);
    CHECK(!fresh.undo_depth() && app.input_text().empty() && !app.assistant().offer());
    CHECK(!w.shows(u8"MCP 提案あり") && !w.shows(u8"MCP 準備完了"));
    w.menu();
    CHECK(w.shows(u8"ローカルで共有しますか") && !w.enabled(ShareReview) && !w.enabled(ShareStop));
}

void failures() {
    for (auto mode:{"extra-server","missing-tool","extra-tool","tool-name","schema","endpoint","plugin",
                    "wrong-server","tools-error","failed-status","standalone","more","startup-failure",
                    "hints","resource","connector","missing-origin","unverified"}) {
        scenario(mode);
        Window w;
        w.start();
        w.error();
        CHECK(marked("inventory") && !marked("thread") && !marked("models") && !w.doc().undo_depth());
    }
    for (auto mode:{"changed","unverified-thread","foreign","forbidden"}) {
        scenario(mode);
        Window w;
        w.stroke();
        w.connect();
        w.send();
        w.error();
        const bool sent=std::string_view(mode)=="foreign" || std::string_view(mode)=="forbidden";
        CHECK(marked("thread") && marked("verified") && marked("turn1")==sent);
        CHECK(w.doc().undo_depth()==1 && !w.doc().redo_depth());
    }
    scenario("after-proposal");
    Window w;
    w.stroke();
    const auto before=w.doc().target();
    w.connect(McpPropose);
    w.send(true);
    w.error();
    CHECK(marked("proposed") && w.doc().target()==before && w.doc().undo_depth()==1);
    w.menu();
    CHECK(w.shows(u8"接続エラー") && !w.enabled(ShareReview) && !w.enabled(ShareAccept));
    CHECK(w.enabled(McpView));
}

void lifetimes() {
    scenario("connecting");
    {
        Window w;
        w.start();
        w.wait([&]{return marked("blocked");});
        w.disconnect();
        CHECK(!marked("thread"));
    }
    scenario("idle-exit");
    {
        Window w;
        w.connect();
        CHECK(std::ofstream("exit").put('1'));
        w.error();
        CHECK(!marked("thread"));
    }
    scenario("unconfirmed");
    {
        Window w;
        w.connect();
        w.send();
        w.wait([&]{return marked("turn1");});
        w.disconnect();
        CHECK(marked("interrupted") && w.app.status().find(u8"停止は確認できません")!=View::npos);
    }
    for (auto reason:{"disconnect","change","stop","close","destroy"}) {
        scenario("interrupt");
        const std::string_view action(reason);
        std::cout << "cancel via " << action << std::endl;
        {
            Window w;
            w.stroke();
            w.connect();
            w.send();
            w.wait([&]{return marked("turn1");});
            if (action=="change") w.stroke();
            if (action=="disconnect") w.disconnect();
            if (action=="close") w.app.close_requested();
            if (action=="stop") {
                w.app.key({Key::F8});
                w.push(control(C::Cancel));
            }
            if (action!="destroy") w.drained();
            CHECK(w.doc().undo_depth()==(action=="change" ? 2u : 1u));
        }
        CHECK(marked("interrupted") && marked("stopped") && marked("assistant-stopped"));
    }
}
} // namespace

int slopigment_cli(int argc,char** argv) try {
    const std::string_view mode=argc>=2 ? argv[1] : "";
    if (mode=="--version" || mode=="login" || mode=="app-server") return offline_peer(argc,argv);
    const auto executable=codex::native::executable();
    if (mode=="--missing-cli") {
        CHECK(executable.empty());
        missing(true);
    } else {
        const auto self=fs::absolute(fs::path(std::u8string(argv[0],argv[0]+std::string_view(argv[0]).size())));
        CHECK(!executable.empty() && executable.parent_path()==self.parent_path());
        if (mode=="--missing") missing(false);
        else if (mode=="--coexist") {
            scenario("coexist");
            { Window w; w.connect(); }
            scenario("still-active");
            { Window w; w.start(); w.error(); CHECK(marked("inventory") && !marked("thread")); }
        }
        else if (mode=="--test") {
            normal();
            switch_project();
            failures();
            lifetimes();
        } else return 2;
    }
    return 0;
} catch (const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
} catch (...) { return 1; }

#ifndef SLOPIGMENT_WIDE_ENTRY
int main(int argc,char** argv) { return slopigment_cli(argc,argv); }
#endif
