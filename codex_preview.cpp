// SPDX-License-Identifier: Apache-2.0
#include "codex_preview.hpp"
#include "product/codexlive/service.hpp"
#include <atomic>
#include <thread>
#include <utility>

namespace assistant_cli {
namespace api = slopigment::studio::integration;

// Legacy synchronous discovery, for explicit calls on a worker only. Studio
// retains its own service so each send can be checked against its exact list.
std::vector<Model> available() {
    std::vector<Model> result;
    for (const auto& offer : catalog(1).models) {
        Model model{{offer.id.begin(),offer.id.end()},{},offer.accepts_images};
        for (const auto& e : offer.efforts) model.efforts.emplace_back(e.begin(),e.end());
        result.push_back(std::move(model));
    }
    return result;
}
aw::prompt::Catalog catalog(std::uint64_t revision) {
    if (!revision) return {};
    return slopigment::studio::codex::local_cli()->models(revision,{});
}

Job::Job() = default;
Job::Job(Start launch) : launch_(std::move(launch)) {}
Job::~Job() = default;

void Job::stop() { process.reset(); }

bool Job::submit(const api::Request& request, const std::wstring& model,
                 const std::wstring& effort, int topic) {
    if (process || !launch_ || !request.id || instruction.empty() ||
        topic < aw::free_topic || topic > 2 || request.scope.destination != aw::destination)
        return false;
    const auto area = request.scope.region.value_or(slopigment::Bounds{});
    if (request.scope.region && !aw::same(area,aw::whole) && !aw::same(area,aw::center)) return false;
    if (request.alpha.size() != std::size_t(area.right-area.left)*(area.bottom-area.top)) return false;
    advice.clear();
    try {
        process = launch_(request,model,effort,topic,instruction,line);
    } catch (...) { return false; }
    if (!process) return false;
    target = request.scope.target;
    x0 = area.left;
    y0 = area.top;
    width = area.right-area.left;
    height = area.bottom-area.top;
    return true;
}

int Job::poll(api::Edit& edit) {
    if (!process) return -1;
    try {
        api::Edit received;
        std::wstring text;
        const auto state = process->poll(text,received);
        if (!state) return 0;
        stop();
        if (state > 0 && !text.empty()) {
            advice = std::move(text);
            edit = std::move(received);
            return 1;
        }
    } catch (...) { stop(); }
    return -1;
}

struct Worker::Run {
    api::RequestId id{};
    std::optional<aw::Reply> result;
    std::atomic<bool> done{};
    std::jthread thread; // joined before result and done are destroyed
};

Worker::Worker() = default;
Worker::Worker(Submit submit) : submit_(std::move(submit)) {}
Worker::~Worker() = default;

bool Worker::launch(aw::Submission out) {
    if (run_ || !submit_ || !out.review() || !out.request().id) return false;
    try {
        auto state = std::make_unique<Run>();
        state->id = out.request().id;
        state->thread = std::jthread([s=state.get(),submit=submit_,data=std::move(out)](std::stop_token stop) mutable {
            try {
                const auto target = data.request().scope.target;
                if (!stop.stop_requested()) {
                    auto reply = submit(std::move(data),stop);
                    if (reply && reply->id == s->id && reply->target == target)
                        s->result = std::move(reply);
                }
            } catch (...) {}
            s->done = true;
        });
        run_ = std::move(state);
        return true;
    } catch (...) { return false; }
}

bool Worker::cancel(api::RequestId id) {
    return run_ && run_->id == id && run_->thread.request_stop();
}

int Worker::poll(aw::Reply& out) {
    if (!run_) return -1;
    if (!run_->done) return 0;
    const bool ok = !run_->thread.get_stop_token().stop_requested() && run_->result.has_value();
    if (ok) out = std::move(*run_->result);
    run_.reset();
    return ok ? 1 : -1;
}
} // namespace assistant_cli
