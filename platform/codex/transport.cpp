// SPDX-License-Identifier: Apache-2.0
#include "platform/codex/server.hpp"
#include "product/aiworkspace/protocol.hpp"
#include "product/gui/png.hpp"
#include "tools/assistant/json.hpp"
#include <array>
#include <atomic>
#include <condition_variable>
#include <fstream>
#include <mutex>
#include <set>
#include <thread>
#include <utility>

namespace slopigment::studio::codex {
namespace aw = aiworkspace;
namespace ap = aiprompt;
namespace fs = std::filesystem;
using assistant::Json;
using assistant::Object;
using assistant::Array;
using native::Arguments;
using native::Budget;
using native::Clock;
using namespace std::chrono_literals;

namespace rpc {
Scratch::~Scratch() { std::error_code ec; fs::remove_all(dir,ec); }

void Scratch::put(const char* file, std::span<const std::uint8_t> data) const {
    std::ofstream out(dir/file,std::ios::binary);
    out.write(reinterpret_cast<const char*>(data.data()),std::streamsize(data.size()));
    out.close();
    if (!out) throw Error::Local;
}

// Search only newly arrived bytes. Rescanning a multi-MiB PNG for a newline
// after every pipe read would make the cost quadratic.
std::optional<std::string> Lines::next(Error malformed) {
    std::array<char,8192> block;
    std::size_t scanned{};
    for (;;) {
        auto at = pending.find('\n',scanned);
        if (std::min(at,pending.size()) > frames.line_bytes) throw malformed;
        if (at != pending.npos) {
            auto tail = pending.substr(at+1);
            pending.resize(at);
            if (!pending.empty() && pending.back() == '\r') pending.pop_back();
            return std::exchange(pending,std::move(tail));
        }
        auto n = child.read(block);
        if (!n) {
            if (!pending.empty()) throw malformed;
            return {};
        }
        total += n;
        if (total > frames.total_bytes) throw malformed;
        scanned = pending.size();
        pending.append(block.data(),n);
    }
}

namespace {
constexpr std::string_view disabled_features[]{
    "apps","plugins","remote_plugin","hooks","memories","shell_tool","shell_snapshot",
    "unified_exec","unified_exec_tty","browser_use","computer_use","view_image",
    "multi_agent","multi_agent_v2","code_mode","code_mode_host","goals","sleep_tool",
    "workspace_dependencies","skill_mcp_dependency_install","daemon_auto_start",
    "unbounded_connection_retries"
};

void restrict_cli(Arguments& args, Purpose purpose, const StudioMcp* mcp) {
    if ((purpose == Purpose::StudioMcp) != bool(mcp)) throw Error::Disallowed;
    // No redirects to a configured provider or loading of project notes.
    for (auto setting : {"model_provider=\"openai\"","approval_policy=\"never\"","sandbox_mode=\"read-only\"",
                         "web_search=\"disabled\"","project_doc_max_bytes=0",mcp ? mcp->setting.c_str() : "mcp_servers={}",
                         "shell_environment_policy.inherit=\"none\"","analytics.enabled=false",
                         "history.persistence=\"none\""})
        args.insert(args.end(),{"-c",setting});
    for (auto feature : disabled_features)
        args.insert(args.end(),{"--disable",std::string(feature)});
    args.insert(args.end(),{purpose == Purpose::ImageGeneration ? "--enable" : "--disable",
                            "image_generation"});
    args.insert(args.end(),{"--enable","skip_host_skill_discovery"});
}

std::string preflight(const fs::path& exe, const fs::path& dir, Budget budget) {
    auto process = native::start(exe,{"--version"},dir,budget);
    process->close_input();
    Lines lines{*process};
    const auto version = lines.next();
    constexpr std::string_view prefix = "codex-cli ";
    if (!version || !version->starts_with(prefix) || version->size() <= prefix.size() ||
        version->find_first_not_of("0123456789.",prefix.size()) != version->npos ||
        (*version)[prefix.size()] == '.' || version->back() == '.' ||
        version->find("..") != version->npos || std::ranges::count(*version,'.') != 2 ||
        lines.next() || process->wait()) throw Error::Missing;
    // Only the status code matters. No account/read, token, or auth file.
    process = native::start(exe,{"login","status"},dir,budget);
    process->close_input();
    std::array<char,4096> discard;
    std::size_t size{};
    while (auto n = process->read(discard)) if ((size+=n) > 65536) throw Error::Login;
    if (process->wait()) throw Error::Login;
    return version->substr(prefix.size());
}

bool same_offer(const ap::Model& a, const ap::Model& b) {
    return a.id == b.id && a.path == b.path && a.name == b.name && a.usage == b.usage &&
           a.accepts_images == b.accepts_images && a.efforts == b.efforts &&
           a.default_effort == b.default_effort && a.workflow == b.workflow &&
           a.usage_detail == b.usage_detail;
}

} // namespace

// Only counters cross the worker boundary. Reading them must never wait for
// stdio, encoding or the idle reaper.
struct Metrics {
    mutable std::mutex mutex;
    Evidence value;
    Evidence read() const { std::lock_guard lock(mutex); return value; }
    void record(auto update) { std::lock_guard lock(mutex); update(value); }
};

std::string path_text(const fs::path& p) {
    const auto bytes = p.u8string();
    std::string text(bytes.begin(),bytes.end());
    if (!assistant::valid_utf8(text)) throw Error::Local;
    return text;
}

// CLI overrides merge TOML maps. Only extract simple MCP section names.
// Never copy settings, command lines or environment values into overrides.
static std::set<std::string> exclusions(Purpose purpose) {
    std::set<std::string> names;
    const auto path=native::config_path();
    std::error_code ec;
    if (!path.is_absolute() || !fs::is_regular_file(path,ec)) return names;
    if (fs::file_size(path,ec)>4*1024*1024 || ec) throw Error::Disallowed;
    std::ifstream input(path,std::ios::binary);
    std::string line;
    while (std::getline(input,line)) {
        std::string_view s(line);
        if (s.starts_with("\xef\xbb\xbf")) s.remove_prefix(3);
        auto trim=[&] { while (!s.empty() && (s.front()==' ' || s.front()=='\t')) s.remove_prefix(1); };
        auto take=[&](std::string_view prefix) {
            trim();
            if (!s.starts_with(prefix)) return false;
            s.remove_prefix(prefix.size());
            return true;
        };
        if (!take("[") || !take("mcp_servers") || !take(".")) continue;
        trim();
        char quote=0;
        if (!s.empty() && (s.front()=='"' || s.front()=='\'')) { quote=s.front(); s.remove_prefix(1); }
        const auto n=s.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-");
        if (!n || n>96) continue;
        const std::string name(s.substr(0,n));
        s.remove_prefix(n);
        if (quote && !take(std::string_view(&quote,1))) continue;
        if (!take("]") && !take(".")) continue;
        if (name=="slopigment" && purpose==Purpose::StudioMcp) throw Error::Disallowed;
        names.insert(name);
        if (names.size()>64) throw Error::Disallowed;
    }
    return names;
}

// Disabled registrations can remain in mcpServerStatus/list on Codex 0.178.
// Ignore only names explicitly disabled at launch and proven inert. A partial
// page, duplicate, active endpoint or unknown registration still fails closed.
Json Server::inventory(Object params) {
    if (!excluded.empty()) params["limit"]=static_cast<int>(excluded.size())+2;
    auto page=request("mcpServerStatus/list",std::move(params));
    if (!page.at("nextCursor").null()) throw Error::Disallowed;
    if (excluded.empty()) return page;
    auto remaining=excluded;
    Array active;
    for (const auto& row : page.at("data").list()) {
        const auto name=row.at("name").str();
        if (!excluded.contains(name)) { active.push_back(row); continue; }
        if (!remaining.erase(name) || !row.at("tools").obj().empty() ||
            !row.at("resources").list().empty() || !row.at("resourceTemplates").list().empty())
            throw Error::Disallowed;
        if (row.has("runtimeStatus") && !row.at("runtimeStatus").null() &&
            row.at("runtimeStatus")!="disabled") throw Error::Disallowed;
        for (auto key : {"serverInfo","serverCapabilities","toolsError",
                         "toolListMeta","environmentId","pluginId"})
            if (row.has(key) && !row.at(key).null()) throw Error::Disallowed;
    }
    page["data"]=std::move(active);
    return page;
}

static auto launch(const fs::path& exe, const fs::path& cwd, Budget limit, Purpose purpose,
                   const StudioMcp* mcp, const std::set<std::string>& excluded) {
    Arguments args{"app-server","--stdio"};
    restrict_cli(args,purpose,mcp);
    for (const auto& name : excluded)
        args.insert(args.end(),{"-c","mcp_servers."+name+".enabled=false"});
    return native::start(exe,args,cwd,limit);
}

Server::Server(const fs::path& exe, Budget limit, Purpose mode, const StudioMcp* mcp)
    : purpose(mode), version(preflight(exe,scratch.dir,limit)),
      excluded(exclusions(mode)),
      child(launch(exe,scratch.dir,limit,purpose,mcp,excluded)), lines{*child}, budget(limit) {}

void Server::begin(Budget limit) {
    budget = limit;
    child->reset_budget(limit);
    lines.total = lines.ordinary_bytes = 0; // keep any unread frame fragment across operations
}
void Server::close() noexcept {
    // Try graceful EOF. Native destruction terminates an unresponsive
    // child and its helpers on any error.
    try {
        child->reset_budget({Clock::now()+150ms,{}});
        child->close_input();
        (void)child->wait();
    } catch (...) {}
}

std::int64_t Server::send(std::string_view method, Object params) {
    budget.check();
    child->write(assistant::dump(Object{{"id",++sequence},{"method",method},
                                        {"params",std::move(params)}})+"\n");
    return sequence;
}

Json Server::read(bool allow_eof) {
    budget.check();
    auto line = lines.next(stage);
    if (!line && allow_eof) return {};
    if (!line) throw stage == Error::Protocol ? Error::Unavailable : stage;
    auto parse = lines.frames.parse_large;
    auto frame = parse ? parse(*line,lines.ordinary_bytes) : assistant::parse(*line);
    if (!frame.object() || (frame.has("jsonrpc") && frame.at("jsonrpc") != "2.0")) throw stage;
    if (frame.has("method")) {
        // No server-initiated requests (approval, credentials, tools, etc.).
        // The caller tears down this connection without granting anything.
        if (frame.has("id")) throw Error::Disallowed;
        if (frame.at("method").str().empty() || frame.has("result") || frame.has("error")) throw stage;
        if (purpose == Purpose::StudioMcp) {
            const auto method = frame.get_str("method");
            if (method == "mcpServer/status/updated" || method == "mcpServerStatus/updated") {
                const auto& p = frame.at("params");
                if (p.at("name") != "slopigment" ||
                    (p.has("environmentId") && !p.at("environmentId").null()) ||
                    (p.has("error") && !p.at("error").null()) ||
                    (p.has("failureReason") && !p.at("failureReason").null()) ||
                    (p.at("status") != "starting" && p.at("status") != "ready")) throw Error::Disallowed;
            }
        }
    } else if (!frame.has("id")) throw stage;
    return frame;
}

Json Server::response(std::int64_t id, const std::function<void(Json)>& event) {
    for (;;) {
        auto frame = read();
        if (frame.has("method")) {
            event(std::move(frame));
            continue;
        }
        // One outstanding request on this private channel. No response
        // from a previous operation can satisfy the next one.
        if (frame.at("id") != Json(id) || frame.has("error") || !frame.at("result").object())
            throw stage;
        return std::move(frame["result"]);
    }
}
Json Server::notification() {
    auto frame = read();
    if (!frame.has("method")) throw stage;
    return frame;
}
Json Server::request(std::string_view method, Object params) {
    return response(send(method,std::move(params)),[&](const Json& frame){
        if (purpose == Purpose::Studio) return;
        // Discovery on this fresh connection precedes any other operation.
        const auto name = frame.get_str("method");
        if (name == "error" || name == "model/rerouted" || name.starts_with("hook/") ||
            name.starts_with("turn/") || name.starts_with("item/")) throw Error::Disallowed;
    });
}
bool Server::initialize() {
    auto init = request("initialize",{
        {"clientInfo",Object{{"name","slopigment_studio"},{"version","1.0"}}},
        {"capabilities",Object{{"explicitGatewayOauth",true}}}});
    const auto& agent = init.at("userAgent").str();
    if (agent.empty() || init.at("platformFamily").str().empty() || init.at("platformOs").str().empty())
        throw Error::Handshake;
    child->write("{\"method\":\"initialized\"}\n");
    const auto at = agent.find("/"+version);
    if (at == agent.npos) return false;
    const auto end = at+1+version.size();
    return end == agent.size() || agent[end] == ' ' || agent[end] == ')';
}

static Json next_cursor(const Json& page, std::set<std::string>& seen, Error error) {
    auto cursor = page.has("nextCursor") ? page.at("nextCursor") : Json{};
    if (!cursor.null() && (cursor.str().empty() || cursor.str().size() > 4096 ||
                          !seen.insert(cursor.str()).second)) throw error;
    return cursor;
}

bool Server::image_enabled() {
    if (purpose != Purpose::ImageGeneration) return false;
    // Model.inputModalities describes inputs. It says nothing about the
    // availability of the image tool on this particular connection.
    stage = Error::Handshake;
    Json cursor;
    std::set<std::string> cursors;
    bool found{};
    do {
        if (cursors.size() >= 32) return false;
        const auto page = request("experimentalFeature/list",{{"limit",64},{"cursor",cursor}});
        for (const auto& feature : page.at("data").list()) {
            const auto& name = feature.at("name").str();
            const auto enabled = feature.at("enabled").flag();
            if (name == "image_generation") {
                if (found || !enabled || feature.get_str("stage") == "removed") return false;
                found = true;
            }
            if (enabled && std::ranges::find(disabled_features,name) != std::end(disabled_features))
                throw Error::Disallowed;
        }
        cursor = next_cursor(page,cursors,stage);
    } while (!cursor.null());
    return found;
}

std::string Server::new_thread(const ap::Options& options, std::string_view instructions) {
    stage = Error::ThreadStart;
    const auto cwd = path_text(scratch.dir);
    Object params{
        {"model",options.model},{"modelProvider","openai"},{"ephemeral",true},{"cwd",cwd},
        {"approvalPolicy","never"},{"approvalsReviewer","user"},{"sandbox","read-only"}};
    if (purpose == Purpose::ImageGeneration) {
        if (instructions.empty()) throw Error::Disallowed;
        params.emplace("baseInstructions",instructions);
        params.emplace("config",Object{{"model_reasoning_effort",options.effort}});
    }
    const auto call = send("thread/start",std::move(params));
    std::set<std::string> active;
    const auto result = response(call,[&](const Json& frame){
        // A fresh thread has no earlier turn or running hook. An
        // unrelated thread's notifications cannot grant or deny consent.
        const auto method = frame.get_str("method");
        if (purpose != Purpose::Studio && (method == "error" || method == "model/rerouted"))
            throw Error::Disallowed;
        if (method.starts_with("hook/") || method.starts_with("item/") || method.starts_with("turn/"))
            active.insert(rpc::identity(frame.at("params").at("threadId")));
    });
    const auto& thread = result.at("thread");
    const auto& sandbox = result.at("sandbox");
    auto id = rpc::identity(thread.at("id"));
    if (active.contains(id)) throw Error::Disallowed;
    if (purpose == Purpose::ImageGeneration) {
        for (const auto* source : {&result,&thread})
            for (auto key : {"effort","reasoningEffort"})
                if (auto v = source->find(key); v && !v->null() && *v != options.effort)
                    throw Error::Changed;
    }
    // Verify the effective policy before disclosing text or writing pixels.
    if ((result.has("threadId") && result.at("threadId") != id) ||
        result.at("model") != options.model || result.at("modelProvider") != "openai" ||
        result.at("cwd") != cwd || result.at("approvalPolicy") != "never" ||
        result.at("approvalsReviewer") != "user" ||
        sandbox.at("type") != "readOnly" || sandbox.get_bool("networkAccess",false) ||
        (result.has("instructionSources") && !result.at("instructionSources").list().empty()) ||
        thread.at("cwd") != cwd || thread.at("modelProvider") != "openai" ||
        (thread.has("model") && !thread.at("model").null() && thread.at("model") != options.model) ||
        !thread.at("ephemeral").flag() || !thread.at("turns").list().empty() ||
        (thread.has("parentThreadId") && !thread.at("parentThreadId").null()) ||
        (thread.has("forkedFromId") && !thread.at("forkedFromId").null()) ||
        !threads.insert(id).second) throw Error::ThreadStart;
    return id;
}

bool Server::interrupt(rpc::Turn& turn, std::int64_t start_id, Metrics* stats) {
    // Cancellation can race the turn/start response. Only an acknowledged
    // ID may be interrupted. Never grant the old budget another send.
    begin({Clock::now()+500ms,{}});
    stage = Error::Interrupt;
    try {
        if (turn.id.empty()) {
            auto result = response(start_id,[&](Json frame){ turn.event(std::move(frame)); });
            turn.bind(result);
        }
        if (!turn.interruptible()) return false;
        const auto call = send("turn/interrupt",{{"threadId",turn.thread},{"turnId",turn.id}});
        if (stats) stats->record([](auto& e){ ++e.interrupts; });
        bool stopped{};
        const auto terminal = [&](const Json& frame) {
            if (frame.get_str("method") != "turn/completed") return;
            const auto& p = frame.at("params");
            if (p.at("threadId") != turn.thread || p.at("turn").at("id") != turn.id) return;
            const auto& t = p.at("turn");
            if (stopped || t.at("status") != "interrupted" ||
                (p.has("turnId") && p.at("turnId") != turn.id) ||
                (t.has("threadId") && t.at("threadId") != turn.thread) ||
                (t.has("error") && !t.at("error").null())) throw Error::Interrupt;
            stopped = true;
        };
        response(call,terminal);
        while (!stopped) terminal(notification());
        if (stats) stats->record([](auto& e){ ++e.interrupted; });
        return true;
    } catch (...) { return false; }
}

ap::Catalog discover(Server& server, std::uint64_t revision, unsigned& pages) {
    server.stage = Error::Catalog;
    ap::Catalog result{std::string(aw::destination),revision,{}};
    Json cursor;
    std::set<std::string> cursors;
    do {
        if (pages >= 32) throw Error::Catalog;
        auto page = server.request("model/list",{
            {"limit",64},{"includeHidden",false},{"cursor",cursor},{"modelProvider","openai"}});
        ++pages;
        for (const auto& row : page.at("data").list()) {
            if (row.at("hidden").flag()) continue;
            const auto& id = row.at("model").str();
            if (!aw::identifier(id)) continue;
            // v2/ModelListResponse defaults omitted inputModalities to text + image.
            ap::Model model{ap::Path::CodexDirect,id,row.at("displayName").str(),ap::Usage::Quota,
                            true,{},{},{},"消費量・料金は契約によります"};
            if (const auto* modes = row.find("inputModalities")) {
                if (std::ranges::find(modes->list(),Json("text")) == modes->list().end()) continue;
                model.accepts_images = std::ranges::find(modes->list(),Json("image")) != modes->list().end();
            } else if (server.purpose == Purpose::ImageGeneration) continue;
            for (const auto& option : row.at("supportedReasoningEfforts").list()) {
                const auto& level = option.at("reasoningEffort").str();
                if (aw::identifier(level) && id.size()+level.size()+1 <= 128 &&
                    std::ranges::find(model.efforts,level) == model.efforts.end())
                    model.efforts.push_back(level);
            }
            if (model.efforts.empty() || model.efforts.size() > 32) continue;
            const auto& def = row.at("defaultReasoningEffort").str();
            if (std::ranges::find(model.efforts,def) != model.efforts.end()) model.default_effort = def;
            ap::PromptEditor check;
            if (!check.set_catalog({result.destination,revision,{model}})) continue;
            const auto previous = std::ranges::find(result.models,id,&ap::Model::id);
            if (previous != result.models.end()) {
                if (!same_offer(*previous,model)) throw Error::Catalog;
                continue;
            }
            if (result.models.size() >= 512) throw Error::Catalog;
            if (row.at("isDefault").flag()) result.models.insert(result.models.begin(),std::move(model));
            else result.models.push_back(std::move(model));
        }
        cursor = next_cursor(page,cursors,Error::Catalog);
    } while (!cursor.null());
    if (result.models.empty()) throw Error::NoModels;
    return result;
}

void Server::run(Turn& turn, Object params, Metrics* stats) {
    stage = Error::TurnStart;
    const auto start_id = send("turn/start",std::move(params));
    if (stats) stats->record([](auto& e){ ++e.attempts; e.input_tokens = e.output_tokens = 0; });
    const auto event = [&](Json frame){ turn.event(std::move(frame)); };
    try {
        auto result = response(start_id,event);
        stage = Error::Protocol;
        turn.bind(result);
        while (!turn.completed) event(notification());
    } catch (Error error) {
        if (!turn.completed && (error == Error::Timeout || (error == Error::Cancelled && budget.stop.stop_requested()))) {
            if (!interrupt(turn,start_id,stats) && error == Error::Cancelled) throw Error::Interrupt;
        }
        throw;
    }
}

void Server::unsubscribe(Turn& turn) {
    const auto event = [&](Json frame){ turn.event(std::move(frame)); };
    stage = Error::Protocol;
    begin({std::min(budget.until,Clock::now()+1s),budget.stop});
    auto released = response(send("thread/unsubscribe",{{"threadId",turn.thread}}),event);
    const auto& status = released.at("status");
    if (status != "unsubscribed" && status != "notLoaded" && status != "notSubscribed") throw Error::Protocol;
    if (purpose == Purpose::ImageGeneration) {
        // This connection is single-use. Drain through EOF, including frames
        // buffered after the release response, under the same shutdown deadline.
        child->close_input();
        for (;;) {
            auto frame = read(true);
            if (frame.null()) break;
            if (!frame.has("method")) throw Error::Protocol;
            event(std::move(frame));
        }
        if (child->wait()) throw Error::Unavailable;
    }
}
} // namespace rpc

namespace {
using rpc::Server;
using rpc::Metrics;
using rpc::same_offer;
using rpc::discover;
using rpc::path_text;

aw::Reply decode(const aw::Plan& plan, std::string_view message) {
    if (message.size() > aiprovider::Limits::json_bytes) throw Error::Schema;
    const auto payload = assistant::parse(message);
    if (payload.obj().size() != (plan.correction ? 2u : 1u)) throw Error::Schema;
    std::vector<aw::Point> points;
    if (plan.correction) {
        const auto& list = payload.at("points").list();
        if (list.size() > 5) throw Error::Schema;
        for (const auto& point : list) {
            if (point.obj().size() != 2) throw Error::Schema;
            points.push_back({double(point.at("x").as_int()),double(point.at("y").as_int())});
        }
    }
    auto reply = aw::reply(plan,payload.at("advice").str(),points);
    if (!reply) throw Error::Invalid;
    return std::move(*reply);
}

aw::Reply execute(Server& server, const aw::Plan& plan, const ap::Options& options,
                  std::span<const std::uint16_t> alpha, Metrics& stats) {
    rpc::Turn turn(server.new_thread(options),options);
    stats.record([](auto& e){ ++e.threads; });
    server.stage = Error::Local;
    Array input{Object{{"type","text"},{"text",plan.input}}};
    const auto png = server.scratch.dir/"selection.png";
    if (plan.region) {
        const auto b = *plan.region;
        std::vector<std::uint16_t> gray;
        gray.reserve(alpha.size());
        for (auto a : alpha) gray.push_back(std::uint16_t(65535-a));
        server.scratch.put("selection.png",gui::encode_png(gray,b.right-b.left,b.bottom-b.top));
        input.emplace_back(Object{{"type","localImage"},{"path",path_text(png)}});
    }
    const auto budget = server.budget;
    server.run(turn,{
        {"threadId",turn.thread},{"input",std::move(input)},{"model",options.model},
        {"effort",options.effort},{"outputSchema",assistant::parse(plan.schema)},
        {"approvalPolicy","never"},{"sandboxPolicy",Object{{"type","readOnly"},{"networkAccess",false}}}},
        &stats);
    server.stage = Error::Local;
    if (plan.region && !fs::remove(png)) throw Error::Local;
    // Drain late accounting notifications while releasing this thread. The
    // final answer never depends on token counts. A new request gets a new ID.
    server.unsubscribe(turn);
    if (!turn.input) {
        // Accounting may already be in flight when the release is acknowledged.
        server.begin({std::min(budget.until,Clock::now()+120ms),budget.stop});
        try { while (!turn.input) turn.event(server.notification()); }
        catch (Error e) { if (e != Error::Timeout) throw; }
    }
    server.stage = Error::Schema;
    auto reply = decode(plan,turn.answer());
    budget.check();
    stats.record([&](auto& e){
        e.input_tokens = turn.input;
        e.output_tokens = turn.output;
        if (turn.input && turn.output) ++e.usage_reports;
        if (plan.correction) ++e.edits;
        else ++e.consultations;
    });
    return reply;
}

class Cli final : public Service {
    const fs::path supplied_;
    const std::chrono::milliseconds limit_, idle_;
    std::mutex serial_; // only workers acquire this during normal Studio use
    std::atomic<Error> error_{};
    Metrics stats_;
    ap::Catalog catalog_;
    fs::path exe_;
    std::unique_ptr<Server> server_;
    Clock::time_point expires_{};
    std::condition_variable_any changed_;
    std::jthread reaper_; // joins before the connection and synchronization objects die

    void retain() {
        expires_ = Clock::now()+idle_;
        if (!reaper_.joinable()) reaper_ = std::jthread([this](std::stop_token stop){
            std::unique_lock lock(serial_);
            while (!stop.stop_requested()) {
                changed_.wait(lock,stop,[this]{return bool(server_);});
                if (stop.stop_requested()) break;
                const auto due = expires_;
                changed_.wait_until(lock,stop,due,[&]{return !server_ || expires_ != due;});
                if (server_ && Clock::now() >= expires_) {
                    server_->close();
                    server_.reset();
                }
            }
            if (server_) server_->close();
        });
        changed_.notify_all();
    }
    ap::Catalog refresh(std::uint64_t revision, Budget budget) {
        if (!server_) {
            server_ = std::make_unique<Server>(exe_,budget);
            const bool installed = server_->initialize() && supplied_.empty();
            stats_.record([&](auto& e){ ++e.servers; e.installed = installed; });
        } else server_->begin(budget);
        unsigned pages{};
        auto offers = discover(*server_,revision,pages);
        budget.check();
        stats_.record([&](auto& e){ e.pages += pages; });
        return offers;
    }
    bool matches(const ap::Review& r) const {
        if (!catalog_.revision || r.catalog_revision != catalog_.revision || r.usage != ap::Usage::Quota ||
            r.options.path != ap::Path::CodexDirect || !r.options.context.references.empty() ||
            !r.options.context.mask.empty() || !r.options.workflow.empty() ||
            (r.destination != aw::destination && r.destination != "CodexCLI")) return false;
        for (const auto& m : catalog_.models) {
            if (m.id == r.options.model && m.name == r.model_name && m.usage_detail == r.usage_detail &&
                (m.accepts_images || r.options.context.scope == ap::Scope::TextOnly) &&
                std::ranges::find(m.efforts,r.options.effort) != m.efforts.end()) return true;
        }
        return false;
    }

public:
    Cli(fs::path supplied = {}, std::chrono::milliseconds limit = 0ms, std::chrono::milliseconds idle = 2min)
        : supplied_(std::move(supplied)), limit_(limit), idle_(idle) {}
    Error error() const override { return error_.load(); }
    Evidence evidence() const override { return stats_.read(); }

    ap::Catalog models(std::uint64_t revision, std::stop_token stop) override {
        std::lock_guard lock(serial_);
        error_ = Error::None;
        catalog_ = {};
        try {
            Budget budget{Clock::now()+(limit_.count() ? limit_ : 30s),stop};
            budget.check();
            if (!revision) throw Error::Catalog;
            const auto exe = supplied_.empty() ? native::executable() : supplied_;
            if (!exe.is_absolute() || !fs::is_regular_file(exe)) throw Error::Missing;
            if (exe != exe_) server_.reset();
            exe_ = exe;
            catalog_ = refresh(revision,budget);
            retain();
            return catalog_;
        } catch (Error e) { error_ = e; }
          catch (...) { error_ = server_ ? server_->stage : Error::Local; }
        server_.reset();
        catalog_ = {};
        stats_.record([](auto& e){ e.installed = false; });
        return {std::string(aw::destination),revision,{}};
    }

    std::optional<aw::Reply> submit(aw::Submission data, std::stop_token stop) override {
        std::lock_guard lock(serial_);
        error_ = Error::None;
        try {
            Budget budget{Clock::now()+(limit_.count() ? limit_ : 150s),stop};
            budget.check();
            if (data.mcp() || !data.review() || !matches(*data.review())) throw Error::Changed;
            const auto& r = *data.review();
            const auto& o = r.options;
            const auto& req = data.request();
            const bool edit = o.mode == ap::Mode::Collaborate || o.mode == ap::Mode::PartialEdit;
            if (req.scope.target != o.target || (o.mode != ap::Mode::Consult && !edit && o.mode != ap::Mode::Redline)
                || (o.mode == ap::Mode::Consult) != (req.scope.kind == integration::Kind::Advice)
                || (o.context.scope == ap::Scope::TextOnly) != !req.scope.region
                || (req.scope.region && !aw::same(o.context.region,*req.scope.region))) throw Error::Changed;
            auto plan = aw::plan(req,o.model,o.effort,aw::free_topic,r.text,edit || data.line());
            if (!plan) throw Error::Changed;
            // The controller verified the actual selected-layer pixels before
            // handing off this detached plane. Never query a live document here.
            if (!server_) {
                // Recheck the reviewed offer after idle or an earlier failure.
                // This is a new explicit consent, never a retry of a turn.
                const auto updated = refresh(r.catalog_revision,budget);
                // A subsequent turn can select another cached model. Retain
                // only offers still identical to the visible catalog.
                std::erase_if(catalog_.models,[&](const ap::Model& offer) {
                    const auto model = std::ranges::find(updated.models,offer.id,&ap::Model::id);
                    return model == updated.models.end() || !same_offer(offer,*model);
                });
                if (!matches(r)) throw Error::Changed;
            } else server_->begin(budget);
            auto reply = execute(*server_,*plan,o,req.alpha,stats_);
            retain();
            return reply;
        } catch (Error e) { error_ = e; }
          catch (...) { error_ = server_ ? server_->stage : Error::Local; }
        server_.reset();
        return {};
    }
};
} // namespace

std::shared_ptr<Service> local_cli() { return std::make_shared<Cli>(); }

std::shared_ptr<Service> native::with_executable(fs::path path, std::chrono::milliseconds timeout,
                                                  std::chrono::milliseconds idle) {
    if (path.empty()) throw Error::Missing;
    return std::make_shared<Cli>(std::move(path),timeout,idle);
}
} // namespace slopigment::studio::codex
