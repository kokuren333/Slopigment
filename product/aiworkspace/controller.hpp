// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "modules/aihost/module.hpp"
#include "product/aiworkspace/workspace.hpp"

namespace slopigment::studio::aiworkspace {

// One event-thread controller borrowing the very same Session as Workbench.
// Transport here is only the local, one-shot handoff to App, never a provider.
class Studio final : private aiprovider::Transport {
public:
    explicit Studio(api::Session& session) : controller_(session) {}
    [[nodiscard]] const aihost::Controller& controller() const { return controller_; }
    [[nodiscard]] const aihost::Status& status() const { return status_; }
    [[nodiscard]] api::RequestId id() const { return key_.id; }
    [[nodiscard]] const prompt::Review* review() const { return review_.get(); }
    [[nodiscard]] bool prepare(const Draft&, const prompt::Catalog&);
    [[nodiscard]] std::optional<Submission> send(std::uint64_t revision);
    [[nodiscard]] bool receive(const Reply&);
    [[nodiscard]] bool progress(int percent);
    [[nodiscard]] bool compare();
    void hide();
    [[nodiscard]] core::Result accept();
    void discard(bool reject);
    void fail();

private:
    aiprovider::Key key_{};
    std::optional<aiprovider::Packet> packet_;
    std::shared_ptr<const prompt::Review> review_;
    aihost::Adopt approval_{};
    std::uint64_t sequence_{};
    aihost::Status status_{};
    aihost::Controller controller_; // destroyed before its transport

    aiprovider::Failure submit(aiprovider::Packet) override;
    bool cancel(aiprovider::Key) override;
    aihost::Outcome call(std::string_view, aihost::Arguments);
    void clear();
};
} // namespace slopigment::studio::aiworkspace
