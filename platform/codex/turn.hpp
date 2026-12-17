// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "product/codexlive/service.hpp"
#include "tools/assistant/json.hpp"
#include <functional>
#include <map>
#include <set>

namespace slopigment::studio::codex::rpc {
using assistant::Json;

// IDs are opaque strings. Never coerce a number, empty ID or nil UUID.
inline std::string identity(const Json& value) {
    const auto& s = value.str();
    if (s.empty() || s.size() > 256 || s == "00000000-0000-0000-0000-000000000000" ||
        std::ranges::any_of(s,[](unsigned char c){ return c <= 32 || c == 127; }))
        throw Error::Protocol;
    return s;
}

enum class ItemSource { Snapshot, Started, Completed, Summary };
using ImageCheck = std::function<void(const Json&,ItemSource)>;
using McpCheck = std::function<void(const Json&,ItemSource)>;

// Exactly one turn of a new ephemeral thread. The response to turn/start
// binds the turn ID. Notifications alone cannot select the active turn.
class Turn {
    struct Item {
        std::string type, phase, text;
        bool started{}, completed{};
    };
    std::map<std::string,Item> items_;
    std::vector<Json> early_;
    const std::string model_, effort_;
    const ImageCheck image_;
    const McpCheck mcp_;
    std::string final_id_, legacy_id_;
    unsigned unphased_{};
    bool started_{}, in_progress_{};

    // Reporting model or effort is optional. A reported value cannot
    // contradict what the artist approved. Never fill in missing telemetry.
    void verify(const Json& source,std::string_view turn_id) const {
        if ((source.has("threadId") && source.at("threadId") != thread) ||
            (source.has("turnId") && source.at("turnId") != turn_id)) throw Error::Protocol;
        const auto differs = [&](std::string_view field,std::string_view expected) {
            const auto* value = source.find(field);
            return value && !value->null() && *value != expected;
        };
        if (differs("model",model_) || differs("modelProvider","openai") ||
            differs("effort",effort_) || differs("reasoningEffort",effort_)) throw Error::Changed;
    }

    std::string_view kind(const Json& item, ItemSource source, std::string_view turn_id) const {
        const auto& type = item.at("type").str();
        if (mcp_ && type == "mcpToolCall") {
            verify(item,turn_id);
            if (item.has("itemId") && item.at("itemId") != item.at("id")) throw Error::Protocol;
            (void)identity(item.at("id"));
            mcp_(item,source);
            return type;
        }
        if (type != "userMessage" && type != "agentMessage" && type != "reasoning" &&
            type != (image_ ? "imageGeneration" : "plan"))
            throw Error::Disallowed;
        if (image_) {
            verify(item,turn_id);
            const auto key = identity(item.at("id"));
            if (item.has("itemId") && item.at("itemId") != key) throw Error::Protocol;
            if (item.has("error") && !item.at("error").null()) throw Error::TurnFailed;
            image_(item,source);
        }
        return type;
    }
    void item(const Json& value, bool done) {
        const auto type = kind(value,done ? ItemSource::Completed : ItemSource::Started,id);
        const auto key = identity(value.at("id"));
        auto& entry = items_[key];
        if (items_.size() > 512 || entry.completed || (entry.started && !done) ||
            (!entry.type.empty() && entry.type != type)) throw Error::Protocol;
        entry.type = type;
        entry.started = true;
        entry.completed = done;
        if (type != "agentMessage") return;
        verify(value,id);
        const auto* phase = value.find("phase");
        if (phase && !phase->null()) {
            const auto& p = phase->str();
            if ((p != "commentary" && p != "partial_answer" && p != "final_answer") ||
                (!entry.phase.empty() && entry.phase != p)) throw Error::Protocol;
            entry.phase = p;
        }
        if (!done) return;
        entry.text = value.at("text").str();
        if (entry.phase == "commentary" || entry.phase == "partial_answer") return;
        if (entry.phase == "final_answer") {
            if (!final_id_.empty()) throw Error::Ambiguous;
            final_id_ = key;
        } else if (++unphased_ == 1) {
            legacy_id_ = key;
        }
    }
    void usage(const Json& p) {
        // An accounting update is neither a result nor proof of completion.
        const auto* usage = p.find("tokenUsage");
        const auto* counts = usage ? usage->find("last") : nullptr;
        if (!counts) return;
        const auto* in = counts->find("inputTokens");
        const auto* out = counts->find("outputTokens");
        if (!in || !out || !in->integer() || !out->integer()) return;
        try {
            const auto a = in->i64(), b = out->i64();
            if (a > 0 && b > 0) { input = std::uint64_t(a); output = std::uint64_t(b); }
        } catch (const assistant::Failure&) {} // Out-of-range telemetry is not usage evidence.
    }
    void terminal(const Json& turn) {
        const auto& status = turn.at("status").str();
        if (status == "interrupted") throw Error::Cancelled;
        if (status != "completed" || (turn.has("error") && !turn.at("error").null()))
            throw Error::TurnFailed;
        // A populated summary must not smuggle operations or override the
        // authoritative item/completed notification.
        std::set<std::string> seen;
        for (const auto& it : turn.at("items").list()) {
            const auto type = kind(it,ItemSource::Summary,id);
            const auto key = identity(it.at("id"));
            const auto found = items_.find(key);
            if (!seen.insert(key).second || (found != items_.end() && found->second.type != type))
                throw Error::Protocol;
            if (type != "agentMessage") continue;
            verify(it,id);
            if (found == items_.end() || !found->second.completed || it.at("text") != found->second.text)
                throw Error::Protocol;
            if (auto phase = it.find("phase"); phase && !phase->null() && *phase != found->second.phase)
                throw Error::Protocol;
        }
        for (const auto& [key,entry] : items_)
            if ((entry.type == "agentMessage" || entry.type == "mcpToolCall") && !entry.completed)
                throw Error::Protocol;
        completed = true;
    }

public:
    const std::string thread;
    std::string id;
    bool completed{};
    std::uint64_t input{}, output{};

    Turn(std::string thread_id,const aiprompt::Options& approved, ImageCheck image = {}, McpCheck mcp = {})
        : model_(approved.model), effort_(approved.effort), image_(std::move(image)),
          mcp_(std::move(mcp)), thread(std::move(thread_id)) {
        if (image_ && mcp_) throw Error::Disallowed;
    }

    bool interruptible() const { return in_progress_ && !completed; }

    void bind(const Json& result) {
        if (!id.empty()) throw Error::Protocol;
        const auto& turn = result.at("turn");
        const auto acknowledged = identity(turn.at("id"));
        verify(result,acknowledged);
        verify(turn,acknowledged);
        const auto& status = turn.at("status").str();
        if (status == "interrupted") throw Error::Cancelled;
        if ((status != "inProgress" && status != "completed") ||
            (turn.has("error") && !turn.at("error").null())) throw Error::TurnFailed;
        for (const auto& it : turn.at("items").list())
            (void)kind(it,ItemSource::Snapshot,acknowledged);
        id = acknowledged;
        in_progress_ = status == "inProgress";
        for (auto& frame : early_) event(std::move(frame));
        early_.clear();
    }

    void event(Json frame) {
        const auto method = frame.get_str("method");
        const auto* params = frame.find("params");
        const bool lifecycle = method == "turn/started" || method == "turn/completed";
        const bool accounting = method == "thread/tokenUsage/updated";
        if (!lifecycle && !accounting && !method.starts_with("hook/") && !method.starts_with("item/") &&
            method != "error" && method != "model/rerouted" && method != "turn/diff/updated") return;
        // Unattributable accounting is ignored, never counted as evidence.
        if (accounting && (!params || !params->has("threadId") || params->at("threadId") != thread ||
            !params->has("turnId") || !params->at("turnId").text())) return;
        if (!params || !params->has("threadId")) throw Error::Protocol;
        const auto& p = *params;
        if (identity(p.at("threadId")) != thread) return;
        if (method.starts_with("hook/")) throw Error::Disallowed;
        if (id.empty()) {
            if (early_.size() >= 512) throw Error::Protocol;
            early_.push_back(std::move(frame));
            return;
        }
        if (accounting) {
            if (p.at("turnId") == id) usage(p);
            return;
        }
        if (identity(lifecycle ? p.at("turn").at("id") : p.at("turnId")) != id) return;
        if (lifecycle) verify(p.at("turn"),id);
        verify(p,id);
        if (method == "error") throw Error::TurnFailed;
        if (method == "model/rerouted") throw Error::Changed;
        if (image_ && p.has("error") && !p.at("error").null()) throw Error::TurnFailed;
        if (method == "item/started" || method == "item/completed") {
            if (completed) throw Error::Protocol;
            if (image_ && p.has("itemId") && p.at("itemId") != p.at("item").at("id"))
                throw Error::Protocol;
            if (image_ && method == "item/completed" && p.at("item").at("type") == "imageGeneration" &&
                (!p.at("completedAtMs").integer() || p.at("completedAtMs").i64() < 0))
                throw Error::Protocol;
            item(p.at("item"),method == "item/completed");
        } else if (method == "turn/started") {
            const auto& turn = p.at("turn");
            if (started_ || completed || turn.at("status") != "inProgress" ||
                (turn.has("error") && !turn.at("error").null())) throw Error::Protocol;
            for (const auto& it : turn.at("items").list()) (void)kind(it,ItemSource::Snapshot,id);
            started_ = true;
        } else if (method == "turn/completed") {
            if (completed) throw Error::Protocol;
            terminal(p.at("turn"));
        } else if (method == "item/agentMessage/delta") {
            // Keep only the identity. Never infer an answer from streamed text.
            auto& entry = items_[identity(p.at("itemId"))];
            if (items_.size() > 512 || completed || entry.completed ||
                (!entry.type.empty() && entry.type != "agentMessage")) throw Error::Protocol;
            entry.type = "agentMessage";
        } else if (mcp_ && method == "item/mcpToolCall/progress") {
            const auto found = items_.find(identity(p.at("itemId")));
            if (found == items_.end() || found->second.type != "mcpToolCall" ||
                found->second.completed) throw Error::Protocol;
        } else if (!method.starts_with("item/reasoning/") && (image_ || method != "item/plan/delta")) {
            throw Error::Disallowed;
        }
    }

    const std::string& answer() const {
        if (!completed) throw Error::Protocol;
        if (!final_id_.empty()) return items_.at(final_id_).text;
        if (!unphased_) throw Error::NoAnswer;
        if (unphased_ != 1) throw Error::Ambiguous;
        return items_.at(legacy_id_).text;
    }
};
} // namespace slopigment::studio::codex::rpc
