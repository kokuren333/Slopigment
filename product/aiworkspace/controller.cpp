// SPDX-License-Identifier: Apache-2.0
#include "product/aiworkspace/controller.hpp"
#include <utility>

namespace slopigment::studio::aiworkspace {
namespace host = aihost;
namespace provider = aiprovider;
namespace {
// The public catalog uses a human-readable label. Provider identifiers cannot
// contain spaces. Only this exact pair is accepted, never an arbitrary address.
constexpr std::string_view endpoint_id = "CodexCLI";
}

host::Outcome Studio::call(std::string_view op, host::Arguments args) {
    const auto target = id() ? key_.target : controller_.session()->document().target();
    host::Permit permit{};
    permit.document = target.document;
    permit.read = true;
    permit.operation = op;
    permit.max_pixels = aiprompt::PromptEditor::max_pixels;
    const auto* draft = std::get_if<host::Instruction>(&args);
    const auto* context = draft ? &draft->context : review_ ? &review_->options.context : nullptr;
    if (context && context->scope == prompt::Scope::Rectangle) permit.region = context->region;
    if (op == "ai.send") {
        permit.send = key_;
        permit.destination = endpoint_id;
        permit.quota = true;
    } else if (op == "ai.accept") permit.adopt = true;
    else permit.propose = true;
    auto result = controller_.gui(permit, {op, target, ++sequence_, std::move(args)});
    status_ = result.status;
    return result;
}

bool Studio::prepare(const Draft& draft, const prompt::Catalog& catalog) {
    const auto& o = draft.options;
    if (id() || !catalog.revision || catalog.destination != destination ||
        o.target != controller_.session()->document().target() || !o.workflow.empty() ||
        controller_.session()->document().drawing()
        || o.path != prompt::Path::CodexDirect || !o.context.references.empty() ||
        !o.context.mask.empty() || !identifier(o.model) || !identifier(o.effort) ||
        (o.mode != prompt::Mode::Consult && o.mode != prompt::Mode::Collaborate &&
         o.mode != prompt::Mode::PartialEdit)) return false;
    const auto offer = std::ranges::find_if(catalog.models, [&](const auto& m) {
        return usable(m) && m.id == o.model;
    });
    if (offer == catalog.models.end() ||
        std::ranges::find(offer->efforts,o.effort) == offer->efforts.end() ||
        (!offer->accepts_images && o.context.scope != prompt::Scope::TextOnly)) return false;
    if (controller_.catalog().revision != catalog.revision) {
        provider::Endpoint endpoint;
        endpoint.destination = endpoint_id;
        for (const auto& m : catalog.models) {
            if (!usable(m)) continue;
            endpoint.models.push_back({provider::Provider::CodexCLI,m.id,m.name,provider::Usage::Quota,
                m.accepts_images,false,m.efforts,m.default_effort,{}});
        }
        if (!controller_.bind(std::move(endpoint),catalog.revision,*this)) return false;
    }
    // A version identifies one immutable offer list, including its image and
    // effort capabilities. Do not mix display data from a different list.
    const auto& bound = controller_.catalog().models;
    const auto active = std::ranges::find(bound,o.model,&prompt::Model::id);
    if (active == bound.end() || active->name != offer->name ||
        active->accepts_images != offer->accepts_images || active->efforts != offer->efforts ||
        active->default_effort != offer->default_effort) return false;
    auto out = call("ai.prepare",host::Instruction{draft.text,o.mode,o.path,o.model,o.effort,{},o.context,{}});
    if (!out || !out.confirmation) return false;
    key_ = out.confirmation->provider.key;
    // Keep the usage detail from the host's offer. It is not a provider setting.
    auto display = std::make_shared<prompt::Review>(*out.confirmation->prompt);
    display->usage_detail = offer->usage_detail;
    review_ = std::move(display);
    return true;
}

provider::Failure Studio::submit(provider::Packet packet) {
    if (packet_ || packet.key != key_ || packet.destination != endpoint_id || !packet.mask.empty() ||
        (key_.output != provider::Output::Text && key_.output != provider::Output::Tools))
        return provider::Failure::Rejected;
    packet_.emplace(std::move(packet));
    return provider::Failure::None;
}

bool Studio::cancel(provider::Key key) {
    if (key != key_) return false;
    packet_.reset();
    return true; // local queue revoked; App separately stops an active worker
}

std::optional<Submission> Studio::send(std::uint64_t revision) {
    if (!review_ || revision != review_->catalog_revision) return {};
    const auto& o = review_->options;
    const bool consult = o.mode == prompt::Mode::Consult;
    const host::Send grant{id(),revision,review_->usage,true,false,true};
    if (!call("ai.send",grant) || !packet_) return {};
    api::Scope scope{key_.target,consult ? api::Kind::Advice : api::Kind::Edit,
                     std::string(destination),o.model+" "+o.effort,packet_->region};
    Submission result({id(),std::move(scope),std::move(packet_->alpha)},review_,!consult);
    result.packet_ = std::exchange(packet_,{});
    return result;
}

bool Studio::progress(int percent) {
    if (key_.target != controller_.session()->document().target() ||
        !controller_.progress(key_,percent)) return false;
    status_.percent = percent;
    return true;
}

bool Studio::receive(const Reply& r) {
    if (!id() || r.id != id() || r.target != key_.target ||
        r.target != controller_.session()->document().target() ||
        controller_.session()->document().drawing() ||
        r.edit.dabs.size() > core::Proposal::max_dabs) return false;
    // Only exact monochrome additions have a one-operation manuscript undo.
    // Do not convert replacement images or coloured working copies to dabs.
    host::Delivery delivery;
    if (key_.output == provider::Output::Text) {
        if (!r.edit.dabs.empty()) return false;
        delivery = api::Advice{r.advice};
    } else {
        if (r.edit.dabs.empty()) return false;
        host::Drawing drawing;
        if (review_->options.mode == prompt::Mode::Collaborate)
            drawing.operations.push_back({host::Tool::NewLayer,{}});
        for (auto d : r.edit.dabs)
            drawing.operations.push_back({host::Tool::Brush,{d.x,d.y,d.radius,d.alpha}});
        delivery = std::move(drawing);
    }
    if (!controller_.receive(key_,std::move(delivery))) return false;
    const auto advanced = call("ai.advance",host::Step{id(),1});
    if (!advanced || !advanced.status.can_compare) return false;
    if (key_.output == provider::Output::Text) {
        auto answer = call("ai.compare",host::Compare{id()});
        return answer && answer.answer == r.advice && !answer.approval.review;
    }
    return true;
}

bool Studio::compare() {
    approval_ = {};
    auto out = call("ai.compare",host::Compare{id(),host::View::Proposal,true,1});
    if (!out || out.approval.destination != host::Surface::Manuscript ||
        !out.approval.review || !out.changed) {
        hide();
        return false;
    }
    approval_ = out.approval;
    return true;
}

void Studio::hide() {
    approval_ = {};
    if (status_.phase == host::Phase::Reviewed) (void)call("ai.hide",host::Job{id()});
}

core::Result Studio::accept() {
    if (!approval_.review) return {Verdict::Invalid};
    auto out = call("ai.accept",std::exchange(approval_,{}));
    if (!out || !out.added || out.replayed) return {Verdict::Invalid};
    clear();
    return {Verdict::Ready,out.damage,true};
}

void Studio::clear() {
    key_ = {};
    review_.reset();
    approval_ = {};
    packet_.reset();
}

void Studio::discard(bool reject) {
    if (id()) (void)call(reject ? "ai.reject" : "ai.cancel", host::Job{id()});
    clear();
}

void Studio::fail() {
    if (controller_.fail(key_,provider::Failure::Rejected)) {
        status_.phase = host::Phase::Failed;
        clear();
    } else discard(false);
}
} // namespace slopigment::studio::aiworkspace
