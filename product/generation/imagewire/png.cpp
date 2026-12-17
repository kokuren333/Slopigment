// SPDX-License-Identifier: Apache-2.0
#include "product/generation/imagewire/wire.hpp"
#include <array>
#include <stdexcept>

namespace slopigment::studio::generation::wire {
namespace {
// Locate a long quoted token only. The regular parser still checks the entire
// envelope, including UTF-8, escapes, duplicate keys, node count and depth.
std::string_view long_string(std::string_view line) {
    std::size_t pos{};
    for (;;) {
        const auto begin = line.find('"',pos);
        if (begin == line.npos) return {};
        pos = begin+1;
        for (;;) {
            const auto at = line.find_first_of("\"\\",pos);
            if (at == line.npos) throw Error::Protocol;
            if (line[at] == '"') {
                pos = at+1;
                break;
            }
            pos = at+2;
        }
        if (pos-begin-2 > assistant::max_string) return line.substr(begin,pos-begin);
    }
}

std::string unquote(std::string_view token) {
    auto body = token.substr(1, token.size()-2);
    std::string value;
    value.reserve(std::min(body.size(),encoded_limit));
    while (!body.empty()) {
        // Valid base64 consists entirely of ASCII. Avoid splitting an escaped
        // slash or a six-byte Unicode escape across two JSON strings.
        auto n = std::min(body.size(),assistant::max_string);
        if (n < body.size()) {
            const auto slash = body.substr(n-5,5).find('\\');
            if (slash != body.npos) n = n-5+slash;
        }
        std::string part{"\""};
        part.append(body.substr(0,n));
        part += '"';
        value += assistant::parse(part).str();
        if (value.size() > encoded_limit) throw Failure::InvalidPng;
        body.remove_prefix(n);
    }
    return value;
}

Json& result_slot(Json& envelope) {
    Json* image{};
    if (envelope.get_str("method") == "item/completed") {
        image = &envelope["params"]["item"];
    } else if (envelope.get_str("method") == "turn/completed") {
        for (auto& it : envelope["params"]["turn"]["items"].list()) {
            if (it.get_str("type") != "imageGeneration") continue;
            if (image) throw Error::Ambiguous;
            image = &it;
        }
    }
    if (!image || image->get_str("type") != "imageGeneration" ||
        !image->at("result").null()) throw Error::Protocol;
    return (*image)["result"];
}

constexpr auto alphabet = [] {
    std::array<int,256> table{};
    table.fill(-1);
    constexpr std::string_view symbols =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    for (int i=0; i<64; ++i) table[static_cast<unsigned char>(symbols[i])] = i;
    return table;
}();

std::vector<std::uint8_t> base64(std::string_view text, Budget budget) {
    if (text.empty() || text.size() > encoded_limit || text.size()%4) throw Failure::InvalidPng;
    const auto padding = text.ends_with("==") ? 2u : text.ends_with('=') ? 1u : 0u;
    const auto bytes = text.size()/4*3-padding;
    if (bytes > png_limit) throw Failure::InvalidPng;
    std::vector<std::uint8_t> png;
    png.reserve(bytes);
    std::uint32_t bits{};
    unsigned count{};
    for (std::size_t i=0; i<text.size()-padding; ++i) {
        if (!(i%65536)) budget.check();
        const int digit = alphabet[static_cast<unsigned char>(text[i])];
        if (digit < 0) throw Failure::InvalidPng;
        bits = (bits<<6) | unsigned(digit);
        count += 6;
        if (count >= 8) {
            count -= 8;
            png.push_back(std::uint8_t(bits>>count));
        }
    }
    // RFC 4648 requires zero pad bits. Reject alternate spellings of a PNG.
    if ((bits & ((1u<<count)-1)) || png.size() != bytes) throw Failure::InvalidPng;
    return png;
}
} // namespace

Json parse_frame(std::string_view line, std::size_t& ordinary_bytes) {
    if (line.size() > frames.line_bytes) throw Error::Protocol;
    const auto token = line.size() > assistant::max_string ? long_string(line) : std::string_view{};
    // Only the payload gets the extra space. In particular, a burst of small
    // events racing turn/start must fit the ordinary receive budget.
    const auto envelope = line.size()-token.size()+(token.empty() ? 0 : 4);
    if (envelope > assistant::max_line || ordinary_bytes >= frames.ordinary_limit - envelope)
        throw Error::Protocol;
    ordinary_bytes += envelope+1;
    if (token.empty()) return assistant::parse(line);
    const auto offset = std::size_t(token.data()-line.data());
    std::string small(line.substr(0,offset));
    small += "null";
    small += line.substr(offset+token.size());
    auto frame = assistant::parse(small);
    auto& slot = result_slot(frame);
    // Prove the splice was exactly this field. A second bounded parse with
    // a different value prevents even a forged placeholder in another field
    // from moving an oversized string into a trusted result.
    slot = true;
    small.replace(offset,4,"true");
    if (frame != assistant::parse(small)) throw Error::Protocol;
    slot = unquote(token);
    return frame;
}

gui::RgbaImage decode(std::string_view result, bool transparent, Budget budget) {
    budget.check();
    gui::RgbaImage image;
    try {
        image = gui::read_rgba_png(base64(result,budget));
    } catch (const std::invalid_argument&) {
        throw Failure::InvalidPng;
    }
    budget.check();
    if (transparent) {
        // A requested cutout needs some coverage below 100%. Never binarize
        // feathers, remove islands, or replace the RGB of transparent pixels.
        bool has_alpha{};
        for (std::size_t i=3; i<image.rgba.size(); i+=4)
            if (image.rgba[i] < 255) { has_alpha = true; break; }
        if (!has_alpha) throw Failure::NoTransparency;
    }
    return image;
}
} // namespace slopigment::studio::generation::wire
