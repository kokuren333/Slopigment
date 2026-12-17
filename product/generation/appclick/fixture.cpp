// SPDX-License-Identifier: Apache-2.0
// This executable doubles as the fake App Server. The only tool process is
// the built assistant, attached to a real pair of pipes for its full lifetime.
#include "product/generation/appclick/protocol.hpp"
#include "product/generation/sharedsession/tools.hpp"
#include "product/generation/sharedsession/transport.hpp"
#include "product/aiworkspace/protocol.hpp"
#include "product/gui/png.hpp"
#include "test_support.hpp"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

namespace {
using namespace slopigment::studio;
using namespace assistant;
using namespace std::chrono_literals;
namespace native = codex::native;
namespace rpc = codex::rpc;
namespace live = slopigment::studio::sharedsession;
namespace fs = std::filesystem;

fs::path root() { return fs::current_path().parent_path(); }
void mark(const string& event) { CHECK(std::ofstream(root()/event).put('1')); }
void output(const Json& frame) { std::cout << dump(frame) << std::endl; }
void notice(string_view method,Object params) {
    output(Object{{"method",method},{"params",std::move(params)}});
}

// Accept precisely the generated subset of TOML. Strings are parsed as a
// separate token, so a quote in a directory name cannot add a setting.
struct Config {
    fs::path command;
    native::Arguments args;
    explicit Config(int argc,char** argv) {
        CHECK(argc>4 && string_view(argv[2])=="--stdio" && (argc-3)%2==0);
        std::set<string> settings,disabled,enabled;
        string_view table;
        for (int i=3;i<argc;i+=2) {
            const string_view key(argv[i]), value(argv[i+1]);
            if (key=="--disable") CHECK(disabled.insert(string(value)).second);
            else if (key=="--enable") CHECK(enabled.insert(string(value)).second);
            else {
                CHECK(key=="-c");
                if (value.starts_with("mcp_servers=")) {
                    CHECK(table.empty());
                    table=value;
                } else CHECK(settings.insert(string(value)).second);
            }
        }
        if (fs::is_regular_file(root()/"config.toml")) {
            CHECK(settings.erase("mcp_servers.other.enabled=false")==1);
            CHECK(settings.erase("mcp_servers.second.enabled=false")==1);
        }
        CHECK(settings==std::set<string>{"model_provider=\"openai\"","approval_policy=\"never\"",
            "sandbox_mode=\"read-only\"","web_search=\"disabled\"","project_doc_max_bytes=0",
            "shell_environment_policy.inherit=\"none\"","analytics.enabled=false","history.persistence=\"none\""});
        CHECK(enabled==std::set<string>{"skip_host_skill_discovery"});
        for (auto name:{"apps","plugins","remote_plugin","hooks","memories","shell_tool","shell_snapshot",
                       "unified_exec","unified_exec_tty","browser_use","computer_use","view_image",
                       "multi_agent","multi_agent_v2","image_generation","code_mode","code_mode_host",
                       "goals","sleep_tool","workspace_dependencies","skill_mcp_dependency_install",
                       "daemon_auto_start","unbounded_connection_retries"}) CHECK(disabled.contains(name));
        auto take=[&](string_view literal) {
            CHECK(table.starts_with(literal));
            table.remove_prefix(literal.size());
        };
        auto quoted=[&]() -> string {
            CHECK(!table.empty() && table.front()=='"');
            for (std::size_t i=1; i<table.size(); ++i) {
                if (table[i]=='\\') { ++i; continue; }
                if (table[i]!='"') continue;
                const auto result=parse(table.substr(0,i+1)).str();
                table.remove_prefix(i+1);
                return result;
            }
            throw std::runtime_error("unterminated TOML string");
        };
        auto path=[&] {
            const auto s=quoted();
            return fs::path(std::u8string(s.begin(),s.end()));
        };
        take("mcp_servers={slopigment={command=");
        command=path();
        CHECK(command.is_absolute() && command==native::packaged_assistant());
        take(",args=[");
        args.push_back(quoted());
        take(",");
        args.push_back(quoted());
        take(",");
        args.push_back(quoted());
        take("]");
        CHECK(args[0]=="--session" && live::valid_id(args[1]) && args[2]=="--mcp");
        if (command.extension()!=".exe") {
            take(",env={XDG_RUNTIME_DIR=");
            CHECK(path()==root());
            take("}");
        }
        take("}}");
        CHECK(table.empty());
    }
};

struct Assistant {
    std::unique_ptr<native::Process> child;
    rpc::Lines reader;
    int id{};
    Json info,tools,resources;
    explicit Assistant(const Config& config)
        : child(native::start(config.command,config.args,root(),{native::Clock::now()+30s,{}})),
          reader{*child} {
        reader.frames.line_bytes=2*1024*1024;
        info=request("initialize",{{"protocolVersion","2025-06-18"},{"capabilities",Object{}},
            {"clientInfo",Object{{"name","offline"},{"version","1"}}}});
        CHECK(info.at("serverInfo").at("name")=="slopigment_studio");
        child->write("{\"jsonrpc\":\"2.0\",\"method\":\"notifications/initialized\"}\n");
        auto result=request("tools/list",{});
        Object entries;
        for (const auto& row:result.at("tools").list())
            CHECK(entries.emplace(row.at("name").str(),row).second);
        CHECK(entries.size()==4);
        tools=std::move(entries);
        resources=request("resources/list",{}).at("resources");
        mark("assistant");
    }
    Json request(string_view name,Object params) {
        child->write(dump(Object{{"jsonrpc","2.0"},{"id",++id},{"method",name},{"params",std::move(params)}})+"\n");
        reader.total=0;
        auto line=reader.next();
        CHECK(line);
        const auto result=parse_mcp_result(*line,reader.frames.line_bytes,live::max_frame);
        CHECK(result.at("id")==id && !result.has("error"));
        return result.at("result");
    }
    Json call(string_view name,Json args = Object{},string_view error = {}) {
        auto result=request("tools/call",{{"name",name},{"arguments",std::move(args)}});
        CHECK(result.at("isError").flag()==!error.empty());
        if (!error.empty()) {
            const auto body=parse(result.at("content").list().front().at("text").str());
            CHECK(body.at("error").at("code")==error);
        }
        return result;
    }
    void finish() {
        child->close_input();
        CHECK(child->wait()==0);
        mark("assistant-stopped");
    }
};

struct Peer {
    string mode;
    Assistant& assistant;
    int sequence{},number{};
    string thread,turn;
    void result(Json body) { output(Object{{"id",sequence},{"result",std::move(body)}}); }
    Json read(string_view method) {
        string line;
        CHECK(std::getline(std::cin,line));
        const auto frame=parse(line);
        CHECK(frame.at("method")==method);
        if (method=="initialized") {
            CHECK(!frame.has("id"));
            return {};
        }
        CHECK(frame.at("id")==++sequence);
        return frame.at("params");
    }
    void inventory(const Json& params,bool bound) {
        CHECK(params.at("detail")=="full" && params.at("cursor").null() && params.at("limit")== (fs::is_regular_file(root()/"config.toml") ? 4 : 2));
        CHECK(params.obj().size()==(bound?4u:3u));
        if (bound) CHECK(params.at("threadId")==thread);
        Json server=Object{{"name","slopigment"},{"runtimeStatus",bound ? Json("ready") : Json{}},
            {"pluginId",nullptr},{"environmentId",nullptr},{"httpOrigin",nullptr},{"httpUrl",nullptr},
            {"serverInfo",assistant.info.at("serverInfo")},{"serverCapabilities",assistant.info.at("capabilities")},
            {"tools",assistant.tools},{"toolsError",nullptr},{"toolListMeta",nullptr},
            {"resources",assistant.resources},{"resourceTemplates",Array{}},{"authStatus","unsupported"}};
        if (mode=="missing-tool") server["tools"].obj().erase("live.render");
        if (mode=="extra-tool") server["tools"]["live.accept"]=assistant.tools.at("live.state");
        if (mode=="schema") server["tools"]["live.state"]["inputSchema"]=Object{};
        if (mode=="hints") server["tools"]["live.propose"]["annotations"]["readOnlyHint"]=true;
        if (mode=="connector") server["tools"]["live.render"]["_meta"]["connector_id"]="foreign";
        if (mode=="resource") server["resources"]=Array{Object{{"uri","unexpected"}}};
        if (mode=="missing-origin") server.obj().erase("httpOrigin");
        if (mode=="tool-name") server["tools"]["live.state"]["name"]="live.accept";
        if (mode=="endpoint") server["httpUrl"]="unexpected";
        if (mode=="plugin") server["pluginId"]="unexpected";
        if (mode=="wrong-server") server["name"]="other";
        if (mode=="tools-error") server["toolsError"]="private-child-message";
        if (mode=="failed-status") server["runtimeStatus"]="failed";
        if (mode=="standalone") server["serverInfo"]["name"]="slopigment_assistant";
        if (mode=="unverified" || (mode=="unverified-thread" && bound)) {
            // A cached tool list alone does not attest to a running helper.
            server["serverInfo"]=nullptr;
            server["runtimeStatus"]=nullptr;
        }
        Array rows{server};
        if (mode=="coexist" || mode=="still-active") {
            Json inactive=Object{{"name","other"},{"tools",Object{}},{"resources",Array{}},
                {"resourceTemplates",Array{}},{"runtimeStatus",nullptr},{"serverInfo",nullptr}};
            rows.push_back(inactive);
            inactive["name"]="second";
            inactive["runtimeStatus"]="disabled";
            if (mode=="still-active") inactive["tools"]=assistant.tools;
            rows.push_back(inactive);
        }
        if (mode=="extra-server" || (mode=="changed" && bound)) {
            server["name"]="other";
            rows.push_back(server);
        }
        if (mode=="startup-failure")
            notice("mcpServer/status/updated",{{"name","slopigment"},{"status","failed"},{"error","private-child-message"}});
        mark(bound?"verified":"inventory");
        result(Object{{"data",rows},{"nextCursor",mode=="more" ? Json("next") : Json{}}});
    }
    void models(const Json& params) {
        CHECK(params.at("modelProvider")=="openai" && !params.at("includeHidden").flag());
        assistant.call("live.state",Object{},"busy");
        mark("models");
        result(parse(R"({"data":[{"model":"synthetic","displayName":"合成試験","hidden":false,"isDefault":true,"inputModalities":["text","image"],"supportedReasoningEfforts":[{"reasoningEffort":"low"},{"reasoningEffort":"high"}],"defaultReasoningEffort":"low"}],"nextCursor":null})"));
    }
    void start(const Json& params) {
        CHECK(params.at("ephemeral").flag() && params.at("model")=="synthetic" &&
              params.at("sandbox")=="read-only" && params.at("modelProvider")=="openai");
        CHECK(params.at("approvalPolicy")=="never" && params.at("approvalsReviewer")=="user");
        CHECK(!params.has("input") && !params.has("config"));
        thread="ephemeral-"+std::to_string(++number);
        turn="request-"+std::to_string(number);
        const auto cwd=params.at("cwd");
        Object t{{"id",thread},{"cwd",cwd},{"turns",Array{}},{"modelProvider","openai"},{"ephemeral",true}};
        mark("thread");
        result(Object{{"thread",t},{"cwd",cwd},{"model","synthetic"},{"modelProvider","openai"},
            {"approvalPolicy","never"},{"approvalsReviewer","user"},{"instructionSources",Array{}},
            {"sandbox",Object{{"type","readOnly"},{"networkAccess",false}}}});
        inventory(read("mcpServerStatus/list"),true);
    }
    void item(const Json& value,bool done) {
        notice(done?"item/completed":"item/started",{{"turnId",turn},{"threadId",thread},{"item",value}});
    }
    void complete(string_view status) {
        notice("turn/completed",{{"threadId",thread},{"turn",Object{{"id",turn},{"status",status},
                                 {"items",Array{}},{"error",nullptr}}}});
    }
    Json invoke(string_view name,Json args=Object{}) {
        Json op=Object{{"type","mcpToolCall"},{"id",name},{"server","slopigment"},{"tool",name},
            {"status","inProgress"},{"arguments",args},{"result",nullptr},{"error",nullptr}};
        item(op,false);
        notice("item/mcpToolCall/progress",{{"itemId",name},{"threadId",thread},{"turnId",turn},{"message","test"}});
        op["result"]=assistant.call(name,std::move(args));
        op["status"]="completed";
        item(op,true);
        return op.at("result").at("structuredContent");
    }
    void run(const Json& params) {
        CHECK(params.at("threadId")==thread && params.at("model")=="synthetic");
        CHECK(params.at("approvalPolicy")=="never" && params.at("sandboxPolicy").at("type")=="readOnly" &&
              !params.at("sandboxPolicy").at("networkAccess").flag());
        CHECK(params.at("outputSchema")==parse(aiworkspace::advice_schema));
        const auto& input=params.at("input").list();
        CHECK(input.size()==1 && input[0].at("type")=="text");
        const auto& prompt=input[0].at("text").str();
        CHECK(prompt.ends_with("作者の入力\n合成の相談") && prompt.find("live.render")!=string::npos);
        const bool proposals=mode=="propose" || mode=="after-proposal" || mode=="creation-consult";
        CHECK((prompt.find("live.propose")!=string::npos)==proposals);
        CHECK(params.at("effort")=="high");
        mark("turn"+std::to_string(number));
        result(Object{{"turn",Object{{"id",turn},{"status","inProgress"},{"items",Array{}}}}});
        if (mode=="interrupt" || mode=="unconfirmed") {
            const auto cancel=read("turn/interrupt");
            CHECK(cancel.at("threadId")==thread && cancel.at("turnId")==turn);
            mark("interrupted");
            if (mode=="unconfirmed") output(Object{{"id",sequence},{"error",Object{{"code",-1}}}});
            else {
                complete("interrupted");
                result(Object{});
            }
            return;
        }
        if (mode=="foreign" || mode=="forbidden") {
            item(Object{{"type","mcpToolCall"},{"id","bad"},{"server",mode=="foreign"?"other":"slopigment"},
                        {"tool",mode=="foreign"?"live.state":"live.propose"},{"status","inProgress"}},false);
            return;
        }
        if (mode=="creation-consult") {
            const auto state=invoke("live.state");
            CHECK(state.at("width")==63 && state.at("height")==47 && state.at("pending").null());
            CHECK(state.at("undoDepth")==4 && state.at("layerCount")==6);
            const auto target=state.at("target");
            CHECK(target.at("layer")==17 && target.at("revision")==4);
            const auto area=Object{{"left",31},{"top",23},{"right",32},{"bottom",24}};
            const auto image=invoke("live.render",Object{{"ifTarget",target},{"region",area}});
            CHECK(image.at("png")==live::base64(gui::encode_rgba_png(gui::RgbaImage{1,1,{32,119,237,255}})));
            mark("updated-canvas");
        } else if (!exercise_tools(proposals)) return;
        item(Object{{"type","agentMessage"},{"id","final"},{"phase","final_answer"},
                    {"text",R"({"advice":"合成の回答"})"}},true);
        complete("completed");
        CHECK(read("thread/unsubscribe").at("threadId")==thread);
        result(Object{{"status","unsubscribed"}});
    }
    bool exercise_tools(bool proposals) {
        const auto state=invoke("live.state");
        CHECK(state.at("width")==1920 && state.at("height")==1080 && state.at("pending").null());
        CHECK(state.at("undoDepth")==1);
        const auto target=state.at("target");
        const auto area=Object{{"left",832},{"top",412},{"right",1088},{"bottom",668}};
        const auto image=invoke("live.render",Object{{"ifTarget",target},{"region",area}});
        CHECK(image.at("width")==256 && image.at("height")==256 &&
              image.at("png").str().size()>assistant::max_string);
        auto proposal=assistant.tools.at("live.propose").at("_meta").at("example").at("args");
        proposal["ifTarget"]=target;
        if (proposals) {
            CHECK(invoke("live.propose",proposal).at("status")=="pending");
            mark("proposed");
            if (mode=="after-proposal") {
                notice("mcpServer/status/updated",{{"name","slopigment"},{"status","failed"},
                                                   {"error","private-child-message"}});
                return false;
            }
        } else {
            assistant.call("live.propose",proposal,"view_only");
            assistant.call("live.cancel",Object{{"ifTarget",target},{"proposal",1}},"view_only");
            mark("view-only");
        }
        return true;
    }

    void serve() {
        const auto init=read("initialize");
        CHECK(init.at("clientInfo").at("name")=="slopigment_studio");
        CHECK(init.at("capabilities").at("explicitGatewayOauth").flag());
        result(Object{{"userAgent","test/0.177.0"},{"platformFamily","offline"},{"platformOs","test"}});
        read("initialized");
        auto query=read("mcpServerStatus/list");
        if (mode=="connecting") {
            mark("blocked");
            string extra;
            CHECK(!std::getline(std::cin,extra));
            return;
        }
        if (mode!="unverified")
            notice("mcpServer/status/updated",{{"name","slopigment"},{"status","ready"},{"error",nullptr}});
        inventory(query,false);
        if (mode=="idle-exit") {
            for (int i=0;i<500 && !fs::exists(root()/"exit");++i) std::this_thread::sleep_for(10ms);
            return;
        }
        string line;
        while (std::getline(std::cin,line)) {
            const auto frame=parse(line);
            CHECK(frame.at("id")==++sequence);
            const auto& params=frame.at("params");
            if (frame.at("method")=="model/list") {
                models(params);
                if (mode=="creation-fault") {
                    for (int n=0;n<500 && !fs::exists(root()/"exit");++n) std::this_thread::sleep_for(10ms);
                    return;
                }
                if (mode=="creation-write") {
                    for (auto phase:{"running","review"}) {
                        for (int n=0;n<500 && !fs::exists(root()/phase);++n) std::this_thread::sleep_for(10ms);
                        CHECK(fs::exists(root()/phase));
                        assistant.call("live.state",Object{},"busy");
                        for (auto tool:{"live.propose","live.cancel"})
                            assistant.call(tool,assistant.tools.at(tool).at("_meta").at("example").at("args"),"busy");
                        mark(string(phase)+"-blocked");
                    }
                }
            }
            else if (frame.at("method")=="thread/start") start(params);
            else if (frame.at("method")=="turn/start") run(params);
            else CHECK(false);
        }
    }
};
} // namespace

int offline_peer(int argc,char** argv) try {
    CHECK(argc>=2);
    const std::string_view command(argv[1]);
    if (command=="--version") { mark("version"); std::cout << "codex-cli 0.177.0\n"; return 0; }
    if (command=="login") { CHECK(argc==3 && std::string_view(argv[2])=="status"); return 0; }
    CHECK(command=="app-server" && fs::is_empty("."));
    Config config(argc,argv);
    mark("started");
    string mode;
    CHECK(std::ifstream(root()/"mode")>>mode);
    Assistant proxy(config);
    Peer peer{mode,proxy,0,0,{},{}};
    peer.serve();
    if (mode=="view") {
        // Let the click handler finish revoking before reusing the old pipes.
        for (int i=0;i<100 && !fs::exists(root()/"revoked");++i) std::this_thread::sleep_for(1ms);
        CHECK(fs::exists(root()/"revoked"));
        proxy.call("live.state",Object{},"session_unavailable");
        mark("revoked-ok");
    }
    proxy.finish();
    mark("stopped");
    return 0;
} catch (...) {
    mark("fixture-failed");
    return 1;
}
