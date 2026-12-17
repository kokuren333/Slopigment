// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "product/generation/creative.hpp"
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <utility>

namespace slopigment::studio::creative {
// Only the GUI owns a Flow. A worker receives an immutable Ticket. The identity
// must be new per connection, even if a reopened document happens to match.
struct Scope {
    Target target;
    std::uint64_t connection{};
    bool may_propose{};
    bool operator==(const Scope&) const = default;
};
struct Ticket {
    std::shared_ptr<const Job> snapshot;
    Scope scope;
};
enum class Phase { Idle, Confirm, Running, Review, Compared };
class Flow {
    Phase phase_=Phase::Idle;
    Ticket ticket_{};
    std::optional<Proposal> pending_;
    bool same(const Scope& current) const noexcept {
        return current.may_propose && current.connection && current==ticket_.scope;
    }
    static bool valid_layer(const Job& job, const Proposal& p) noexcept {
        const auto a=job.request.region, b=p.region;
        const auto& image=p.layer.image;
        if (a.left<0 || a.top<0 || a.right<=a.left || a.bottom<=a.top ||
            a.right-a.left>16777216/(a.bottom-a.top) ||
            p.layer.target!=job.request.target || p.mode!=job.mode ||
            a.left!=b.left || a.right!=b.right || a.top!=b.top || a.bottom!=b.bottom ||
            p.layer.x!=b.left || p.layer.y!=b.top || image.width!=b.right-b.left ||
            image.height!=b.bottom-b.top || image.width<=0 || image.height<=0 ||
            image.rgba.size()!=std::size_t(image.width)*image.height*4) return false;
        for (std::size_t i=3;i<image.rgba.size();i+=4) if (image.rgba[i]) return true;
        return false;
    }
public:
    Phase phase() const noexcept { return phase_; }
    void discard() noexcept { ticket_={}; pending_.reset(); phase_=Phase::Idle; }
    void observe(Scope now) noexcept { if (!same(now)) discard(); }
    const Job* confirmation() const noexcept {
        return phase_==Phase::Confirm ? ticket_.snapshot.get() : nullptr;
    }
    bool prepare(Job draft, Scope now, decltype(&validate) check = validate) {
        if (!check || phase_!=Phase::Idle || !now.connection || !now.may_propose ||
            !now.target.document || !now.target.layer || draft.request.target!=now.target)
            return false;
        check(draft);
        ticket_={std::make_shared<const Job>(std::move(draft)),now};
        phase_=Phase::Confirm;
        return true;
    }
    // Call only from an explicit per-request consent gesture, never on connect.
    std::optional<Ticket> approve(Scope now) noexcept {
        observe(now);
        if (phase_!=Phase::Confirm) return {};
        phase_=Phase::Running;
        return ticket_;
    }
    bool receive(const Ticket& sent, Scope now, Response response) {
        observe(now);
        if (phase_!=Phase::Running || ticket_.snapshot!=sent.snapshot ||
            sent.scope!=ticket_.scope) return false;
        if (!response.error.empty() || !response.proposal ||
            !valid_layer(*sent.snapshot,*response.proposal)) {
            discard();
            return false;
        }
        pending_=std::move(response.proposal);
        phase_=Phase::Review;
        return true;
    }
    const Proposal* preview() const noexcept { return pending_ ? &*pending_ : nullptr; }
    void displayed(Scope now) noexcept {
        observe(now);
        if (phase_==Phase::Review) phase_=Phase::Compared;
    }
    std::optional<core::Result> adopt(integration::Session& session, Scope now,
                                      decltype(&creative::accept) insert = creative::accept) {
        observe(now);
        if (phase_!=Phase::Compared || !pending_) return {};
        if (!insert || session.document().check(now.target)!=Verdict::Ready) { discard(); return {}; }
        auto result=insert(session,*pending_);
        if (result.committed) discard();
        return result;
    }
};
// Alternate function bindings are supplied only by isolated offline tests.
struct Worker {
    decltype(&creative::paint) stroke;
    decltype(&creative::generate) image;
    decltype(&creative::place) place_layer;
};
inline Response execute(const Ticket& request, std::stop_token stop,
                        Worker worker = {paint,generate,place}) {
    if (stop.stop_requested() || !request.snapshot || !request.scope.connection ||
        !request.scope.may_propose || request.scope.target!=request.snapshot->request.target)
        return {{},"cancelled"};
    try {
        const auto& job=*request.snapshot;
        const auto run=job.mode==Mode::Paint ? worker.stroke : worker.image;
        if (!run || !worker.place_layer) return {{},"unavailable"};
        auto reply=run(job,stop);
        if (stop.stop_requested()) return {{},"cancelled"};
        if (!reply.error.empty()) return {{},std::move(reply.error)};
        auto result=worker.place_layer(job,std::move(reply.image));
        if (stop.stop_requested()) return {{},"cancelled"};
        return {std::move(result),{}};
    } catch (...) { return {{},"creation_failed"}; }
}
}
