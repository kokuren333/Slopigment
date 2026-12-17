// SPDX-License-Identifier: Apache-2.0
#include "product/generation/wire/fixture.hpp"
#include "product/gui/probe.hpp"
#include <atomic>
#include <chrono>
#include <fstream>
#include <iostream>
#include <iterator>
#include <thread>

namespace creative_fixture {
namespace {
using namespace std::chrono_literals;
using creative::Job;
using creative::Mode;
using generation::Reply;
using Clock = std::chrono::steady_clock;
constexpr string_view submitted = "FAMHBT", released = "FAMHBTU";
string_view scenario;

Job job(Mode mode = Mode::Retouch, int refs = 3) {
    Job j;
    j.request = {{981650,9,2},{37,19,41,21},string(prompt),string(model),string(effort),
                 mode != Mode::Background};
    j.width = 1920;
    j.height = 1080;
    j.mode = mode;
    if (mode != Mode::Canvas) j.context = sample(0);
    for (int i = 1; i <= refs; ++i) j.references.push_back(sample(i));
    return j;
}

string read(const char* file) {
    std::ifstream stream(file);
    return {std::istreambuf_iterator<char>(stream),{}};
}
void select(string_view mode) {
    scenario = mode;
    fs::remove("trace");
    check(bool(std::ofstream("scenario") << mode));
}
void events(string_view expected) {
    check(!fs::exists("peer-failure") && !fs::exists("fixture-failed"));
    check(read("trace") == expected);
}
void cleaned() {
    for (const auto& entry : fs::directory_iterator(".")) {
        const auto name = entry.path().filename().u8string();
        check(!name.starts_with(u8"slopigment-") && !name.starts_with(u8"Slopigment-"));
        check(entry.path().extension() != ".png" && entry.path().extension() != ".toml");
    }
}
void accepted(const Reply& reply) {
    events(released);
    check(reply.error.empty() && reply.image.width == 4 && reply.image.height == 1);
    check(reply.image.rgba == image_fixture::samples);
}
void rejected(const Reply& reply, string_view reason = {}) {
    check(reply.image.width == 0 && reply.image.height == 0 && reply.image.rgba.empty());
    check(!reply.error.empty() && assistant::valid_utf8(reply.error) && reply.error.find(reason) != string::npos);
    for (string_view secret : {prompt,model,effort,thread,turn,string_view("input-"),
                               string_view("private-data"),string_view("slopigment-"),string_view("981650")})
        check(reply.error.find(secret) == string::npos);
}

void before_launch() {
    select("before-launch");
    auto invalid = [](auto mutate) {
        auto j = job();
        mutate(j);
        rejected(creative::generate(j,{}));
    };
    invalid([](Job& j){ j.mode = Mode::Paint; });
    invalid([](Job& j){ j.mode = static_cast<Mode>(90); });
    invalid([](Job& j){ j.mode = Mode::Canvas; });
    invalid([](Job& j){ j.mode = Mode::Background; j.context.reset(); });
    invalid([](Job& j){ j.context.reset(); });
    invalid([](Job& j){ j.context->width = 2; j.context->height = 4; });
    invalid([](Job& j){ j.context->rgba.pop_back(); });
    invalid([](Job& j){ j.references.push_back(sample(1)); });
    invalid([](Job& j){ j.references.back().rgba.pop_back(); });
    invalid([](Job& j){ j.references[0] = {}; });
    invalid([](Job& j){ j.references[1] = {32768,32768,{}}; });
    invalid([](Job& j){ j.references[2].width = -1; });
    invalid([](Job& j){ j.width = 32769; });
    invalid([](Job& j){ j.height = 20; });
    invalid([](Job& j){ j.request.region = {}; });
    invalid([](Job& j){ j.request.region = {-1,0,3,2}; });
    invalid([](Job& j){ j.request.target.layer = 0; });
    invalid([](Job& j){ j.request.target.document = 0; });
    invalid([](Job& j){ j.request.model = "x --foo"; });
    invalid([](Job& j){ j.request.effort = ""; });
    invalid([](Job& j){ j.request.prompt = "　"; });
    invalid([](Job& j){ j.request.prompt = string(16385,'a'); });
    invalid([](Job& j){ j.request.prompt = string("x\0",2); });
    invalid([](Job& j){ j.request.prompt = "\xff"; });
    std::stop_source stopped;
    stopped.request_stop();
    rejected(creative::generate(job(),stopped.get_token()),"中止");
    rejected(creative::wire::with_executable(job(),{},{},1s),"CLI");
    check(!fs::exists("version"));
    events("");
    cleaned();
}

void successes() {
    for (string_view name : {"blank","one","background","crop","three","older","early","absolute"}) {
        select(name);
        const auto input = name=="blank" ? job(Mode::Canvas,0) : name=="one" ? job(Mode::Canvas,1) :
            name=="background" ? job(Mode::Background,2) : job(Mode::Retouch,name=="crop" ? 0 : 3);
        accepted(creative::generate(input,{}));
        cleaned();
    }
}

void failures() {
    struct Case { string_view name, reason{}, trace{submitted}; };
    for (Case row : {
        Case{"disabled","画像生成機能","F"}, Case{"shell","許可","F"},
        Case{"global-mcp","許可","FA"}, Case{"more-mcp","許可","FA"},
        Case{"model","自動切替","FAM"}, Case{"effort","自動切替","FAM"},
        Case{"text-only","自動切替","FAM"}, Case{"unsafe","一時スレッド","FAMH"},
        Case{"thread-mcp","許可","FAMHB"}, Case{"mcp-status","許可"},
        Case{"approval","許可"}, Case{"command","許可"}, Case{"mcp","許可"},
        Case{"edit","許可"}, Case{"agent","許可"}, Case{"reroute","自動切替"},
        Case{"no-echo","入力"}, Case{"echo-missing","入力"}, Case{"echo-text","入力"},
        Case{"echo-order","入力"}, Case{"echo-path","入力"}, Case{"echo-extra","入力"},
        Case{"echo-detail","入力"}, Case{"wrong-start","入力"}, Case{"wrong-order","入力"},
        Case{"wrong-path","入力"}, Case{"bad-hash","入力"}, Case{"missing-input","入力"},
        Case{"other-input","入力"}, Case{"tamper","入力",released},
        Case{"corrupt","PNG",released}, Case{"opaque","透過",released},
        Case{"empty","透明",released}, Case{"no-alpha","透過"}, Case{"quota","上限"},
        Case{"path-only","未対応"}, Case{"duplicate"}, Case{"late",{},released},
        Case{"foreign","ありません"}, Case{"summary-text","入力"}, Case{"summary-input","入力"},
        Case{"summary-origin","識別子"}, Case{"summary-image"}, Case{"failed","正常"}}) {
        select(row.name);
        auto reply = creative::generate(job(),{});
        events(row.trace);
        rejected(reply,row.reason);
        cleaned();
    }
}

void interruptions(const fs::path& exe) {
    select("timeout");
    rejected(creative::wire::with_executable(job(),{},exe,1500ms),"時間切れ");
    events("FAMHBTX");
    cleaned();
    select("cancel");
    Reply reply;
    std::jthread worker([&](std::stop_token stop){ reply = creative::generate(job(),stop); });
    const auto until = Clock::now()+6s;
    while (read("trace") != submitted) {
        check(Clock::now() < until);
        std::this_thread::sleep_for(3ms);
    }
    worker.request_stop();
    worker.join();
    events("FAMHBTX");
    rejected(reply,"中止");
    cleaned();
}

void while_connected() {
    using namespace gui;
    using namespace gui::probe;
    select("connected");
    check(bool(std::ofstream("mode") << "view"));
    App app;
    (void)app.paint(true);
    const auto wait = [&](auto ready) {
        const auto until = Clock::now()+8s;
        do {
            (void)app.poll();
            check(!fs::exists("fixture-failed") && Clock::now() < until);
            if (ready()) return;
            std::this_thread::sleep_for(5ms);
        } while (true);
    };
    const auto& doc = app.session().document();
    const auto target = doc.target();
    click(app,FileMenu);
    click(app,McpMenu);
    (void)app.paint(true);
    click(app,McpView);
    wait([&]{ return contains(app.paint(true),u8"MCP 準備完了"); });
    click(app,Back);
    check(fs::exists("inventory") && fs::exists("assistant"));
    auto request = job(Mode::Canvas,1);
    request.request.target = target;
    Reply reply;
    std::atomic<bool> done{};
    std::jthread worker([&](std::stop_token stop){
        reply = creative::generate(request,stop);
        done = true;
    });
    wait([&]{return done.load();});
    worker.join();
    accepted(reply);
    check(!fs::exists("stopped") && !fs::exists("thread") && doc.target() == target && !doc.undo_depth());
    check(contains(app.paint(true),u8"MCP 準備完了"));
    app.key({Key::F8});
    wait([&]{ return app.assistant().offer() != nullptr; });
    check(fs::exists("models") && !fs::exists("thread") && !app.running());
    app.key({Key::Escape});
    click(app,FileMenu);
    click(app,McpMenu);
    (void)app.paint(true);
    click(app,ShareStop);
    check(bool(std::ofstream("revoked").put('1')));
    wait([&]{ return !app.poll(); });
    check(fs::exists("revoked-ok") && fs::exists("assistant-stopped") && fs::exists("stopped"));
    check(doc.target() == target && !doc.undo_depth());
    cleaned();
}
} // namespace

int run(const fs::path& self) try {
    // run.py sets an isolated package-only PATH. Refuse a manual invocation
    // that could reach an installed provider, even for a negative case.
    auto exe = codex::native::executable();
    check(exe == self.parent_path()/("codex"+self.extension().string()));
    check(fs::current_path() == self.parent_path().parent_path() && fs::equivalent(fs::temp_directory_path(),"."));
    before_launch();
    successes();
    failures();
    interruptions(exe);
    while_connected();
    return 0;
} catch (image_fixture::Failure failure) {
    std::cerr << "creative_wire " << scenario << " check " << failure.line << " peer "
              << read("peer-failure") << " trace " << read("trace") << '\n';
    return 1;
} catch (...) {
    std::cerr << "creative_wire " << scenario << " failed\n";
    return 1;
}
} // namespace creative_fixture

int slopigment_cli(int argc,char** argv) {
    if (argc < 2) return 2;
    if (std::string_view(argv[1]) != "--test") return creative_fixture::peer(argc,argv);
    auto self = std::u8string(argv[0],argv[0]+std::string_view(argv[0]).size());
    return creative_fixture::run(std::filesystem::absolute(std::filesystem::path(self)));
}
#ifndef SLOPIGMENT_WIDE_ENTRY
int main(int argc,char** argv) { return slopigment_cli(argc,argv); }
#endif
