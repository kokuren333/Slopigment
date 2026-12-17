// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "product/gui/gui.hpp"

namespace slopigment::studio::gui {
int studio_self_test(App&);
// Runs with the same event path as the interactive host.
std::string benchmark(App&, const std::function<void(const Frame&)>& present);

class LiveTest {
    std::vector<std::uint32_t> before_, reviewed_;
    Target target_{};
public:
    static constexpr int interrupted = 47;
    bool begin(App&); // opens the ordinary draft surface
    std::optional<int> check(App&);
};
} // namespace slopigment::studio::gui
