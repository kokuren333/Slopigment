// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "product/generation/sharedsession/server.hpp"
#include "product/generation/sharedsession/tools.hpp"

namespace slopigment::studio::sharedsession {
struct Request {
    Kind kind{};
    string scope;
    Target expected{};
    Bounds area{};
    std::uint64_t number{};
    gui::RgbaImage image;
};
Request decode(string_view data, string_view session);
} // namespace slopigment::studio::sharedsession
