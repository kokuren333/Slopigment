// SPDX-License-Identifier: Apache-2.0
#include "product/generation/appclick/protocol.hpp"
#include "product/generation/sharedsession/tools.hpp"
#include "product/generation/sharedsession/transport.hpp"
#include "product/aiworkspace/protocol.hpp"

namespace slopigment::studio::codex::rpc {
namespace {
// JSON's double-quoted UTF-8 strings are TOML basic strings with this
// serializer (no escaped solidus). TOML additionally requires escaping DEL.
std::string quoted_path(const std::filesystem::path& path) {
    const auto bytes = path.u8string();
    const std::string s(bytes.begin(),bytes.end());
    if (!path.is_absolute() || !assistant::valid_utf8(s) || s.find('\0') != s.npos)
        throw Error::Local;
    auto text = assistant::dump(s);
    for (auto i = text.find('\x7f'); i != text.npos; i = text.find('\x7f',i+6))
        text.replace(i,1,"\\u007f");
    return text;
}

std::string studio_setting(std::string_view session) {
    if (!sharedsession::valid_id(session)) throw Error::Disallowed;
    const auto command = native::packaged_assistant();
    if (command.empty()) throw Error::Missing;
    std::string setting = "mcp_servers={slopigment={command=" + quoted_path(command) +
        ",args=[\"--session\"," + assistant::dump(session) + ",\"--mcp\"]";
    // Codex starts in its own scratch directory with a minimal environment.
    // Pass only the IPC location to the proxy, never the Studio environment.
    const auto runtime = native::sharing_runtime();
    if (!runtime.empty()) setting += ",env={XDG_RUNTIME_DIR=" + quoted_path(runtime) + "}";
    return setting + "}}";
}
} // namespace

StudioMcp::StudioMcp(std::string_view session) : setting(studio_setting(session)) {}
} // namespace slopigment::studio::codex::rpc

namespace slopigment::studio::appclick {
namespace {
namespace rpc = codex::rpc;
namespace aw = aiworkspace;
namespace live = sharedsession;
using codex::Error;
using assistant::Json;
using assistant::Object;
using assistant::Array;

bool present(const Json& item,std::string_view key) {
    const auto* value = item.find(key);
    return value && !value->null();
}

void check_server(const Json& row) {
    // The initial listing may lack a runtime status. In that case the
    // helper's initialize response must identify the live Studio server.
    const auto& info = row.at("serverInfo");
    const auto& status = row.at("runtimeStatus");
    if (row.at("name") != "slopigment" || !row.at("toolsError").null() ||
        !row.at("pluginId").null() || present(row,"environmentId") ||
        !row.at("httpOrigin").null() || present(row,"httpUrl") ||
        (info.null() && status.null()) ||
        (!info.null() && info.at("name") != "slopigment_studio") ||
        (!status.null() && status != "ready" && status != "connected") ||
        row.at("authStatus") != "unsupported")
        throw Error::Disallowed;
    const auto& tools = row.at("tools").obj();
    if (tools.size() != live::catalog().size()) throw Error::Disallowed;
    for (const auto& tool : live::catalog()) {
        const auto it = tools.find(tool.name);
        if (it == tools.end()) throw Error::Disallowed;
        const auto& actual = it->second;
        if (actual.at("name") != tool.name || actual.at("inputSchema") != tool.input ||
            (present(actual,"description") && actual.at("description") != tool.description) ||
            (present(actual,"outputSchema") && actual.at("outputSchema") != tool.output))
            throw Error::Disallowed;
        if (present(actual,"annotations")) {
            const auto& hints = actual.at("annotations");
            if (hints.at("readOnlyHint") != tool.read_only() || hints.at("openWorldHint") != false ||
                hints.at("destructiveHint") != (tool.kind==live::Kind::Cancel)) throw Error::Disallowed;
        }
        if (present(actual,"_meta") && (present(actual.at("_meta"),"connectorId") ||
                                        present(actual.at("_meta"),"connector_id"))) throw Error::Disallowed;
    }
    const auto& resources = row.at("resources").list();
    if (resources.size()>1 || (!resources.empty() && resources.front().at("uri") != live::guide_uri) ||
        !row.at("resourceTemplates").list().empty())
        throw Error::Disallowed;
}

// Keep discovery, ordinary messages and non-MCP modes on their old limits.
// One render can occur three times in a completed item and again in a summary.
constexpr std::size_t max_event = 3*live::max_frame + assistant::max_line;
Json read_event(std::string_view line, std::size_t& ordinary) {
    auto frame = assistant::parse_mcp_result(line,max_event,live::max_frame);
    const auto method = frame.get_str("method");
    if (method == "item/started" || method == "item/completed") {
        if (frame.at("params").at("item").get_str("type") == "mcpToolCall") return frame;
    } else if (method == "turn/completed") {
        for (const auto& item : frame.at("params").at("turn").at("items").list())
            if (item.get_str("type") == "mcpToolCall") return frame;
    }
    if ((ordinary += line.size()+1) > rpc::Frames::ordinary_limit) throw Error::Protocol;
    return assistant::parse(line);
}

void check_call(const Json& item, rpc::ItemSource source, bool proposals) {
    const auto* tool = live::lookup(item.at("tool").str());
    if (item.at("server") != "slopigment" || !tool || (!proposals && !tool->read_only()) ||
        present(item,"pluginId") || present(item,"environmentId")) throw Error::Disallowed;
    const bool done = source == rpc::ItemSource::Completed || source == rpc::ItemSource::Summary;
    if (present(item,"error") || item.at("status") != (done ? "completed" : "inProgress"))
        throw Error::TurnFailed;
}

void validate(const aiprompt::Catalog& catalog,const aw::Submission& job) {
    const auto* review = job.review();
    const auto& req = job.request();
    if (!review || !job.mcp() || job.mcp()->visible.empty() || job.line() || !req.id ||
        req.scope.kind != integration::Kind::Advice || req.scope.region || !req.alpha.empty() ||
        req.scope.destination != aw::destination || catalog.destination != aw::destination ||
        !catalog.revision || review->catalog_revision != catalog.revision ||
        review->destination != "CodexCLI" || review->usage != aiprompt::Usage::Quota)
        throw Error::Changed;
    const auto& o = review->options;
    const auto offer = std::ranges::find(catalog.models,o.model,&aiprompt::Model::id);
    if (offer == catalog.models.end() || !aw::usable(*offer) || !offer->accepts_images ||
        offer->name != review->model_name || offer->usage_detail != review->usage_detail ||
        std::ranges::find(offer->efforts,o.effort) == offer->efforts.end() ||
        o.mode != aiprompt::Mode::Consult || o.path != aiprompt::Path::CodexDirect ||
        o.target != req.scope.target || req.scope.model != o.model+" "+o.effort ||
        o.context.scope != aiprompt::Scope::TextOnly || !o.context.references.empty() ||
        !o.context.mask.empty() || !o.workflow.empty()) throw Error::Changed;
}
} // namespace

void verify_inventory(rpc::Server& server, std::string_view thread) {
    if (server.purpose != rpc::Purpose::StudioMcp) throw Error::Disallowed;
    server.stage = Error::Disallowed;
    // Never filter by name. A second registration, even on another page,
    // invalidates the entire connection before a user turn can start.
    Object params{{"detail","full"},{"cursor",nullptr},{"limit",2}};
    if (!thread.empty()) params.emplace("threadId",thread);
    auto page = server.request("mcpServerStatus/list",std::move(params));
    const auto& rows = page.at("data").list();
    if (rows.size()!=1 || !page.at("nextCursor").null()) throw Error::Disallowed;
    check_server(rows.front());
}

aw::Reply consult(rpc::Server& server, const aiprompt::Catalog& catalog,
                  const aw::Submission& job, std::atomic<bool>& serving) {
    validate(catalog,job);
    const auto& review = *job.review();
    const auto& options = review.options;
    const auto proposals = job.mcp()->proposals;
    rpc::Turn turn(server.new_thread(options),options,{},
        [proposals](const Json& item, rpc::ItemSource source){ check_call(item,source,proposals); });
    verify_inventory(server,turn.thread);
    const auto prompt = aw::mcp_directions(proposals) + review.text;
    server.lines.frames = {max_event,8*1024*1024,read_event};
    serving = true;
    try {
        server.run(turn,{
            {"threadId",turn.thread},{"model",options.model},{"effort",options.effort},
            {"approvalPolicy","never"},{"sandboxPolicy",Object{{"type","readOnly"},{"networkAccess",false}}},
            {"input",Array{Object{{"type","text"},{"text",prompt}}}},
            {"outputSchema",assistant::parse(aw::advice_schema)}});
    } catch (...) { serving = false; throw; }
    serving = false;
    server.unsubscribe(turn);
    server.lines.frames = {};
    server.stage = Error::Schema;
    const auto response = assistant::parse(turn.answer());
    if (response.obj().size()!=1) throw Error::Schema;
    auto advice = aw::checked_text(response.at("advice").str(),4096);
    if (!advice) throw Error::Invalid;
    return {job.request().id,options.target,std::move(*advice),{}};
}
} // namespace slopigment::studio::appclick
