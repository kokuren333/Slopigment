// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "product/generation/creative.hpp"
#include "test_support.hpp"
#include "tools/assistant/json.hpp"
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string_view>

#ifdef NDEBUG
#error Direct paint tests must run with checks enabled
#endif

namespace paint_test {
namespace fs = std::filesystem;
using assistant::Array;
using assistant::Json;
using assistant::Object;
using std::string;
using std::string_view;
using namespace slopigment::studio;
constexpr string_view model = "offline-pen";
constexpr string_view effort = "high";

inline string read(const fs::path& path) {
    std::ifstream stream(path,std::ios::binary);
    return {std::istreambuf_iterator<char>(stream),std::istreambuf_iterator<char>()};
}
int child(int argc, char** argv);
} // namespace paint_test
