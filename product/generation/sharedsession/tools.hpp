// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "tools/assistant/json.hpp"
#include <span>

namespace slopigment::studio::sharedsession {
using assistant::Array;
using assistant::Json;
using assistant::Object;
using assistant::string;
using assistant::string_view;

inline constexpr int max_side = 256;
inline constexpr std::size_t max_png = 320 * 1024;
inline constexpr std::size_t max_encoded = 4 * ((max_png + 2) / 3);
inline constexpr std::size_t max_frame = max_encoded + 8192;
inline constexpr std::size_t max_layer_samples = 4194304;
inline constexpr string_view guide_uri = "slopigment://studio/local-sharing";

enum class Kind { State, Render, Propose, Cancel };
struct Tool {
    Kind kind;
    string_view name, description;
    Json input, output, example;
    bool read_only() const { return kind == Kind::State || kind == Kind::Render; }
    Json describe() const;
};
std::span<const Tool> catalog();
const Tool* lookup(string_view);
Json capabilities();
string guide();
Json parse_frame(string_view);
Json validate(Json value, const Json& schema, string path = "args");
Json call(string_view session, string_view name, const Json& args);
Json line(string_view session, const Json& request);
string base64(std::span<const std::uint8_t>);
} // namespace slopigment::studio::sharedsession
