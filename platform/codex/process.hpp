// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "product/codexlive/service.hpp"
#include <chrono>
#include <filesystem>
#include <span>

namespace slopigment::studio::codex::native {
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
using Arguments = std::vector<std::string>;

struct Budget {
    Clock::time_point until;
    std::stop_token stop;
    void check() const {
        if (stop.stop_requested()) throw Error::Cancelled;
        if (Clock::now() >= until) throw Error::Timeout;
    }
};

// Single worker ownership. A retained connection gets a fresh deadline and
// stop token per operation, including the bounded interrupt exchange.
struct Process {
    explicit Process(Budget budget) : budget_(budget) {}
    virtual ~Process() = default;
    void reset_budget(Budget budget) { budget_ = budget; }
    virtual void write(std::string_view) = 0;
    virtual void close_input() = 0;
    virtual std::size_t read(std::span<char>) = 0;
    virtual int wait() = 0;
protected:
    Budget budget_;
};
std::unique_ptr<Process> start(const fs::path& executable, const Arguments&,
                               const fs::path& cwd, Budget);
fs::path executable();
fs::path scratch();
// Only the fixed, non-link sibling of the running Studio executable.
fs::path packaged_assistant();
fs::path sharing_runtime();
fs::path config_path();

// Test seam for an explicitly supplied, offline executable. No environment
// variable, UI command or smoke argument selects this path.
std::shared_ptr<Service> with_executable(fs::path, std::chrono::milliseconds timeout,
                                         std::chrono::milliseconds idle = std::chrono::minutes(2));
} // namespace slopigment::studio::codex::native
