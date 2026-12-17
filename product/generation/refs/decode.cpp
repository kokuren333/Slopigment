// SPDX-License-Identifier: Apache-2.0
#include "product/generation/refs/detail.hpp"
#include <algorithm>
#include <array>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace slopigment::studio::creative {
namespace {
using refs_detail::Data;
using Bytes = std::vector<std::uint8_t>;
constexpr std::array<std::uint8_t, 8> signature{137, 80, 78, 71, 13, 10, 26, 10};

void require(bool valid) {
    if (!valid) throw std::invalid_argument("invalid or unsupported reference image");
}

Data take(Data& input, std::size_t count) {
    require(count <= input.size());
    const auto bytes = input.first(count);
    input = input.subspan(count);
    return bytes;
}

std::uint32_t number(Data bytes, bool little = false) {
    std::uint32_t value = 0;
    for (std::size_t i = 0; i < bytes.size(); ++i)
        value = (value << 8) | bytes[little ? bytes.size()-1-i : i];
    return value;
}

// Read only Orientation in the primary TIFF directory. Never follow nested
// pointers to thumbnails, profiles, strings or other unreviewed content.
unsigned orientation(Data tiff) {
    require(tiff.size() >= 8 && tiff[0] == tiff[1] && (tiff[0] == 'I' || tiff[0] == 'M'));
    const bool little = tiff[0] == 'I';
    require(number(tiff.subspan(2, 2), little) == 42);
    const auto offset = number(tiff.subspan(4, 4), little);
    require(offset >= 8 && offset <= tiff.size() && !(offset & 1));
    auto directory = tiff.subspan(offset);
    const auto count = number(take(directory, 2), little);
    require(directory.size() >= count * 12 + 4);
    unsigned result{};
    for (unsigned i = 0; i < count; ++i) {
        auto entry = take(directory, 12);
        if (number(take(entry, 2), little) != 0x0112) continue;
        require(!result && number(take(entry, 2), little) == 3 &&
                number(take(entry, 4), little) == 1);
        result = number(take(entry, 2), little);
        require(result >= 1 && result <= 8);
    }
    return result ? result : 1;
}

gui::RgbaImage orient(gui::RgbaImage image, unsigned value) {
    refs_detail::clear_hidden(image);
    if (value == 1) return image;
    const bool transpose = value >= 5;
    const bool flip_x = value == 2 || value == 3 || value == 6 || value == 7;
    const bool flip_y = value == 3 || value == 4 || value == 7 || value == 8;
    gui::RgbaImage out{image.width, image.height, {}};
    if (transpose) std::swap(out.width, out.height);
    out.rgba.resize(image.rgba.size());
    for (int y = 0; y < image.height; ++y) for (int x = 0; x < image.width; ++x) {
        int u = transpose ? y : x, v = transpose ? x : y;
        if (flip_x) u = out.width-1-u;
        if (flip_y) v = out.height-1-v;
        std::copy_n(&image.rgba[(y*image.width+x)*4], 4, &out.rgba[(v*out.width+u)*4]);
    }
    return out;
}

// studio_png verifies the chunks it sees. Check discarded or rewritten chunks
// here as well so stripping metadata cannot hide corruption.
std::uint32_t crc(Data bytes) {
    static constexpr auto table = [] {
        std::array<std::uint32_t, 256> result{};
        for (unsigned i = 0; i < result.size(); ++i) {
            auto v = i;
            for (int n = 0; n < 8; ++n) v = (v >> 1) ^ ((v & 1) ? 0xedb88320u : 0u);
            result[i] = v;
        }
        return result;
    }();
    std::uint32_t value = 0xffffffffu;
    for (auto b : bytes) value = table[(value ^ b) & 255] ^ (value >> 8);
    return ~value;
}

struct Chunk {
    Data content;
    std::string_view name;
    Data body;
    std::uint32_t checksum;
    explicit Chunk(Data& file) {
        const auto n = number(take(file, 4));
        require(n <= reference_max_bytes);
        content = take(file, 4 + n);
        name = {reinterpret_cast<const char*>(content.data()), 4};
        for (char c : name) require((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'));
        require(name[2] <= 'Z');
        body = content.subspan(4);
        checksum = number(take(file, 4));
    }
};

void expand_transparency(gui::RgbaImage& image, Data palette, Data alpha) {
    auto& p = image.rgba;
    if (!palette.empty()) {
        for (std::size_t i = 0; i < p.size(); i += 4) {
            const unsigned index = p[i];
            require(index < palette.size()/3);
            std::copy_n(&palette[3*index], 3, &p[i]);
            p[i+3] = index < alpha.size() ? alpha[index] : 255;
        }
    } else if (!alpha.empty()) {
        const auto r = alpha[1], g = alpha.size() == 2 ? r : alpha[3], b = alpha.size() == 2 ? r : alpha[5];
        for (std::size_t i = 0; i < p.size(); i += 4)
            if (p[i] == r && p[i+1] == g && p[i+2] == b) p[i+3] = 0;
    }
}

gui::RgbaImage png(Data bytes, std::size_t remaining_pixels) {
    auto file = bytes.subspan(signature.size());
    const Chunk header(file);
    require(header.name == "IHDR" && header.body.size() == 13);
    const auto h = header.body;
    if (refs_detail::pixels(number(h.first(4)), number(h.subspan(4, 4))) > remaining_pixels)
        throw std::invalid_argument("reference pixel budget exceeded");
    const unsigned type = h[9];
    require(h[8] == 8 && (type == 0 || type == 2 || type == 3 || type == 4 || type == 6) &&
            !h[10] && !h[11] && !h[12]);

    // Copy only when metadata must be removed or palette indices need a gray
    // view. Both indexed and grayscale PNG8 have the same one-byte filters.
    Bytes filtered;
    auto pending = bytes;
    if (type == 3) {
        require(header.checksum == crc(header.content));
        const auto prefix = bytes.first(bytes.size() - file.size());
        filtered.assign(prefix.begin(), prefix.end());
        filtered[25] = 0;
        const auto check = crc(Data(filtered).subspan(12, 17));
        for (unsigned i = 0; i < 4; ++i) filtered[29+i] = std::uint8_t(check >> (24-8*i));
        pending = file;
    }
    Data palette, alpha;
    bool data{}, closed{}, exif{}, linear{};
    unsigned value = 1;
    for (unsigned count = 0; ; ++count) {
        require(count < 65536);
        const auto before = file;
        const Chunk c(file);
        const auto name = c.name;
        if (name == "IDAT") {
            require(!closed && (type != 3 || !palette.empty()));
            data = true;
            continue;
        }
        if (name == "IEND") {
            require(data && c.body.empty() && file.empty());
            break;
        }
        closed = data;
        if (name == "sRGB" || name == "cHRM" || name == "gAMA") {
            require(!data && palette.empty());
            if (name == "gAMA") {
                require(c.body.size() == 4 && number(c.body) != 0);
                linear = number(c.body) == 100000;
            }
            continue;
        }
        require(c.checksum == crc(c.content));
        if (name == "PLTE") {
            require(!data && palette.empty() && alpha.empty() && (type == 2 || type == 3 || type == 6) &&
                    !c.body.empty() && c.body.size() <= 768 && c.body.size()%3 == 0);
            palette = c.body;
        } else if (name == "tRNS") {
            require(!data && alpha.empty() && !c.body.empty());
            if (type == 3) require(c.body.size() <= palette.size()/3);
            else {
                require((type == 0 && c.body.size() == 2) || (type == 2 && c.body.size() == 6));
                for (std::size_t i = 0; i < c.body.size(); i += 2) require(!c.body[i]);
            }
            alpha = c.body;
        } else if (name == "eXIf") {
            require(!exif);
            value = orientation(c.body);
            exif = true;
        } else {
            require(name.front() >= 'a' && name != "acTL" && name != "fcTL" && name != "fdAT");
        }
        const auto keep = pending.first(pending.size() - before.size());
        filtered.insert(filtered.end(), keep.begin(), keep.end());
        pending = file;
    }
    // A linear-to-sRGB conversion would change the palette indices or color key.
    require(!linear || (type != 3 && alpha.empty()));
    if (!filtered.empty()) {
        filtered.insert(filtered.end(), pending.begin(), pending.end());
        bytes = filtered;
    }
    auto image = gui::read_rgba_png(bytes);
    expand_transparency(image, type == 3 ? palette : Data{}, alpha);
    return orient(std::move(image), value);
}
} // namespace

refs_detail::JpegInfo refs_detail::inspect_jpeg(Data file) {
    require(file.size() <= reference_max_bytes && number(take(file, 2)) == 0xffd8);
    constexpr std::array<std::uint8_t, 6> tag{'E', 'x', 'i', 'f', 0, 0};
    JpegInfo result;
    bool exif{}, scan{}, started{}, entropy{};
    unsigned components{}, markers{};
    while (markers < 65536) {
        if (scan) {
            const auto next = std::ranges::find(file, 0xff);
            if (next != file.begin()) entropy = true;
            file = file.subspan(std::size_t(next - file.begin()));
        }
        require(take(file, 1)[0] == 0xff);
        while (!file.empty() && file.front() == 0xff) file = file.subspan(1);
        const auto marker = take(file, 1)[0];
        if (scan && (!marker || (marker >= 0xd0 && marker <= 0xd7))) {
            if (!marker) entropy = true;
            continue;
        }
        require(!scan || entropy);
        ++markers;
        scan = false;
        if (marker == 0xd9) {
            require(started && file.empty());
            return result;
        }
        const auto length = number(take(file, 2));
        require(length >= 2);
        const auto body = take(file, length-2);
        if (marker == 0xe1 && body.size() >= tag.size() && std::ranges::equal(body.first(tag.size()), tag)) {
            require(!exif);
            result.orientation = orientation(body.subspan(tag.size()));
            exif = true;
        } else if (marker >= 0xc0 && marker <= 0xc2) {
            require(!result.width && body.size() >= 6 && body[0] == 8 &&
                    (body[5] == 1 || body[5] == 3) && body.size() == 6u + 3u*body[5]);
            components = body[5];
            result.height = number(body.subspan(1, 2));
            result.width = number(body.subspan(3, 2));
            pixels(result.width, result.height);
        } else if (marker == 0xda) {
            require(result.width && !body.empty() && body[0] >= 1 && body[0] <= components &&
                    body.size() == 4u + 2u*body[0]);
            entropy = false;
            started = scan = true;
        } else {
            require((marker >= 0xe0 && marker <= 0xef) || marker == 0xfe ||
                    marker == 0xc4 || marker == 0xdb || marker == 0xdd);
        }
    }
    throw std::invalid_argument("too many JPEG segments");
}

gui::RgbaImage refs_detail::decode(Data bytes, std::size_t remaining_pixels) {
    require(bytes.size() <= reference_max_bytes && bytes.size() >= signature.size());
    if (std::ranges::equal(bytes.first(signature.size()), signature)) return png(bytes, remaining_pixels);
    require(bytes[0] == 0xff && bytes[1] == 0xd8);
#ifdef SLOPIGMENT_REFS_JPEG
    const auto info = refs_detail::inspect_jpeg(bytes);
    if (std::size_t(info.width) * info.height > remaining_pixels)
        throw std::invalid_argument("reference pixel budget exceeded");
    return orient(refs_detail::decode_jpeg(bytes, info.width, info.height), info.orientation);
#else
    throw std::invalid_argument("JPEG references require Windows");
#endif
}

gui::RgbaImage decode_reference(std::span<const std::uint8_t> bytes) {
    return refs_detail::decode(bytes, gui::png_pixel_limit);
}
} // namespace slopigment::studio::creative
