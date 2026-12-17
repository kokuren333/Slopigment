// SPDX-License-Identifier: Apache-2.0
#include "json.hpp"
#include <charconv>
#include <limits>

namespace assistant {
[[noreturn]] void fail(string code, string message, string path, string recovery) {
    if (recovery.empty()) recovery = "catalog.describe で形式を確認し、状態を照会してから再試行してください。";
    throw Failure{std::move(code), std::move(message), std::move(path), std::move(recovery)};
}

Json failure_json(const Failure& e) {
    return Object{{"code",e.code},{"message",e.message},{"path",e.path},{"recovery",e.recovery}};
}

bool Json::integer() const {
    return number() && token().find_first_of(".Ee") == string::npos;
}

namespace {
template<class T> T convert(const Json& n) {
    T result{};
    const auto& token = n.token();
    if (token == "-0") return 0;
    const auto end = token.data() + token.size();
    auto [p,ec] = std::from_chars(token.data(), end, result);
    if (ec != std::errc{} || p != end) fail("out_of_range", "整数が範囲外です。");
    return result;
}
}
int Json::as_int() const { return convert<int>(*this); }
std::int64_t Json::i64() const { return convert<std::int64_t>(*this); }
std::uint64_t Json::u64() const { return convert<std::uint64_t>(*this); }

const Json* Json::find(string_view key) const {
    if (!object()) return nullptr;
    auto it = obj().find(key);
    return it == obj().end() ? nullptr : &it->second;
}
const Json& Json::at(string_view key) const {
    if (auto p = find(key)) return *p;
    fail("missing_field", "必須の項目がありません。", string(key));
}
int Json::get_int(string_view key, int fallback) const {
    auto p = find(key);
    return p ? p->as_int() : fallback;
}
bool Json::get_bool(string_view key, bool fallback) const {
    auto p = find(key);
    return p ? p->flag() : fallback;
}
string_view Json::get_str(string_view key, string_view fallback) const {
    auto p = find(key);
    return p ? string_view(p->str()) : fallback;
}

bool valid_utf8(string_view input) {
    for (std::size_t i = 0; i < input.size();) {
        const auto lead = static_cast<unsigned char>(input[i++]);
        if (lead <= 0x7f) continue;
        if (lead < 0xc2 || lead > 0xf4) return false;
        const unsigned count = lead < 0xe0 ? 1 : lead < 0xf0 ? 2 : 3;
        if (count > input.size() - i) return false;
        const auto second = static_cast<unsigned char>(input[i]);
        if ((lead == 0xe0 && second < 0xa0) || (lead == 0xed && second >= 0xa0) ||
            (lead == 0xf0 && second < 0x90) || (lead == 0xf4 && second >= 0x90)) return false;
        for (unsigned j = 0; j < count; ++j)
            if ((input[i++] & 0xc0) != 0x80) return false;
    }
    return true;
}

namespace {
void utf8(string& out, unsigned c) {
    auto next = [&](unsigned v) { out += static_cast<char>(0x80 | (v & 63)); };
    if (c < 128) out += static_cast<char>(c);
    else if (c < 2048) {
        out += static_cast<char>(0xc0 | (c >> 6));
        next(c);
    } else if (c < 65536) {
        out += static_cast<char>(0xe0 | (c >> 12));
        next(c >> 6); next(c);
    } else {
        out += static_cast<char>(0xf0 | (c >> 18));
        next(c >> 12); next(c >> 6); next(c);
    }
}

struct Parser {
    string_view s;
    std::size_t image_limit = max_string;
    bool mcp_result{};
    std::size_t pos = 0, nodes = 0;
    [[noreturn]] void bad() const {
        fail("invalid_json", "JSON の構文または UTF-8 が不正です。", "byte[" + std::to_string(pos) + "]",
             "重複キーを除き、UTF-8 の JSON を一行で送ってください。");
    }
    [[noreturn]] void limit() const {
        fail("input_limit", "JSON の長さ、要素数、深さ、数値桁数のいずれかが上限を超えました。",
             "byte[" + std::to_string(pos) + "]", "小さな単位に分割してください。");
    }
    char peek() const { return pos < s.size() ? s[pos] : '\0'; }
    bool take(char c) {
        if (peek() != c) return false;
        ++pos;
        return true;
    }
    void space() {
        while (take(' ') || take('\t') || take('\n') || take('\r')) {}
    }
    unsigned hex4() {
        unsigned n = 0;
        for (int i = 0; i < 4; ++i) {
            char c = peek();
            n *= 16;
            if (c >= '0' && c <= '9') n += c - '0';
            else if (c >= 'a' && c <= 'f') n += c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') n += c - 'A' + 10;
            else bad();
            ++pos;
        }
        return n;
    }
    string read_string(std::size_t bound = max_string) {
        if (!take('"')) bad();
        string result;
        while (!take('"')) {
            if (static_cast<unsigned char>(peek()) < 32) bad();
            if (!take('\\')) result += s[pos++];
            else {
                if (pos == s.size()) bad();
                const auto c = s[pos++];
                switch (c) {
                case '"': case '\\': case '/': result += c; break;
                case 'b': result += '\b'; break;
                case 'f': result += '\f'; break;
                case 'n': result += '\n'; break;
                case 'r': result += '\r'; break;
                case 't': result += '\t'; break;
                case 'u': {
                    auto cp = hex4();
                    if (cp >= 0xd800 && cp <= 0xdbff) {
                        if (!take('\\') || !take('u')) bad();
                        const auto tail = hex4();
                        if (tail < 0xdc00 || tail > 0xdfff) bad();
                        cp = 65536 + ((cp - 0xd800) << 10) + tail - 0xdc00;
                    } else if (cp >= 0xdc00 && cp <= 0xdfff) bad();
                    utf8(result, cp);
                    break;
                }
                default: bad();
                }
            }
            if (result.size() > bound) limit();
        }
        return result;
    }
    bool digit() const { return peek() >= '0' && peek() <= '9'; }
    void digits() {
        if (!digit()) bad();
        while (digit()) ++pos;
    }
    Json read_number() {
        const auto begin = pos;
        take('-');
        if (!take('0')) digits();
        if (take('.')) digits();
        if (take('e') || take('E')) {
            if (!take('+')) take('-');
            digits();
        }
        if (pos - begin > 64) limit();
        return Number{string(s.substr(begin, pos - begin))};
    }
    Json read(std::size_t depth, bool image = false) {
        if (depth > max_depth || ++nodes > max_nodes) limit();
        space();
        if (peek() == '"') return read_string(image ? image_limit : max_string);
        if (take('{')) {
            Object fields;
            space();
            if (take('}')) return fields;
            do {
                space();
                auto key = read_string();
                space();
                if (!take(':') || fields.contains(key)) bad();
                auto value = read(depth + 1,key == "png" || (mcp_result && (key == "data" || key == "text")));
                fields.emplace(std::move(key),std::move(value));
                space();
            } while (take(','));
            if (!take('}')) bad();
            return fields;
        }
        if (take('[')) {
            Array elements;
            space();
            if (take(']')) return elements;
            do {
                elements.push_back(read(depth + 1));
                space();
            } while (take(','));
            if (!take(']')) bad();
            return elements;
        }
        if (s.substr(pos, 4) == "null") { pos += 4; return nullptr; }
        if (s.substr(pos, 4) == "true") { pos += 4; return true; }
        if (s.substr(pos, 5) == "false") { pos += 5; return false; }
        return read_number();
    }
};

void quote(string& out, string_view s) {
    static constexpr char hex[] = "0123456789abcdef";
    out += '"';
    for (unsigned char c : s) {
        if (c < 32) {
            out += "\\u00";
            out += hex[c >> 4];
            out += hex[c & 15];
        } else {
            if (c == '"' || c == '\\') out += '\\';
            out += static_cast<char>(c);
        }
    }
    out += '"';
}
void encode(string& out, const Json& j) {
    if (j.null()) out += "null";
    else if (j.boolean()) out += j.flag() ? "true" : "false";
    else if (j.number()) out += j.token();
    else if (j.text()) quote(out, j.str());
    else {
        const bool obj = j.object();
        out += obj ? '{' : '[';
        bool first = true;
        const auto delimiter = [&] {
            if (!first) out += ',';
            first = false;
        };
        if (obj) {
            for (auto& [key,v] : j.obj()) {
                delimiter();
                quote(out,key);
                out += ':';
                encode(out,v);
            }
        } else {
            for (auto& v : j.list()) {
                delimiter();
                encode(out,v);
            }
        }
        out += obj ? '}' : ']';
    }
    if (out.size() > max_reply) fail("output_limit", "応答の上限を超えました。");
}
} // namespace

Json parse(string_view input) {
    return parse_image_frame(input,max_line,max_string);
}
static Json bounded_frame(string_view input, std::size_t frame_limit, std::size_t image_limit, bool mcp) {
    Parser p{input,image_limit,mcp};
    if (input.size() > frame_limit || frame_limit > max_reply || image_limit > frame_limit) p.limit();
    if (!valid_utf8(input)) p.bad();
    auto j = p.read(1);
    p.space();
    if (p.pos != input.size()) p.bad();
    return j;
}
Json parse_image_frame(string_view input, std::size_t frame_limit, std::size_t image_limit) {
    return bounded_frame(input,frame_limit,image_limit,false);
}
Json parse_mcp_result(string_view input, std::size_t frame_limit, std::size_t content_limit) {
    return bounded_frame(input,frame_limit,content_limit,true);
}
string dump(const Json& data) {
    string output;
    encode(output,data);
    return output;
}
} // namespace assistant
