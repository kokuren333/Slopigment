// SPDX-License-Identifier: Apache-2.0
#include "assistant.hpp"
#ifdef SLOPIGMENT_SHAREDSESSION
#include "product/generation/sharedsession/tools.hpp"
namespace live = slopigment::studio::sharedsession;
#endif
#include <algorithm>
#include <initializer_list>

namespace assistant {
namespace {
struct RpcFailure {
    int code;
    string_view message;
};
[[noreturn]] void invalid_params() {
    throw RpcFailure{-32602,"引数が不正です。"};
}
void keys(const Json& params, std::initializer_list<string_view> names) {
    if (!params.object()) invalid_params();
    for (const auto& [key,v] : params.obj()) {
        if (key == "_meta") {
            if (!v.object()) invalid_params();
        } else if (std::find(names.begin(),names.end(),key) == names.end()) invalid_params();
    }
}
void listing(const Json& params) {
    keys(params,{"cursor"});
    // All entries are returned on the first page. There is no nextCursor.
    if (auto c = params.find("cursor"); c && (!c->text() || !c->str().empty())) invalid_params();
}
Json tool_result(Json data, bool error, bool structured) {
    Json reply = Object{{"content",Array{Object{{"type","text"},{"text",dump(data)}}}},{"isError",error}};
    if (structured && !error) reply["structuredContent"] = std::move(data);
    return reply;
}
constexpr string_view supported[] = {"2024-11-05","2025-03-26","2025-06-18","2025-11-25"};
} // namespace

Json cli_error(const Failure& e) {
    return Object{{"ok",false},{"error",failure_json(e)}};
}
Json Protocol::cli(const Json& envelope) {
    try {
#ifdef SLOPIGMENT_SHAREDSESSION
        if (!session.empty()) return live::line(session,envelope);
#endif
        return engine.line(envelope);
    } catch (const Failure& e) {
        return cli_error(e);
    } catch (const std::exception&) {
        return cli_error({"internal_error","内部処理が失敗しました。",{},"状態を確認してください。"});
    }
}

Json rpc_error(const Json& id, int code, string_view message, const Json& data) {
    Json error = Object{{"code",code},{"message",message}};
    if (!data.null()) error["data"] = data;
    return Object{{"jsonrpc","2.0"},{"id",id},{"error",std::move(error)}};
}

std::optional<Json> Protocol::rpc(const Json& envelope) {
    const auto* id = envelope.find("id");
    const auto* method = envelope.find("method");
    const auto* ver = envelope.find("jsonrpc");
    if (!method || !method->text() || !ver || !ver->text() || ver->str() != "2.0" ||
        (id && !id->text() && !id->integer()))
        return rpc_error(nullptr,-32600,"JSON-RPC 2.0 のリクエストが必要です。");
    // Notifications have no response and cannot invoke an editing tool.
    // There are no asynchronous jobs or subscriptions to cancel.
    if (!id) return std::nullopt;
    for (const auto& [key,v] : envelope.obj()) {
        if (key != "id" && key != "jsonrpc" && key != "method" && key != "params")
            return rpc_error(*id,-32600,"未対応の要求項目です。");
    }
    auto params = envelope.find("params");
    try {
        auto data = handle(method->str(),params ? *params : Json(Object{}));
        Object reply{{"jsonrpc","2.0"},{"id",*id}};
        reply.emplace("result",std::move(data));
        return std::optional<Json>(std::in_place,std::move(reply));
    } catch (const RpcFailure& e) {
        return rpc_error(*id,e.code,e.message);
    } catch (const Failure& e) {
        return rpc_error(*id,-32602,"引数を確認してください。",failure_json(e));
    } catch (const std::exception&) {
        return rpc_error(*id,-32603,"内部処理が失敗しました。");
    }
}

Json Protocol::handle(string_view method, const Json& params) {
    if (method == "initialize") {
        if (initialized) throw RpcFailure{-32600,"既に初期化されています。"};
        keys(params,{"protocolVersion","clientInfo","capabilities"});
        if (const auto* v = params.find("protocolVersion"); v && !v->text()) invalid_params();
        if (const auto* c = params.find("clientInfo"); c && !c->object()) invalid_params();
        if (const auto* c = params.find("capabilities"); c && !c->object()) invalid_params();
        const auto requested = params.get_str("protocolVersion");
        const auto selected = std::ranges::find(supported,requested) != std::end(supported)
            ? requested : supported[std::size(supported)-1];
        Json hello = Object{{"protocolVersion",selected},
            {"serverInfo",Object{{"name","slopigment_assistant"},{"version",version}}},
            {"capabilities",Object{{"tools",Object{{"listChanged",false}}},
                 {"resources",Object{{"subscribe",false},{"listChanged",false}}}}},
            {"instructions","メモリ内の単色文書を一つ扱います。初めに slopigment://assistant/getting-started を参照してください。"}};
        structured = selected >= "2025-06-18";
#ifdef SLOPIGMENT_SHAREDSESSION
        if (!session.empty()) {
            hello["serverInfo"]["name"] = "slopigment_studio";
            hello["instructions"] = live::capabilities().at("instructions");
        }
#endif
        initialized = true;
        return hello;
    }
    if (method == "ping") {
        keys(params,{});
        return Object{};
    }
    if (!initialized) throw RpcFailure{-32002,"先に initialize を送ってください。"};
#ifdef SLOPIGMENT_SHAREDSESSION
    if (!session.empty()) {
        // A live interpreter has no fallback to the standalone document,
        // even when permission has been revoked or the selected GUI exits.
        if (method == "tools/list") {
            listing(params);
            Array tools;
            for (const auto& op : live::catalog()) {
                auto tool = op.describe();
                if (!structured) tool.obj().erase("outputSchema");
                tools.push_back(std::move(tool));
            }
            return Object{{"tools",std::move(tools)}};
        }
        if (method == "tools/call") {
            keys(params,{"name","arguments"});
            const auto* name = params.find("name");
            const auto* args = params.find("arguments");
            if (!name || !name->text() || (args && !args->object()) || !live::lookup(name->str()))
                invalid_params();
            try {
                auto data = live::call(session,name->str(),args ? *args : Json(Object{}));
                auto reply = tool_result(data,false,structured);
                if (data.has("png")) reply["content"].list().emplace_back(
                    Object{{"type","image"},{"mimeType","image/png"},{"data",data.at("png")}});
                return reply;
            } catch (const Failure& e) {
                return tool_result(cli_error(e),true,false);
            }
        }
        if (method == "resources/list") {
            listing(params);
            return Object{{"resources",Array{Object{{"uri",live::guide_uri},{"name","local-sharing"},
                {"mimeType","text/markdown"},{"description","起動中の Studio と共有する手順と合成例"}}}}};
        }
        if (method == "resources/read") {
            keys(params,{"uri"});
            const auto* uri = params.find("uri");
            if (!uri || !uri->text()) invalid_params();
            if (uri->str()!=live::guide_uri) throw RpcFailure{-32002,"リソースがありません。"};
            return Object{{"contents",Array{Object{{"uri",live::guide_uri},
                {"mimeType","text/markdown"},{"text",live::guide()}}}}};
        }
        if (method != "resources/templates/list") throw RpcFailure{-32601,"未対応のメソッドです。"};
    }
#endif
    if (method == "tools/list") {
        listing(params);
        Array tools;
        for (const auto& op : catalog()) {
            Json tool = Object{{"name",op.id},{"description",op.purpose},{"inputSchema",op.input},
                {"annotations",Object{{"readOnlyHint",op.read_only()},{"openWorldHint",false}}}};
            if (structured) tool["outputSchema"] = op.output;
            tools.push_back(std::move(tool));
        }
        return Object{{"tools",std::move(tools)}};
    }
    if (method == "tools/call") {
        keys(params,{"name","arguments"});
        auto name = params.find("name");
        auto args = params.find("arguments");
        if (!name || !name->text() || (args && !args->object())) invalid_params();
        if (!lookup(name->str())) throw RpcFailure{-32602,"未登録のツールです。"};
        try {
            return tool_result(engine.call(name->str(),args ? *args : Json(Object{})),false,structured);
        } catch (const Failure& e) {
            return tool_result(cli_error(e),true,false);
        }
    }
    if (method == "resources/list") {
        listing(params);
        return Object{{"resources",Array{Object{{"uri",guide_uri},{"name","getting-started"},
            {"mimeType","text/markdown"},{"description","オフライン制作の始め方と実行例"}}}}};
    }
    if (method == "resources/templates/list") {
        listing(params);
        return Object{{"resourceTemplates",Array{}}};
    }
    if (method == "resources/read") {
        keys(params,{"uri"});
        auto uri = params.find("uri");
        if (!uri || !uri->text()) invalid_params();
        if (uri->str() != guide_uri) throw RpcFailure{-32002,"リソースがありません。"};
        return Object{{"contents",Array{Object{{"uri",guide_uri},{"mimeType","text/markdown"},{"text",guide()}}}}};
    }
    throw RpcFailure{-32601,"未対応のメソッドです。"};
}
} // namespace assistant
