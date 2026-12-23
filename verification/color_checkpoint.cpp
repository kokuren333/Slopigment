// SPDX-License-Identifier: Apache-2.0
#include "modules/core/checkpoint.hpp"
#include "test_support.hpp"
#include <array>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <type_traits>

using namespace slopigment;
using namespace slopigment::studio;
using namespace slopigment::studio::core;
namespace fs = std::filesystem;

constexpr LayerId bg = 11, middle = 22, control = 7;
constexpr int width = 133, height = 67;
constexpr color::Rgba16 pigment{11000, 14000, 19000, 24000};

static void dot(Document& doc, int x, int y, Brush brush = {}, BrushPaint paint = {}) {
    const auto target = doc.target();
    CHECK(doc.ink(target, {Event::Begin, 1, {x, y, 65535, true}}, brush, paint).verdict
          == Verdict::Ready);
    const auto end = doc.ink(target, {Event::End, 1, {}});
    CHECK(end.verdict == Verdict::Ready && end.committed);
}

static void inspect(const Document& doc, std::uint64_t id, std::uint64_t revision) {
    const auto& layers = doc.layers();
    CHECK(doc.target() == (Target{id, revision, middle}));
    CHECK(layers.layer_count() == 4 && layers.width() == width && layers.height() == height);
    CHECK(layers.selected_id() == middle && layers.last_layer_id() == 30 && doc.dpi() == 320);
    CHECK(layers.layer_at(0).id == LayerModel::paper_id);
    CHECK(layers.layer_at(1).id == bg && layers.layer_at(1).visible && doc.locked(bg));
    CHECK(layers.layer_at(2).id == middle && layers.layer_at(2).visible && !doc.locked(middle));
    CHECK(layers.layer_at(3).id == control && !layers.layer_at(3).visible && doc.locked(control));
    CHECK(layers.name(bg) == "背景" && layers.name(middle) == "中割り・色" &&
          layers.name(control) == "対照");
    CHECK(layers.layer_at(1).opacity == 33000 && layers.layer_at(2).opacity == 60311 &&
          layers.layer_at(3).opacity == 61111);
    CHECK(doc.layer_pixels(bg).pixel(130, 65) == (color::Rgba16{0, 0, 0, 12345}));
    CHECK(doc.layer_pixels(control).pixel(4, 4) == (color::Rgba16{0, 0, 0, 54321}));
    const auto p = doc.layer_pixels(middle);
    CHECK(p.is_color() && p.color_tile_count() == 2);
    CHECK(p.pixel(10, 10) == color::Rgba16{});
    CHECK(p.pixel(71, 29) == pigment);
    CHECK(p.pixel(131, 65) == (color::Rgba16{0, 0, 0, 45678}));
    bool empty_override = false, fallback = false, color = false;
    p.visit_storage([&](int x, int y, const auto& tile) {
        if constexpr (std::is_same_v<std::remove_cvref_t<decltype(tile)>, Canvas::Tile>) {
            CHECK(x == 2 && y == 1 && tile[67] == 45678 && !fallback);
            fallback = true;
        } else {
            if (x == 0 && y == 0) {
                CHECK(!empty_override);
                for (auto px : tile) CHECK(px == color::Rgba16{});
                empty_override = true;
            } else {
                CHECK(x == 1 && y == 0 && !color);
                color = true;
            }
        }
    });
    CHECK(empty_override && fallback && color);
}

static std::vector<std::uint8_t> get(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    CHECK(file.good());
    return {std::istreambuf_iterator<char>(file), {}};
}

template<class E, class F> static void rejects(F call) {
    try { call(); } catch (const E&) { return; }
    CHECK(false);
}

static void produce(const fs::path& dir) {
    const std::array<LayerModel::InitialLayer, 3> layers{{
        {{bg, true, 33000}, "背景"}, {{middle, true, 60311}, "中割り・色"},
        {{control, false, 61111}, "対照"}}};
    RasterSnapshot snapshot(width, height, layers, middle, 30, 320, 9);
    Canvas::Tile tile{};
    tile[66] = 12345;
    snapshot.insert_tile(bg, 2, 1, tile);
    tile = {}; tile[4*64+4] = 54321;
    snapshot.insert_tile(control, 0, 0, tile);
    tile = {}; tile[67] = 45678;
    snapshot.insert_tile(middle, 2, 1, tile);
    tile = {}; tile[10*64+10] = 65535;
    snapshot.insert_tile(middle, 0, 0, tile);
    snapshot.lock_layer(bg);
    snapshot.lock_layer(control);
    Document doc(100, std::move(snapshot));
    BrushPaint paint;
    paint.foreground = pigment;
    dot(doc, 71, 29, {2, 1, false, TipShape::Flat}, paint);
    dot(doc, 10, 10, {1, 1, true}); // RGBA override fully clears latent black pixel
    inspect(doc, 100, 11);
    fs::create_directories(dir);
    const auto path = dir / "original.slcr";
    checkpoint::save(doc, path);

    // Validation failure while a stroke is pending must not clobber saved bytes.
    const auto old = get(path);
    CHECK(old == checkpoint::encode(doc));
    const auto before = doc.target();
    CHECK(doc.ink(before, {Event::Begin, 2, {76, 29, 32768, true}}, {}, paint).verdict
          == Verdict::Ready);
    rejects<std::logic_error>([&] { checkpoint::save(doc, path); });
    CHECK(get(path) == old);
    CHECK(doc.ink(before, {Event::Cancel, 2, {}}).verdict == Verdict::Ready);

    // Replacement failure after staging leaves destination and staging clean.
    const auto blocked = dir / "blocked.slcr";
    fs::create_directories(blocked);
    const auto marker = blocked / "keep";
    std::ofstream(marker) << "keep";
    rejects<fs::filesystem_error>([&] { checkpoint::save(doc, blocked); });
    CHECK(get(marker) == (std::vector<std::uint8_t>{'k','e','e','p'}));
    for (const auto& entry : fs::directory_iterator(dir))
        CHECK(!entry.path().filename().string().starts_with(".slcr-stage-"));
    fs::remove(marker); fs::remove(blocked);
    std::cout << "Process 1: three populated native layer storages, including transparent override.\n";
}

static void reopen(const fs::path& dir) {
    const auto original = dir / "original.slcr";
    const auto resaved = dir / "resaved.slcr";
    auto doc = checkpoint::open(original, 200);
    inspect(*doc, 200, 11);
    CHECK(!doc->undo_depth() && !doc->redo_depth());
    checkpoint::save(*doc, resaved);
    CHECK(get(original) == get(resaved));
    const auto id = doc->target().layer;
    const auto before = doc->layer_pixels(id).pixel(79, 38);
    BrushPaint paint;
    paint.foreground = {17000, 9000, 4700, 20000};
    dot(*doc, 79, 38, {4, 1, false, TipShape::Soft}, paint);
    const auto painted = doc->layer_pixels(id).pixel(79, 38);
    CHECK(painted != before && painted.a > 0 && painted.r <= painted.a);
    CHECK(doc->undo(doc->target()).committed && doc->layer_pixels(id).pixel(79,38) == before);
    CHECK(doc->redo(doc->target()).committed && doc->layer_pixels(id).pixel(79,38) == painted);
    checkpoint::save(*doc, resaved); // actual successful replacement
    auto again = checkpoint::open(resaved, 201);
    inspect(*again, 201, 14);
    CHECK(again->layer_pixels(id).pixel(79,38) == painted);
    CHECK(get(original) != get(resaved));
    CHECK(again->create_layer(again->target()) == Verdict::Ready && again->target().layer == 31);
    std::cout << "Process 2: byte-identical baseline resave, edited save replacing old file, fresh ID.\n";
}

static void malformed(const fs::path& dir) {
    const auto original = get(dir / "original.slcr");
    auto rejects_bytes = [](auto&& bytes) {
        rejects<std::invalid_argument>([&] { (void)checkpoint::decode(bytes, 300); });
    };
    for (std::size_t n : {0u, 7u, 19u, 43u, 70u})
        rejects_bytes(std::span{original}.first(n));
    rejects_bytes(std::span{original}.first(original.size()-1));
    auto bytes = original;
    bytes.push_back(0); rejects_bytes(bytes);
    const auto modify = [&](std::size_t offset, unsigned value) {
        bytes = original; bytes[offset] = static_cast<std::uint8_t>(value); rejects_bytes(bytes);
    };
    modify(4, 2);   // unknown version
    modify(8, 0); modify(9, 255); // first mutation is valid dimension but incompatible tiles
    modify(20 + 4, 5);   // selected layer missing
    modify(42 + 8, 128); // invalid flags
    // Header(42), first layer fixed(13), name(6), count(4), tile header(5),
    // edge tile(5*3*2), middle fixed(13), name(15), count(4).
    constexpr std::size_t first = 65, middle_tile = 132;
    modify(first, 255); // column out of range
    modify(first+4, 1); // color tile on a gray layer
    modify(middle_tile+5, 1); // transparent pixel with red > alpha
    bytes = original;
    const std::size_t second = middle_tile + 5 + 64*64*8;
    bytes[second] = 0;
    rejects_bytes(bytes); // second RGBA tile duplicates the first
    rejects<std::invalid_argument>([&] { (void)checkpoint::decode(original, 0); });
    rejects<std::invalid_argument>([&] { (void)checkpoint::open(dir/"wrong.slpj", 300); });

    // Cropped Gray16 tiles (1 x 64 pixels) fit the wire budget but not their
    // padded 64 x 64 allocations: 65 layers x 512 tiles x 8192 bytes.
    std::vector<std::uint8_t> narrow{'S','L','C','R',1,0,0,0};
    auto put = [&](std::uint64_t value, unsigned n) {
        for (unsigned i = 0; i < n; ++i)
            narrow.push_back(static_cast<std::uint8_t>(value >> (i*8)));
    };
    put(1,2); put(32768,2); put(0,4); put(0,8); put(1,8); put(65,8); put(65,2);
    for (unsigned layer = 1; layer <= 65; ++layer) {
        put(layer,8); put(1,1); put(65535,2); put(0,2); put(512,4);
        for (unsigned row = 0; row < 512; ++row) {
            put(0,2); put(row,2); put(0,1); narrow.insert(narrow.end(), 128, 0);
        }
    }
    CHECK(narrow.size() < 5u*1024*1024);
    rejects<std::length_error>([&] { (void)checkpoint::decode(narrow, 301); });
    std::cout << "Process 3: malformed, bounds, duplicate, premultiplication and extension checks.\n";
}

int main(int argc, char** argv) {
    CHECK(argc == 3);
    std::string_view mode = argv[1];
    const fs::path path = argv[2];
    if (mode == "produce") produce(path);
    else if (mode == "reopen") reopen(path);
    else if (mode == "malformed") malformed(path);
    else CHECK(false);
}
