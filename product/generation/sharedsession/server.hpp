// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "product/generation/api.hpp"
#include <memory>

namespace slopigment::studio::sharedsession {
struct Proposal {
    std::uint64_t id{};
    generation::Placement placement;
    // Opaque 1:1 Studio previews, never exposed to the IPC caller.
    std::vector<std::uint32_t> before, after;
};
enum class Update { None, Arrived, Cancelled, Stale, Offline };

// Owned only by the Studio event thread. There is no writer or acceptance
// callback in the transport. The worker only sees detached, bounded values.
class Server {
public:
    explicit Server(bool proposals = true);
    ~Server();
    Server(const Server&) = delete;
    Server& operator=(const Server&) = delete;
    const std::string& id() const;
    // An empty visible area blocks all requests, including state reads.
    Update poll(const core::Document&, Bounds visible, bool defer_delivery);
    const Proposal* pending() const { return pending_ ? &*pending_ : nullptr; }
    void discard() { pending_.reset(); }
private:
    struct Bridge;
    std::unique_ptr<Bridge> bridge_;
    const bool proposals_;
    std::optional<Proposal> pending_;
    std::uint64_t last_{};
};
} // namespace slopigment::studio::sharedsession
