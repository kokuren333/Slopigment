// SPDX-License-Identifier: Apache-2.0
#include "product/slpj/fixture.hpp"
#include "product/shared/surface.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <iostream>
#include <limits>
#include <utility>

namespace slopigment::studio::slpj::test {
void recovery(const char* executable);

void vectors() {
    const auto v1 = unhex(SLPJ_V1);
    const auto v2 = unhex(SLPJ_V2);
    CHECK(v1.size() == 76 && v2.size() == 119);
    project::Project legacy;
    CHECK(project::decode(v1, legacy) == Error::None);
    CHECK(legacy.layers.size() == 1 && legacy.layers[0].name == "墨");
    CHECK(legacy.layers[0].rgba == Buffer{17, 34, 51, 0, 68, 85, 102, 255});
    Buffer bytes;
    CHECK(project::encode(legacy, bytes) == Error::None && bytes == v1);
    const auto before = legacy;
    CHECK(project::decode(v2, legacy) == Error::UnsupportedVersion && legacy == before);

    constexpr LayerId hidden = 0x0102030405060708ull;
    constexpr auto project_id = 0x2011223344556677ull;
    constexpr auto last = 0x1000000000000000ull;
    const Limits exact{v2.size(), Canvas::tile_bytes()};
    Opened opened;
    CHECK(open(v2, 10, opened, exact) == Error::None && opened.project_id == project_id);
    auto& session = *opened.session;
    const auto& doc = session.document();
    const auto& stack = doc.layers();
    CHECK(stack.width() == 65 && stack.height() == 2 && doc.dpi() == 300);
    CHECK(doc.target() == Target{10, 0, hidden} && session.workspace().target() == doc.target());
    CHECK(stack.layer_count() == 3 && stack.last_layer_id() == last && stack.selected_id() == hidden);
    CHECK(stack.layer_at(0).id == 0 && stack.layer_at(0).visible && stack.layer_at(0).opacity == 65535);
    CHECK(stack.layer_at(1).id == hidden && !stack.layer_at(1).visible && doc.locked(hidden));
    CHECK(stack.layer_at(1).opacity == 0x1234 && stack.name(hidden) == "墨");
    CHECK(stack.layer_at(2).id == 7 && stack.name(7).empty() && !doc.locked(7));
    CHECK(stack.layer_at(2).visible && stack.layer_at(2).opacity == 65535);
    CHECK(stack.canvas(7).tile_count() == 0 && stack.canvas(hidden).tile_count() == 1);
    CHECK(stack.canvas(hidden).alpha(64, 0) == 1 && stack.canvas(hidden).alpha(64, 1) == 0xf001);
    CHECK(stack.sample_gray(64, 1) == 65535 && doc.check(doc.target()) == Verdict::Invalid);
    CHECK(saved(doc, project_id, exact) == v2);
    CHECK(session.select_layer(doc.target(), 7) == Verdict::Ready);
    CHECK(session.create_layer(doc.target()) == Verdict::Ready && doc.target().layer == last + 1);

    // Produce the vector independently of all values decoded above.
    const LayerModel::InitialLayer layers[]{{{hidden, false, 0x1234}, "墨"}, {{7}}};
    core::RasterSnapshot raw(65, 2, layers, hidden, last, 300);
    raw.lock_layer(hidden);
    Canvas::Tile tile{};
    tile[0] = 1;
    tile[64] = 0xf001;
    raw.insert_tile(hidden, 1, 0, tile);
    CHECK(saved(raw, project_id, exact) == v2);
}

void all_alpha() {
    const LayerModel::InitialLayer layers[]{{{9, false, 32769}, "線"}, {{3, true, 32901}, "線"}, {{7, true, 0}}};
    core::RasterSnapshot raw(257, 257, layers, 3, 101, 600);
    raw.lock_layer(9);
    // Reverse insertion order, all 65536 values, explicit allocated zero
    // tile, a clipped 1x1 tile and a missing neighbor.
    for (int y = 3; y >= 0; --y) {
        for (int x = 3; x >= 0; --x) {
            Canvas::Tile tile;
            const auto base = static_cast<std::size_t>((y * 256 + x) * 64);
            for (std::size_t i = 0; i < tile.size(); ++i)
                tile[i] = static_cast<std::uint16_t>(base + (i / 64) * 256 + i % 64);
            raw.insert_tile(3, x, y, tile);
        }
    }
    raw.insert_tile(3, 4, 4, Canvas::Tile{12345});
    raw.insert_tile(3, 1, 4, {});
    raw.insert_tile(9, 0, 1, Canvas::Tile{65534, 17});
    integration::Session original(11, std::move(raw));
    const auto& doc = original.document();
    const auto bytes = saved(doc);
    auto copy = doc.snapshot(19 * Canvas::tile_bytes());
    CHECK(copy && copy->source() == doc.target() && saved(*copy) == bytes);
    stroke(original, 63, 63, 54321);
    CHECK(saved(*copy) == bytes && saved(doc) != bytes);

    Opened current;
    CHECK(open(bytes, 12, current) == Error::None && current.project_id == 71);
    auto& s = *current.session;
    const auto& reopened = s.document();
    CHECK(reopened.dpi() == 600 && reopened.undo_depth() == 0 && reopened.redo_depth() == 0);
    CHECK(reopened.history_bytes() == 0 && !reopened.drawing() && s.proposals().phase() == integration::Phase::Idle);
    CHECK(reopened.check(copy->source()) == Verdict::Stale && !s.undo().committed);
    const auto& stack = reopened.layers();
    CHECK(stack.selected_id() == 3 && stack.last_layer_id() == 101 && stack.layer_count() == 4);
    CHECK(stack.name(9) == "線" && stack.name(3) == "線" && reopened.locked(9));
    CHECK(stack.canvas(3).tile_count() == 18 && stack.canvas(9).alpha(0, 64) == 65534);
    CHECK(stack.canvas(3).alpha(256, 256) == 12345 && stack.canvas(3).alpha(256, 255) == 0);
    for (int y = 0; y <= 256; ++y) {
        for (int x = 0; x <= 256; ++x) {
            if (x < 256 && y < 256) CHECK(stack.canvas(3).alpha(x, y) == y * 256 + x);
            CHECK(stack.sample_gray(x, y) == copy->layers().sample_gray(x, y));
        }
    }
    CHECK(saved(reopened) == bytes);
    stroke(s, 63, 63, 54321);
    const auto edited = saved(reopened);
    CHECK(edited == saved(doc) && reopened.undo_depth() == 1 && reopened.redo_depth() == 0);
    CHECK(s.undo().committed && saved(reopened) == bytes && reopened.redo_depth() == 1);
    CHECK(s.redo().committed && saved(reopened) == edited && reopened.target().revision == 3);
    CHECK(stack.canvas(9).alpha(0, 64) == 65534);
    CHECK(open(edited, 13, current) == Error::None && saved(current.session->document()) == edited);
    CHECK(current.session->document().undo_depth() == 0);
}

void high_water() {
    integration::Session session(19, 65, 65);
    const auto& doc = session.document();
    const auto initial = doc.target();
    const auto request = session.prepare({initial, integration::Kind::Edit, "local", "test", Bounds{0,0,65,65}});
    CHECK(request && session.dispatch(request, integration::Consent::Granted));
    CHECK(session.receive(request, initial, integration::Edit{{{7, 7, 1, 42}}}));
    CHECK(session.preview(request) && session.accept(request).committed);
    const auto deleted = doc.layers().layer_at(2).id;
    CHECK(session.undo().committed && doc.layers().layer_count() == 2 && doc.redo_depth() == 1);
    CHECK(doc.layers().last_layer_id() == deleted);
    const auto bytes = saved(doc);
    Opened current;
    CHECK(open(bytes, 20, current) == Error::None);
    auto& s = *current.session;
    CHECK(s.document().redo_depth() == 0 && !s.redo().committed);
    CHECK(s.document().check(initial) == Verdict::Stale && !s.accept(request).committed);
    CHECK(s.create_layer(s.document().target()) == Verdict::Ready);
    CHECK(s.document().target().layer == deleted + 1 && doc.layers().layer_count() == 2);

    // Once the last ID has been issued even Redo cannot reuse it. Strokes
    // on the surviving layer are still available.
    constexpr auto last = std::numeric_limits<LayerId>::max();
    const LayerModel::InitialLayer layers[]{{{1}}};
    core::Document almost(21, core::RasterSnapshot(2, 2, layers, 1, last - 1));
    const core::Dab dabs[]{{0, 0, 1, 1}};
    const auto ink = almost.validate_proposal(almost.target(), {0, 0, 2, 2}, dabs);
    CHECK(ink && almost.accept(*ink).committed && almost.layers().last_layer_id() == last);
    CHECK(almost.target().layer == 1 && almost.select_layer(almost.target(), last) == Verdict::Ready);
    const auto issued = saved(almost);
    CHECK(open(issued, 22, current) == Error::None);
    auto& exhausted = *current.session;
    CHECK(exhausted.document().target() == Target{22, 0, last});
    CHECK(exhausted.create_layer(exhausted.document().target()) == Verdict::Invalid);
    stroke(exhausted, 1, 1, 32769);
    CHECK(exhausted.undo().committed && saved(exhausted.document()) == issued);
    CHECK(almost.undo(almost.target()).committed);
    const auto after = almost.target();
    CHECK(almost.redo(after).verdict == Verdict::Invalid && almost.target() == after);
    CHECK(almost.redo_depth() == 1 && almost.layers().last_layer_id() == last);
}

void clipped_rows() {
    const LayerModel::InitialLayer layers[]{{{47}}};
    for (int w = 1; w <= 64; ++w) for (int h = 1; h <= 64; ++h) {
        core::RasterSnapshot raster(64 + w, 64 + h, layers, 47, 48);
        Canvas::Tile pixels{};
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const auto i = static_cast<std::size_t>(y * 64 + x);
                pixels[i] = static_cast<std::uint16_t>(i + 1);
            }
        raster.insert_tile(47, 1, 1, pixels);
        const auto bytes = saved(raster);
        CHECK(bytes.size() == 92u + static_cast<unsigned>(2 * w * h));
        Opened opened;
        CHECK(open(bytes, 5, opened) == Error::None);
        const auto& canvas = opened.session->document().layers().canvas(47);
        CHECK(canvas.tile_count() == 1);
        canvas.visit_tiles([&](int x, int y, const auto& tile) {
            CHECK(x == 1 && y == 1 && tile == pixels);
        });
    }
}

void corners_and_pen() {
    for (auto [width, height] : {std::pair{1,1}, {257,129}, {1920,1080}, {4096,4096}, {32768,32768}}) {
        integration::Session s(1, width, height);
        CHECK(saved(s.document()).size() == 80);
        stroke(s, 0, 0, 1);
        if (width > 1) {
            stroke(s, width-1, 0, 258);
            stroke(s, 0, height-1, 32768);
            stroke(s, width-1, height-1, 65534);
        }
        const auto bytes = saved(s.document());
        // At 257x129 the radius-one brush straddles both final boundaries.
        const auto tiles = s.document().layers().canvas(1).tile_count();
        CHECK(tiles <= 9 && bytes.size() <= 80 + tiles * (12 + 8192));
        Opened current;
        CHECK(open(bytes, 2, current) == Error::None);
        auto& live = *current.session;
        const auto& doc = live.document();
        const auto& canvas = doc.layers().canvas(1);
        CHECK(saved(doc) == bytes && canvas.alpha(0, 0) == 1);
        if (width > 1) {
            CHECK(canvas.alpha(width-1, 0) == 258 && canvas.alpha(0, height-1) == 32768);
            CHECK(canvas.alpha(width-1, height-1) == 65534 && canvas.tile_count() == tiles);
        }
        const surface::Rect page = live.workspace().layout().canvas();
        input::PointerInput pen{input::Source::Pen, 6, input::Action::Down, page.x, page.y, true, true, 0, true};
        CHECK(live.pointer(pen) && canvas.alpha(0,0) == 1);
        pen.action = input::Action::Update;
        pen.pressure = 1024;
        CHECK(live.pointer(pen) && canvas.alpha(0,0) == 65535);
        pen.action = input::Action::Up;
        pen.contact = false;
        const auto up = live.pointer(pen);
        CHECK(up && up->committed && live.undo().committed && saved(doc) == bytes);
        CHECK(live.redo().committed && canvas.alpha(0,0) == 65535);
        std::cout << width << 'x' << height << " bytes=" << bytes.size() << '\n';
    }
}

void legacy_ink() {
    constexpr auto maximum = std::numeric_limits<LayerId>::max();
    project::Project p{65, 1, 72, 2, maximum, 99, {
        {4, false, 0, "下", Buffer(65 * 4)}, {2, true, 1, "上", Buffer(65 * 4)}
    }};
    p.layers[0].rgba.back() = 255;
    p.layers[1].rgba[3] = 127;
    Buffer bytes;
    CHECK(project::encode(p, bytes) == Error::None);
    Opened current;
    CHECK(open(bytes, 123, current) == Error::None && current.project_id == 99);
    auto& s = *current.session;
    const auto& doc = s.document();
    CHECK(doc.layers().canvas(4).alpha(64, 0) == 65535);
    CHECK(doc.layers().canvas(2).alpha(0, 0) == 127 * 257 && doc.layers().name(2) == "上");
    CHECK(doc.dpi() == 72 && doc.layers().last_layer_id() == maximum);
    CHECK(s.create_layer(doc.target()) == Verdict::Invalid && doc.target().revision == 0);
    stroke(s, 1, 0, 3);
    const auto modern = saved(doc, current.project_id);
    CHECK(open(modern, 124, current) == Error::None);
    CHECK(current.session->document().layers().last_layer_id() == maximum);
    CHECK(saved(current.session->document(), current.project_id) == modern);
}

// Optional, synthetic in-memory measurement. No timing threshold in CTest.
void measure(bool dense) {
    using Clock = std::chrono::steady_clock;
    const LayerModel::InitialLayer layers[]{{{1}}};
    core::RasterSnapshot raw(4096, 4096, layers, 1, 1);
    Canvas::Tile tile{};
    for (std::size_t i = 0; i < tile.size(); ++i) tile[i] = static_cast<std::uint16_t>(i * 13 + 1);
    for (int y = 0; y < 64; y += dense ? 1 : 63)
        for (int x = 0; x < 64; x += dense ? 1 : 63) raw.insert_tile(1, x, y, tile);
    core::Document doc(10, std::move(raw));
    std::array<double, 5> copy{}, encode_us{}, open_us{};
    std::size_t size{};
    for (std::size_t i = 0; i < copy.size(); ++i) {
        const auto a = Clock::now();
        auto snapshot = doc.snapshot();
        const auto b = Clock::now();
        const auto bytes = saved(*snapshot);
        const auto c = Clock::now();
        Opened opened;
        CHECK(open(bytes, 20 + i, opened) == Error::None);
        const auto d = Clock::now();
        CHECK(saved(opened.session->document()) == bytes);
        size = bytes.size();
        using Microseconds = std::chrono::duration<double, std::micro>;
        copy[i] = Microseconds(b - a).count();
        encode_us[i] = Microseconds(c - b).count();
        open_us[i] = Microseconds(d - c).count();
    }
    const auto median = [](auto values) { std::sort(values.begin(), values.end()); return values[2]; };
    std::cout << "tiles=" << doc.layers().canvas(1).tile_count() << " bytes=" << size
              << " median_us snapshot=" << median(copy) << " encode=" << median(encode_us)
              << " open=" << median(open_us) << '\n';
}
} // namespace slopigment::studio::slpj::test

int main(int argc, char** argv) try {
    using namespace slopigment::studio::slpj::test;
    if (argc == 2) {
        const std::string_view mode(argv[1]);
        CHECK(mode == "--sparse" || mode == "--dense");
        measure(mode == "--dense");
        return 0;
    }
    CHECK(argc == 1);
    vectors();
    all_alpha();
    clipped_rows();
    high_water();
    corners_and_pen();
    legacy_ink();
    recovery(argv[0]);
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
