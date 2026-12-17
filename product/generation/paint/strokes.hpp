// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "platform/codex/process.hpp"
#include "product/generation/creative.hpp"
#include "tools/assistant/json.hpp"

namespace slopigment::studio::creative::direct {
enum class Failure { Limit, NoInk };

struct Drawing {
    explicit Drawing(Bounds region);
    const int width, height;
    const assistant::Json schema;
    gui::RgbaImage render(std::string_view answer, const std::optional<gui::RgbaImage>& context,
                          codex::native::Budget) const;
};
} // namespace slopigment::studio::creative::direct
