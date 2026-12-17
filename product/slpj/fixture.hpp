// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "product/slpj/module.hpp"
#include "test_support.hpp"
#include <charconv>
#include <string_view>

namespace slopigment::studio::slpj::test {
// Hex strings are the independent vectors in format.json, passed by CMake.
inline Buffer unhex(std::string_view hex) {
    CHECK(hex.size() % 2 == 0);
    Buffer bytes(hex.size() / 2);
    for (auto& b : bytes) {
        const auto end = hex.data() + 2;
        const auto result = std::from_chars(hex.data(), end, b, 16);
        CHECK(result.ec == std::errc{} && result.ptr == end);
        hex.remove_prefix(2);
    }
    return bytes;
}

inline Buffer saved(const auto& source, std::uint64_t project_id = 71, Limits limits = {}) {
    Buffer result;
    CHECK(encode(source, project_id, result, limits) == Error::None);
    return result;
}

inline void stroke(integration::Session& s, int x, int y, std::uint16_t a) {
    CHECK(s.mapped_ink({Event::Begin, 19, {x, y, a, true}}, {}).verdict == Verdict::Ready);
    CHECK(s.mapped_ink({Event::End, 19, {}}, {}).committed);
}
} // namespace slopigment::studio::slpj::test
