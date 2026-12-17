// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "product/aiworkspace/workspace.hpp"
#include <stop_token>

namespace slopigment::studio::gui { struct Services; }

namespace slopigment::studio::codex {
enum class Error {
    None, Missing, Login, NoModels, Catalog, Local, Timeout, Cancelled,
    Unavailable, Invalid, Disallowed, Changed, Handshake, ThreadStart, TurnStart,
    Protocol, TurnFailed, NoAnswer, Ambiguous, Schema, Interrupt
};

// Counts only. Never retain a question, answer, image, account or thread ID
// in diagnostics. Usage is separate from the success of the last turn.
struct Evidence {
    bool installed{};
    unsigned pages{}, attempts{}, consultations{}, edits{};
    std::uint64_t input_tokens{}, output_tokens{};
    unsigned servers{}, threads{}, usage_reports{}, interrupts{}, interrupted{};
};

// One instance per Studio window. Discovery and submit run on workers.
// Submission is move-only and can be obtained only after explicit consent.
class Service {
public:
    virtual ~Service() = default;
    virtual aiprompt::Catalog models(std::uint64_t revision, std::stop_token) = 0;
    virtual std::optional<aiworkspace::Reply> submit(aiworkspace::Submission, std::stop_token) = 0;
    virtual Error error() const = 0;
    virtual Evidence evidence() const = 0;
};

// Construction and connection are inert. Only discovery may locate the CLI.
std::shared_ptr<Service> local_cli();
std::string_view error_name(Error);
void connect(gui::Services&, std::shared_ptr<Service>);
} // namespace slopigment::studio::codex
