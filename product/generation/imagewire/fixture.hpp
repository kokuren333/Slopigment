// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "product/generation/imagewire/wire.hpp"
#include <source_location>

#ifdef NDEBUG
#error Release tests require active checks
#endif

namespace image_fixture {
namespace fs = std::filesystem;
using Bytes = std::vector<std::uint8_t>;
inline constexpr std::string_view prompt = "線と色 \"&$|\\\n二行目";
inline constexpr std::string_view model = "paper-text-v2";
inline constexpr std::string_view effort = "high";
inline const Bytes samples{23,130,175,0, 250,79,40,127, 7,190,59,128, 228,48,252,255};

struct Failure { unsigned line; };
inline void check(bool ok, const std::source_location& where = std::source_location::current()) {
    if (!ok) throw Failure{where.line()};
}
inline fs::path root() {
    auto dir = fs::temp_directory_path().lexically_normal();
    if (dir.filename().empty()) dir = dir.parent_path();
    check(dir.filename() == "imagewire-test-temp");
    return dir;
}

Bytes png(Bytes pixels, std::size_t metadata = 0);
std::string encode(const Bytes&);
int child(int argc, char** argv);
} // namespace image_fixture
