// SPDX-License-Identifier: Apache-2.0
// A single-use App Server peer. Only the test harness reads ../scenario and
// the independently encoded expected inputs, outside the worker's directory.
#include "product/generation/sharedsession/tools.hpp"
#include "product/gui/png.hpp"
#include "test_support.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>

namespace {
using namespace slopigment::studio;
using namespace assistant;
namespace fs=std::filesystem;

string read(const fs::path& file) {
    std::ifstream stream(file,std::ios::binary);
    CHECK(stream);
    return {std::istreambuf_iterator<char>(stream),{}};
}
string utf8(const fs::path& path) {
    const auto u=path.u8string();
    return {u.begin(),u.end()};
}
void emit(const Json& value) { std::cout<<dump(value)<<std::endl; }
void notify(string_view event,Object body) {
    emit(Object{{"method",event},{"params",std::move(body)}});
}
Object turn(string_view status,Array items={}) {
    return {{"id","turn"},{"status",status},{"items",std::move(items)},{"error",nullptr}};
}
void item(const Object& value,bool done=true) {
    Object params{{"threadId","thread"},{"turnId","turn"},{"item",value}};
    if (done) params["completedAtMs"]=123;
    notify(done?"item/completed":"item/started",std::move(params));
}

struct Peer {
    const Json scenario=parse(read("../scenario"));
    const string mode=scenario.at("kind").str();
    const bool brush=mode=="strokes JSON";
    int id{};

    void policy(int argc,char** argv) const {
        CHECK(argc>3 && string_view(argv[2])=="--stdio" && fs::is_empty("."));
        std::map<string_view,std::set<string_view>> flags;
        for (int i=3;i<argc;i+=2) CHECK(i+1<argc && flags[argv[i]].insert(argv[i+1]).second);
        CHECK(flags.size()==3 && flags.at("-c")==std::set<string_view>{
            "model_provider=\"openai\"","approval_policy=\"never\"","sandbox_mode=\"read-only\"",
            "mcp_servers={}","web_search=\"disabled\"","project_doc_max_bytes=0",
            "shell_environment_policy.inherit=\"none\"","analytics.enabled=false","history.persistence=\"none\""});
        std::set<string_view> allowed{"skip_host_skill_discovery"};
        if (!brush) allowed.insert("image_generation");
        CHECK(flags.at("--enable")==allowed && flags.at("--disable").contains("image_generation")==brush);
        for (auto f:{"shell_tool","unified_exec","hooks","view_image","apps","plugins","multi_agent",
                     "browser_use","computer_use","code_mode"})
            CHECK(flags.at("--disable").contains(f));
    }
    Json request(string_view method) {
        string line;
        CHECK(std::getline(std::cin,line));
        auto frame=parse(line);
        CHECK(frame.at("method")==method);
        if (method=="initialized") { CHECK(frame.obj().size()==1); return {}; }
        CHECK(frame.at("id")==++id);
        return std::move(frame["params"]);
    }
    void reply(Object value) const { emit(Object{{"id",id},{"result",std::move(value)}}); }
    void inventory(bool bound) {
        auto query=request("mcpServerStatus/list");
        CHECK(query.at("detail")=="full" && query.has("threadId")==bound && fs::is_empty("."));
        if (bound) CHECK(query.at("threadId")=="thread");
        reply({{"data",Array{}},{"nextCursor",nullptr}});
    }
    void start() {
        CHECK(request("initialize").at("clientInfo").at("name")=="slopigment_studio");
        reply({{"userAgent","test/0.177.0"},{"platformFamily","offline"},{"platformOs","test"}});
        request("initialized");
        if (!brush) {
            CHECK(request("experimentalFeature/list").at("cursor").null());
            reply({{"data",Array{Object{{"name","image_generation"},{"enabled",true}}}},{"nextCursor",nullptr}});
            inventory(false);
        }
        CHECK(request("model/list").at("modelProvider")=="openai");
        Object row{{"model","synthetic"},{"id","entry"},{"displayName","Synthetic"},{"hidden",false},
                   {"isDefault",true},{"inputModalities",Array{"text","image"}},{"defaultReasoningEffort","low"},
                   {"supportedReasoningEfforts",Array{Object{{"reasoningEffort","low"}},Object{{"reasoningEffort","high"}}}}};
        reply({{"data",Array{row}},{"nextCursor",nullptr}});
        const auto p=request("thread/start");
        CHECK(p.at("ephemeral").flag() && p.at("cwd")==utf8(fs::current_path()) &&
              p.at("model")=="synthetic" && p.at("modelProvider")=="openai" &&
              p.at("approvalPolicy")=="never" && p.at("sandbox")=="read-only");
        Object thread{{"id","thread"},{"turns",Array{}},{"modelProvider","openai"},
                      {"ephemeral",true},{"cwd",p.at("cwd")}};
        reply({{"thread",thread},{"cwd",p.at("cwd")},{"model","synthetic"},{"modelProvider","openai"},
               {"reasoningEffort","high"},{"approvalPolicy","never"},{"approvalsReviewer","user"},
               {"sandbox",Object{{"type","readOnly"},{"networkAccess",false}}}});
        inventory(true);
    }
    void run() {
        const auto p=request("turn/start");
        CHECK(p.at("model")=="synthetic" && p.at("effort")=="high" && p.at("threadId")=="thread");
        CHECK(p.at("approvalPolicy")=="never" &&
              p.at("sandboxPolicy")==Object{{"type","readOnly"},{"networkAccess",false}});
        CHECK(p.has("outputSchema")==brush);
        if (brush) CHECK(p.at("outputSchema").at("properties").has("strokes"));
        const auto& input=p.at("input").list();
        const auto n=scenario.at("images").as_int();
        CHECK(input.size()==std::size_t(n+1));
        const auto text=input.front().get_str("text");
        CHECK(text.ends_with(scenario.get_str("prompt")) && text.find(mode)!=text.npos);
        CHECK(text.find(scenario.get_str("size"))!=text.npos && text.find(".png")==text.npos);
        CHECK(std::distance(fs::directory_iterator("."),fs::directory_iterator{})==n);
        Array origins;
        for (int i=1;i<=n;++i) {
            const string name=(brush?"reference-":"input-")+std::to_string(i)+".png";
            if (brush) CHECK(input[i]==Object{{"type","localImage"},{"path",utf8(fs::absolute(name))}});
            else CHECK(input[i]==Object{{"type","localImage"},{"path",name},{"detail","original"}});
            CHECK(fs::is_regular_file(fs::symlink_status(name)));
            CHECK(read(name)==read("../expected"+std::to_string(i)));
            origins.emplace_back(Object{{"path",name}});
        }
        CHECK(std::ofstream("../turns",std::ios::app|std::ios::binary).put(mode.front()));
        reply({{"turn",turn("inProgress")}});
        notify("turn/started",{{"threadId","thread"},{"turn",turn("inProgress")}});
        Array items;
        if (brush) {
            item({{"type","agentMessage"},{"id","reply"},{"phase","final_answer"},
                  {"text",R"({"strokes":[{"color":{"r":255,"g":0,"b":0,"a":255},"width":2,"points":[{"x":3,"y":3,"pressure":65535},{"x":9,"y":3,"pressure":65535}]}]})"}});
        } else {
            Object user{{"type","userMessage"},{"id","user"},{"clientId",nullptr},{"content",input}};
            item(user);
            Object image{{"type","imageGeneration"},{"id","image"},{"status","in_progress"},
                         {"failure",nullptr},{"generationId",nullptr},{"result",""},{"revisedPrompt",nullptr}};
            item(image,false);
            image["status"]="completed";
            image["generationId"]="art";
            image["inputImages"]=std::move(origins);
            const auto png=gui::encode_rgba_png(gui::RgbaImage{1,1,{32,119,237,255}});
            image["result"]=sharedsession::base64(png);
            item(image);
            items={user,image};
        }
        notify("turn/completed",{{"threadId","thread"},{"turn",turn("completed",std::move(items))}});
        CHECK(request("thread/unsubscribe").at("threadId")=="thread");
        CHECK(std::ofstream("../workers",std::ios::app|std::ios::binary).put(mode.front()));
        reply({{"status","unsubscribed"}});
    }
};
} // namespace

int creation_peer(int argc,char** argv) try {
    Peer peer;
    peer.policy(argc,argv);
    peer.start();
    peer.run();
    return 0;
} catch (const std::exception& e) {
    std::ofstream("../fixture-failed")<<e.what();
    return 1;
}
