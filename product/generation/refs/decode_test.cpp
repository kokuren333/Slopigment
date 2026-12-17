// SPDX-License-Identifier: Apache-2.0
#include "product/generation/refs/detail.hpp"
#include "test_support.hpp"
#include <algorithm>
#include <array>
#include <iterator>
#include <string_view>

using namespace slopigment::studio;
using namespace slopigment::studio::creative;
namespace {
using Bytes = std::vector<std::uint8_t>;
using Data = std::span<const std::uint8_t>;

void put(Bytes& out, std::uint32_t n, unsigned size = 4, bool little = false) {
    for (unsigned i = 0; i < size; ++i)
        out.push_back(std::uint8_t(n >> (8 * (little ? i : size-1-i))));
}

void chunk(Bytes& out, std::string_view name, const Bytes& data) {
    put(out, std::uint32_t(data.size()));
    const auto start = out.size();
    out.insert(out.end(), name.begin(), name.end());
    out.insert(out.end(), data.begin(), data.end());
    std::uint32_t crc = 0xffffffff;
    for (auto byte : Data(out).subspan(start)) {
        crc ^= byte;
        for (int i = 0; i < 8; ++i) crc = (crc & 1) ? (crc >> 1) ^ 0xedb88320u : crc >> 1;
    }
    put(out, ~crc);
}

Bytes header(unsigned w, unsigned h, std::uint8_t type, std::uint8_t depth = 8, std::uint8_t interlace = 0) {
    Bytes file{137, 80, 78, 71, 13, 10, 26, 10}, body;
    put(body, w);
    put(body, h);
    body.insert(body.end(), {depth, type, 0, 0, interlace});
    chunk(file, "IHDR", body);
    return file;
}

// One stored block, with optional invalid Adler-32 inside a correct IDAT CRC.
Bytes finish(Bytes file, const Bytes& rows, bool corrupt = false) {
    CHECK(rows.size() < 65536);
    Bytes stream{0x78, 1, 1};
    put(stream, std::uint32_t(rows.size()), 2, true);
    put(stream, 65535u-std::uint32_t(rows.size()), 2, true);
    std::uint32_t a = 1, b = 0;
    for (auto v : rows) {
        stream.push_back(v);
        a = (a+v) % 65521;
        b = (b+a) % 65521;
    }
    put(stream, ((b<<16) | a) ^ unsigned(corrupt));
    chunk(file, "IDAT", Bytes(stream.begin(), stream.begin()+4));
    chunk(file, "IDAT", Bytes(stream.begin()+4, stream.end()));
    chunk(file, "IEND", {});
    return file;
}

// Exercise the real scanline cap without a large uncompressed test fixture.
// Fixed Huffman codes for a zero literal, repetitions at distance 1, then EOB.
Bytes large_png(unsigned height, bool alpha) {
    auto file = header(4096, height, alpha ? 6 : 2);
    const unsigned size = height * (1 + 4096 * (alpha ? 4 : 3));
    Bytes stream{0x78, 1};
    unsigned bits{}, used{};
    const auto emit = [&](unsigned value, unsigned width) {
        bits |= value << used;
        used += width;
        while (used >= 8) {
            stream.push_back(std::uint8_t(bits));
            bits >>= 8;
            used -= 8;
        }
    };
    emit(3, 3);
    emit(0x0c, 8);
    for (unsigned i = 0; i < (size-1)/258; ++i) emit(0xa3, 13);
    for (unsigned i = 0; i < (size-1)%258; ++i) emit(0x0c, 8);
    emit(0, 7);
    if (used) stream.push_back(std::uint8_t(bits));
    put(stream, ((size%65521) << 16) | 1u);
    chunk(file, "IDAT", stream);
    chunk(file, "IEND", {});
    return file;
}

Bytes exif(unsigned value, bool little = true) {
    const auto order = std::uint8_t(little ? 'I' : 'M');
    Bytes data{order, order};
    put(data, 42, 2, little);
    put(data, 8, 4, little);
    put(data, 1, 2, little);
    put(data, 0x0112, 2, little);
    put(data, 3, 2, little);
    put(data, 1, 4, little);
    put(data, value, 2, little);
    put(data, 0, 2);
    put(data, 0);
    return data;
}

void invalid(Data file) {
    try {
        (void)decode_reference(file);
    } catch (const std::invalid_argument& e) {
        CHECK(std::string_view(e.what()).find("private") == std::string_view::npos);
        return;
    }
    CHECK(false);
}

void formats() {
    const gui::RgbaImage src{3, 1, {44, 55, 66, 0, 1, 2, 3, 1, 8, 9, 10, 255}};
    const auto file = gui::encode_rgba_png(src);
    const auto clean = decode_reference(file);
    CHECK(clean.rgba == Bytes({0, 0, 0, 0, 1, 2, 3, 1, 8, 9, 10, 255}));
    CHECK(gui::read_rgba_png(file).rgba == src.rgba); // the document reader still preserves hidden RGB
    auto rgb = header(2, 1, 2);
    chunk(rgb, "tEXt", {'K', 0, 'p', 'r', 'i', 'v', 'a', 't', 'e'});
    chunk(rgb, "pHYs", {0, 0, 0, 1, 0, 0, 0, 1, 1});
    const auto opaque = decode_reference(finish(rgb, {1, 10, 20, 30, 1, 1, 1})); // Sub filter
    CHECK(opaque.rgba == Bytes({10, 20, 30, 255, 11, 21, 31, 255}));
    CHECK(gui::encode_rgba_png(opaque) == gui::encode_rgba_png(
        gui::RgbaImage{2, 1, {10, 20, 30, 255, 11, 21, 31, 255}}));
    chunk(rgb, "tRNS", {0, 10, 0, 20, 0, 30});
    CHECK(decode_reference(finish(rgb, {0, 10, 20, 30, 11, 20, 30})).rgba ==
          Bytes({0, 0, 0, 0, 11, 20, 30, 255}));
    auto gray = header(2, 1, 0);
    chunk(gray, "tRNS", {0, 7});
    CHECK(decode_reference(finish(gray, {0, 7, 8})).rgba == Bytes({0, 0, 0, 0, 8, 8, 8, 255}));
    CHECK(decode_reference(finish(header(2, 1, 4), {0, 100, 0, 50, 97})).rgba ==
          Bytes({0, 0, 0, 0, 50, 50, 50, 97}));
    auto indexed = header(3, 1, 3);
    chunk(indexed, "PLTE", {44, 55, 66, 1, 2, 3, 8, 9, 10});
    chunk(indexed, "tRNS", {0, 1});
    CHECK(decode_reference(finish(indexed, {1, 0, 1, 1})).rgba == clean.rgba);
    invalid(finish(indexed, {0, 0, 1, 3}));
    CHECK(decode_reference(finish(header(4096, 1, 2), Bytes(1 + 3*4096))).width == 4096);
    CHECK(decode_reference(finish(header(1, 4096, 6), Bytes(5*4096))).height == 4096);
}

void orientations() {
    constexpr std::array<std::string_view, 8> layout{
        "123456", "321654", "654321", "456123", "142536", "415263", "635241", "362514"};
    for (unsigned o = 1; o <= 8; ++o) for (bool little : {true, false}) {
        auto file = header(3, 2, 0);
        chunk(file, "eXIf", exif(o, little));
        auto image = decode_reference(finish(file, {0, 1, 2, 3, 0, 4, 5, 6}));
        CHECK(image.width == (o < 5 ? 3 : 2) && image.height == (o < 5 ? 2 : 3));
        CHECK(image.rgba.size() == 24);
        for (unsigned i = 0; i < 6; ++i) {
            CHECK(image.rgba[i*4] == layout[o-1][i]-'0');
            CHECK(image.rgba[i*4+3] == 255);
        }
        CHECK(decode_reference(gui::encode_rgba_png(image)).rgba == image.rgba);
    }
}

void large_images() {
    {
        const auto square = decode_reference(large_png(4096, false));
        CHECK(square.width == 4096 && square.height == 4096);
        CHECK(square.rgba.size() == 4096u * 4096 * 4);
        CHECK(square.rgba[3] == 255 && square.rgba.back() == 255);
    }
    {
        const auto rgba = decode_reference(large_png(4095, true));
        CHECK(rgba.width == 4096 && rgba.height == 4095 && rgba.rgba.back() == 0);
    }
    invalid(large_png(4096, true));
}

void malformed() {
    constexpr std::string_view url = "https://private.invalid/image.png";
    invalid(Bytes(url.begin(), url.end()));
    invalid(Bytes(reference_max_bytes+1));
    auto good = finish(header(1, 1, 2), {0, 7, 8, 9});
    for (std::size_t i = 0; i < good.size(); ++i) {
        invalid(Data(good).first(i));
        auto damaged = good;
        damaged[i] ^= 1;
        invalid(damaged);
    }
    good.push_back(0);
    invalid(good);
    for (unsigned n : {0u, 4097u, 0xffffffffu}) {
        invalid(finish(header(n, 1, 2), {0, 1, 2, 3}));
        invalid(finish(header(1, n, 6), {0, 1, 2, 3, 4}));
    }
    invalid(finish(header(1, 1, 2, 16), Bytes(7)));
    invalid(finish(header(1, 1, 2, 8, 1), Bytes(4)));
    invalid(finish(header(1, 1, 2), {5, 1, 2, 3}));
    invalid(finish(header(1, 1, 2), Bytes(3)));
    invalid(finish(header(1, 1, 2), Bytes(65535)));
    invalid(finish(header(1, 1, 2), Bytes(4), true));
    invalid(finish(header(1, 1, 3), Bytes(2)));
    for (auto name : {"IHDR", "AAAA", "aAaa", "acTL", "fcTL", "fdAT", "tRNS", "PLTE"}) {
        auto file = header(1, 1, 6);
        chunk(file, name, {1});
        invalid(finish(file, Bytes(5)));
    }
    auto duplicate = header(1, 1, 6);
    chunk(duplicate, "eXIf", exif(1));
    chunk(duplicate, "eXIf", exif(2));
    invalid(finish(duplicate, Bytes(5)));
    auto split = header(1, 1, 6);
    chunk(split, "IDAT", {});
    chunk(split, "tEXt", {'K', 0, 'V'});
    invalid(finish(split, Bytes(5)));
    auto corrupt = header(1, 1, 6);
    chunk(corrupt, "tEXt", {'K', 0, 'p', 'r', 'i', 'v', 'a', 't', 'e'});
    corrupt.back() ^= 1;
    invalid(finish(corrupt, Bytes(5)));
    for (auto tag : {exif(0), exif(9), Bytes{}, Bytes(6), Bytes(26)}) {
        auto file = header(1, 1, 6);
        chunk(file, "eXIf", tag);
        invalid(finish(file, Bytes(5)));
    }
    for (auto pos : {0u, 2u, 7u, 9u, 12u, 17u}) {
        auto tag = exif(1);
        tag[pos] = 255;
        auto file = header(1, 1, 6);
        chunk(file, "eXIf", tag);
        invalid(finish(file, Bytes(5)));
    }
}

void segment(Bytes& out, std::uint8_t marker, const Bytes& body) {
    out.insert(out.end(), {0xff, marker});
    put(out, std::uint32_t(body.size()+2), 2);
    out.insert(out.end(), body.begin(), body.end());
}

// Baseline grayscale. Two 8x8 blocks have luminance 64 and 192, DC quantizer
// 8, and no AC coefficients. Build the tables and entropy stream in memory.
Bytes jpeg(unsigned orientation, unsigned width = 16) {
    Bytes file{0xff, 0xd8}, app{'E', 'x', 'i', 'f', 0, 0};
    const auto tiff = exif(orientation);
    app.insert(app.end(), tiff.begin(), tiff.end());
    segment(file, 0xe1, app);
    Bytes q(65, 8);
    q[0] = 0;
    segment(file, 0xdb, q);
    segment(file, 0xc0, {8, 0, 8, std::uint8_t(width >> 8), std::uint8_t(width), 1, 1, 0x11, 0});
    Bytes dc(17), ac(17);
    dc[1] = dc[2] = 1;
    dc.insert(dc.end(), {7, 8});
    ac[0] = 0x10;
    ac[1] = 1;
    ac.push_back(0);
    segment(file, 0xc4, dc);
    segment(file, 0xc4, ac);
    segment(file, 0xda, {1, 1, 0, 0, 63, 0});
    file.insert(file.end(), {0b00111111, 0b01010000, 0b00001111, 0xff, 0xd9});
    return file;
}

void jpegs() {
    auto file = jpeg(6);
    const auto info = refs_detail::inspect_jpeg(file);
    CHECK(info.width == 16 && info.height == 8 && info.orientation == 6);
    for (std::size_t i = 0; i < file.size(); ++i)
        CHECK(rejects([&] { (void)refs_detail::inspect_jpeg(Data(file).first(i)); }));
    for (const auto& bad : {jpeg(0), jpeg(9), jpeg(1, 0), jpeg(1, 4097)}) {
        CHECK(rejects([&] { (void)refs_detail::inspect_jpeg(bad); }));
        invalid(bad);
    }
    auto empty_scan = file;
    empty_scan.erase(empty_scan.end()-5, empty_scan.end()-2);
    CHECK(rejects([&] { (void)refs_detail::inspect_jpeg(empty_scan); }));
    invalid(empty_scan);
#ifdef SLOPIGMENT_REFS_JPEG
    const auto decoded = decode_reference(file);
    CHECK(decoded.width == 8 && decoded.height == 16);
    for (int i = 0; i < 128; ++i) {
        const auto* p = &decoded.rgba[i*4];
        CHECK(p[0] == p[1] && p[1] == p[2] && p[3] == 255);
        CHECK(i < 64 ? p[0] < 100 : p[0] > 150);
    }
    CHECK(gui::read_rgba_png(gui::encode_rgba_png(decoded)).rgba == decoded.rgba);
#else
    invalid(file);
#endif
    file.push_back(0);
    CHECK(rejects([&] { (void)refs_detail::inspect_jpeg(file); }));
    invalid(file);
}
} // namespace

void decode_tests() {
    formats();
    orientations();
    large_images();
    malformed();
    jpegs();
}
