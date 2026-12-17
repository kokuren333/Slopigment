// SPDX-License-Identifier: Apache-2.0
#include "modules/psd/module.hpp"
#include "test_support.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <limits>
#include <string>
#include <system_error>

namespace {
using namespace slopigment::studio::psd;
using Byte = std::uint8_t;
using File = std::vector<Byte>;

void check_layers(Document expected, const ImportedPsd& opened) {
    CHECK(opened.can_rewrite() && opened.warnings().empty());
    CHECK(opened.width() == expected.width && opened.height() == expected.height);
    CHECK(opened.layers().size() == expected.layers.size());
    for (std::size_t i = 0; i < expected.layers.size(); ++i) {
        const auto& in = expected.layers[i];
        const auto& out = opened.layers()[i];
        CHECK(out.id && (in.id ? out.file_id == in.id && out.id == in.id : !out.file_id));
        CHECK(out.name == in.name && out.visible == in.visible && out.opacity == in.opacity);
        CHECK(out.x == in.x && out.y == in.y && out.width == in.width && out.height == in.height);
        CHECK(std::ranges::equal(out.pixels, in.pixels));
    }
}

void golden_file() {
    const Rgba8 dot[] = {{33, 105, 183, 85}};
    const Layer layer[] = {{u8"A", 0, 0, 1, 1, dot}};
    // The 90-byte record is followed by 12 bytes of layer data, an empty
    // global mask and 6 bytes of preview.
    constexpr Byte golden[] = {
        '8','B','P','S', 0,1, 0,0,0,0,0,0, 0,4, 0,0,0,1, 0,0,0,1, 0,8, 0,3,
        0,0,0,0, 0,0,0,0, 0,0,0,112, 0,0,0,104, 255,255,
        0,0,0,0, 0,0,0,0, 0,0,0,1, 0,0,0,1, 0,4,
        255,255, 0,0,0,3, 0,0, 0,0,0,3, 0,1, 0,0,0,3, 0,2, 0,0,0,3,
        '8','B','I','M', 'n','o','r','m', 255,0,0,0, 0,0,0,32,
        0,0,0,0, 0,0,0,0, 1,'A',0,0,
        '8','B','I','M', 'l','u','n','i', 0,0,0,8, 0,0,0,1, 0,'A', 0,0,
        0,0,85, 0,0,33, 0,0,105, 0,0,183, 0,0,0,0,
        0,0, 181,205,231,85
    };
    static_assert(sizeof golden == 156);
    const auto bytes = write_psd({1, 1, layer}, sizeof golden);
    CHECK(std::ranges::equal(bytes, golden));
    CHECK(write_psd({1, 1, layer}) == bytes);
    const auto opened = read_psd(golden, {sizeof golden, 8, 1});
    check_layers({1, 1, layer}, opened);
    CHECK(std::ranges::equal(opened.original_bytes(), golden));
    CHECK(opened.layers()[0].id == 1 && opened.has_merged_alpha());
    CHECK(opened.preview()[0] == Rgba8{181,205,231,85});
}

// Test-only reader. Bound each section by its own length before entering it.
struct Reader {
    std::span<const Byte> rest;
    std::span<const Byte> take(std::size_t count) {
        CHECK(count <= rest.size());
        auto part = rest.first(count);
        rest = rest.subspan(count);
        return part;
    }
    std::uint32_t read(unsigned count) {
        std::uint32_t value = 0;
        for (auto b : take(count)) value = value * 256 + b;
        return value;
    }
    std::int32_t coord() { return static_cast<std::int32_t>(read(4)); }
    Reader block() { return {take(read(4))}; }
    void tag(std::string_view text) { CHECK(std::ranges::equal(take(text.size()), text)); }
    void done() const { CHECK(rest.empty()); }
};

struct Names {
    std::string_view legacy;
    std::u16string_view unicode;
};

// Verify every layer sample independently of the merged result.
std::vector<Rgba8> inspect(Document doc, std::span<const Names> names,
                           std::span<const Byte> file) {
    Reader in{file};
    in.tag("8BPS");
    CHECK(in.read(2) == 1 && in.read(4) == 0 && in.read(2) == 0);
    CHECK(in.read(2) == 4 && in.coord() == doc.height && in.coord() == doc.width);
    CHECK(in.read(2) == 8 && in.read(2) == 3);
    in.block().done();
    in.block().done();
    auto masks = in.block();
    auto layers = masks.block();
    CHECK(layers.rest.size() % 2 == 0);
    CHECK(layers.read(2) == 65536 - doc.layers.size());
    CHECK(doc.layers.size() == names.size());
    for (std::size_t i = 0; i < doc.layers.size(); ++i) {
        const auto& layer = doc.layers[i];
        CHECK(layers.coord() == layer.y && layers.coord() == layer.x);
        CHECK(layers.coord() == layer.y + layer.height && layers.coord() == layer.x + layer.width);
        CHECK(layers.read(2) == 4);
        for (auto id : {65535u, 0u, 1u, 2u}) {
            CHECK(layers.read(2) == id);
            CHECK(layers.read(4) == layer.pixels.size() + 2);
        }
        layers.tag("8BIMnorm");
        CHECK(layers.read(1) == static_cast<unsigned>(layer.opacity) && layers.read(1) == 0);
        CHECK(layers.read(1) == (layer.visible ? 0u : 2u) && layers.read(1) == 0);
        auto extra = layers.block();
        extra.block().done();
        extra.block().done();
        CHECK(extra.read(1) == names[i].legacy.size());
        extra.tag(names[i].legacy);
        for (auto j = names[i].legacy.size() + 1; j % 4; ++j) CHECK(extra.read(1) == 0);
        extra.tag("8BIMluni");
        auto name = extra.block();
        CHECK(name.read(4) == names[i].unicode.size());
        for (char16_t unit : names[i].unicode) CHECK(name.read(2) == unit);
        CHECK(name.read(2) == 0);
        name.done();
        extra.done();
    }
    for (const auto& layer : doc.layers) {
        for (auto member : {&Rgba8::a, &Rgba8::r, &Rgba8::g, &Rgba8::b}) {
            CHECK(layers.read(2) == 0);
            for (const auto& p : layer.pixels) CHECK(layers.read(1) == p.*member);
        }
    }
    layers.done();
    masks.block().done();
    masks.done();
    CHECK(in.read(2) == 0);
    std::vector<Rgba8> preview(static_cast<std::size_t>(doc.width * doc.height));
    for (auto member : {&Rgba8::r, &Rgba8::g, &Rgba8::b, &Rgba8::a})
        for (auto& p : preview) p.*member = static_cast<Byte>(in.read(1));
    in.done();
    const auto opened = read_psd(file);
    check_layers(doc, opened);
    CHECK(std::ranges::equal(opened.preview(), preview));
    return preview;
}

void layered_file() {
    const Rgba8 bottom[] = {
        {255,0,0,255}, {0,255,0,255}, {13,17,19,0},
        {0,0,255,85}, {1,2,3,0}, {0,0,0,255}
    };
    std::array<Rgba8, 9> top{{
        {1,2,3,4}, {5,6,7,8}, {9,10,11,12},
        {13,14,15,16}, {0,0,255,255}, {255,0,0,128},
        {17,18,19,20}, {21,22,23,0}, {0,0,0,255}
    }};
    const auto original = top;
    const Rgba8 corner[] = {{10,20,30,255}, {31,32,33,34}, {35,36,37,38}, {39,40,41,42}};
    const Rgba8 dot[] = {{255,255,0,255}};
    Layer layers[] = {
        {u8"Base", 0, 0, 3, 2, bottom},
        {u8"墨\U0002000bX", -1, -1, 3, 3, top, true, 128},
        {u8"", 2, 1, 2, 2, corner},
        {u8"Off", 0, 0, 1, 1, dot, false, 255},
        {u8"Z", 0, 1, 1, 1, dot, true, 0}
    };
    Names names[] = {{"Base", u"Base"}, {"Layer #2", u"墨\U0002000bX"}, {"", u""},
                     {"Off", u"Off"}, {"Z", u"Z"}};
    const Document doc{3, 2, layers};
    const auto bytes = write_psd(doc);
    const std::vector<Rgba8> expected = {
        {127,0,128,255}, {64,191,0,255}, {255,255,255,0},
        {170,170,255,85}, {127,127,127,128}, {10,20,30,255}
    };
    CHECK(inspect(doc, names, bytes) == expected);
    CHECK(top == original);
    layers[3].visible = true;
    const auto shown = write_psd(doc);
    CHECK(inspect(doc, names, shown)[0] == dot[0]);
    std::size_t changes = 0;
    for (std::size_t i = 0; i < bytes.size() - 24; ++i) {
        if (bytes[i] == shown[i]) continue;
        CHECK(bytes[i] == 2 && shown[i] == 0);
        ++changes;
    }
    CHECK(changes == 1);
    layers[3].visible = false;
    CHECK(write_psd(doc) == bytes);
    layers[3].pixels = std::span(corner).first(1);
    CHECK(inspect(doc, names, write_psd(doc)) == expected);
    std::swap(layers[0], layers[1]);
    std::swap(names[0], names[1]);
    names[0].legacy = "Layer #1";
    CHECK(inspect(doc, names, write_psd(doc))[0] == bottom[0]);
}

// A separate floating-point oracle for the normal, two-layer case.
Rgba8 reference(Rgba8 lower, Rgba8 upper, int opacity) {
    auto nearest = [](double x) {
        // Break exact half ties upward despite floating-point noise.
        return static_cast<Byte>(std::floor(x + 0.5 + 1e-10));
    };
    const double a = (upper.a / 255.0) * (opacity / 255.0);
    const double b = (lower.a / 255.0) * (1 - a);
    const Byte alpha = nearest((a + b) * 255);
    if (!alpha) return {255,255,255,0};
    auto color = [&](Byte bottom, Byte top) {
        const Byte straight = nearest((a * top + b * bottom) / (a + b));
        return nearest(straight * (alpha / 255.0) + (255 - alpha));
    };
    return {color(lower.r, upper.r), color(lower.g, upper.g), color(lower.b, upper.b), alpha};
}

void all_opacities() {
    std::array<Rgba8, 256> lower{}, upper{};
    for (std::size_t i = 0; i < upper.size(); ++i) {
        lower[i] = {11, 255, 0, static_cast<Byte>(i % 3 ? 37 * i : 0)};
        upper[i] = {253, 0, 255, static_cast<Byte>(i)};
    }
    Layer stack[] = {{u8"L", 0, 0, 256, 1, lower}, {u8"U", 0, 0, 256, 1, upper}};
    const Names names[] = {{"L", u"L"}, {"U", u"U"}};
    const Document doc{256, 1, stack};
    for (int opacity = 0; opacity <= 255; ++opacity) {
        stack[1].opacity = opacity;
        const auto merged = inspect(doc, names, write_psd(doc));
        for (std::size_t i = 0; i < merged.size(); ++i)
            CHECK(merged[i] == reference(lower[i], upper[i], opacity));
    }
}

void boundaries() {
    const Rgba8 pixel[] = {{12,34,56,255}};
    constexpr auto first = std::numeric_limits<std::int32_t>::min();
    constexpr auto last = std::numeric_limits<std::int32_t>::max();
    const std::u8string ascii(255, u8'A');
    const auto wide = std::u8string(253, u8'H') + u8"\U0010ffff";
    const std::string legacy1(255, 'A');
    const std::u16string utf1(255, u'A'), utf2 = std::u16string(253, u'H') + u"\U0010ffff";
    const Layer offscreen[] = {
        {ascii, first, first, 1, 1, pixel}, {wide, last - 1, last - 1, 1, 1, pixel},
        {u8"Layer #2", -1, 0, 1, 1, pixel}, {u8"水", 0, -1, 1, 1, pixel}
    };
    const Names names[] = {{legacy1, utf1}, {"Layer #2", utf2},
                           {"Layer #3", u"Layer #2"}, {"Layer #4", u"水"}};
    for (const Document doc : {Document{30000, 1, offscreen}, Document{1, 30000, offscreen}}) {
        const auto preview = inspect(doc, names, write_psd(doc));
        CHECK(std::ranges::all_of(preview, [](Rgba8 p) { return p == Rgba8{255,255,255,0}; }));
    }

    // Lengths over 16 bits, negative offset and odd scanlines.
    std::vector<Rgba8> plane(257 * 257);
    for (std::size_t i = 0; i < plane.size(); ++i)
        plane[i] = {static_cast<Byte>(i), static_cast<Byte>(i / 257), 17, 255};
    const Layer large[] = {{u8"XY", 0, -128, 257, 257, plane}};
    const Names xy[] = {{"XY", u"XY"}};
    const Document doc{257, 129, large};
    const auto preview = inspect(doc, xy, write_psd(doc));
    CHECK(std::ranges::equal(preview, std::span(plane).subspan(257 * 128)));

    const std::vector<Layer> many(32767, Layer{u8"X", 0, 0, 1, 1, pixel});
    const std::vector<Names> labels(many.size(), Names{"X", u"X"});
    const Document limit{1, 1, many};
    CHECK(inspect(limit, labels, write_psd(limit))[0] == pixel[0]);
}

void exceeds_limit(Document doc, std::size_t budget = default_byte_limit) {
    try { (void)write_psd(doc, budget); }
    catch (const std::length_error&) { return; }
    CHECK(false);
}

void rejection() {
    const Rgba8 pixel[] = {{7,8,9,10}};
    const Layer valid{u8"A", 0, 0, 1, 1, pixel};
    const Layer single[] = {valid};
    CHECK(rejects([] { (void)write_psd({1, 1, {}}); }));
    const std::vector<Layer> too_many(32768, valid);
    CHECK(rejects([&] { (void)write_psd({1, 1, too_many}); }));
    auto invalid = [&](Layer bad) {
        const Layer stack[] = {valid, bad};
        CHECK(rejects([&] { (void)write_psd({1, 1, stack}); }));
    };
    for (int n : {-1, 0, 30001, std::numeric_limits<int>::max()}) {
        CHECK(rejects([&] { (void)write_psd({n, 1, single}); }));
        CHECK(rejects([&] { (void)write_psd({1, n, single}); }));
        invalid({u8"A", 0, 0, n, 1, pixel});
        invalid({u8"A", 0, 0, 1, n, pixel});
    }
    invalid({u8"A", 0, 0, 1, 1, {}});
    invalid({u8"A", 0, 0, 2, 1, pixel});
    const Rgba8 surplus[2]{};
    invalid({u8"A", 0, 0, 1, 1, surplus});
    constexpr auto last = std::numeric_limits<std::int32_t>::max();
    invalid({u8"A", last, 0, 1, 1, pixel});
    invalid({u8"A", 0, last, 1, 1, pixel});
    for (int opacity : {-1, 256, 65535}) invalid({u8"A", 0, 0, 1, 1, pixel, false, opacity});
    for (auto mode : {BlendMode::Multiply, BlendMode::Screen, static_cast<BlendMode>(99)})
        invalid({u8"A", 0, 0, 1, 1, pixel, false, 255, mode});
    invalid({u8"A", 0, 0, 1, 1, pixel, true, 255, BlendMode::Normal, true});
    invalid({u8"A", 0, 0, 1, 1, pixel, true, 255, BlendMode::Normal, false, true});
    // Numeric code units keep deliberately malformed UTF-8 byte-exact on MSVC.
    const std::u8string malformed[] = {
        {0x80}, {0xc0,0xaf}, {0xc2}, {0xe1,0x21}, {0xe0,0x80,0x81},
        {0xed,0xa0,0x80}, {0xf0,0x8f,0xbf,0xbf}, {0xf4,0x90,0x80,0x80}, {0xff}
    };
    CHECK(malformed[0].size()==1 && malformed[0][0]==0x80);
    for (const auto& text : malformed)
        invalid({text, 0, 0, 1, 1, pixel});
    invalid({std::u8string_view(u8"A\0B", 3), 0, 0, 1, 1, pixel});
    invalid({std::u8string(256, u8'X'), 0, 0, 1, 1, pixel});
    invalid({std::u8string(254, u8'X') + u8"\U00010000", 0, 0, 1, 1, pixel});
    exceeds_limit({1, 1, single}, 0);
    exceeds_limit({1, 1, single}, 155);
    exceeds_limit({8192, 8192, single}); // preview alone consumes the default budget
    exceeds_limit({30000, 30000, single}, std::numeric_limits<std::size_t>::max());
    const std::vector<Rgba8> tile(512 * 512);
    const std::vector<Layer> repeated(2048, Layer{u8"A", 0, 0, 512, 512, tile});
    exceeds_limit({1, 1, repeated}, max_file_bytes);
}

void set_be(File& bytes, std::size_t at, std::size_t value, unsigned width = 4) {
    while (width) {
        bytes.at(at + --width) = static_cast<Byte>(value);
        value >>= 8;
    }
    CHECK(value == 0);
}

void append(File& bytes, std::size_t value, unsigned width = 4) {
    const auto at = bytes.size();
    bytes.resize(at + width);
    set_be(bytes, at, value, width);
}

std::size_t size_at(const File& bytes, std::size_t at) {
    return Reader{std::span(bytes).subspan(at)}.read(4);
}

// Independent single-record fixture. Supply individual channel streams and
// a composite stream including their compression words. No production encoder.
struct Field {
    int id;
    File stream;
};

File fixture(unsigned width, unsigned height, const std::vector<Field>& fields,
             const File& preview, bool alpha = false, unsigned planes = 3,
             const File& tags = {}) {
    File file{'8','B','P','S',0,1,0,0,0,0,0,0};
    append(file, planes, 2);
    append(file, height);
    append(file, width);
    file.insert(file.end(), {0,8,0,3});
    file.resize(42); // no color data or resources, reserve nested lengths
    append(file, alpha ? 65535 : 1, 2);
    file.resize(52); // top and left
    append(file, height);
    append(file, width);
    append(file, fields.size(), 2);
    for (const auto& field : fields) {
        append(file, static_cast<std::uint16_t>(field.id), 2);
        append(file, field.stream.size());
    }
    file.insert(file.end(), {'8','B','I','M','n','o','r','m',255,0,0,0});
    append(file, 12 + tags.size());
    file.insert(file.end(), {0,0,0,0,0,0,0,0,1,'X',0,0});
    file.insert(file.end(), tags.begin(), tags.end());
    for (const auto& field : fields)
        file.insert(file.end(), field.stream.begin(), field.stream.end());
    if (file.size() % 2) file.push_back(0);
    set_be(file, 38, file.size() - 42);
    append(file, 0); // global mask
    set_be(file, 34, file.size() - 38);
    file.insert(file.end(), preview.begin(), preview.end());
    return file;
}

File packed(std::vector<File> rows) {
    File data{0,1};
    for (const auto& row : rows) append(data, row.size(), 2);
    for (const auto& row : rows) data.insert(data.end(), row.begin(), row.end());
    return data;
}

void check_truncation(const File& file) {
    for (std::size_t i = 0; i < file.size(); ++i)
        CHECK(rejects([&] { (void)read_psd(std::span(file).first(i)); }));
    auto suffix = file;
    suffix.push_back(128);
    CHECK(rejects([&] { (void)read_psd(suffix); }));
}

void packbits_rows() {
    const Rgba8 expected[] = {{128,128,128,255}, {9,11,15,255}, {31,65,77,255}, {31,65,77,255}};
    const Layer layer[] = {{u8"X",0,0,2,2,expected}};
    const auto raw = read_psd(write_psd({2,2,layer}));
    for (bool noop : {false, true}) {
        auto run = [=](Byte v) { return noop ? File{255,v,128} : File{255,v}; };
        const auto red = packed({{1,128,9},run(31)});
        const auto green = packed({{1,128,11},run(65)});
        const auto blue = packed({{1,128,15},run(77)});
        const auto merged = packed({{1,128,9},run(31),{1,128,11},run(65),{1,128,15},run(77)});
        const auto file = fixture(2,2,{{2,blue},{0,red},{1,green}},merged);
        CHECK(size_at(file, 64) == (noop ? 12 : 11));
        const auto opened = read_psd(file);
        CHECK(!opened.has_merged_alpha());
        check_layers({2,2,layer}, opened);
        CHECK(compare_previews(raw, opened) == Difference{4});
        CHECK(std::ranges::equal(opened.original_bytes(), file));
        const auto edited = read_psd(replace_layer_pixels(opened, 1, expected));
        CHECK(edited.layers()[0].file_id == 1 && compare_previews(raw, edited) == Difference{4});
        check_truncation(file);

        const auto preview = 38 + size_at(file, 34);
        CHECK(preview == (noop ? 148 : 146));
        auto bad = [&](std::size_t at, Byte v) {
            auto copy = file;
            copy.at(at) = v;
            CHECK(rejects([&] { (void)read_psd(copy); }));
        };
        // Data begins at 108, two lengths per layer plane, six for composite.
        for (auto start : {std::size_t{108}, preview}) {
            const auto row = start + (start == 108 ? 6 : 14);
            auto crossed = file;
            ++crossed[start + 3];
            --crossed[start + 5]; // unchanged sum, packets cross the row boundary
            CHECK(rejects([&] { (void)read_psd(crossed); }));
            bad(start + 1, 2);   // ZIP
            bad(start + 2, 255); // row beyond section
            bad(start + 3, 0);   // empty row
            bad(row, 2);         // too many literals
            bad(row + 3, 254);   // repeat past width
            bad(row + 3, 128);   // incomplete literal after no-op
            if (noop) bad(row + 5, 0); // non-no-op after width reached
        }
        bad(67, static_cast<Byte>(red.size() + 1));
        bad(67, static_cast<Byte>(red.size() - 1));
        if (!noop) bad(preview - 5, 1); // only layer info has an alignment byte
    }

    // Max literal and repeat runs, a one-byte tail, mixed per-channel
    // compression, and independently raw or compressed composite.
    File row{128,127}, raw_plane{0,0}, alpha{0,0};
    std::vector<Rgba8> pixels;
    for (unsigned i = 0; i < 257; ++i) {
        Byte v = static_cast<Byte>(i < 128 ? i : i < 256 ? 91 : 7);
        if (i < 128) row.push_back(v);
        raw_plane.push_back(v);
        alpha.push_back(255);
        pixels.push_back({v,v,v,255});
    }
    row.insert(row.end(), {129,91,0,7,128});
    const auto compressed = packed({row});
    File flat{0,0};
    for (const auto& p : {raw_plane,raw_plane,raw_plane,alpha})
        flat.insert(flat.end(), p.begin() + 2, p.end());
    const Layer odd[] = {{u8"X",0,0,257,1,pixels}};
    const auto rle = packed({row,row,row,{129,255,129,255,0,255}});
    for (const auto& composite : {flat, rle}) {
        const auto mixed = fixture(257,1,{{1,raw_plane},{2,compressed},{-1,alpha},{0,compressed}},
                                   composite,true,4);
        const auto decoded = read_psd(mixed);
        check_layers({257,1,odd}, decoded);
        CHECK(std::ranges::equal(decoded.preview(), pixels));
    }
    // Exercise every control, including an unsigned 16-bit maximum row length.
    for (unsigned control = 0; control < 256; ++control) {
        const auto n = control < 128 ? control + 1 : control == 128 ? 1u : 257 - control;
        File packet(control == 128 ? 65533 : 1,static_cast<Byte>(control));
        if (control == 128) packet.push_back(0);
        packet.insert(packet.end(),control < 128 ? n : 1,128);
        const auto stream = packed({packet});
        const auto file = fixture(n,1,{{2,stream},{1,stream},{0,stream}},packed({packet,packet,packet}));
        const auto doc = read_psd(file,{file.size(),8*n,1});
        CHECK(doc.can_rewrite() && doc.preview().size() == n);
        for (auto p : doc.preview()) CHECK(p == Rgba8{128,128,128,255});
        CHECK(std::ranges::equal(doc.layers()[0].pixels,doc.preview()));
    }
}

// Repackage writer output into literal-only scanlines. Lengths in different
// layer records and the aggregate preview table are intentionally independent.
File pack_writer_output(const File& raw) {
    File file;
    Reader header{raw};
    header.take(14);
    const auto height = header.read(4), width = header.read(4);
    header.take(20);
    const auto count = 65536u - header.read(2);
    const auto records = raw.size() - header.rest.size();
    auto at = records;
    for (unsigned i = 0; i < count; ++i) at += 58 + size_at(raw, at + 54);
    file.assign(raw.data(), raw.data() + at);
    Reader data{std::span(raw).subspan(at)};
    auto encode = [&](std::size_t w, std::size_t h) {
        CHECK(data.read(2) == 0);
        std::vector<File> rows(h);
        for (auto& row : rows) {
            auto src = data.take(w);
            while (!src.empty()) {
                const auto p = src.first(std::min<std::size_t>(128, src.size()));
                row.push_back(static_cast<Byte>(p.size() - 1));
                row.insert(row.end(), p.begin(), p.end());
                src = src.subspan(p.size());
            }
        }
        auto stream = packed(rows);
        file.insert(file.end(), stream.begin(), stream.end());
        return stream.size();
    };
    at = records;
    for (unsigned i = 0; i < count; ++i) {
        Reader bounds{std::span(raw).subspan(at)};
        const auto y = bounds.coord(), x = bounds.coord();
        const auto h = static_cast<unsigned>(bounds.coord() - y);
        const auto w = static_cast<unsigned>(bounds.coord() - x);
        for (unsigned c = 0; c < 4; ++c) set_be(file, at + 20 + c * 6, encode(w,h));
        at += 58 + size_at(raw, at + 54);
    }
    set_be(file,38,file.size() - 42);
    CHECK(data.read(4) == 0);
    append(file,0);
    set_be(file,34,file.size() - 38);
    encode(width,4 * height);
    data.done();
    return file;
}

void editable_separation() {
    std::vector<Rgba8> paint(257 * 129, {17,21,39,85});
    paint.front() = {3,17,41,0};
    paint.back() = {7,43,159,255};
    const Rgba8 ink[] = {{0,0,0,255},{2,1,3,128},{6,5,4,0}};
    Layer stack[] = {{u8"同名",0,0,257,129,paint}, {u8"同名",-1,0,3,1,ink,true,129},
                     {u8"同名",0,0,257,129,paint,false,31}};
    stack[0].id = 57;
    stack[1].id = 0xffff'ffffu;
    stack[2].id = 2;
    const Document original{257,129,stack};
    const auto raw = write_psd(original);
    const auto compressed = pack_writer_output(raw);
    auto changed = paint;
    changed[64 * 257 + 128] = {241,12,71,199};
    for (const auto* file : {&raw, &compressed}) {
        const auto source = read_psd(*file);
        check_layers(original, source);
        CHECK(source.layers()[0].pixels.data() != source.layers()[2].pixels.data());
        const auto result = replace_layer_pixels(source,57,changed);
        CHECK(result == replace_layer_pixels(source,57,changed));
        const auto edited = read_psd(result);
        CHECK(compare_previews(source,edited).different == 1);
        CHECK(edited.layers()[1] == source.layers()[1] && edited.layers()[2] == source.layers()[2]);
        CHECK(std::ranges::equal(edited.layers()[0].pixels,changed));
        CHECK(replace_layer_pixels(edited,57,paint) == raw);
        check_layers(original,source);
        CHECK(std::ranges::equal(source.original_bytes(),*file));
        CHECK(rejects([&] { (void)replace_layer_pixels(source,57,ink); }));
        CHECK(rejects([&] { (void)replace_layer_pixels(source,3,paint); }));
        CHECK(rejects([&] { (void)replace_layer_pixels(source,0x1'0000'0039ull,paint); }));
    }
    std::swap(stack[0],stack[2]);
    const auto reordered = read_psd(write_psd(original));
    check_layers(original,reordered);
    CHECK(reordered.layers()[2].id == 57 && reordered.layers()[0].id == 2);
    const auto edited = read_psd(replace_layer_pixels(reordered,57,changed));
    CHECK(edited.layers()[0] == reordered.layers()[0]);
    CHECK(std::ranges::equal(edited.layers()[2].pixels,changed));
    stack[0].id = stack[2].id;
    CHECK(rejects([&] { (void)write_psd(original); }));
    stack[0].id += 1ull << 32;
    CHECK(rejects([&] { (void)write_psd(original); }));
}

void original_only(const File& file, Warning expected) {
    auto buffer = file;
    const auto source = read_psd(buffer);
    std::fill(buffer.begin(),buffer.end(),0); // caller's storage is independent
    CHECK(!source.can_rewrite());
    CHECK(std::ranges::find(source.warnings(),expected) != source.warnings().end());
    for (const auto warning : source.warnings()) {
        CHECK(!warning.message().empty());
        CHECK(warning.layer <= source.layers().size());
    }
    const auto& first = source.layers().front();
    auto change = first.pixels;
    change[0].b ^= 1;
    CHECK(rejects([&] { (void)replace_layer_pixels(source,first.id,change); }));
    CHECK(std::ranges::equal(source.original_bytes(),file));
}

void conflicting_ids() {
    const Rgba8 dot[] = {{1,2,3,4}};
    std::vector<Layer> stack(5,Layer{u8"重複",0,0,1,1,dot});
    stack[1].id = 7;
    stack[2].id = 8;
    stack[3].id = 9;
    stack[4].id = 1;
    auto file = write_psd({1,1,stack});
    const auto valid = read_psd(file);
    check_layers({1,1,stack},valid);
    CHECK(valid.layers()[0].id == 2);
    std::size_t start = 44;
    for (int i = 0; i < 5; ++i) {
        start += 58 + size_at(file,start + 54);
        if (i == 2 || i == 3) set_be(file,start - 4,i == 2 ? 7 : 0);
    }
    const auto result = read_psd(file);
    CHECK(result.warnings().size() == 3);
    const unsigned ids[] = {2,3,4,5,1};
    for (std::size_t i = 0; i < 5; ++i) CHECK(result.layers()[i].id == ids[i]);
    CHECK(result.layers()[1].file_id == 7 && result.layers()[2].file_id == 7);
    original_only(file,{WarningCode::InvalidId,2,7});
    original_only(file,{WarningCode::InvalidId,3,7});
    original_only(file,{WarningCode::InvalidId,4,0});
}

void matte_and_transparency() {
    const Rgba8 pixels[] = {{21,90,198,0},{21,90,198,85},{21,90,198,255}};
    const Layer layer[] = {{u8"縁",0,0,3,1,pixels}};
    auto bytes = write_psd({3,1,layer});
    const auto base = read_psd(bytes);
    const Rgba8 stored[] = {{255,255,255,0},{177,200,236,85},{21,90,198,255}};
    CHECK(std::ranges::equal(base.preview(),stored));
    CHECK(std::ranges::equal(base.layers()[0].pixels,pixels));
    for (unsigned i = 0; i < 3; ++i) {
        const auto p = base.layers()[0].pixels[i];
        for (auto c : {&Rgba8::r,&Rgba8::g,&Rgba8::b}) {
            const auto black = (p.*c * p.a + 127) / 255;
            CHECK(base.preview()[i].*c - (255 - p.a) == black);
        }
    }
    // Change only merged RGB to straight color. Do not remove a guessed
    // matte or lose hidden color from the layer on inspection.
    auto offset = bytes.size() - 12;
    for (const auto c : {&Rgba8::r,&Rgba8::g,&Rgba8::b})
        for (const auto p : pixels) bytes[offset++] = p.*c;
    const auto straight = read_psd(bytes);
    CHECK(std::ranges::equal(straight.preview(),pixels));
    CHECK(straight.layers()[0] == base.layers()[0]);
    CHECK(compare_previews(base,straight) == Difference{3,2,2,760,234,0,0});
    CHECK(compare_previews(straight,base,156) == Difference{3,2,1,760,234,0,0});
    CHECK(compare_previews(straight,base,234) == Difference{3,2,0,760,234});
    original_only(bytes,{WarningCode::PreviewMismatch});
    const auto different_shape = read_psd(write_psd({1,3,layer}));
    CHECK(rejects([&] { (void)compare_previews(base,different_shape); }));
}

void compatibility_warnings() {
    const Rgba8 edge[] = {{49,5,11,0},{49,5,11,95},{49,5,11,255}};
    const Rgba8 tint[] = {{6,11,241,255},{6,11,241,255},{6,11,241,255}};
    const Layer stack[] = {{u8"縁",0,0,3,1,edge},{u8"色",0,0,3,1,tint}};
    const auto normal = write_psd({3,1,stack});
    const auto second = 44 + 58 + size_at(normal,44 + 54);
    auto file = normal;
    file[second + 51] = 1;
    const auto clipped = read_psd(file);
    CHECK(clipped.layers()[1].name == u8"色");
    CHECK(compare_previews(read_psd(normal),clipped) == Difference{3});
    original_only(file,{WarningCode::Clipping,2,1});
    file[file.size() - 11] = 1; // also change one stored red sample
    CHECK(compare_previews(clipped,read_psd(file)) == Difference{3,1,1,5,5,1,0});
    original_only(file,{WarningCode::Clipping,2,1});
    file = normal;
    set_be(file,second + 46,0x6d756c20); // mul
    original_only(file,{WarningCode::BlendMode,2,0x6d756c20});
    file = normal;
    file[second + 52] = 3;
    original_only(file,{WarningCode::LayerFlags,2,3});
    file = normal;
    set_be(file,42,2,2);
    CHECK(!read_psd(file).has_merged_alpha());
    original_only(file,{WarningCode::ExtraChannel,0,3});
    file = normal;
    file[normal.size() - 12] = 255;
    original_only(file,{WarningCode::PreviewMismatch});

    for (bool mask : {true,false}) {
        file = normal;
        const auto len = mask ? 20u : 8u;
        const auto at = second + (mask ? 58u : 62u);
        file.insert(file.begin() + static_cast<std::ptrdiff_t>(at + 4),len,0);
        set_be(file,at,len);
        for (std::size_t position : std::array<std::size_t,3>{34,38,second + 54})
            set_be(file,position,size_at(file,position) + len);
        original_only(file,{mask ? WarningCode::Mask : WarningCode::BlendRanges,2});
    }
    const File tag{'8','B','I','M','l','e','v','l',0,0,0,2,0,1};
    const File red{0,0,7}, green{0,0,12}, blue{0,0,19}, rgb{0,0,7,12,19};
    const std::vector<Field> fields{{1,green},{2,blue},{0,red}};
    original_only(fixture(1,1,fields,rgb,false,3,tag),{WarningCode::LayerTag,1,0x6c65766c});
    auto unknown = tag;
    set_be(unknown,4,0x58616263);
    original_only(fixture(1,1,fields,rgb,false,3,unknown),{WarningCode::LayerTag,1,0x58616263});
    auto mask_fields = fields;
    mask_fields.push_back({-2,blue});
    original_only(fixture(1,1,mask_fields,rgb),{WarningCode::Mask,1,65534});
    mask_fields.back().id = 3;
    original_only(fixture(1,1,mask_fields,rgb),{WarningCode::ExtraChannel,1,3});
    original_only(fixture(1,1,fields,{0,0,7,12,19,0},false,4),
                  {WarningCode::ExtraChannel,0,3});
    file = fixture(1,1,fields,rgb);
    file[105] = 255;
    original_only(file,{WarningCode::LegacyName,1});
    file = normal;
    file[111] = 'Q'; // legacy name differs while the unicode name stays intact
    original_only(file,{WarningCode::LegacyName,1});

    file = normal;
    const auto end = 38 + size_at(file,34);
    file.insert(file.begin() + static_cast<std::ptrdiff_t>(end),unknown.begin(),unknown.end());
    set_be(file,34,size_at(file,34) + unknown.size());
    original_only(file,{WarningCode::GlobalTag,0,0x58616263});
    file = normal;
    file.insert(file.begin() + static_cast<std::ptrdiff_t>(end),14,0);
    set_be(file,end - 4,14);
    set_be(file,34,size_at(file,34) + 14);
    original_only(file,{WarningCode::GlobalMask});
    file = normal;
    file.insert(file.begin() + 34,{'8','B','I','M',4,15,0,0,0,0,0,1,43,0});
    set_be(file,30,14);
    original_only(file,{WarningCode::ImageResource,0,1039});
    CHECK(read_psd(file).warnings()[0].message().find(u8"ICC") != std::u8string_view::npos);
    file = normal;
    file.insert(file.begin() + 30,{2,3});
    set_be(file,26,2);
    original_only(file,{WarningCode::ColorData});
}

template<class F>
void limit_error(F call) {
    try { call(); }
    catch (const std::length_error&) { return; }
    CHECK(false);
}

void bounded_input() {
    const Rgba8 dot[] = {{13,27,211,1}};
    const Layer one[] = {{u8"A",0,0,1,1,dot}};
    const auto raw = write_psd({1,1,one});
    check_truncation(raw);
    auto current = read_psd(raw);
    auto corrupt = [&](std::size_t at, std::size_t value, unsigned n = 4) {
        auto file = raw;
        set_be(file,at,value,n);
        CHECK(rejects([&] { current = read_psd(file); }));
        CHECK(std::ranges::equal(current.original_bytes(),raw));
    };
    constexpr unsigned offsets[] = {0,14,18,26,30,34,38,52,56,64,70,76,82,86,98,102,106,114,122,126,146};
    for (auto pos : offsets)
        corrupt(pos,0xffff'ffffu);
    for (auto pos : std::to_array<unsigned>({34,38,64,70,76,82,98,122})) {
        corrupt(pos,size_at(raw,pos) - 1);
        corrupt(pos,size_at(raw,pos) + 1);
    }
    for (auto pos : std::to_array<unsigned>({4,6,12,22,24,42,60,62,68,74,97,110,132,134,150}))
        corrupt(pos,0xabcd,2);
    corrupt(4,2,2);   // PSB
    corrupt(12,3,2);  // negative layer count needs merged alpha
    corrupt(22,16,2);
    corrupt(24,4,2);  // CMYK
    corrupt(42,0,2);
    corrupt(42,32768,2);
    corrupt(44,0x8000'0000u); // rectangle difference exceeds INT32_MAX
    corrupt(56,0);
    corrupt(68,1,2);          // duplicate green, missing red
    for (unsigned unit : {0u,0xd800u,0xdfffu}) corrupt(130,unit,2);
    const File zero{0,0,0};
    const File rgb{0,0,0,0,0};
    for (const auto& row : std::vector<File>{{128},{255},{0},{1,29},{128,128,128}}) {
        const auto file = fixture(1,1,{{0,packed({row})},{1,zero},{2,zero}},rgb);
        CHECK(rejects([&] { (void)read_psd(file); }));
    }

    const Layer hidden[] = {one[0],{u8"B",-13,0,1,1,dot,false}};
    const auto file = pack_writer_output(write_psd({1,1,hidden}));
    check_layers({1,1,hidden},read_psd(file,{file.size(),12,2}));
    limit_error([&] { (void)read_psd(file,{file.size()-1,12,2}); });
    limit_error([&] { (void)read_psd(file,{file.size(),11,2}); });
    limit_error([&] { (void)read_psd(file,{file.size(),12,1}); });
    limit_error([&] { (void)replace_layer_pixels(current,1,dot,raw.size()); });
    auto huge = raw;
    set_be(huge,52,30000);
    set_be(huge,56,30000);
    limit_error([&] { (void)read_psd(huge,{raw.size(),std::numeric_limits<std::size_t>::max()}); });
    set_be(huge,14,30000);
    set_be(huge,18,30000);
    limit_error([&] { (void)read_psd(huge); });

    std::stop_source stop;
    stop.request_stop();
    try {
        current = read_psd(file,{},stop.get_token());
        CHECK(false);
    } catch (const std::system_error& error) {
        CHECK(error.code() == std::errc::operation_canceled);
    }
    CHECK(std::ranges::equal(current.original_bytes(),raw));
    CHECK(read_psd(file).can_rewrite());
}

void operation_parity() {
    const auto catalog = operations();
    CHECK(catalog.size() == 4);
    for (const auto& op : catalog) {
        CHECK(op.version == 1 && op.snapshot_only && op.replayable);
        CHECK(!op.changes_history && !op.requires_device && op.permission == "read_supplied_data");
        CHECK(!op.requires_ja.empty() && !op.recovery_ja.empty());
        CHECK(!op.purpose.empty() && !op.inputs.empty() && !op.result_type.empty());
        CHECK(!op.outputs.empty() && !op.errors.empty() && !op.example.empty());
        CHECK(op.cancellable == (op.id == "psd.read"));
        CHECK(std::ranges::count(catalog,op.id,&Operation::id) == 1);
        for (const auto& arg : op.inputs) {
            CHECK(!arg.path.empty() && !arg.type.empty() && arg.minimum <= arg.maximum);
            CHECK(std::ranges::count(op.inputs,arg.path,&FieldSpec::path) == 1);
        }
    }
    auto invoke = [&](std::string_view name, const Request& request) {
        const auto op = std::ranges::find(catalog,name,&Operation::id);
        CHECK(op != catalog.end());
        return execute(op->id,op->version,request);
    };
    const Rgba8 original[] = {{20,35,71,255},{255,0,0,0}};
    const Rgba8 paint[] = {{20,37,71,255},{255,0,0,0}};
    Layer layer[] = {{u8"色",0,0,2,1,original}};
    layer[0].id = 7;
    const Document document{2,1,layer};
    const auto bytes = std::get<File>(invoke("psd.write",WriteRequest{document}));
    CHECK(bytes == write_psd(document));
    const auto source = std::get<ImportedPsd>(invoke("psd.read",ReadRequest{bytes}));
    check_layers(document,source);
    CHECK(std::ranges::equal(source.original_bytes(),bytes));
    const Request action = ReplaceRequest{source,7,paint};
    const auto out = std::get<File>(invoke("psd.replace_layer_pixels",action));
    CHECK(out == replace_layer_pixels(source,7,paint));
    CHECK(out == std::get<File>(invoke("psd.replace_layer_pixels",action)));
    const auto edited = read_psd(out);
    const auto diff = std::get<Difference>(invoke("psd.compare_previews",CompareRequest{source,edited,1}));
    CHECK(diff == compare_previews(source,edited,1));
    CHECK(diff == Difference{2,1,1,2,2,0,0});
    CHECK(std::ranges::equal(source.layers()[0].pixels,original));
    auto changed = pack_writer_output(bytes);
    changed.back() ^= 1;
    const auto direct = read_psd(changed);
    const auto warned = std::get<ImportedPsd>(invoke("psd.read",ReadRequest{changed}));
    CHECK(!warned.can_rewrite() && std::ranges::equal(direct.warnings(),warned.warnings()));
    CHECK(std::ranges::equal(direct.layers(),warned.layers()));
    CHECK(std::ranges::equal(direct.preview(),warned.preview()));
    CHECK(rejects([&] { (void)invoke("psd.replace_layer_pixels",ReplaceRequest{warned,7,paint}); }));
    CHECK(rejects([&] { (void)replace_layer_pixels(direct,7,paint); }));
    CHECK(rejects([&] { (void)execute("psd.replace_layer_pixels",2,action); }));
    CHECK(rejects([&] { (void)execute("psd.write",1,action); }));
    CHECK(rejects([&] { (void)execute("psd.unknown",1,action); }));
    for (int t : {-1,256}) {
        CHECK(rejects([&] { (void)invoke("psd.compare_previews",CompareRequest{source,edited,t}); }));
        CHECK(rejects([&] { (void)compare_previews(source,edited,t); }));
    }
    limit_error([&] { (void)invoke("psd.read",ReadRequest{bytes,{bytes.size(),15,1}}); });
    limit_error([&] { (void)invoke("psd.write",WriteRequest{document,bytes.size()-1}); });
}

} // namespace

int main() try {
    golden_file();
    layered_file();
    all_opacities();
    boundaries();
    rejection();
    packbits_rows();
    editable_separation();
    conflicting_ids();
    matte_and_transparency();
    compatibility_warnings();
    bounded_input();
    operation_parity();
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "%s\n", error.what());
    return 1;
}
