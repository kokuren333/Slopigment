// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "platform/codex/server.hpp"
#include "product/generation/api.hpp"
#include <chrono>
#include <filesystem>
#include <string_view>
#include <vector>

namespace slopigment::studio::generation::wire {
using codex::native::Budget;
using codex::native::Clock;
using codex::Error;
using assistant::Json;
enum class Failure { Missing, FileOnly, Limit, InvalidPng, NoTransparency, Input, NoPixels };

inline constexpr std::size_t png_limit = 16u * 1024 * 1024;
inline constexpr std::size_t encoded_limit = 4 * ((png_limit + 2) / 3);

Json parse_frame(std::string_view, std::size_t& ordinary_bytes);
inline constexpr codex::rpc::Frames frames{
    encoded_limit + assistant::max_line, 2 * encoded_limit + codex::rpc::Frames::ordinary_limit, parse_frame
};
gui::RgbaImage decode(std::string_view, bool transparent, Budget);

// Only the explicit creative worker supplies this. Borrow detached pixels for
// one synchronous call. No paths, server handles or live document access.
struct Artwork {
    std::string directions;
    std::vector<const gui::RgbaImage*> images;
};
Reply run(const Request&, std::stop_token, const std::filesystem::path* supplied,
          std::chrono::milliseconds timeout, const Artwork* = nullptr);

// Test entry point only. Even an empty path must not select the installed CLI.
Reply with_executable(const Request&, std::stop_token, const std::filesystem::path&,
                      std::chrono::milliseconds timeout);
} // namespace slopigment::studio::generation::wire
