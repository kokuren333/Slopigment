// SPDX-License-Identifier: Apache-2.0
#include "product/generation/wire/fixture.hpp"
#include <algorithm>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <set>

int offline_peer(int,char**); // Unmodified Studio MCP fixture, running the actual assistant.

namespace creative_fixture {
namespace {
using assistant::Array;
using assistant::Json;
using assistant::Object;
using image_fixture::encode;
using image_fixture::png;

// Independent SHA-256 vectors for the four synthetic PNGs (stored DEFLATE).
constexpr string_view hashes[]{
    "34bc8e2e59765c1f75080d36401b323c640351a6f8af66c77223a1123e528797",
    "82892c458069a7aad281b5ea6da3795251e898c468fb7655ec6c901175f70bf8",
    "dfbbe83b479c3dbb83f16628ca869c90030222556c5058579842b845cd8e00fd",
    "506014a51c31810089140d524b74ec7919c9b2d2de8fa2a09bf83deb3d657557"
};
fs::path root() { return fs::current_path().parent_path(); }
void mark(char event) { check(bool(std::ofstream(root()/"trace",std::ios::app).put(event))); }

void policy(int argc, char** argv) {
    check(argc > 4 && string_view(argv[1]) == "app-server" && string_view(argv[2]) == "--stdio");
    std::map<string_view,std::set<string_view>> flags;
    check((argc-3)%2 == 0);
    for (int i = 3; i < argc; i += 2) check(flags[argv[i]].insert(argv[i+1]).second);
    check(flags.size() == 3);
    check(flags.at("--enable") == std::set<string_view>{"image_generation","skip_host_skill_discovery"});
    check(flags.at("-c") == std::set<string_view>{
        "model_provider=\"openai\"","approval_policy=\"never\"","sandbox_mode=\"read-only\"",
        "web_search=\"disabled\"","project_doc_max_bytes=0","mcp_servers={}",
        "shell_environment_policy.inherit=\"none\"","analytics.enabled=false","history.persistence=\"none\""});
    for (auto name : {"shell_tool","unified_exec","unified_exec_tty","view_image","apps","hooks","plugins",
                      "multi_agent","multi_agent_v2","browser_use","computer_use","memories","code_mode"})
        check(flags.at("--disable").contains(name));
}

void emit(const Json& frame) { std::cout << assistant::dump(frame) << std::endl; }
void notice(string_view method, Object params) {
    emit(Object{{"method",method},{"params",std::move(params)}});
}
struct Closed {};

struct Peer {
    string mode;
    int sequence{};
    Json read(string_view method) {
        string line;
        if (!std::getline(std::cin,line)) throw Closed{};
        auto frame = assistant::parse(line);
        check(frame.at("method") == method);
        if (method == "initialized") { check(frame.obj().size() == 1); return {}; }
        check(frame.obj().size() == 3 && frame.at("id") == ++sequence);
        return std::move(frame["params"]);
    }
    void result(Object body) const { emit(Object{{"id",sequence},{"result",std::move(body)}}); }

    void inventory(bool bound) {
        const auto query = read("mcpServerStatus/list");
        Object expected{{"detail","full"},{"limit",1},{"cursor",nullptr}};
        if (bound) expected["threadId"] = thread;
        check(query == expected && fs::is_empty("."));
        mark(bound ? 'B' : 'A');
        Array registrations;
        if (mode == (bound ? "thread-mcp" : "global-mcp"))
            registrations.emplace_back(Object{{"name","slopigment"}});
        result({{"data",registrations},{"nextCursor",mode == "more-mcp" ? Json("more") : Json{}}});
    }

    void prepare() {
        check(fs::is_empty("."));
        check(read("initialize").at("clientInfo").at("name") == "slopigment_studio");
        result({{"userAgent","fixture/0.177.0"},{"platformFamily","offline"},{"platformOs","test"}});
        read("initialized");
        check(read("experimentalFeature/list").at("cursor").null());
        mark('F');
        result({{"data",Array{Object{{"name","image_generation"},{"enabled",mode != "disabled"}},
                               Object{{"name","shell_tool"},{"enabled",mode == "shell"}}}},
                {"nextCursor",nullptr}});
        inventory(false);
        const auto query = read("model/list");
        check(query.at("modelProvider") == "openai" && query.at("includeHidden") == false);
        mark('M');
        Array kinds{"text"};
        if (mode != "text-only" && mode != "blank") kinds.emplace_back("image");
        result({{"data",Array{Object{
            {"model",mode=="model" ? "another" : model},{"displayName","合成"},{"hidden",false},
            {"isDefault",true},{"inputModalities",kinds},{"defaultReasoningEffort","low"},
            {"supportedReasoningEfforts",Array{Object{{"reasoningEffort","low"}},
                Object{{"reasoningEffort",mode=="effort" ? "medium" : effort}}}}}}},
            {"nextCursor",nullptr}});
        const auto p = read("thread/start");
        mark('H');
        const auto cwd = fs::current_path().u8string();
        check(p.obj().size() == 9 && p.at("cwd") == string(cwd.begin(),cwd.end()));
        check(p.at("modelProvider") == "openai" && p.at("model") == model && p.at("ephemeral") == true);
        check(p.at("approvalPolicy") == "never" && p.at("approvalsReviewer") == "user" &&
              p.at("sandbox") == "read-only" && p.at("config") == Object{{"model_reasoning_effort",effort}});
        const auto base = p.get_str("baseInstructions");
        check(base.find("image_generation") != base.npos && base.find(prompt) == base.npos);
        check(fs::is_empty("."));
        result({{"thread",Object{{"id",thread},{"turns",Array{}},{"cwd",p.at("cwd")},
                                {"ephemeral",true},{"modelProvider","openai"}}},
            {"cwd",p.at("cwd")},{"modelProvider","openai"},{"model",model},{"reasoningEffort",effort},
            {"approvalPolicy","never"},{"approvalsReviewer","user"},
            {"sandbox",Object{{"type","readOnly"},{"networkAccess",mode=="unsafe"}}}});
        inventory(true);
    }

    // Open only the known synthetic names in the private cwd. Verify every
    // decoded channel including RGB under zero alpha, plus the complete bytes.
    Array inspect(const Json& p) const {
        check(p.obj().size() == 6 && p.at("threadId") == thread && p.at("model") == model &&
              p.at("effort") == effort && p.at("approvalPolicy") == "never" &&
              p.at("sandboxPolicy") == Object{{"type","readOnly"},{"networkAccess",false}});
        const bool canvas = mode == "blank" || mode == "one" || mode == "connected";
        const bool background = mode == "background";
        const int refs = mode == "blank" || mode == "crop" ? 0 : canvas ? 1 : background ? 2 : 3;
        const auto& input = p.at("input").list();
        const auto count = std::size_t(refs + !canvas);
        check(input.size() == count+1);
        check(std::size_t(std::distance(fs::directory_iterator("."),fs::directory_iterator{})) == count);
        const auto& text = input.front();
        check(text.obj().size() == 3 && text.at("type") == "text" && text.at("text_elements") == Array{});
        const auto body = text.get_str("text");
        check(body.ends_with(prompt) && body.find("4 x 2 px") != body.npos);
        check(body.find(canvas ? "blank canvas" : background ? "background layer" : "selected crop") != body.npos);
        check((body.find("visual references") != body.npos) == (refs > 0));
        check((body.find("transparent background") != body.npos) == !background);
        for (auto value : {"input-",".png","slopigment-","1920","981650","--session"})
            check(body.find(value) == body.npos);
        Array origins;
        for (std::size_t i = 0; i < count; ++i) {
            const string name = "input-" + std::to_string(i+1) + ".png";
            check(input[i+1] == Object{{"type","localImage"},{"path",name},{"detail","original"}});
            const int index = int(i) + int(canvas);
            const auto expected = sample(index);
            check(fs::is_regular_file(fs::symlink_status(name)) && fs::file_size(name) < 1024);
            std::ifstream stream(name,std::ios::binary);
            const image_fixture::Bytes bytes{std::istreambuf_iterator<char>(stream),{}};
            check(bytes == gui::encode_rgba_png(expected));
            auto decoded = gui::read_rgba_png(bytes);
            check(decoded.width == expected.width && decoded.height == expected.height &&
                  decoded.rgba == expected.rgba);
            origins.emplace_back(Object{{"path",name},{"sha256",hashes[index]}});
        }
        return origins;
    }

    static Object state(string_view status, Array items = {}) {
        return {{"id",turn},{"status",status},{"items",std::move(items)},{"error",nullptr}};
    }
    static void item(const Object& value, bool done, string_view which = turn) {
        notice(done ? "item/completed" : "item/started",
               {{"threadId",thread},{"turnId",which},{"item",value},{"completedAtMs",123}});
    }
    static void finish(Object final) {
        notice("turn/completed",{{"threadId",thread},{"turn",std::move(final)}});
    }

    void run() {
        const auto params = read("turn/start");
        auto origins = inspect(params);
        mark('T');
        notice("turn/started",{{"threadId",thread},{"turn",state("inProgress")}});
        if (mode != "early") result({{"turn",state("inProgress")}});
        if (mode == "timeout" || mode == "cancel") {
            check(read("turn/interrupt") == Object{{"threadId",thread},{"turnId",turn}});
            mark('X');
            result({});
            finish(state("interrupted"));
            return;
        }
        if (mode == "mcp-status") notice("mcpServer/status/updated",{{"name","slopigment"},{"status","ready"}});
        if (mode == "approval") emit(Object{{"id",77},{"method","item/commandExecution/requestApproval"},
                                             {"params",Object{}}});
        if (mode == "reroute") notice("model/rerouted",{{"threadId",thread},{"turnId",turn}});
        if (mode == "mcp" || mode == "command" || mode == "edit" || mode == "agent")
            item({{"type",mode=="mcp" ? "mcpToolCall" : mode=="command" ? "commandExecution" :
                          mode=="edit" ? "fileChange" : "collabAgentToolCall"},{"id","other"}},false);

        auto content = params.at("input").list();
        if (mode == "echo-order") std::swap(content[1],content[2]);
        if (mode == "echo-text") content.front()["text"] = "private-data";
        if (mode == "echo-extra") content.back()["url"] = "private-data";
        if (mode == "echo-path") content[1]["path"] = "../input-1.png";
        if (mode == "echo-detail") content[1]["detail"] = "low";
        if (mode == "echo-missing") content.pop_back();
        if (mode == "absolute") {
            for (std::size_t i = 0; i < origins.size(); ++i) {
                auto path = fs::absolute(origins[i].get_str("path")).u8string();
                content[i+1]["path"] = origins[i]["path"] = string(path.begin(),path.end());
            }
        }
        Object user{{"type","userMessage"},{"id","user"},{"clientId",nullptr},{"content",content}};
        if (mode != "no-echo") item(user,true);
        Object start{{"type","imageGeneration"},{"id","image"},{"status","in_progress"},
                     {"failure",nullptr},{"generationId",nullptr},{"result",""},{"revisedPrompt",nullptr}};
        if (mode == "wrong-start") start["inputImages"] = Array{Object{{"path","unapproved"}}};
        item(start,false);
        if (mode == "bad-hash") origins[0]["sha256"] = string(64,'f');
        if (mode == "wrong-path") origins[0]["path"] = "private-data";
        if (mode == "wrong-order") std::swap(origins[1],origins[2]);
        if (mode == "missing-input") origins.clear();
        if (mode == "other-input") origins.push_back(origins.front());
        if (mode == "tamper") {
            std::fstream file("input-1.png",std::ios::binary | std::ios::in | std::ios::out);
            check(bool(file.put('X')));
        }
        auto rgba = image_fixture::samples;
        if (mode == "opaque" || mode == "empty")
            for (std::size_t i = 3; i < rgba.size(); i += 4) rgba[i] = mode == "opaque" ? 255 : 0;
        auto data = png(rgba,mode=="early" ? 300000 : 0);
        if (mode == "corrupt") data.back() ^= 1;
        Object image{{"type","imageGeneration"},{"id","image"},{"status","completed"},
            {"generationId","art-1"},{"revisedPrompt",nullptr},{"inputImages",origins},{"failure",nullptr},
            {"transparentBackground",mode!="background" && mode!="no-alpha"},{"result",encode(data)}};
        if (mode == "older") image.erase("inputImages");
        if (mode == "path-only") { image.erase("result"); image["savedPath"] = "input-1.png"; }
        if (mode == "quota") image["failure"] = Object{{"type","usageLimitExceeded"}};
        item(image,true,mode == "foreign" ? "other-turn" : turn);
        if (mode == "duplicate") item(image,true);
        if (mode == "summary-text") user["content"].list().front()["text"] = "private-data";
        if (mode == "summary-image") image["result"] = "AAAA";
        if (mode == "summary-origin") image["generationId"] = "art-2";
        if (mode == "summary-input") image["inputImages"].list()[1]["path"] = "private-data";
        finish(state(mode == "failed" ? "failed" : "completed",mode == "foreign" ? Array{} : Array{user,image}));
        if (mode == "early") result({{"turn",state("inProgress")}});
        check(read("thread/unsubscribe") == Object{{"threadId",thread}});
        mark('U');
        result({{"status","unsubscribed"}});
        if (mode == "late") item(image,true);
        read("forbidden");
    }
};
} // namespace

int peer(int argc, char** argv) try {
    if (string_view(argv[1]) != "app-server") return offline_peer(argc,argv);
    for (int i = 2; i < argc; ++i)
        if (string_view(argv[i]).starts_with("mcp_servers={slopigment=")) return offline_peer(argc,argv);
    policy(argc,argv);
    Peer peer;
    check(bool(std::ifstream(root()/"scenario") >> peer.mode));
    peer.prepare();
    peer.run();
    return 0;
} catch (Closed) {
    return 0;
} catch (image_fixture::Failure failure) {
    std::ofstream(root()/"peer-failure") << failure.line;
    return 1;
} catch (...) {
    std::ofstream(root()/"peer-failure") << "protocol";
    return 1;
}
} // namespace creative_fixture
