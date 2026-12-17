// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <concepts>
#include <cstdint>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace assistant {
using std::string;
using std::string_view;

inline constexpr std::size_t max_line = 262144;
inline constexpr std::size_t max_nodes = 32768;
inline constexpr std::size_t max_depth = 32;
inline constexpr std::size_t max_string = 65536;
inline constexpr std::size_t max_reply = 16 * 1024 * 1024;

struct Failure {
    string code, message, path, recovery;
};
[[noreturn]] void fail(string code, string message, string path = {}, string recovery = {});
struct Json;
using Array = std::vector<Json>;
using Object = std::map<string, Json, std::less<>>;

// Retain valid number tokens exactly. In particular, never round a stamp or RPC ID
// through a double. Non-integral numbers are valid JSON but not drawing arguments.
struct Number {
    string token;
    bool operator==(const Number&) const = default;
};
struct Json {
    using Storage = std::variant<std::nullptr_t, bool, Number, string, Array, Object>;
    Storage value = nullptr;
    Json() = default;
    Json(std::nullptr_t) {}
    Json(bool b) : value(b) {}
    template<std::integral I> Json(I i) : value(Number{std::to_string(i)}) {}
    Json(Number n) : value(std::move(n)) {}
    Json(const char* s) : value(string(s)) {}
    Json(string_view s) : value(string(s)) {}
    Json(string s) : value(std::move(s)) {}
    Json(Array a) : value(std::move(a)) {}
    Json(Object o) : value(std::move(o)) {}
    bool operator==(const Json&) const = default;

    bool null() const { return std::holds_alternative<std::nullptr_t>(value); }
    bool boolean() const { return std::holds_alternative<bool>(value); }
    bool number() const { return std::holds_alternative<Number>(value); }
    bool integer() const;
    bool text() const { return std::holds_alternative<string>(value); }
    bool array() const { return std::holds_alternative<Array>(value); }
    bool object() const { return std::holds_alternative<Object>(value); }
    const string& str() const { return std::get<string>(value); }
    const string& token() const { return std::get<Number>(value).token; }
    const Object& obj() const { return std::get<Object>(value); }
    Object& obj() { return std::get<Object>(value); }
    const Array& list() const { return std::get<Array>(value); }
    Array& list() { return std::get<Array>(value); }
    bool flag() const { return std::get<bool>(value); }
    int as_int() const;
    std::int64_t i64() const;
    std::uint64_t u64() const;
    const Json& at(string_view key) const;
    const Json* find(string_view key) const;
    bool has(string_view key) const { return find(key) != nullptr; }
    int get_int(string_view key, int fallback) const;
    bool get_bool(string_view key, bool fallback) const;
    string_view get_str(string_view key, string_view fallback = {}) const;
    Json& operator[](string key) { return obj()[std::move(key)]; }
};

bool valid_utf8(string_view input);
Json parse(string_view input);
// Opt-in live IPC only. Keep the usual limits for keys and non-image fields.
Json parse_image_frame(string_view input, std::size_t frame_limit, std::size_t image_limit);
// App Server echoes live.render in text, structuredContent and image blocks.
Json parse_mcp_result(string_view input, std::size_t frame_limit, std::size_t content_limit);
string dump(const Json& data);
Json failure_json(const Failure& e);
} // namespace assistant
