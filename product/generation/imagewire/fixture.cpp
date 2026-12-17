// SPDX-License-Identifier: Apache-2.0
#include "product/generation/imagewire/fixture.hpp"
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <thread>

namespace image_fixture {
using namespace std::chrono_literals;
using assistant::Array;
using assistant::Json;
using assistant::Object;
using std::string;
using std::string_view;

// A single unfiltered scanline. The optional text chunk exercises the real
// frame boundary without allocating a canvas-sized fixture.
Bytes png(Bytes pixels, std::size_t metadata) {
    check(pixels.size() == 16);
    Bytes bytes{137,80,78,71,13,10,26,10};
    auto number = [&](std::uint32_t n) {
        for (int shift : {24,16,8,0}) bytes.push_back(std::uint8_t(n>>shift));
    };
    auto chunk = [&](string_view type, const Bytes& data) {
        number(std::uint32_t(data.size()));
        auto begin = bytes.size();
        bytes.insert(bytes.end(),type.begin(),type.end());
        bytes.insert(bytes.end(),data.begin(),data.end());
        std::uint32_t crc = 0xffffffff;
        for (auto i=begin; i<bytes.size(); ++i) {
            crc ^= bytes[i];
            for (int j=0; j<8; ++j) crc = (crc>>1)^((crc&1) ? 0xedb88320u : 0);
        }
        number(~crc);
    };
    chunk("IHDR",{0,0,0,4,0,0,0,1,8,6,0,0,0});
    if (metadata) {
        Bytes text(metadata+2,'x');
        text[1] = 0;
        chunk("tEXt",text);
    }
    pixels.insert(pixels.begin(),0);
    Bytes z{120,1,1,17,0,238,255};
    unsigned a=1, b=0;
    for (auto v : pixels) {
        z.push_back(v);
        a = (a+v)%65521;
        b = (b+a)%65521;
    }
    z.insert(z.end(),{std::uint8_t(b>>8),std::uint8_t(b),std::uint8_t(a>>8),std::uint8_t(a)});
    chunk("IDAT",z);
    chunk("IEND",{});
    return bytes;
}

string encode(const Bytes& bytes) {
    constexpr string_view alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    string out;
    for (std::size_t i=0; i<bytes.size(); i+=3) {
        unsigned v = bytes[i]<<16;
        if (i+1 < bytes.size()) v |= bytes[i+1]<<8;
        if (i+2 < bytes.size()) v |= bytes[i+2];
        out += alphabet[v>>18];
        out += alphabet[(v>>12)&63];
        out += i+1 < bytes.size() ? alphabet[(v>>6)&63] : '=';
        out += i+2 < bytes.size() ? alphabet[v&63] : '=';
    }
    return out;
}

namespace {
struct Closed {};
void mark(const string& mode, char code) {
    const auto file = fs::current_path().parent_path()/(mode+".events");
    check(bool(std::ofstream(file,std::ios::app | std::ios::binary).put(code)));
}

void arguments(const std::vector<string_view>& args) {
    check(args.size() >= 2 && args[0] == "app-server" && args[1] == "--stdio" && args.size()%2 == 0);
    std::map<string_view,std::set<string_view>> flags;
    for (std::size_t i=2; i<args.size(); i+=2)
        check(flags[args[i]].insert(args[i+1]).second);
    check(flags.size() == 3);
    check(flags.at("--enable") == std::set<string_view>{"image_generation","skip_host_skill_discovery"});
    check(flags.at("--disable") == std::set<string_view>{
        "apps","plugins","remote_plugin","hooks","memories","shell_tool","shell_snapshot",
        "unified_exec","unified_exec_tty","browser_use","computer_use","view_image",
        "multi_agent","multi_agent_v2","code_mode","code_mode_host","goals","sleep_tool",
        "workspace_dependencies","skill_mcp_dependency_install","daemon_auto_start",
        "unbounded_connection_retries"});
    check(flags.at("-c") == std::set<string_view>{
        "model_provider=\"openai\"","approval_policy=\"never\"","sandbox_mode=\"read-only\"",
        "web_search=\"disabled\"","project_doc_max_bytes=0","mcp_servers={}",
        "shell_environment_policy.inherit=\"none\"","analytics.enabled=false","history.persistence=\"none\""});
}

void emit(const Json& value) { std::cout << assistant::dump(value) << std::endl; }
void notice(string_view method, Object params) {
    emit(Object{{"method",method},{"params",std::move(params)}});
}

struct Peer {
    const string mode;
    int sequence{};
    const string thread{"private-thread"}, turn{"private-turn"};
    Json request(string_view method) {
        string line;
        if (!std::getline(std::cin,line)) throw Closed{};
        auto frame = assistant::parse(line);
        check(frame.at("method") == method);
        if (method == "initialized") {
            check(!frame.has("id"));
            return {};
        }
        check(frame.at("id") == ++sequence && frame.obj().size() == 3);
        return std::move(frame["params"]);
    }
    void result(Object body) const {
        emit(Object{{"id",sequence},{"result",std::move(body)}});
    }
    void error() const {
        emit(Object{{"id",sequence},{"error",Object{{"code",-1},{"message","sensitive diagnostic"}}}});
    }

    void discover() {
        auto init = request("initialize");
        check(init.at("clientInfo").at("name") == "slopigment_studio");
        check(init.at("capabilities").at("explicitGatewayOauth").flag());
        result({{"userAgent",mode == "wrong-version" ? "fixture/0.1.0" : "fixture/0.177.4"},
                {"platformOs","test"},{"platformFamily","test"}});
        request("initialized");
        mark(mode,'I');
        auto first = request("experimentalFeature/list");
        check(first == Object{{"cursor",nullptr},{"limit",64}});
        mark(mode,'F');
        if (mode == "feature-error") { error(); return; }
        result({{"data",Array{Object{{"name","shell_tool"},{"stage","stable"},
                                      {"enabled",mode=="shell-on"}}}},{"nextCursor","more"}});
        check(request("experimentalFeature/list").at("cursor") == "more");
        mark(mode,'F');
        Array features{Object{{"name",mode=="missing-feature" ? "other" : "image_generation"},
                              {"enabled",mode!="disabled"},{"stage",mode=="removed" ? "removed" : "stable"}}};
        if (mode == "duplicate-feature") features.push_back(features.front());
        result({{"data",features},{"nextCursor",mode=="feature-cycle" ? Json("more") : Json{}}});
        auto catalog = request("model/list");
        mark(mode,'M');
        check(catalog == Object{{"cursor",nullptr},{"includeHidden",false},{"limit",64},{"modelProvider","openai"}});
        Object other{{"hidden",false},{"id","entry1"},{"model","default"},{"displayName","標準"},
                     {"isDefault",true},{"inputModalities",Array{"image","text"}},
                     {"defaultReasoningEffort","low"},{"supportedReasoningEfforts",Array{
                         Object{{"reasoningEffort","low"}}}}};
        result({{"data",Array{other}},{"nextCursor","more"}});
        check(request("model/list").at("cursor") == "more");
        mark(mode,'M');
        Array levels{Object{{"reasoningEffort","low"}}};
        if (mode != "no-effort") levels.push_back(Object{{"reasoningEffort",effort}});
        Object selected{{"hidden",mode=="hidden"},{"id","entry2"},{"model",model},{"displayName","合成"},
                        {"isDefault",false},{"inputModalities",Array{mode=="no-text" ? "image" : "text"}},
                        {"supportedReasoningEfforts",levels},{"defaultReasoningEffort","low"}};
        if (mode == "unreported-input") selected.erase("inputModalities");
        result({{"data",Array{selected}},{"nextCursor",mode=="model-cycle" ? Json("more") : Json{}}});
    }

    void start() {
        const auto p = request("thread/start");
        mark(mode,'H');
        const auto dir = fs::current_path().u8string();
        check(fs::is_empty(".") && p.obj().size() == 9 && p.at("cwd") == string(dir.begin(),dir.end()));
        check(p.at("ephemeral") == true && p.at("model") == model && p.at("modelProvider") == "openai");
        check(p.at("approvalPolicy") == "never" && p.at("sandbox") == "read-only" &&
              p.at("approvalsReviewer") == "user");
        check(p.at("config") == Object{{"model_reasoning_effort",effort}});
        const auto base = p.get_str("baseInstructions");
        check(base.find("image_generation") != base.npos && base.find(prompt) == base.npos);
        Object t{{"id",thread},{"ephemeral",mode!="persist"},{"cwd",p.at("cwd")},
                 {"modelProvider","openai"},{"turns",Array{}}};
        if (mode == "hook") notice("hook/started",{{"threadId",thread}});
        result({{"thread",t},{"threadId",thread},{"modelProvider","openai"},{"cwd",p.at("cwd")},
                {"approvalPolicy","never"},{"approvalsReviewer","user"},
                {"reasoningEffort",mode=="bad-thread-effort" ? "low" : effort},
                {"model",mode=="bad-thread-model" ? "fallback" : model},
                {"sandbox",Object{{"type","readOnly"},{"networkAccess",mode=="unsafe"}}}});
    }

    Object state(string_view status) const {
        return {{"id",turn},{"items",Array{}},{"error",nullptr},{"status",status}};
    }
    Object event(Json item) const {
        return {{"threadId",thread},{"turnId",turn},{"item",std::move(item)},{"completedAtMs",123}};
    }
    void done(Object state) const {
        notice("turn/completed",{{"threadId",thread},{"turn",std::move(state)}});
    }
    void interrupt() {
        const auto p = request("turn/interrupt");
        check(p == Object{{"threadId",thread},{"turnId",turn}});
        mark(mode,'X');
        if (mode == "cancel-no-ack") {
            result({});
            request("forbidden");
            return;
        }
        if (mode == "cancel-race") done(state("interrupted"));
        result({});
        if (mode != "cancel-race")
            done(state(mode=="cancel-after-image" ? "completed" : "interrupted"));
    }

    void run() {
        const auto p = request("turn/start");
        mark(mode,'T');
        const bool transparent = mode!="opaque" && mode!="keep-alpha";
        const string prefix = transparent ? "Generate one PNG with a transparent background.\n\n"
                                          : "Generate one PNG.\n\n";
        const Array expected{Object{{"type","text"},{"text",prefix+string(prompt)}}};
        check(fs::is_empty("."));
        check(p == Object{{"threadId",thread},{"model",model},{"effort",effort},
                          {"approvalPolicy","never"},{"input",expected},
                          {"sandboxPolicy",Object{{"type","readOnly"},{"networkAccess",false}}}});
        if (mode == "wrong-rpc") { emit(Object{{"id",99},{"result",Object{}}}); return; }
        if (mode == "start-error") { error(); return; }

        const auto acknowledge = [&] {
            auto active = state("inProgress");
            active["model"] = mode=="bad-model" ? "default" : model;
            active["reasoningEffort"] = mode=="bad-effort" ? "low" : effort;
            if (mode == "nil-turn") active["id"] = "00000000-0000-0000-0000-000000000000";
            result({{"threadId",mode=="wrong-thread" ? "other" : thread},{"turn",std::move(active)}});
        };
        notice("turn/started",{{"threadId",thread},{"turn",state("inProgress")}});
        const bool early = mode=="early" || mode=="early-error";
        if (mode == "cancel-race") std::this_thread::sleep_for(100ms);
        if (!early) acknowledge();
        if (mode == "timeout" || (mode.starts_with("cancel") && mode!="cancel-after-image")) {
            interrupt();
            return;
        }
        if (mode == "disconnect") return;
        if (mode == "broken-json") { std::cout << "{\"method\":" << std::flush; return; }
        if (mode == "approval")
            emit(Object{{"id",sequence},{"method","item/commandExecution/requestApproval"},{"params",Object{}}});
        if (mode == "reroute") notice("model/rerouted",{{"threadId",thread},{"turnId",turn}});
        if (mode == "retry") notice("error",{{"threadId",thread},{"turnId",turn},{"willRetry",true},
                                              {"error",Object{{"message","sensitive diagnostic"}}}});
        if (mode == "command" || mode == "mcp" || mode == "view" || mode == "web") {
            const auto tool = mode=="command" ? "commandExecution" : mode=="mcp" ? "mcpToolCall" :
                              mode=="view" ? "imageView" : "webSearch";
            notice("item/started",event(Object{{"type",tool},{"id","operation"}}));
        }
        Array echoed = expected;
        if (mode == "upload") echoed.push_back(Object{{"type","localImage"},{"path","sensitive"}});
        if (mode == "changed-text") echoed.front()["text"] = "sensitive";
        notice("item/completed",event(Object{{"type","userMessage"},{"id","user"},{"content",echoed}}));
        notice("item/completed",event(Object{{"type","reasoning"},{"id","reason"}}));
        notice("item/completed",event(Object{{"type","agentMessage"},{"id","message"},
                                               {"text",encode(png(samples))},{"phase","final_answer"}}));

        auto pixels = samples;
        if (mode == "opaque" || mode == "opaque-fallback")
            for (std::size_t i=3; i<pixels.size(); i+=4) pixels[i]=255;
        if (mode == "second") pixels[4] = 13;
        auto other = pixels;
        other[4] ^= 255;
        Object item{{"type","imageGeneration"},{"id","art"},{"status","completed"},
                    {"revisedPrompt","sensitive"},{"generationId","gen"},{"failure",nullptr},
                    {"inputImages",Array{}},{"transparentBackground",transparent},
                    {"imageMetadata",Object{{"workflow","sensitive"}}},{"result",encode(png(other))}};
        // Valid but unrelated pixels must not be accepted or counted as duplicates.
        auto foreign = event(item);
        foreign["threadId"] = "elsewhere";
        notice("item/completed",foreign);
        foreign["threadId"] = thread;
        foreign["turnId"] = "another-turn";
        notice("item/completed",foreign);
        notice("turn/completed",{{"threadId","elsewhere"},{"turn",state("failed")}});

        Object started{{"type","imageGeneration"},{"id","art"},{"status","in_progress"},
                       {"revisedPrompt",nullptr},{"generationId",nullptr},{"failure",nullptr},{"result",""}};
        if (mode == "generation-mismatch") started["generationId"] = "another-generation";
        if (mode == "input-at-start") started["inputImages"] = Array{Object{{"path","sensitive"}}};
        if (mode != "orphan" && mode != "text-only") notice("item/started",event(started));
        if (mode == "start-twice") notice("item/started",event(started));

        auto bytes = png(pixels,mode=="large" ? 3200000 : 5);
        if (mode == "bad-crc") bytes.back() ^= 1;
        if (mode == "not-png") bytes.front() ^= 1;
        item["result"] = encode(bytes);
        if (mode == "first") {
            // Same prompt and IDs on two private pipes, second finishes first.
            mark(mode,'B');
            const auto release = fs::current_path().parent_path()/"release-first";
            while (!fs::exists(release)) std::this_thread::sleep_for(5ms);
        }
        if (mode == "old") {
            item.erase("inputImages");
            item.erase("transparentBackground");
            item["generationId"] = nullptr;
            item["revisedPrompt"] = nullptr;
        }
        if (mode == "bad-status") item["status"] = "failed";
        if (mode == "pending") item["status"] = "in_progress";
        if (mode == "usage") item["failure"] = Object{{"type","usageLimitExceeded"},
                                                        {"limitId","sensitive"},{"resetsAt",nullptr}};
        if (mode == "failure") item["failure"] = Object{{"type","unknown"}};
        if (mode == "missing-failure") item.erase("failure");
        if (mode == "bad-flag") item["transparentBackground"] = false;
        if (mode == "input") item["inputImages"] = Array{Object{{"path","sensitive"},{"sha256",string(64,'a')}}};
        if (mode == "bad-input") item["inputImages"] = nullptr;
        if (mode == "new-id") item["id"] = "art-two";
        if (mode == "bad-id") item["id"] = "";
        if (mode == "body-turn") item["turnId"] = "other";
        if (mode == "wrong-type") item["type"] = "agentMessage";
        if (mode == "bad-base64") item["result"] = "data:image/png;base64,"+item.at("result").str();
        if (mode == "empty") item["result"] = "";
        if (mode == "path-only" || mode == "file-id" || mode == "id-and-path" ||
            mode == "inline-path" || mode == "invalid-inline") {
            const auto file = fs::current_path()/"possible-result.png";
            const auto name = file.u8string();
            if (mode != "file-id") {
                const auto bait = png(other);
                std::ofstream stream(file,std::ios::binary);
                stream.write(reinterpret_cast<const char*>(bait.data()),std::streamsize(bait.size()));
                check(bool(stream));
                item["savedPath"] = string(name.begin(),name.end());
            }
            if (mode != "path-only") item["fileId"] = "sensitive";
            if (mode == "invalid-inline") item["result"] = "AAAA";
            else if (mode != "inline-path") item.erase("result");
        }

        auto completed = event(item);
        if (mode == "missing-thread") completed.erase("threadId");
        if (mode == "wrong-item") completed["itemId"] = "other";
        if (mode == "missing-time") completed.erase("completedAtMs");
        if (mode == "foreign-only") completed["turnId"] = "other";
        if (mode == "split") {
            completed["item"]["revisedPrompt"] = "分割";
            const auto data = assistant::dump(Object{{"method","item/completed"},{"params",completed}});
            const auto cut = data.find("分割")+1;
            std::cout << data.substr(0,cut) << std::flush;
            std::this_thread::sleep_for(10ms);
            std::cout << data.substr(cut) << "\r\n" << std::flush;
        } else if (mode != "text-only" && mode != "summary-only") notice("item/completed",completed);
        if (mode == "cancel-after-image") {
            mark(mode,'B');
            interrupt();
            return;
        }
        if (mode == "duplicate") notice("item/completed",completed);
        if (mode == "multiple") {
            started["id"] = "another";
            notice("item/started",event(started));
            completed["item"]["id"] = "another";
            notice("item/completed",completed);
        }
        if (mode == "no-terminal") return;
        auto terminal = state(mode=="failed" ? "failed" : mode=="interrupted" ? "interrupted" : "completed");
        if (mode == "turn-error") terminal["error"] = Object{{"message","sensitive diagnostic"}};
        if (mode == "terminal-effort") terminal["effort"] = "low";
        if (mode == "summary-tool") terminal["items"] = Array{Object{{"type","fileChange"},{"id","tool"}}};
        if ((mode.starts_with("summary") && mode != "summary-tool") || mode == "large") {
            if (mode == "summary-change") item["result"] = encode(png(other));
            if (mode == "summary-id") item["id"] = "elsewhere";
            if (mode == "summary-origin") item["generationId"] = "another-generation";
            if (mode == "summary-file") {
                item.erase("result");
                item["fileId"] = "sensitive";
            }
            terminal["items"] = Array{item};
            if (mode == "summary-duplicate") terminal["items"].list().push_back(item);
        }
        done(std::move(terminal));
        if (mode == "early-error") error();
        else if (early) acknowledge();
        check(request("thread/unsubscribe") == Object{{"threadId",thread}});
        mark(mode,'U');
        if (mode == "late-duplicate") notice("item/completed",completed);
        if (mode == "double-end") done(state("completed"));
        result({{"status","unsubscribed"}});
        if (mode == "after-release") notice("item/completed",completed);
        if (mode == "extra-reply") result({{"status","unsubscribed"}});
        if (mode == "nonzero-exit") return;
        // No retry, second turn or tool approval is permissible.
        request("forbidden");
    }
};
} // namespace

int child(int argc, char** argv) {
    const auto parent = fs::current_path().parent_path();
    if (parent.filename()!="imagewire-test-temp") return 90;
    const auto mode = fs::path(argv[0]).stem().string();
    try {
        check(fs::is_empty("."));
        std::vector<string_view> args(argv+1,argv+argc);
        if (args == std::vector<string_view>{"--version"}) {
            mark(mode,'V');
            std::cout << "codex-cli 0.177.4\n";
        } else if (args == std::vector<string_view>{"login","status"}) {
            mark(mode,'L');
            if (mode == "login") return 1;
        } else {
            arguments(args);
            mark(mode,'S');
            Peer peer{mode};
            peer.discover();
            peer.start();
            peer.run();
            if (mode == "nonzero-exit") return 1;
        }
    } catch (Closed) {
    } catch (...) {
        mark(mode,'!');
        return 91;
    }
    return 0;
}
} // namespace image_fixture
