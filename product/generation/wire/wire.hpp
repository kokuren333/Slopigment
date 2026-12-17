// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "product/generation/creative.hpp"
#include <chrono>
#include <filesystem>

namespace slopigment::studio::creative::wire {
// Offline test seam. An empty supplied path never selects an installed CLI.
generation::Reply with_executable(const Job&, std::stop_token, const std::filesystem::path&,
                                  std::chrono::milliseconds timeout);
}
