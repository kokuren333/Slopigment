// SPDX-License-Identifier: Apache-2.0
#include "product/presets/module.hpp"
#include "tools/assistant/json.hpp"
#include <charconv>

namespace slopigment::studio::presets {
namespace {
using ::assistant::Json;

// The JSON reader validates UTF-8 and decodes escapes before this display check.
bool valid_label(std::string_view name) {
    if (name.empty() || name.size() > max_name_bytes) return false;
    bool visible = false;
    for (std::size_t i = 0; i < name.size();) {
        const auto lead = static_cast<unsigned char>(name[i++]);
        unsigned cp = lead;
        if (lead >= 0x80) {
            cp &= lead < 0xe0 ? 0x1fu : lead < 0xf0 ? 0x0fu : 0x07u;
            while (i < name.size() && (name[i] & 0xc0) == 0x80)
                cp = (cp << 6) | (name[i++] & 0x3f);
        }
        if (cp < 0x20 || (cp >= 0x7f && cp <= 0x9f) || cp == 0xad || cp == 0x061c ||
            (cp >= 0x200b && cp <= 0x200f) || (cp >= 0x2028 && cp <= 0x202e) ||
            (cp >= 0x2060 && cp <= 0x206f) || cp == 0xfeff ||
            (cp >= 0xfdd0 && cp <= 0xfdef) || (cp & 0xffff) >= 0xfffe) return false;
        if (cp != ' ' && cp != 0xa0 && cp != 0x1680 && !(cp >= 0x2000 && cp <= 0x200a) &&
            cp != 0x202f && cp != 0x205f && cp != 0x3000 &&
            !(cp >= 0x300 && cp <= 0x36f) && !(cp >= 0xfe00 && cp <= 0xfe0f) &&
            !(cp >= 0xe0100 && cp <= 0xe01ef)) visible = true;
    }
    return visible;
}

std::optional<int> number(const Json& value, int low, int high) {
    if (!value.integer()) return {};
    const int n = value.as_int();
    if (n < low || n > high) return {};
    return n;
}

std::optional<Brush> read_brush(const Json& value) {
    if (!value.object() || value.obj().size() != 5) return {};
    const auto radius = number(value.at("radius_px"), 1, 32);
    const auto stabilization = number(value.at("stabilization"), 0, 100);
    const auto pickup = number(value.at("pickup"), 0, 65535);
    const auto deposit = number(value.at("deposit"), 0, 65535);
    const auto& wet = value.at("wet");
    if (!radius || !stabilization || !pickup || !deposit || !wet.boolean()) return {};
    return Brush{*radius, *stabilization, *pickup, *deposit, wet.flag()};
}

std::optional<std::array<std::uint8_t, 3>> read_color(std::string_view text) {
    if (text.size() != 7 || text.front() != '#') return {};
    unsigned rgb{};
    const auto end = text.data() + text.size();
    const auto [ptr, ec] = std::from_chars(text.data() + 1, end, rgb, 16);
    if (ec != std::errc{} || ptr != end) return {};
    return std::array{static_cast<std::uint8_t>(rgb >> 16),
                      static_cast<std::uint8_t>(rgb >> 8), static_cast<std::uint8_t>(rgb)};
}
} // namespace

std::optional<Preset> parse(std::string_view input) {
    if (input.size() > max_bytes) return {};
    if (input.starts_with("\xef\xbb\xbf")) input.remove_prefix(3); // Windows UTF-8 files.
    try {
        const auto root = ::assistant::parse(input);
        if (!root.object() || root.at("version") != Json(1)) return {};
        const auto& name = root.at("name");
        if (!name.text() || !valid_label(name.str())) return {};
        const auto* brush = root.find("brush");
        const auto* colors = root.find("colors");
        if ((!brush && !colors) || root.obj().size() != (brush && colors ? 4u : 3u)) return {};

        Preset result{name.str(), {}, {}};
        if (brush) {
            result.brush = read_brush(*brush);
            if (!result.brush) return {};
        }
        if (colors) {
            if (!colors->array() || colors->list().empty() || colors->list().size() > max_colors)
                return {};
            for (const auto& item : colors->list()) {
                if (!item.text()) return {};
                const auto rgb = read_color(item.str());
                if (!rgb) return {};
                result.colors.push_back(*rgb);
            }
        }
        return result;
    } catch (const ::assistant::Failure&) {
        return {}; // Invalid JSON, missing key or integer overflow.
    }
}
} // namespace slopigment::studio::presets
