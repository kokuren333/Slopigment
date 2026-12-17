// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "platform/codex/server.hpp"
#include <atomic>

namespace slopigment::studio::appclick {
void verify_inventory(codex::rpc::Server&, std::string_view thread = {});
aiworkspace::Reply consult(codex::rpc::Server&, const aiprompt::Catalog&,
                           const aiworkspace::Submission&, std::atomic<bool>& serving);
} // namespace slopigment::studio::appclick
