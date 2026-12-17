// SPDX-License-Identifier: Apache-2.0
// Test-only stdio peer. No installed CLI, account, artwork or network.
#include "product/aiworkspace/protocol.hpp"
#include "product/gui/png.hpp"
#include "tools/assistant/json.hpp"
#include "test_support.hpp"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <thread>

namespace {
using namespace assistant;
using namespace std::chrono_literals;
namespace fs = std::filesystem;
namespace aw = slopigment::studio::aiworkspace;

void emit(const Json& obj) { std::cout << dump(obj) << std::endl; }
void notice(string_view name, Object params) { emit(Object{{"method",name},{"params",std::move(params)}}); }
void result(int id, Object value) { emit(Object{{"id",id},{"result",std::move(value)}}); }
void error(int id) {
    emit(Object{{"id",id},{"error",Object{{"code",-32000},{"message","private-child-diagnostic"}}}});
}

void check_image(const Json& part, const string& prompt) {
    CHECK(part.at("type") == "localImage" && part.obj().size()==2);
    const auto& raw = part.at("path").str();
    const fs::path file(std::u8string(raw.begin(),raw.end()));
    CHECK(file.is_absolute() && file == fs::current_path()/"selection.png");
    std::ifstream in(file,std::ios::binary);
    CHECK(in);
    const std::vector<std::uint8_t> png{std::istreambuf_iterator<char>(in),{}};
    const auto gray = slopigment::studio::gui::read_png(png);
    CHECK(prompt.find(std::to_string(gray.width)+"×"+std::to_string(gray.height))!=string::npos);
    CHECK(std::ranges::any_of(gray.gray,[](auto v){return v<65535;}));
    if (prompt.ends_with("全体")) {
        CHECK(gray.width==1920 && gray.height==1080);
        for (int y=0; y<1080; ++y) for (int x=0; x<820; ++x) CHECK(gray.gray[y*1920+x]==65535);
    }
    if (prompt.ends_with("暗部の階調")) {
        CHECK(gray.width==1920 && gray.height==1080);
        // These two tones are indistinguishable in the 8-bit thumbnail.
        CHECK(gray.gray[30*1920+30]==1 && gray.gray[30*1920+90]==2);
        CHECK(gray.gray[30*1920+150]==65535); // ink belonging only to the layer below
    }
}

string answer(const string& prompt, bool edit) {
    if (!edit && prompt.find("確認番号 ") != string::npos)
        return dump(Object{{"advice","余白を残しましょう。"+prompt.substr(prompt.size()-6)}});
    if (prompt.ends_with("重複")) return R"({"advice":"二重","advice":"重複"})";
    if (prompt.ends_with("余分")) return R"({"advice":"文","tools":[]})";
    if (prompt.ends_with("空白")) return R"({"advice":"　 "})";
    if (prompt.ends_with("不可視")) return R"({"advice":"\u200b\u200c\u00a0"})";
    if (prompt.ends_with("不正")) return R"({"advice":"文","points":[{"x":0,"y":10},{"x":12,"y":12}]})";
    if (prompt.ends_with("小数")) return R"({"advice":"文","points":[{"x":10.1,"y":10},{"x":12,"y":12}]})";
    if (prompt.ends_with("同一点")) return R"({"advice":"文","points":[{"x":13,"y":11},{"x":13,"y":11}]})";
    if (prompt.ends_with("点不足")) return R"({"advice":"文","points":[{"x":13,"y":11}]})";
    if (prompt.ends_with("記号")) CHECK(prompt.ends_with("\"$ & | \\ \n日本語記号"));
    return edit ? R"({"advice":"下に余白を残します。","points":[{"x":15,"y":23},{"x":34,"y":23}]})"
                : R"({"advice":"山の下に少し余白を残しましょう。"})";
}

struct Peer {
    string mode;
    int sequence{}, threads{};
    string thread, turn, model;
    bool is(string_view name) const { return mode.starts_with(name); }

    Json request(string_view method = {}) {
        string line;
        CHECK(std::getline(std::cin,line));
        auto frame = parse(line);
        if (!method.empty()) CHECK(frame.at("method")==method);
        if (method=="initialized") CHECK(!frame.has("id"));
        else CHECK(frame.at("id")==++sequence && frame.at("params").object());
        return frame;
    }

    bool list(const Json& p) {
        CHECK(p.at("cursor").null() && !p.at("includeHidden").flag() && p.at("limit")==64);
        CHECK(p.at("modelProvider")=="openai");
        if (is("empty")) {
            result(sequence,{{"data",Array{Object{{"hidden",true}}}},{"nextCursor",nullptr}});
            return false;
        }
        if (is("wrong id")) { result(99,{}); return false; }
        if (is("error response")) { error(sequence); return false; }
        notice("account/rateLimits/updated",{});
        auto first = parse(R"({"data":[{"hidden":true},{"hidden":false,"model":"--bad"},{"hidden":false,"model":"audio","displayName":"音声","inputModalities":["audio"]},{"hidden":false,"id":"entry0","model":"paper-text","displayName":"相談","isDefault":true,"inputModalities":["text"],"supportedReasoningEfforts":[{"reasoningEffort":"low"}],"defaultReasoningEffort":"low"}],"nextCursor":"page-2"})");
        result(sequence,first.obj());
        CHECK(request("model/list").at("params").at("cursor")=="page-2");
        if (is("repeated")) {
            result(sequence,{{"data",Array{}},{"nextCursor","page-2"}});
            return false;
        }
        auto second = parse(R"({"data":[{"hidden":false,"id":"entry1","model":"paper-ink","displayName":"描画","isDefault":false,"inputModalities":["text","image"],"supportedReasoningEfforts":[{"reasoningEffort":"medium"},{"reasoningEffort":"low"},{"reasoningEffort":"bad value"}],"defaultReasoningEffort":"medium"}],"nextCursor":null})");
        if (is("dynamic")) {
            auto& row = second["data"].list().front();
            row.obj().erase("inputModalities");
            row["supportedReasoningEfforts"].list().push_back(Object{{"reasoningEffort","persistent"}});
            row["defaultReasoningEffort"] = "persistent";
        }
        if (is("overlap") || is("conflict")) {
            auto row = first.at("data").list().back();
            if (is("conflict")) row["inputModalities"] = Array{"text","image"};
            second["data"].list().push_back(std::move(row));
        }
        if (is("refresh") && fs::exists(fs::current_path().parent_path()/"refresh-ready")) {
            auto& row = second["data"].list().front();
            row["supportedReasoningEfforts"].list().push_back(Object{{"reasoningEffort","high"}});
        }
        result(sequence,second.obj());
        return true;
    }

    bool start(const Json& p) {
        CHECK(fs::is_empty("."));
        const auto dir = fs::current_path().u8string();
        CHECK(p.at("cwd")==string(dir.begin(),dir.end()) && p.at("modelProvider")=="openai");
        CHECK(p.at("approvalPolicy")=="never" && p.at("approvalsReviewer")=="user" &&
              p.at("sandbox")=="read-only" && p.at("ephemeral").flag());
        model = p.at("model").str();
        CHECK(model=="paper-text" || model=="paper-ink");
        if (is("thread error")) { error(sequence); return false; }
        ++threads;
        thread = "thread-"+std::to_string(is("replay") ? 1 : threads);
        turn = "turn-"+std::to_string(threads);
        Object created{{"id",thread},{"ephemeral",!is("persist")},{"cwd",p.at("cwd")},
                       {"modelProvider","openai"},{"turns",Array{}}};
        notice("thread/started",{{"thread",created}});
        if (is("hook")) notice("hook/started",{{"threadId",thread},{"turnId",nullptr}});
        result(sequence,{{"thread",created},{"threadId",is("split thread") ? "other" : thread},
                         {"cwd",p.at("cwd")},{"approvalPolicy","never"},
                         {"approvalsReviewer","user"},{"modelProvider","openai"},
                         {"model",is("swapped") ? "other" : model},
                         {"sandbox",Object{{"type","readOnly"},{"networkAccess",is("unsafe")}}}});
        return true;
    }

    Object state(string_view status) const {
        return {{"id",turn},{"items",Array{}},{"status",status},{"error",nullptr}};
    }
    void completed(string_view status) const {
        notice("turn/completed",{{"threadId",thread},{"turn",state(status)}});
    }
    Object item(Json value) const {
        return {{"threadId",thread},{"turnId",turn},{"item",std::move(value)}};
    }
    void usage(int count, string other = {}) const {
        Object counts{{"inputTokens",count},{"outputTokens",12},{"totalTokens",count+12},
                      {"cachedInputTokens",0},{"reasoningOutputTokens",0}};
        notice("thread/tokenUsage/updated",{{"threadId",thread},{"turnId",other.empty()?turn:other},
                                           {"tokenUsage",Object{{"last",counts},{"total",counts}}}});
    }
    void interrupt(const string& prompt) {
        const auto frame = request("turn/interrupt");
        CHECK(frame.at("params").at("threadId")==thread && frame.at("params").at("turnId")==turn);
        notice("turn/completed",{{"threadId","foreign"},{"turn",state("interrupted")}});
        if (prompt.ends_with("停止不能")) {
            result(sequence,{});
            std::this_thread::sleep_for(20s);
            return;
        }
        if (prompt.ends_with("停止異常")) {
            auto invalid = state("interrupted");
            invalid["error"] = Object{{"message","private-child"}};
            notice("turn/completed",{{"threadId",thread},{"turn",invalid}});
            result(sequence,{});
            return;
        }
        if (prompt.ends_with("停止先着")) completed("interrupted");
        result(sequence,{});
        if (!prompt.ends_with("停止先着")) completed("interrupted");
    }

    bool run() {
        const auto frame = request("turn/start");
        const auto& p = frame.at("params");
        CHECK(p.at("threadId")==thread && p.at("model")==model);
        CHECK(p.at("effort")== (is("dynamic") ? "persistent" : "low"));
        CHECK(p.at("approvalPolicy")=="never" && p.at("sandboxPolicy").at("type")=="readOnly" &&
              !p.at("sandboxPolicy").at("networkAccess").flag());
        const auto& schema = p.at("outputSchema");
        const bool edit = schema == parse(aw::correction_schema);
        CHECK(schema.object() && (edit || schema == parse(aw::advice_schema)));
        const auto& input = p.at("input").list();
        CHECK((input.size()==1 || input.size()==2) && input[0].at("type")=="text");
        const auto& prompt = input[0].at("text").str();
        CHECK(prompt.find("作者の入力\n")!=string::npos && prompt.find("作者の入力\n")==prompt.rfind("作者の入力\n"));
        const bool image = input.size()==2;
        CHECK(image==fs::exists("selection.png"));
        if (image) {
            CHECK(model=="paper-ink");
            check_image(input[1],prompt);
        } else CHECK(!edit && prompt.find("添付")==string::npos);
        const auto ends = [&](string_view suffix){ return prompt.ends_with(suffix); };
        if (ends("切断")) { std::cerr << "private-child-diagnostic"; return false; }
        if (ends("過大")) { std::cout << string(max_line+1,'x') << std::endl; return false; }
        if (ends("応答ID")) { result(sequence+1,{}); return false; }
        if (ends("開始エラー")) { error(sequence); return false; }
        if (ends("偽識別子")) turn = "00000000-0000-0000-0000-000000000000";
        const auto accepted = [&]{
            auto active = state(ends("完了報告") ? "completed" : "inProgress");
            if (ends("別モデル")) active["model"] = "unselected";
            if (ends("別強度")) active["reasoningEffort"] = "high";
            if (ends("設定一致")) {
                active["model"] = model;
                active["reasoningEffort"] = p.at("effort");
            }
            Object response{{"turn",active}};
            if (ends("開始先違い") || ends("停止別要求")) response["threadId"] = "foreign";
            if (ends("開始番号矛盾")) response["turnId"] = "other";
            result(sequence,std::move(response));
        };
        // Notifications deliberately race the response. Include a whole
        // foreign turn, mismatched telemetry and non-final messages.
        notice("turn/started",{{"threadId",thread},{"turn",state("inProgress")}});
        const Object progress{{"type","agentMessage"},{"id","a"},{"phase","commentary"},{"text","private-child"}};
        auto foreign = item(progress);
        foreign["threadId"] = "other";
        foreign["item"]["phase"] = "final_answer";
        notice("item/completed",foreign);
        notice("turn/completed",{{"threadId","other"},{"turn",state("failed")}});
        foreign["threadId"] = thread;
        foreign["turnId"] = "other-turn";
        notice("item/completed",foreign);
        notice("item/started",item(Object{{"type","userMessage"},{"id","u"},{"content",input}}));
        notice("item/completed",item(Object{{"type","userMessage"},{"id","u"},{"content",input}}));
        notice("item/completed",item(Object{{"type","reasoning"},{"id","r"}}));
        notice("item/completed",item(progress));
        notice("item/completed",item(Object{{"type","agentMessage"},{"id","b"},{"phase","partial_answer"},{"text","private-child"}}));
        usage(999,"other-turn");
        if (ends("宛先不明の計数")) {
            const Object counts{{"last",Object{{"inputTokens",25},{"outputTokens",16}}}};
            notice("thread/tokenUsage/updated",{{"threadId",thread},{"tokenUsage",counts}});
            notice("thread/tokenUsage/updated",{{"threadId",thread},{"turnId",nullptr},{"tokenUsage",counts}});
        }
        if (ends("先行使用量")) usage(34);
        const bool early = ends("全先着") || ends("先着後エラー");
        if (ends("開始中止") || ends("停止別要求")) std::this_thread::sleep_for(180ms);
        if (!early) accepted();
        if (ends("遅延") || ends("停止先着") || ends("停止不能") || ends("開始中止") ||
            ends("停止異常") || ends("停止別要求") || ends("完了報告")) {
            interrupt(prompt);
            return false;
        }
        if (ends("経路なし")) notice("item/completed",{{"turnId",turn},{"item",progress}});
        if (ends("変更通知")) notice("model/rerouted",{{"threadId",thread},{"turnId",turn}});
        if (ends("操作") || ends("道具")) {
            notice("item/started",item(Object{{"type",ends("操作") ? "commandExecution" : "mcpToolCall"},{"id","tool"}}));
            return false;
        }
        if (ends("承認")) {
            emit(Object{{"id",sequence},{"method","item/commandExecution/requestApproval"},
                        {"params",Object{{"threadId",thread},{"turnId",turn}}}});
            return false;
        }
        if (ends("再送")) {
            notice("error",{{"threadId",thread},{"turnId",turn},{"willRetry",true},
                            {"error",Object{{"message","private-child"}}}});
            return false;
        }
        if (ends("未完")) { std::cout << "{\"method\":\"item/completed\"" << std::flush; return false; }

        Object message{{"type","agentMessage"},{"id","final"},{"text",answer(prompt,edit)}};
        if (ends("本文の識別子矛盾")) message["turnId"] = "other";
        if (ends("本文の設定矛盾")) message["model"] = "other";
        if (ends("種別なし") || ends("曖昧") || ends("優先")) {
            if (!ends("種別なし")) {
                notice("item/completed",item(message));
                message["id"] = "next";
                if (ends("優先")) message["phase"] = "final_answer";
            }
        } else if (ends("未指定")) message["phase"] = nullptr;
        else message["phase"] = ends("未知") ? "future" : "final_answer";
        if (!ends("中間のみ")) {
            Object started{{"type","agentMessage"},{"id",message.at("id")},{"text",""}};
            if (ends("種別矛盾")) started["phase"] = "commentary";
            notice("item/started",item(started));
            notice("item/agentMessage/delta",{{"threadId",thread},{"turnId",turn},{"itemId",message.at("id")},
                                               {"delta","private-child"}});
            if (ends("項目違い")) message["id"] = "new";
            if (ends("分割")) {
                const auto data = dump(Object{{"method","item/completed"},{"params",item(message)}});
                const auto at = data.find("山")+1;
                std::cout << data.substr(0,at) << std::flush;
                std::this_thread::sleep_for(20ms);
                std::cout << data.substr(at) << std::endl;
            } else notice("item/completed",item(message));
            if (ends("二重最終")) message["id"] = "last";
            if (ends("二重最終") || ends("項目重複")) notice("item/completed",item(message));
        }
        if (ends("不正使用量")) usage(-10);
        else if (!ends("証拠なし") && !ends("遅い使用量") && !ends("先行使用量") &&
                 !ends("解除後使用量") && !ends("宛先不明の計数")) usage(23);
        if (ends("完了時操作")) {
            auto summary = state("completed");
            summary["items"] = Array{Object{{"id","bad"},{"type","fileChange"}}};
            notice("turn/completed",{{"threadId",thread},{"turn",summary}});
            return false;
        }
        if (ends("要約一致") || ends("要約二重") || ends("要約相違") || ends("完了時変更")) {
            auto summary = state("completed");
            summary["items"] = Array{progress,message};
            if (ends("要約二重")) summary["items"].list().push_back(message);
            if (ends("要約相違")) summary["items"].list().front()["text"] = "other";
            if (ends("完了時変更")) summary["model"] = "other";
            notice("turn/completed",{{"threadId",thread},{"turn",summary}});
        } else completed(ends("異常終了") ? "failed" : ends("中断終端") ? "interrupted" : "completed");
        if (ends("先着後エラー")) { error(sequence); return false; }
        if (early) accepted();
        const auto release = request("thread/unsubscribe");
        CHECK(release.at("params").at("threadId")==thread && fs::is_empty("."));
        if (ends("遅い使用量")) usage(45);
        result(sequence,{{"status","unsubscribed"}});
        if (ends("解除後使用量")) usage(56);
        notice("thread/closed",{{"threadId",thread}});
        return true;
    }

    void serve() {
        const auto init = request("initialize");
        CHECK(init.at("params").at("clientInfo").at("name")=="slopigment_studio");
        CHECK(init.at("params").at("capabilities").at("explicitGatewayOauth").flag());
        if (is("slow")) std::this_thread::sleep_for(20s);
        if (is("bad handshake")) { error(sequence); return; }
        result(sequence,{{"userAgent","fixture/0.177.4"},{"platformFamily","test"},{"platformOs","test"}});
        request("initialized");
        while (std::cin.peek()!=std::char_traits<char>::eof()) {
            const auto frame = request();
            if (frame.at("method")=="model/list") {
                if (!list(frame.at("params"))) return;
            } else {
                CHECK(frame.at("method")=="thread/start" && sequence>=4);
                if (!start(frame.at("params")) || !run()) return;
            }
        }
    }
};
} // namespace

int fixture(int argc,char** argv) {
    const auto name = fs::path(argv[0]).filename().string();
    const auto scratch = fs::current_path().filename().string();
    CHECK(scratch.starts_with("slopigment-") || scratch.starts_with("Slopigment-"));
    std::vector<string_view> args(argv+1,argv+argc);
    if (args.front()=="exec") {
        // Leave evidence outside the child directory if a forbidden fallback
        // was attempted even on a test which expects the operation to fail.
        const auto root = fs::current_path().parent_path();
        if (root.filename()=="codex-test-temp" || root.filename()=="codex-rpc-temp")
            std::ofstream(root/"unexpected-exec").put('!');
        return 96;
    }
    CHECK(fs::is_empty("."));
    if (args.front()=="--version") {
        std::cout << (name.starts_with("invalid version") ? "codex-cli 0..4\n" : "codex-cli 0.177.4\n");
        return 0;
    }
    if (args.front()=="login") return args.size()==2 && args.back()=="status" && !name.starts_with("denied") ? 0 : 1;
    CHECK(args.size()>2 && args[0]=="app-server" && args[1]=="--stdio");
    for (const auto& arg : args)
        CHECK(arg.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_.=\"{}")==arg.npos);
    auto option = [&](string_view flag,string_view value) {
        auto it = std::ranges::find(args,value);
        return it!=args.end() && it!=args.begin() && *std::prev(it)==flag;
    };
    for (auto key : {"shell_tool","image_generation","apps","plugins","hooks","memories","unified_exec",
                     "multi_agent","multi_agent_v2","view_image","browser_use","computer_use","code_mode",
                     "code_mode_host","goals","remote_plugin","skill_mcp_dependency_install","daemon_auto_start"})
        CHECK(option("--disable",key));
    CHECK(option("--enable","skip_host_skill_discovery"));
    for (auto setting : {"web_search=\"disabled\"","project_doc_max_bytes=0","mcp_servers={}",
                         "approval_policy=\"never\"","model_provider=\"openai\"","sandbox_mode=\"read-only\"",
                         "history.persistence=\"none\""})
        CHECK(option("-c",setting));
    Peer{name}.serve();
    return 0;
}
