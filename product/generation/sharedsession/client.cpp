// SPDX-License-Identifier: Apache-2.0
#include "product/generation/sharedsession/tools.hpp"
#include "product/generation/sharedsession/transport.hpp"
#include "tools/assistant/schema.hpp"

namespace slopigment::studio::sharedsession {
namespace {
[[noreturn]] void unavailable() {
    assistant::fail("session_unavailable","指定された Studio と通信できません。",{},
        "共有が有効か確認し、同じ利用者で新しい ID を指定してください。自動再送はしません。");
}
} // namespace

Json call(string_view session, string_view name, const Json& args) {
    using namespace std::chrono_literals;
    const auto* tool = lookup(name);
    if (!tool) assistant::fail("unknown_operation","ローカル共有では使えない操作です。","op","--live-tools で確認してください。");
    if (!valid_id(session)) unavailable();
    const auto checked = validate(args,tool->input);
    const auto data = assistant::dump(Object{{"session",session},{"version",1},{"op",name},{"args",checked}});
    if (data.size() > max_frame) assistant::fail("input_limit","共有の要求が大きすぎます。",{},"画像を小さくしてください。");
    const Budget budget{{},Clock::now()+5s};
    auto peer = connect_local(session,budget);
    if (!peer || !send_frame(*peer,data,budget)) unavailable();
    const auto reply = read_frame(*peer,budget);
    if (reply.empty()) unavailable();
    auto response = parse_frame(reply);
    const bool ok = response.at("ok").flag();
    Json result;
    if (ok) result = validate(std::move(response["result"]),tool->output,"result");
    // Acknowledge a proposal only after the complete reply passed validation.
    // This receipt never authorizes a document edit.
    constexpr char receipt = '.';
    if (!peer->write({&receipt,1},budget)) unavailable();
    if (!ok) {
        const auto& e = response.at("error");
        assistant::fail(e.at("code").str(),e.at("message").str(),e.at("path").str(),e.at("recovery").str());
    }
    return result;
}

Json line(string_view session, const Json& request) {
    namespace schema = assistant::schema;
    if (!request.object()) assistant::fail("invalid_request","操作の JSON オブジェクトが必要です。",{},"--live-tools で例を確認してください。");
    for (const auto& [key,v] : request.obj())
        if (key!="op" && key!="version" && key!="args")
            assistant::fail("unsupported_field","未対応の項目です。",{},"op, version, args のみ指定してください。");
    if (auto v = request.find("version")) validate(*v,schema::integer(1,1),"version");
    if (!request.has("op")) assistant::fail("missing_field","操作名が必要です。","op","--live-tools で操作名を確認してください。");
    const auto name = validate(request.at("op"),schema::text(1,80),"op").str();
    auto args = request.find("args");
    return Object{{"ok",true},{"op",name},{"result",call(session,name,args ? *args : Json(Object{}))}};
}
} // namespace slopigment::studio::sharedsession
