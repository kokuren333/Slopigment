// SPDX-License-Identifier: Apache-2.0
#include "modules/psd/module.hpp"
#ifdef SLOPIGMENT_LAYERIO
#include "modules/color/module.hpp"
#endif
#include <algorithm>
#include <array>
#include <charconv>
#include <cstdlib>
#include <limits>
#include <stdexcept>
#include <string>
#include <system_error>

namespace slopigment::studio::psd {
namespace {
using Byte = std::uint8_t;
static_assert(sizeof(Rgba8) == 4);

void check_stop(const std::stop_token& stop) {
    if (stop.stop_requested())
        throw std::system_error(std::make_error_code(std::errc::operation_canceled));
}

// Consume one scalar. Reject overlong forms, surrogates, embedded NULs and
// incomplete sequences rather than replacing characters in an editable name.
std::uint32_t next_scalar(std::u8string_view& text) {
    const auto lead = text.front();
    text.remove_prefix(1);
    if (lead > 0 && lead < 0x80) return lead;
    if (lead < 0xc2 || lead > 0xf4) throw std::invalid_argument("invalid UTF-8 layer name");
    const int extra = lead < 0xe0 ? 1 : lead < 0xf0 ? 2 : 3;
    std::uint32_t value = lead & (0x3fu >> extra);
    for (int i = 0; i < extra; ++i) {
        if (text.empty() || (text.front() & 0xc0) != 0x80)
            throw std::invalid_argument("invalid UTF-8 layer name");
        value = (value << 6) | (text.front() & 0x3fu);
        text.remove_prefix(1);
    }
    if ((extra == 2 && value < 0x800) || (extra == 3 && value < 0x10000) ||
        (value >= 0xd800 && value <= 0xdfff) || value > 0x10ffff)
        throw std::invalid_argument("invalid Unicode layer name");
    return value;
}

struct Name {
    std::array<char, 255> legacy{};
    std::array<std::uint16_t, 255> utf16{};
    std::uint32_t legacy_size{}, units{};

    Name(std::u8string_view original, std::size_t ordinal) {
        auto text = original;
        while (!text.empty()) {
            auto cp = next_scalar(text);
            if (units + (cp > 0xffff ? 2u : 1u) > utf16.size())
                throw std::invalid_argument("PSD layer name too long");
            if (cp <= 0xffff) {
                utf16[units++] = static_cast<std::uint16_t>(cp);
            } else {
                cp -= 0x10000;
                utf16[units++] = static_cast<std::uint16_t>(0xd800 + (cp >> 10));
                utf16[units++] = static_cast<std::uint16_t>(0xdc00 + (cp & 0x3ff));
            }
        }
        // A non-ASCII scalar always takes more UTF-8 bytes than UTF-16 units.
        // Reserve the alias prefix so a literal name can't shadow an alias.
        constexpr std::u8string_view prefix = u8"Layer #";
        if (original.size() == units && !original.starts_with(prefix)) {
            std::copy(original.begin(), original.end(), legacy.begin());
            legacy_size = units;
        } else {
            auto digits = std::copy(prefix.begin(), prefix.end(), legacy.data());
            auto end = std::to_chars(digits, legacy.data() + legacy.size(), ordinal).ptr;
            legacy_size = static_cast<std::uint32_t>(end - legacy.data());
        }
    }

    std::uint32_t pascal_bytes() const { return (1 + legacy_size + 3) & ~3u; }
    std::uint32_t unicode_bytes() const { return 4 + 2 * (units + 1); }
    std::uint32_t extra_bytes() const { return 8 + pascal_bytes() + 12 + unicode_bytes(); }
};

std::uint32_t area(int width, int height) {
    if (width < 1 || height < 1 || width > 30000 || height > 30000)
        throw std::invalid_argument("PSD dimensions must be in 1..30000");
    return static_cast<std::uint32_t>(width) * static_cast<std::uint32_t>(height);
}

struct Layout {
    std::uint32_t layer_info;
    std::uint32_t global_tags;
    std::size_t total;
};

Layout validate(Document doc, std::size_t limit) {
    const auto canvas = area(doc.width, doc.height);
    if (doc.layers.empty() || doc.layers.size() > 32767)
        throw std::invalid_argument("invalid PSD layer count");
    std::uint32_t global_tags = 0;
    switch (doc.merged) {
    case MergedImage::WhiteMatte: break;
#ifdef SLOPIGMENT_LAYERIO
    case MergedImage::StraightSrgb: global_tags = 16; break;
#endif
    default: throw std::invalid_argument("unsupported PSD merged image encoding");
    }
    // At most 32767 records of under 4 GiB each, including every plane.
    // The aggregate stays below 2^47 even before applying the output limits.
    std::uint64_t info = 2; // signed layer count
    std::vector<std::uint32_t> ids;
    for (std::size_t i = 0; i < doc.layers.size(); ++i) {
        const auto& layer = doc.layers[i];
        if (layer.blend != BlendMode::Normal || layer.clipped || layer.has_mask) {
            const auto reason = layer.blend == BlendMode::Multiply ? "Multiply blend mode" :
                                layer.blend == BlendMode::Screen ? "Screen blend mode" :
                                layer.blend != BlendMode::Normal ? "blend mode" :
                                layer.clipped ? "clipping" : "mask";
            throw std::invalid_argument("PSD layer " + std::to_string(i + 1) +
                                        " has unsupported " + reason);
        }
        if (layer.opacity < 0 || layer.opacity > 255)
            throw std::invalid_argument("PSD layer " + std::to_string(i+1) + " opacity must be in 0..255");
        const auto pixels = area(layer.width, layer.height);
        if (layer.pixels.size() != pixels)
            throw std::invalid_argument("PSD layer pixel count mismatch");
        constexpr auto last = std::numeric_limits<std::int32_t>::max();
        if (layer.x > last - layer.width || layer.y > last - layer.height)
            throw std::invalid_argument("PSD layer rectangle overflow");
        if (layer.id) {
            if (layer.id > std::numeric_limits<std::uint32_t>::max())
                throw std::invalid_argument("PSD layer " + std::to_string(i+1) + " ID exceeds 32 bits");
            ids.push_back(static_cast<std::uint32_t>(layer.id));
            info += 16; // lyid
        }
        // Fixed record, extra data and four raw planes with compression words.
        info += 58 + Name(layer.name, i + 1).extra_bytes() + 4ull * (2 + pixels);
    }
    std::sort(ids.begin(), ids.end());
    if (std::adjacent_find(ids.begin(), ids.end()) != ids.end())
        throw std::invalid_argument("duplicate PSD layer ID");
    // All records are even and each layer has four equally sized channels.
    // The total bound also bounds every nested 32-bit length.
    const auto total = 26 + 4 + 4 + 4 + (4 + info + 4 + global_tags) + 2 + 4ull * canvas;
    if (total > max_file_bytes) throw std::length_error("PSD v1 file size limit exceeded");
    if (total > limit) throw std::length_error("PSD output budget exceeded");
    return {static_cast<std::uint32_t>(info), global_tags, static_cast<std::size_t>(total)};
}

struct Writer {
    std::span<Byte> remaining;

    std::span<Byte> take(std::size_t size) {
        if (size > remaining.size()) throw std::logic_error("inconsistent PSD layout");
        const auto part = remaining.first(size);
        remaining = remaining.subspan(size);
        return part;
    }
    void u8(Byte v) { take(1).front() = v; }
    void u16(std::uint16_t v) {
        u8(static_cast<Byte>(v >> 8));
        u8(static_cast<Byte>(v));
    }
    void u32(std::uint32_t v) {
        u16(static_cast<std::uint16_t>(v >> 16));
        u16(static_cast<std::uint16_t>(v));
    }
    void tag(const char (&s)[5]) {
        for (int i = 0; i < 4; ++i) u8(static_cast<Byte>(s[i]));
    }
};

struct Channel {
    std::int16_t id;
    Byte Rgba8::*value;
};
constexpr Channel channels[] = {{-1, &Rgba8::a}, {0, &Rgba8::r}, {1, &Rgba8::g}, {2, &Rgba8::b}};

void record(Writer& out, const Layer& layer, std::size_t ordinal) {
    out.u32(static_cast<std::uint32_t>(layer.y));
    out.u32(static_cast<std::uint32_t>(layer.x));
    out.u32(static_cast<std::uint32_t>(layer.y + layer.height));
    out.u32(static_cast<std::uint32_t>(layer.x + layer.width));
    out.u16(4);
    for (auto channel : channels) {
        out.u16(static_cast<std::uint16_t>(channel.id));
        out.u32(2 + static_cast<std::uint32_t>(layer.pixels.size()));
    }
    out.tag("8BIM");
    out.tag("norm");
    out.u8(static_cast<Byte>(layer.opacity));
    out.u8(0); // base
    out.u8(layer.visible ? 0 : 2);
    out.u8(0);

    const Name name(layer.name, ordinal);
    out.u32(name.extra_bytes() + (layer.id ? 16u : 0u));
    out.u32(0); // mask
    out.u32(0); // blending ranges
    out.u8(static_cast<Byte>(name.legacy_size));
    for (std::uint32_t i = 0; i < name.pascal_bytes() - 1; ++i)
        out.u8(static_cast<Byte>(name.legacy[i]));
    out.tag("8BIM");
    out.tag("luni");
    out.u32(name.unicode_bytes());
    out.u32(name.units);
    for (std::uint32_t i = 0; i < name.units; ++i) out.u16(name.utf16[i]);
    out.u16(0);
    if (layer.id) {
        out.tag("8BIM");
        out.tag("lyid");
        out.u32(4);
        out.u32(static_cast<std::uint32_t>(layer.id));
    }
}

// Visit only visible, intersecting layer samples. Each strip's destination
// indices are relative to its top, while layer indices remain local.
template<class Layers, class Visit>
void visible_samples(int width, int begin, int end, const Layers& layers,
                     const std::stop_token& stop, Visit visit) {
    for (const auto& layer : layers) {
        if (!layer.visible || layer.opacity == 0) continue;
        const int left = std::max(0, layer.x);
        const int top = std::max(begin, layer.y);
        const int right = std::min(width, layer.x + layer.width);
        const int bottom = std::min(end, layer.y + layer.height);
        if (left >= right || top >= bottom) continue;
        for (int y = top; y < bottom; ++y) {
            check_stop(stop);
            auto src = static_cast<std::size_t>((y - layer.y) * layer.width + (left - layer.x));
            auto dst = static_cast<std::size_t>((y - begin) * width + left);
            for (int x = left; x < right; ++x, ++src, ++dst) {
                const auto p = layer.pixels[src];
                if (p.a) visit(p,layer.opacity,dst);
            }
        }
    }
}

template<class Layers, class Plane>
void merge(int width, int height, const Layers& layers, MergedImage profile,
           Plane red, Plane green, Plane blue, Plane alpha, const std::stop_token& stop = {}) {
    const auto n = area(width, height);
#ifdef SLOPIGMENT_LAYERIO
    if (profile == MergedImage::StraightSrgb) {
        // Bound the working buffer to 512 KiB. Use the actual PSD byte
        // samples and byte opacity so the preview can be independently rebuilt.
        const int rows = std::min(height,65536/width);
        std::vector<color::Rgba16> strip(static_cast<std::size_t>(width*rows));
        for (int y=0; y<height; y+=rows) {
            check_stop(stop);
            const int end = std::min(y+rows,height);
            const auto count = static_cast<std::size_t>(width*(end-y));
            std::fill_n(strip.begin(),count,color::Rgba16{});
            visible_samples(width,y,end,layers,stop,[&](Rgba8 p, int opacity, std::size_t dst) {
                auto src = color::from_srgb8({p.r,p.g,p.b,p.a});
                if (opacity!=255) src = color::mix_swatches({},src,opacity*257);
                strip[dst] = color::source_over(src,strip[dst]);
            });
            auto dst = static_cast<std::size_t>(y*width);
            for (std::size_t i=0; i<count; ++i,++dst) {
                const auto p = color::to_srgb8(strip[i]);
                red[dst] = p.r;
                green[dst] = p.g;
                blue[dst] = p.b;
                alpha[dst] = p.a;
            }
        }
        return;
    }
#else
    (void)profile;
#endif
    // Preserve the original byte-space profile, including the order of rounding.
    visible_samples(width,0,height,layers,stop,[&](Rgba8 p, int opacity, std::size_t dst) {
        const auto coverage = p.a * static_cast<std::uint32_t>(opacity);
        const auto front = coverage * 255u;
        const auto back = (65025u - coverage) * alpha[dst];
        const auto sum = front + back;
        alpha[dst] = static_cast<Byte>((sum + 32512u) / 65025u);
        if (!alpha[dst]) return;
        if (!back) {
            red[dst] = p.r;
            green[dst] = p.g;
            blue[dst] = p.b;
            return;
        }
        // 255^4 + 255^3 / 2 fits in uint32_t.
        auto over = [=](Byte s, Byte d) {
            return static_cast<Byte>((s * front + d * back + sum / 2) / sum);
        };
        red[dst] = over(p.r, red[dst]);
        green[dst] = over(p.g, green[dst]);
        blue[dst] = over(p.b, blue[dst]);
    });

    // Matte only the final RGB against white. Keep the merged alpha and
    // all editable layer samples unchanged.
    for (std::size_t i = 0; i < n; ++i) {
        if (i % 16384 == 0) check_stop(stop);
        if (alpha[i] == 255) continue;
        auto matte = [a = alpha[i]](Byte c) {
            return static_cast<Byte>(255u - ((255u - c) * a + 127u) / 255u);
        };
        red[i] = matte(red[i]);
        green[i] = matte(green[i]);
        blue[i] = matte(blue[i]);
    }
}

} // namespace

std::vector<std::uint8_t> write_psd(Document document, std::size_t byte_limit) {
    const auto layout = validate(document, byte_limit);
    std::vector<Byte> bytes(layout.total);
    Writer out{bytes};
    out.tag("8BPS");
    out.u16(1);
    out.u32(0);
    out.u16(0);
    out.u16(4);
    out.u32(static_cast<std::uint32_t>(document.height));
    out.u32(static_cast<std::uint32_t>(document.width));
    out.u16(8);
    out.u16(3); // RGB
    out.u32(0); // color mode data
    out.u32(0); // image resources

    out.u32(4 + layout.layer_info + 4 + layout.global_tags);
    out.u32(layout.layer_info);
    // A negative count designates the fourth merged plane as transparency.
    out.u16(static_cast<std::uint16_t>(-static_cast<int>(document.layers.size())));
    for (std::size_t i = 0; i < document.layers.size(); ++i)
        record(out, document.layers[i], i + 1);
    for (const Layer& layer : document.layers) {
        for (auto channel : channels) {
            out.u16(0); // raw channel
            auto plane = out.take(layer.pixels.size());
            for (std::size_t i = 0; i < plane.size(); ++i) plane[i] = layer.pixels[i].*channel.value;
        }
    }
    out.u32(0); // global mask
    if (layout.global_tags) {
        // Application-specific additional layer information. Readers which
        // skip it still get independent normal RGB layers and a fourth plane.
        out.tag("8BIM");
        out.tag("Slrg");
        out.u32(4);
        out.u32(1); // linear-light normal blend, straight sRGB preview
    }
    out.u16(0); // raw composite
    const auto n = area(document.width, document.height);
    if (out.remaining.size() != 4ull * n)
        throw std::logic_error("inconsistent PSD layout");
    merge(document.width, document.height, document.layers, document.merged, out.remaining.first(n),
          out.remaining.subspan(n, n), out.remaining.subspan(2 * n, n), out.remaining.last(n));
    return bytes;
}

namespace {
using Bytes = std::span<const Byte>;
using Warnings = std::vector<Warning>;

void warn(Warnings& warnings, WarningCode code, std::uint32_t ordinal = 0,
          std::uint32_t detail = 0) {
    // A stream of tiny unknown tags must not create an unbounded side table.
    if (warnings.size() >= 131072) throw std::length_error("too many PSD warnings");
    warnings.push_back({code, ordinal, detail});
}

constexpr std::uint32_t key(const char (&text)[5]) {
    std::uint32_t value = 0;
    for (int i = 0; i < 4; ++i) value = value * 256 + static_cast<Byte>(text[i]);
    return value;
}

// A child cursor cannot borrow bytes from its sibling even when the enclosing
// file is long enough. All sizes are checked before slicing or advancing.
struct Cursor {
    Bytes rest;
    Bytes take(std::size_t size) {
        if (size > rest.size()) throw std::invalid_argument("truncated PSD section");
        auto part = rest.first(size);
        rest = rest.subspan(size);
        return part;
    }
    Byte u8() { return take(1).front(); }
    std::uint16_t u16() {
        const auto b = take(2);
        return static_cast<std::uint16_t>(b[0] * 256 + b[1]);
    }
    std::uint32_t u32() {
        const auto high = static_cast<std::uint32_t>(u16());
        return (high << 16) | u16();
    }
    std::int32_t coordinate() { return static_cast<std::int32_t>(u32()); }
    Cursor block() { return {take(u32())}; }
    void finish() const {
        if (!rest.empty()) throw std::invalid_argument("unexpected trailing PSD data");
    }
    void zeros(std::size_t count) {
        for (auto b : take(count))
            if (b != 0) throw std::invalid_argument("nonzero PSD padding");
    }
    Bytes pascal(std::size_t alignment) {
        const auto text = take(u8());
        take((alignment - (text.size() + 1) % alignment) % alignment);
        return text;
    }
};

std::u8string unicode_name(Cursor data) {
    const auto units = data.u32();
    if (units > 255) throw std::invalid_argument("PSD layer name too long");
    Cursor text{data.take(units * 2)};
    if (!data.rest.empty()) data.zeros(2); // optional terminator outside count
    data.finish();
    std::u8string name;
    name.reserve(units * 3);
    while (!text.rest.empty()) {
        std::uint32_t cp = text.u16();
        if (cp == 0 || (cp >= 0xdc00 && cp <= 0xdfff))
            throw std::invalid_argument("invalid UTF-16 PSD layer name");
        if (cp >= 0xd800 && cp < 0xdc00) {
            const auto tail = text.u16();
            if (tail < 0xdc00 || tail > 0xdfff)
                throw std::invalid_argument("invalid UTF-16 PSD surrogate pair");
            cp = 0x10000 + (cp - 0xd800) * 1024 + tail - 0xdc00;
        }
        if (cp < 128) {
            name.push_back(static_cast<char8_t>(cp));
            continue;
        }
        const int shift = cp < 0x800 ? 6 : cp < 0x10000 ? 12 : 18;
        const auto lead = shift == 6 ? 0xc0u : shift == 12 ? 0xe0u : 0xf0u;
        name.push_back(static_cast<char8_t>(lead | (cp >> shift)));
        for (int i = shift - 6; i >= 0; i -= 6)
            name.push_back(static_cast<char8_t>(0x80 | ((cp >> i) & 63)));
    }
    return name;
}

void resources(Cursor input, Warnings& warnings) {
    while (!input.rest.empty()) {
        if (input.u32() != key("8BIM")) throw std::invalid_argument("bad PSD resource signature");
        warn(warnings, WarningCode::ImageResource, 0, input.u16());
        input.pascal(2);
        const auto body = input.block();
        input.take(body.rest.size() % 2);
    }
}

void tags(Cursor input, Warnings& warnings, std::uint32_t ordinal = 0,
          DecodedLayer* layer = nullptr, Bytes legacy = {}, MergedImage* merged = nullptr) {
    bool named = false;
    while (!input.rest.empty()) {
        const auto signature = input.u32();
        if (signature != key("8BIM") && signature != key("8B64"))
            throw std::invalid_argument("bad PSD tag signature");
        const auto code = input.u32();
        auto data = input.block();
        input.take(data.rest.size() % 2);
        if (layer && code == key("luni")) {
            if (named) throw std::invalid_argument("duplicate PSD layer name");
            layer->name = unicode_name(data);
            named = true;
        } else if (layer && code == key("lyid")) {
            if (layer->file_id) throw std::invalid_argument("duplicate PSD layer ID field");
            layer->file_id = data.u32();
            data.finish();
#ifdef SLOPIGMENT_LAYERIO
        } else if (merged && signature==key("8BIM") && code==key("Slrg") &&
                   data.rest.size()==4 && data.u32()==1 && *merged==MergedImage::WhiteMatte) {
            *merged = MergedImage::StraightSrgb;
#endif
        } else {
            warn(warnings, layer ? WarningCode::LayerTag : WarningCode::GlobalTag, ordinal, code);
        }
    }
    if (!layer) return;
    if (!named) {
        if (std::ranges::any_of(legacy, [](Byte c) { return !c || c >= 128; })) {
            warn(warnings, WarningCode::LegacyName, ordinal);
            return;
        }
        layer->name.assign(legacy.begin(), legacy.end());
    }
    // A second, independent legacy label would be discarded on regeneration.
    const Name canonical(layer->name, ordinal);
    if (!std::ranges::equal(legacy, std::span(canonical.legacy).first(canonical.legacy_size)))
        warn(warnings, WarningCode::LegacyName, ordinal);
}

// Borrow the descriptor list for the subsequent plane pass. Never allocate
// a per-channel buffer, including for masks with unrelated rectangles.
Bytes read_record(Cursor& in, DecodedLayer& layer, Warnings& warnings, std::uint32_t ordinal) {
    layer.y = in.coordinate();
    layer.x = in.coordinate();
    const auto h = static_cast<std::int64_t>(in.coordinate()) - layer.y;
    const auto w = static_cast<std::int64_t>(in.coordinate()) - layer.x;
    if (w < 1 || h < 1 || w > 30000 || h > 30000)
        throw std::invalid_argument("unsupported PSD layer rectangle");
    layer.width = static_cast<int>(w);
    layer.height = static_cast<int>(h);
    const auto count = in.u16();
    if (count < 3 || count > 56) throw std::invalid_argument("unsupported PSD layer channels");
    const auto descriptors = in.take(6u * count);
    Cursor fields{descriptors};
    std::uint64_t seen = 0;
    while (!fields.rest.empty()) {
        const auto id = static_cast<std::int16_t>(fields.u16());
        if (id < -3 || id > 55 || fields.u32() < 2)
            throw std::invalid_argument("invalid PSD channel descriptor");
        const auto bit = std::uint64_t{1} << (id + 3);
        if (seen & bit) throw std::invalid_argument("duplicate PSD channel");
        seen |= bit;
        if (id < -1 || id > 2)
            warn(warnings, id < -1 ? WarningCode::Mask : WarningCode::ExtraChannel,
                 ordinal, static_cast<std::uint16_t>(id));
    }
    if ((seen & 0x38) != 0x38) throw std::invalid_argument("missing PSD RGB channel");
    if (in.u32() != key("8BIM")) throw std::invalid_argument("bad PSD blend signature");
    const auto mode = in.u32();
    if (mode != key("norm")) warn(warnings, WarningCode::BlendMode, ordinal, mode);
    layer.opacity = in.u8();
    if (const auto clipping = in.u8()) warn(warnings, WarningCode::Clipping, ordinal, clipping);
    const auto flags = in.u8();
    layer.visible = !(flags & 2);
    if (flags & ~2) warn(warnings, WarningCode::LayerFlags, ordinal, flags);
    in.zeros(1);
    auto extra = in.block();
    if (!extra.block().rest.empty()) warn(warnings, WarningCode::Mask, ordinal);
    if (!extra.block().rest.empty()) warn(warnings, WarningCode::BlendRanges, ordinal);
    const auto legacy = extra.pascal(4);
    tags(extra, warnings, ordinal, &layer, legacy);
    return descriptors;
}

void assign_ids(std::vector<DecodedLayer>& layers, Warnings& warnings) {
    std::vector<std::uint32_t> taken;
    taken.reserve(layers.size());
    for (const auto& layer : layers)
        if (layer.file_id) taken.push_back(*layer.file_id);
    std::sort(taken.begin(), taken.end());
    std::uint32_t next = 1;
    std::uint32_t ordinal = 0;
    for (auto& layer : layers) {
        ++ordinal;
        if (layer.file_id) {
            const auto id = *layer.file_id;
            const auto range = std::equal_range(taken.begin(), taken.end(), id);
            if (id && range.second - range.first == 1) {
                layer.id = id;
                continue;
            }
            // Neither half of a duplicate may masquerade as the original.
            warn(warnings, WarningCode::InvalidId, ordinal, id);
        }
        while (std::binary_search(taken.begin(), taken.end(), next)) ++next;
        layer.id = next++;
    }
}

using Component = Byte Rgba8::*;

// Preflight uses an empty target: validate packet boundaries and the exact
// expansion without allocating pixels or iterating over expanded runs.
struct Scanlines {
    Cursor data;
    Cursor lengths{};
    bool packed;

    Scanlines(Cursor input, std::size_t rows) : data(input) {
        const auto compression = data.u16();
        if (compression > 1)
            throw UnsupportedFormat("unsupported PSD compression",
                u8"この PSD の圧縮方式には対応していません。無圧縮または PackBits で保存した複製を選んでください");
        packed = compression == 1;
        if (packed) lengths = {data.take(2 * rows)};
    }

    void plane(int width, int height, std::span<Rgba8> target, Component component,
               const std::stop_token& stop, bool* differs = nullptr) {
        if (!packed && target.empty()) {
            data.take(area(width, height));
            return;
        }
        const auto columns = static_cast<std::size_t>(width);
        for (int y = 0; y < height; ++y) {
            check_stop(stop);
            std::size_t x = 0;
            auto put = [&](Byte value) {
                auto& sample = target[x++].*component;
                if (differs && sample != value) *differs = true;
                sample = value;
            };
            if (!packed) {
                for (Byte value : data.take(columns)) put(value);
            } else {
                Cursor row{data.take(lengths.u16())};
                while (!row.rest.empty()) {
                    const auto control = row.u8();
                    if (control == 128) continue;
                    const bool literal = control < 128;
                    const auto n = literal ? 1u + control : 257u - control;
                    if (n > columns - x) throw std::invalid_argument("overlong PSD PackBits row");
                    const auto packet = row.take(literal ? n : 1u);
                    if (target.empty()) x += n;
                    else if (literal) {
                        for (Byte value : packet) put(value);
                    } else {
                        for (unsigned i = 0; i < n; ++i) put(packet.front());
                    }
                }
                if (x != columns) throw std::invalid_argument("short PSD PackBits row");
            }
            if (!target.empty()) target = target.subspan(columns);
        }
    }

    void finish() const {
        data.finish();
        lengths.finish();
    }
};

void layer_data(Cursor data, const std::vector<Bytes>& descriptors,
                std::vector<DecodedLayer>& layers, bool decode, const std::stop_token& stop) {
    for (std::size_t i = 0; i < layers.size(); ++i) {
        check_stop(stop);
        auto& layer = layers[i];
        if (decode) layer.pixels.resize(area(layer.width, layer.height), Rgba8{0,0,0,255});
        Cursor fields{descriptors[i]};
        while (!fields.rest.empty()) {
            const auto id = static_cast<std::int16_t>(fields.u16());
            Cursor channel{data.take(fields.u32())};
            if (id < -1 || id > 2) continue; // opaque, already flagged as unsafe
            Scanlines rows(channel, static_cast<std::size_t>(layer.height));
            rows.plane(layer.width, layer.height, layer.pixels, channels[id + 1].value, stop);
            rows.finish();
        }
    }
    if (data.rest.size() == 1) data.zeros(1); // layer info is even-sized
    data.finish();
}

struct InterleavedPlane {
    std::span<Rgba8> pixels;
    Component component;
    Byte& operator[](std::size_t i) const { return pixels[i].*component; }
};

void composite_data(Cursor input, int count, int width, int height, bool alpha,
                    std::span<Rgba8> pixels, const std::stop_token& stop, bool* differs = nullptr) {
    Scanlines rows(input, static_cast<std::size_t>(height * count));
    constexpr Component rgb[] = {&Rgba8::r, &Rgba8::g, &Rgba8::b};
    for (auto component : rgb) rows.plane(width, height, pixels, component, stop, differs);
    if (alpha) {
        rows.plane(width, height, pixels, &Rgba8::a, stop, differs);
    } else {
        for (auto& p : pixels) {
            if (differs && p.a != 255) *differs = true;
            p.a = 255;
        }
    }
    // A fourth channel without a negative layer count is not transparency.
    for (int i = alpha ? 4 : 3; i < count; ++i)
        rows.plane(width, height, {}, &Rgba8::a, stop);
    rows.finish();
}
} // namespace

std::u8string_view Warning::message() const noexcept {
    switch (code) {
    case WarningCode::ColorData: return u8"色モードの追加情報を保持できません";
    case WarningCode::ImageResource:
        if (detail == 1039) return u8"埋め込みICCプロファイルを再出力できません";
        if (detail == 1005) return u8"解像度の指定を再出力できません";
        return u8"画像リソースを再出力できません";
    case WarningCode::GlobalMask: return u8"文書全体のマスクを再現できません";
    case WarningCode::GlobalTag:
        if (detail == key("Slrg")) return u8"統合画像の合成方式が未対応または重複しています";
        return u8"文書の付加情報を再出力できません";
    case WarningCode::LayerTag:
        if (detail == key("lsct")) return u8"層のグループを再現できません";
        if (detail == key("TySh") || detail == key("tySh")) return u8"文字の編集情報を保持できません";
        if (detail == key("SoLd") || detail == key("SoLE")) return u8"スマートオブジェクトを保持できません";
        if (detail == key("lrFX") || detail == key("lfx2")) return u8"レイヤー効果を再現できません";
        if (detail == key("vmsk") || detail == key("vsms")) return u8"ベクトルマスクを保持できません";
        if (detail == key("SoCo") || detail == key("GdFl") || detail == key("PtFl"))
            return u8"塗りつぶし層の編集情報を保持できません";
        if (detail == key("levl") || detail == key("curv") || detail == key("hue2"))
            return u8"色調補正の調整レイヤーを再現できません";
        return u8"調整などの層の付加情報を再出力できません";
    case WarningCode::Mask: return u8"層のマスクを再現できません";
    case WarningCode::BlendRanges: return u8"合成範囲を再現できません";
    case WarningCode::BlendMode: return u8"通常以外の合成モードを再現できません";
    case WarningCode::Clipping: return u8"クリッピングを再現できません";
    case WarningCode::LayerFlags: return u8"透明保護などの層属性を保持できません";
    case WarningCode::ExtraChannel: return u8"追加チャンネルを保持できません。特色や選択範囲の有無を確認してください";
    case WarningCode::LegacyName: return u8"旧形式の層名を再現できません";
    case WarningCode::InvalidId: return u8"層IDがゼロまたは重複しているため仮IDを割り当てました";
    case WarningCode::PreviewMismatch: return u8"保存された統合画像と層の再合成結果が異なります";
    }
    return u8"未対応の情報があります";
}

ImportedPsd read_psd(std::span<const std::uint8_t> bytes, ReadLimits limits, std::stop_token stop) {
    check_stop(stop);
    if (bytes.size() > std::min(limits.file_bytes, max_file_bytes))
        throw std::length_error("PSD input budget exceeded");
    ImportedPsd result;
    Cursor input{bytes};
    if (input.u32() != key("8BPS")) throw std::invalid_argument("invalid PSD signature");
    if (input.u16() != 1)
        throw UnsupportedFormat("expected PSD version 1",
            u8"対応しているのは PSD バージョン 1 です。PSB などの形式は開けません");
    input.zeros(6);
    const int count = input.u16();
    result.height_ = input.coordinate();
    result.width_ = input.coordinate();
    const auto canvas = area(result.width_, result.height_);
    if (count < 3 || count > 56) throw std::invalid_argument("invalid PSD channel count");
    if (input.u16() != 8)
        throw UnsupportedFormat("only 8-bit PSD channels are supported",
            u8"この色深度の PSD は開けません。RGB 各 8 ビットの複製を選んでください");
    const auto mode = input.u16();
    if (mode == 4)
        throw UnsupportedFormat("CMYK PSD is unsupported, cannot preserve separations in RGB8",
            u8"CMYK の色版を保持できないため開けません。元の PSD を残し、RGB 8 ビットの複製を選んでください");
    if (mode != 3)
        throw UnsupportedFormat("only RGB PSD color mode is supported",
            u8"このカラーモードの PSD は開けません。RGB 8 ビットの複製を選んでください");

    auto& warnings = result.warnings_;
    if (!input.block().rest.empty()) warn(warnings, WarningCode::ColorData);
    resources(input.block(), warnings);
    auto masks = input.block();
    auto info = masks.block();
    if (info.rest.size() % 2) throw std::invalid_argument("odd PSD layer info size");
    const int signed_count = static_cast<std::int16_t>(info.u16());
    result.alpha_ = signed_count < 0;
    const auto n = static_cast<std::size_t>(std::abs(signed_count));
    if (!n || n > 32767 || (result.alpha_ && count < 4))
        throw std::invalid_argument("invalid PSD layer count or transparency");
    if (n > limits.layers) throw std::length_error("PSD layer limit exceeded");
    // At least a 64-byte RGB record and three 2-byte compression words.
    if (n > info.rest.size() / 70) throw std::invalid_argument("truncated PSD layer records");
    for (int i = result.alpha_ ? 4 : 3; i < count; ++i)
        warn(warnings, WarningCode::ExtraChannel, 0, static_cast<std::uint32_t>(i));

    // Count the preview, all hidden and off-canvas pixels, and any extra
    // merged planes inspected but not retained. The sum fits in 64 bits.
    const auto budget = std::min(limits.decoded_bytes, max_file_bytes);
    std::uint64_t decoded = static_cast<std::uint64_t>(canvas) *
                            static_cast<unsigned>(std::max(count, 4));
    if (decoded > budget) throw std::length_error("PSD preview budget exceeded");
    auto& layers = result.layers_;
    layers.resize(n);
    std::vector<Bytes> descriptors(n);
    for (std::size_t i = 0; i < n; ++i) {
        check_stop(stop);
        auto& layer = layers[i];
        descriptors[i] = read_record(info, layer, warnings, static_cast<std::uint32_t>(i + 1));
        decoded += 4ull * area(layer.width, layer.height);
        if (decoded > budget) throw std::length_error("PSD decoded budget exceeded");
    }
    if (!masks.block().rest.empty()) warn(warnings, WarningCode::GlobalMask);
    tags(masks, warnings, 0, nullptr, {}, &result.merged_);
    if (result.merged_ == MergedImage::StraightSrgb && !result.alpha_)
        throw std::invalid_argument("straight PSD preview requires a merged transparency plane");
    assign_ids(layers, warnings);

    // Validate all declared channel spans, row tables and packet lengths
    // before allocating any RGBA surface, including the merged image.
    layer_data(info, descriptors, layers, false, stop);
    composite_data(input, count, result.width_, result.height_, result.alpha_, {}, stop);
    layer_data(info, descriptors, layers, true, stop);
    auto& pixels = result.preview_;
    pixels.resize(canvas);
    bool differs = false;
    if (warnings.empty()) {
        // Compare in place as each stored plane replaces the recomposition.
        merge(result.width_, result.height_, layers, result.merged_,
              InterleavedPlane{pixels, &Rgba8::r}, InterleavedPlane{pixels, &Rgba8::g},
              InterleavedPlane{pixels, &Rgba8::b}, InterleavedPlane{pixels, &Rgba8::a}, stop);
    }
    composite_data(input, count, result.width_, result.height_, result.alpha_, pixels,
                   stop, warnings.empty() ? &differs : nullptr);
    if (differs) warn(warnings, WarningCode::PreviewMismatch);
    check_stop(stop);
    result.original_.assign(bytes.begin(), bytes.end());
    check_stop(stop);
    return result;
}

std::vector<std::uint8_t> replace_layer_pixels(const ImportedPsd& source, std::uint64_t id,
                                               std::span<const Rgba8> pixels, std::size_t limit) {
    if (!source.can_rewrite()) {
        if (source.warnings().empty()) throw std::invalid_argument("PSD has no editable layers");
        const auto& warning = source.warnings().front();
        const auto reason = warning.message();
        const auto where = warning.layer ? "layer " + std::to_string(warning.layer) : "document";
        throw std::invalid_argument("PSD read-only (" + where + "): " +
                                    std::string(reason.begin(),reason.end()));
    }
    bool found = false;
    std::vector<Layer> layers;
    layers.reserve(source.layers().size());
    for (const auto& layer : source.layers()) {
        auto plane = std::span<const Rgba8>(layer.pixels);
        if (layer.id == id) {
            found = true;
            plane = pixels;
        }
        layers.push_back({layer.name, layer.x, layer.y, layer.width, layer.height, plane,
                          layer.visible, layer.opacity, BlendMode::Normal, false, false, layer.id});
    }
    if (!found) throw std::invalid_argument("unknown PSD layer ID");
    return write_psd({source.width(), source.height(), layers, source.merged_image()}, limit);
}

Difference compare_previews(const ImportedPsd& a, const ImportedPsd& b, int tolerance) {
    if (tolerance < 0 || tolerance > 255)
        throw std::invalid_argument("PSD tolerance must be in 0..255");
    if (a.width() != b.width() || a.height() != b.height() || a.preview().empty() ||
        a.preview().size() != b.preview().size())
        throw std::invalid_argument("PSD preview dimensions differ");
    Difference result;
    result.pixels = a.preview().size();
    for (std::size_t i = 0; i < a.preview().size(); ++i) {
        int peak = 0;
        for (const auto c : channels) {
            const int delta = std::abs(a.preview()[i].*c.value - b.preview()[i].*c.value);
            result.absolute_sum += static_cast<unsigned>(delta);
            peak = std::max(peak, delta);
        }
        result.maximum = std::max(result.maximum, static_cast<Byte>(peak));
        if (peak) ++result.different;
        if (peak > tolerance) {
            if (!result.above_tolerance) {
                result.first_x = static_cast<int>(i) % a.width();
                result.first_y = static_cast<int>(i) / a.width();
            }
            ++result.above_tolerance;
        }
    }
    return result;
}

std::span<const Operation> operations() noexcept {
    // Numeric limits describe the effective ranges. Nested paths refer to
    // fields of the native request/result types, not a second wire protocol.
    static constexpr FieldSpec budget{"byte_limit","size_t","bytes",0,max_file_bytes,"268435456"};
    static constexpr FieldSpec read[] = {
        {"bytes","uint8[]","bytes",1,max_file_bytes},
        {"limits.file_bytes","size_t","bytes",0,max_file_bytes,"268435456"},
        {"limits.decoded_bytes","size_t","bytes",0,max_file_bytes,"268435456"},
        {"limits.layers","size_t","layers",0,32767,"32767"},
        {"stop","stop_token",{},0,0,"none"}
    };
    static constexpr FieldSpec opened[] = {
        {"width","int","px",1,30000}, {"height","int","px",1,30000},
        {"layers","DecodedLayer[]","bottom_to_top",1,32767},
        {"layers[].id","uint32","local_id",1,0xffff'ffff},
        {"layers[].file_id","uint32?","lyid",0,0xffff'ffff},
        {"layers[].pixels","Rgba8[]","layer_px",1,900000000},
        {"layers[].name","utf8","utf16_units",0,255},
        {"layers[].visible","bool"}, {"layers[].opacity","int","level",0,255},
        {"layers[].x","int32","document_px",INT32_MIN,INT32_MAX-1},
        {"layers[].y","int32","document_px",INT32_MIN,INT32_MAX-1},
        {"layers[].width","int","px",1,30000}, {"layers[].height","int","px",1,30000},
        {"preview","Rgba8[]","canvas_px",1,900000000}, {"has_merged_alpha","bool"},
        {"merged_image","MergedImage"},
        {"warnings","Warning[]","entries",0,131072}, {"warnings[].code","WarningCode"},
        {"warnings[].layer","uint32","record",0,32767}, {"warnings[].detail","uint32"},
        {"warnings[].message","utf8"},
        {"can_rewrite","bool"}, {"original_bytes","uint8[]","bytes",1,max_file_bytes}
    };
    static constexpr FieldSpec write[] = {
        {"document.width","int","px",1,30000}, {"document.height","int","px",1,30000},
        {"document.merged","MergedImage","enum",0,1,"WhiteMatte"},
        {"document.layers","Layer[]","bottom_to_top",1,32767},
        {"document.layers[].id","uint64","lyid",0,0xffff'ffff,"0"},
        {"document.layers[].name","utf8","utf16_units",0,255,"u8\"\""},
        {"document.layers[].x","int32","document_px",INT32_MIN,INT32_MAX-1,"0"},
        {"document.layers[].y","int32","document_px",INT32_MIN,INT32_MAX-1,"0"},
        {"document.layers[].width","int","px",1,30000},
        {"document.layers[].height","int","px",1,30000},
        {"document.layers[].pixels","Rgba8[]","layer_px",1,900000000},
        {"document.layers[].visible","bool",{},0,0,"true"},
        {"document.layers[].opacity","int","level",0,255,"255"},
        {"document.layers[].blend","BlendMode","enum",0,0,"Normal"},
        {"document.layers[].clipped","bool","flag",0,0,"false"},
        {"document.layers[].has_mask","bool","flag",0,0,"false"}, budget
    };
    static constexpr FieldSpec replace[] = {
        {"source","ImportedPsd"}, {"id","uint64","local_id",1,0xffff'ffff},
        {"pixels","Rgba8[]","layer_px",1,900000000}, budget
    };
    static constexpr FieldSpec file[] = {{"bytes","uint8[]","bytes",1,max_file_bytes}};
    static constexpr FieldSpec compare[] = {
        {"a","ImportedPsd"}, {"b","ImportedPsd"}, {"tolerance","int","level",0,255,"0"}
    };
    static constexpr FieldSpec difference[] = {
        {"pixels","uint64","px",1,900000000}, {"different","uint64","px",0,900000000},
        {"above_tolerance","uint64","px",0,900000000},
        {"absolute_sum","uint64","level",0,900000000ll*4*255},
        {"maximum","uint8","level",0,255},
        {"first_x","int","document_px",-1,29999}, {"first_y","int","document_px",-1,29999}
    };
    static constexpr std::string_view errors[]{
        "invalid_argument","length_error","bad_alloc","operation_canceled"};
    static constexpr Operation catalog[] = {
        {"psd.read",1,u8"層と統合画素を読み、原本と互換性警告を保持する",read,
         "ImportedPsd",opened,errors,"ReadRequest{bytes}",
         u8"PSD v1、RGB8、層付き、無圧縮またはPackBits",
         u8"原本を保持し、形式と容量を確認する。取消後は新しいトークンで再試行する",true},
        {"psd.write",1,u8"通常合成の独立した層を無圧縮で書き出す",write,
         "uint8[]",file,std::span(errors).first(3),"WriteRequest{document}",
         u8"下から順に各層の幅×高さ分の非乗算RGBA8。非ゼロのIDは一意",
         u8"寸法、層属性、IDと容量を確認し、元の文書を保って再試行する",false},
        {"psd.replace_layer_pixels",1,u8"警告のない原稿の指定層だけを差し替えた複製を作る",replace,
         "uint8[]",file,std::span(errors).first(3),"ReplaceRequest{source,7,paint}",
         u8"同じ読込結果の層IDと層全体の非乗算RGBA8。警告はゼロ",
         u8"警告時は原本だけを取り出す。ID、画素数、容量の誤りは直して再試行する",false},
        {"psd.compare_previews",1,u8"同寸法の統合画像の保存値を比較する",compare,
         "Difference",difference,std::span(errors).first(1),"CompareRequest{source,edited,1}",
         u8"幅と高さがそれぞれ一致。色変換は行わない",
         u8"同寸法の二つの読込結果と0～255の許容差を指定する",false}
    };
    static_assert(std::size(catalog) == std::variant_size_v<Request>);
    return catalog;
}

Result execute(std::string_view id, unsigned version, const Request& request) {
    if (request.valueless_by_exception()) throw std::invalid_argument("missing PSD request");
    const auto& op = operations()[request.index()];
    if (id != op.id || version != op.version)
        throw std::invalid_argument("unknown PSD operation, version or request type");
    if (auto r = std::get_if<ReadRequest>(&request)) return read_psd(r->bytes,r->limits,r->stop);
    if (auto r = std::get_if<WriteRequest>(&request)) return write_psd(r->document,r->byte_limit);
    if (auto r = std::get_if<ReplaceRequest>(&request))
        return replace_layer_pixels(r->source,r->id,r->pixels,r->byte_limit);
    const auto& r = std::get<CompareRequest>(request);
    return compare_previews(r.a,r.b,r.tolerance);
}

} // namespace slopigment::studio::psd
