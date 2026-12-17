// SPDX-License-Identifier: Apache-2.0
#include "fixture.hpp"
#include <algorithm>
#include <initializer_list>
#include <iostream>
#include <map>
#include <set>

namespace paint_test {
namespace {
void mark(char code) {
    CHECK(std::ofstream("../events",std::ios::app | std::ios::binary).put(code));
}

void policy(int argc, char** argv) {
    CHECK(argc>3 && string_view(argv[1])=="app-server" && string_view(argv[2])=="--stdio");
    std::map<string_view,std::set<string_view>> flags;
    for (int i=3; i<argc; i+=2) CHECK(i+1<argc && flags[argv[i]].insert(argv[i+1]).second);
    CHECK(flags.size()==3);
    CHECK(flags.at("-c")==std::set<string_view>{
        "model_provider=\"openai\"","approval_policy=\"never\"","sandbox_mode=\"read-only\"",
        "mcp_servers={}","web_search=\"disabled\"","project_doc_max_bytes=0",
        "shell_environment_policy.inherit=\"none\"","analytics.enabled=false","history.persistence=\"none\""});
    CHECK(flags.at("--enable")==std::set<string_view>{"skip_host_skill_discovery"});
    for (auto feature : {"image_generation","shell_tool","unified_exec","hooks","view_image",
                         "apps","plugins","code_mode","multi_agent","browser_use","computer_use"})
        CHECK(flags.at("--disable").contains(feature));
}

string utf8(const fs::path& path) {
    const auto u8 = path.u8string();
    return {u8.begin(),u8.end()};
}

const Json& fields(const Json& schema, std::initializer_list<string_view> names) {
    CHECK(schema.at("type")=="object" && schema.at("additionalProperties")==false);
    const auto& keys = schema.at("required").list();
    const auto& props = schema.at("properties");
    CHECK(keys.size()==names.size() && props.obj().size()==names.size());
    for (auto name : names) CHECK(props.has(name) && std::ranges::count(keys,Json(name))==1);
    return props;
}
const Json& list(const Json& schema) {
    CHECK(schema.at("type")=="array" && schema.at("minItems")==1 && schema.at("maxItems")==128);
    return schema.at("items");
}
void integer(const Json& schema, int lo, int hi) {
    CHECK(schema.at("type")=="integer" && schema.at("minimum")==lo && schema.at("maximum")==hi);
}
void check_schema(const Json& schema, int w, int h) {
    const auto& root = fields(schema,{"strokes"});
    const auto& path = fields(list(root.at("strokes")),{"points","color","width"});
    integer(path.at("width"),1,128);
    const auto& color = fields(path.at("color"),{"r","g","b","a"});
    for (auto c : {"r","g","b"}) integer(color.at(c),0,255);
    integer(color.at("a"),1,255);
    const auto& p = fields(list(path.at("points")),{"x","y","pressure"});
    integer(p.at("x"),0,w-1);
    integer(p.at("y"),0,h-1);
    integer(p.at("pressure"),0,65535);
}

void check_input(const Json& p, const Json& scenario) {
    CHECK(p.obj().size()==7 && p.at("threadId")=="thread" && p.at("model")==model &&
          p.at("effort")==effort && p.at("approvalPolicy")=="never");
    CHECK(p.at("sandboxPolicy")==Object{{"type","readOnly"},{"networkAccess",false}});
    int w = scenario.at("width").as_int(), h = scenario.at("height").as_int();
    check_schema(p.at("outputSchema"),w,h);
    const auto& input = p.at("input").list();
    const auto& images = scenario.at("images").list();
    CHECK(input.size()==1+images.size());
    CHECK(input[0].obj().size()==2 && input[0].at("type")=="text");
    const auto text = input[0].get_str("text");
    CHECK(text.ends_with(scenario.at("prompt").str()) && text.find("strokes JSON")!=text.npos);
    CHECK(text.find(std::to_string(w)+" x "+std::to_string(h))!=text.npos);
    CHECK(text.find("91827364")==text.npos && text.find(utf8(fs::current_path()))==text.npos);
    CHECK(text.find("base64")==text.npos && text.find("PNG")==text.npos);
    CHECK((text.find("first image is the matching crop")!=text.npos)==scenario.at("crop").flag());
    CHECK(std::size_t(std::distance(fs::directory_iterator("."),fs::directory_iterator{}))==images.size());
    for (std::size_t i=0; i<images.size(); ++i) {
        const auto& expected = images[i];
        const auto file = fs::current_path()/expected.at("name").str();
        CHECK(input[i+1]==Object{{"type","localImage"},{"path",utf8(file)}});
        const auto raw = read(file);
        const std::vector<std::uint8_t> bytes(raw.begin(),raw.end());
        const auto image = gui::read_rgba_png(bytes);
        CHECK(image.width==expected.at("w").as_int() && image.height==expected.at("h").as_int());
        const auto& rgba = expected.at("rgba").list();
        CHECK(image.rgba.size()==rgba.size());
        for (std::size_t j=0; j<rgba.size(); ++j) CHECK(rgba[j]==image.rgba[j]);
        CHECK(gui::encode_rgba_png(image)==bytes);
    }
}

void send(const Json& frame) { std::cout << assistant::dump(frame) << std::endl; }
void notice(string_view name, Object params) {
    send(Object{{"method",name},{"params",std::move(params)}});
}
Object state(string_view status) {
    return {{"id","turn"},{"items",Array{}},{"status",status},{"error",nullptr}};
}
void finish(string_view status) {
    notice("turn/completed",{{"threadId","thread"},{"turn",state(status)}});
}
void item(const Json& value, string_view thread = "thread") {
    notice("item/completed",{{"threadId",thread},{"turnId","turn"},{"item",value}});
}

struct Server {
    const Json scenario = assistant::parse(read("../scenario"));
    const string mode = scenario.at("mode").str();
    int sequence{};

    Json request(string_view method) {
        string line;
        CHECK(std::getline(std::cin,line));
        auto frame = assistant::parse(line);
        CHECK(frame.at("method")==method);
        if (method=="initialized") { CHECK(frame.obj().size()==1); return {}; }
        CHECK(frame.obj().size()==3 && frame.at("id")==++sequence);
        return std::move(frame["params"]);
    }
    void result(Object data) const {
        send(Object{{"id",sequence},{"result",std::move(data)}});
    }

    void run() {
        CHECK(request("initialize").at("clientInfo").at("name")=="slopigment_studio");
        result({{"userAgent","fake/0.180.0"},{"platformFamily","test"},{"platformOs","offline"}});
        request("initialized");
        mark('I');
        CHECK(request("model/list")==Object{{"limit",64},{"cursor",nullptr},
                                            {"modelProvider","openai"},{"includeHidden",false}});
        mark('M');
        Array inputs{"text"};
        if (mode!="text-only") inputs.emplace_back("image");
        Object row{{"hidden",false},{"id","entry"},{"model",model},{"displayName","Synthetic"},
                   {"isDefault",true},{"inputModalities",inputs},{"defaultReasoningEffort",effort},
                   {"supportedReasoningEfforts",Array{Object{{"reasoningEffort",effort}}}}};
        result({{"data",Array{row}},{"nextCursor",nullptr}});

        const auto dir = utf8(fs::current_path());
        CHECK(request("thread/start")==Object{{"model",model},{"modelProvider","openai"},
              {"ephemeral",true},{"cwd",dir},{"approvalPolicy","never"},
              {"approvalsReviewer","user"},{"sandbox","read-only"}});
        CHECK(fs::is_empty("."));
        mark('H');
        Object thread{{"id","thread"},{"ephemeral",true},{"cwd",dir},{"modelProvider","openai"},
                      {"turns",Array{}}};
        result({{"thread",thread},{"model",model},{"cwd",dir},{"modelProvider","openai"},
                {"approvalPolicy","never"},{"approvalsReviewer","user"},
                {"sandbox",Object{{"type","readOnly"},{"networkAccess",mode=="unsafe"}}}});
        CHECK(request("mcpServerStatus/list")==Object{{"threadId","thread"},{"detail","full"},
                                                     {"limit",1},{"cursor",nullptr}});
        CHECK(fs::is_empty("."));
        mark('Q');
        Array servers;
        if (mode=="mcp-enabled") servers.emplace_back(Object{{"name","unexpected"}});
        result({{"data",servers},{"nextCursor",mode=="more-servers" ? Json("more") : Json()}});
        check_input(request("turn/start"),scenario);
        mark('T');
        result({{"turn",state("inProgress")}});
        notice("turn/started",{{"threadId","thread"},{"turn",state("inProgress")}});
        if (mode=="approval") {
            send(Object{{"id",90},{"method","item/commandExecution/requestApproval"},{"params",Object{}}});
            return;
        }
        if (mode=="mcp" || mode=="tool" || mode=="image") {
            item(Object{{"type",mode=="mcp" ? "mcpToolCall" :
                                mode=="image" ? "imageGeneration" : "commandExecution"},{"id","unsafe"}});
        }
        if (mode=="reroute") notice("model/rerouted",{{"threadId","thread"},{"turnId","turn"}});
        item(Object{{"type","agentMessage"},{"id","other"},{"phase","final_answer"},{"text","{}"}},"foreign");
        item(Object{{"type","agentMessage"},{"id","draft"},{"phase","commentary"},{"text","private draft"}});
        Object answer{{"type","agentMessage"},{"id","reply"},{"phase","final_answer"},
                      {"text",scenario.at("answer")},{"effort",mode=="effort" ? "low" : effort}};
        if (mode!="no-final") item(answer);
        if (mode=="duplicate") item(answer);
        if (mode=="cancel" || mode=="unconfirmed") {
            mark('B');
            CHECK(request("turn/interrupt")==Object{{"threadId","thread"},{"turnId","turn"}});
            mark('X');
            result({});
            if (mode=="cancel") finish("interrupted");
            return;
        }
        finish(mode=="failed" ? "failed" : "completed");
        CHECK(request("thread/unsubscribe")==Object{{"threadId","thread"}});
        CHECK(fs::is_empty("."));
        mark('U');
        result({{"status","unsubscribed"}});
        if (mode=="late") item(answer);
    }
};
} // namespace

int child(int argc, char** argv) {
    if (fs::current_path().parent_path().filename()!="paint-test-temp") return 2;
    try {
        CHECK(fs::is_empty("."));
        if (argc==2 && string_view(argv[1])=="--version") {
            mark('V');
            std::cout << "codex-cli 0.180.0\n";
        } else if (argc==3 && string_view(argv[1])=="login" && string_view(argv[2])=="status") {
            mark('L');
        } else {
            policy(argc,argv);
            mark('S');
            Server{}.run();
        }
        return 0;
    } catch (...) { return 3; }
}
} // namespace paint_test
