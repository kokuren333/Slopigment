// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "product/codexlive/service.hpp"
#include <atomic>
#include <cstdint>
#include <optional>
#include <string>
#include <thread>

namespace slopigment::studio::appclick {
// A single producer/consumer slot. The GUI writes only in Ready, the worker
// only in List/Send. Atomic publication never holds a GUI lock across I/O.
enum class State { Connecting, Ready, List, Catalog, Send, Answer, Closing, Closed };

class Connection {
public:
    Connection(std::string session, Target, bool proposals);
    const std::uint64_t identity;
    const bool proposals;
    Target target() const { return target_; }
    bool adopted(Target prior, Target next);
    State state() const { return state_.load(); }
    void stop() { worker_.request_stop(); }
    bool refresh(std::uint64_t revision);
    bool submit(aiworkspace::Submission);
    aiprompt::Catalog take_catalog();
    aiworkspace::Reply take_answer();
    Bounds allowed(Bounds visible) const;
    std::u8string failure() const;
    bool unconfirmed() const { return state()==State::Closed && error_==codex::Error::Interrupt; }

private:
    Target target_; // GUI thread only
    std::atomic<State> state_{State::Connecting};
    std::atomic<bool> serving_{};
    Bounds approved_{};
    std::uint64_t revision_{};
    aiprompt::Catalog offers_;
    std::optional<aiworkspace::Submission> job_;
    aiworkspace::Reply answer_;
    codex::Error error_{codex::Error::None};
    bool assistant_missing_{};
    void run(std::string, std::stop_token);
    std::jthread worker_; // stop and join before releasing any state
};
} // namespace slopigment::studio::appclick
