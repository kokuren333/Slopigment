// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "modules/aiprompt/module.hpp"
#include "modules/aiprovider/module.hpp"
#include "modules/integration/module.hpp"
#include "product/aiworkspace/mcp.hpp"
#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace slopigment::studio::aiworkspace {
namespace api = integration;
namespace prompt = aiprompt;
using desktop::Action;
using desktop::Control;

inline constexpr std::string_view destination = "Codex CLI";
inline constexpr Bounds whole{0, 0, 1920, 1080}, center{480, 270, 1440, 810};
// The command presets follow the open document. The detached transport
// validates its own crop limits independently after consent.
inline Bounds page_bounds(const LayerModel& layers) {
    return {0,0,layers.width(),layers.height()};
}
inline Bounds center_bounds(const LayerModel& layers) {
    const int w = layers.width(), h = layers.height();
    return {w/4,h/4,w-w/4,h-h/4};
}
inline bool same(Bounds a, Bounds b) {
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

inline bool identifier(std::string_view s) {
    return !s.empty() && s.size() < 80 && s.front() != '-' && s.front() != '.' &&
        s.find("..") == s.npos &&
        s.find_first_not_of("0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ-_.") == s.npos;
}

// Only expose offers which the prompt, host and single-line Session scope
// can all represent. A missing default is allowed. Never invent an effort.
inline bool usable(const prompt::Model& model) {
    return model.path == prompt::Path::CodexDirect && model.usage == prompt::Usage::Quota &&
           model.workflow.empty() && identifier(model.id) && !model.efforts.empty() &&
           std::ranges::all_of(model.efforts,[&](const auto& effort) {
               return identifier(effort) && model.id.size()+1+effort.size() <= 128;
           });
}

struct Draft {
    prompt::Options options;
    std::string text;
    bool line{};
};

// Detached data only. Keep the reviewed settings and payload together when
// handing them to a worker. A reply always carries the original request ID.
class Submission {
    friend class Panel;
    friend class Studio;
    api::Request request_;
    std::shared_ptr<const prompt::Review> review_;
    bool line_;
    std::optional<McpScope> mcp_;
    std::optional<aiprovider::Packet> packet_;
    Submission(api::Request&& request, std::shared_ptr<const prompt::Review> review, bool line)
        : request_(std::move(request)), review_(std::move(review)), line_(line) {}
public:
    Submission(Submission&&) noexcept = default;
    Submission& operator=(Submission&&) noexcept = default;
    const api::Request& request() const { return request_; }
    const prompt::Review* review() const { return review_.get(); }
    bool line() const { return line_; }
    const std::optional<McpScope>& mcp() const { return mcp_; }
    // The legacy request and the controller packet share one detached crop.
    // A transport taking the packet consumes the submission.
    std::optional<aiprovider::Packet> take_packet() && {
        if (mcp_) return {};
        auto packet = std::exchange(packet_, {});
        if (packet) packet->alpha = std::move(request_.alpha);
        return packet;
    }
};
struct Reply {
    api::RequestId id{};
    Target target{};
    std::string advice;
    api::Edit edit;
};

// One host window. PromptEditor validates/freezes the settings. Only Session
// collects pixels, owns the comparison, and can change the document/history.
class Workspace {
public:
    explicit Workspace(api::Session& session) : session_(session) {}
    Workspace(const Workspace&) = delete;
    Workspace& operator=(const Workspace&) = delete;

    [[nodiscard]] api::RequestId id() const { return id_; }
    [[nodiscard]] const prompt::Review* review() const { return review_.get(); }
    [[nodiscard]] bool line() const { return line_; }
    [[nodiscard]] bool consult() const {
        return review_ && review_->options.mode == prompt::Mode::Consult;
    }

    [[nodiscard]] bool prepare(const Draft& draft, const prompt::Catalog& catalog) {
        return bind(draft, catalog, true);
    }

private:
    friend class Panel;
    // The portable overlay owns its controls even when the desktop rail is
    // collapsed. In that case use Session's independent presentation path.
    [[nodiscard]] bool bind(const Draft& draft, const prompt::Catalog& catalog, bool rail) {
        const auto& o = draft.options;
        const auto& doc = session_.document();
        // Replacing a draft revokes the previous confirmation, even on error.
        if (session_.proposals().scope(id_)) {
            if (session_.proposals().phase() != api::Phase::Prepared || !session_.cancel(id_))
                return false;
        }
        clear();
        if (doc.drawing()) return false;
        const bool advice = o.mode == prompt::Mode::Consult;
        if ((!advice && o.mode != prompt::Mode::Redline) || (advice && draft.line)
            || o.path != prompt::Path::CodexDirect || catalog.destination != destination
            || !identifier(o.model) || !identifier(o.effort) || !o.context.references.empty()
            || o.context.scope == prompt::Scope::Mask) return false;
        prompt::PromptEditor editor;
        if (!editor.set_catalog(catalog) || !editor.configure(o) || !editor.set_text(draft.text)
            || !editor.prepare(doc)) return false;
        const auto frozen = editor.review();
        if (frozen->usage != prompt::Usage::Quota) return false;
        std::optional<Bounds> region;
        if (o.context.scope != prompt::Scope::TextOnly) {
            region = frozen->options.context.region;
            if (doc.check(o.target) != Verdict::Ready ||
                (!same(*region, page_bounds(doc.layers())) &&
                 !same(*region, center_bounds(doc.layers())))) return false;
        }
        const auto kind = advice ? api::Kind::Advice : api::Kind::Edit;
        const auto id = session_.prepare({o.target, kind, frozen->destination,
                                          o.model + " " + o.effort, region});
        if (!id) return false;
        if (rail && !session_.present(id)) {
            (void)session_.cancel(id);
            return false;
        }
        id_ = id;
        review_ = frozen;
        line_ = draft.line;
        rail_ = rail;
        return true;
    }

    void clear() {
        id_ = 0;
        review_.reset();
        line_ = comparing_ = false;
    }

public:
    // Capture id before displaying the final confirmation. A stale click,
    // changed catalog, or declined dialog cannot start or retry a job.
    [[nodiscard]] std::optional<api::Request> dispatch(api::RequestId id, api::Consent consent,
                                                        const prompt::Catalog& current) {
        const auto* scope = session_.proposals().scope(id);
        if (id != id_ || !scope || !review_ || session_.proposals().phase() != api::Phase::Prepared ||
            consent != api::Consent::Granted ||
            session_.status() != Verdict::Ready || current.destination != review_->destination ||
            current.revision != review_->catalog_revision ||
            (scope->region && session_.document().check(scope->target) != Verdict::Ready)) return {};
        auto options = review_->options;
        if (options.context.scope == prompt::Scope::SelectedLayer) options.context.region = {};
        prompt::PromptEditor check;
        if (!check.set_catalog(current) || !check.configure(options) ||
            !std::any_of(current.models.begin(), current.models.end(), [&](const auto& m) {
                return m.path == options.path && m.id == options.model && m.name == review_->model_name
                    && m.usage == review_->usage && m.usage_detail == review_->usage_detail;
            })) return {};
        if (rail_ && session_.activate(Control::Send) != Action::Send) return {};
        return session_.dispatch(id, consent);
    }

    // Activate controls on the same event turn. Repaint take_preview_damage()
    // after view changes and the returned damage after acceptance.
    [[nodiscard]] bool show(api::RequestId id, bool proposal) {
        const auto& ui = session_.workspace();
        if (id != id_ || !session_.proposals().scope(id) || consult() || ui.drawing() ||
            (proposal && session_.status() != Verdict::Ready)) return false;
        if (!rail_) {
            if (proposal && !session_.preview(id)) return false;
            comparing_ = proposal;
            return true;
        }
        if (ui.phase() != desktop::Phase::Ready) return false;
        return ui.comparing() == proposal || session_.activate(Control::Compare) == Action::Compare;
    }

    [[nodiscard]] core::Result accept(api::RequestId id) {
        if (id != id_ || consult() || !session_.proposals().scope(id) ||
            session_.status() != Verdict::Ready) return {Verdict::Invalid};
        if (rail_ ? (!session_.workspace().comparing() || session_.activate(Control::Accept) != Action::Accept)
                  : !comparing_) return {Verdict::Invalid};
        return session_.accept(id);
    }

private:
    api::Session& session_;
    api::RequestId id_{};
    std::shared_ptr<const prompt::Review> review_;
    bool line_{}, rail_{true}, comparing_{};
};
} // namespace slopigment::studio::aiworkspace
