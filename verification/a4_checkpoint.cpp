// SPDX-License-Identifier: Apache-2.0
#include "modules/core/checkpoint.hpp"
#include "test_support.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <iostream>
#include <string_view>
#include <type_traits>

using namespace slopigment;
using namespace slopigment::studio;
using namespace slopigment::studio::core;
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

constexpr int w = 4961, h = 7016;
constexpr std::size_t tiles_a4 = 8580;
constexpr LayerId layer_id = 1;
constexpr auto dense_profile = ColorCapacity::A4Dense;
constexpr color::Rgba16 ink{12239, 23143, 46459, 65535};
constexpr HistoryLimits budget{1, 12u * 1024 * 1024};

static long long millis(Clock::time_point since) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - since).count();
}

static void draw(Document& doc, bool dense, bool expect_limit = false) {
    const Brush chisel{102, 100, false, TipShape::Flat};
    BrushPaint paint;
    paint.foreground = ink;
    bool rejected = false;
    for (int y = 32; y < h; y += 64) {
        const auto target = doc.target();
        const auto begin = doc.ink(target, {Event::Begin, 1, {0, y, 65535, true}},
                                   chisel, paint);
        CHECK(doc.history_bytes() <= budget.max_bytes && doc.pending_bytes() <= budget.max_bytes);
        const auto end = begin.verdict != Verdict::Ready ? begin :
                doc.ink(target, {Event::End, 1, {dense ? w-1 : 0, y, 65535, true}});
        if (end.verdict != Verdict::Ready) {
            CHECK(expect_limit && !doc.drawing() && doc.target() == target && !end.committed);
            CHECK(doc.layer_pixels(layer_id).color_tile_count() <= color::Surface::max_tiles);
            rejected = true;
            break;
        }
        CHECK(end.committed);
        if (!dense) break;
    }
    CHECK(expect_limit == rejected);
}

static void inspect(const Document& doc, bool dense) {
    CHECK(doc.dpi() == 600 && doc.layers().width() == w && doc.layers().height() == h);
    CHECK(doc.layers().layer_count() == 2 && doc.target().layer == layer_id);
    const auto pixels = doc.layer_pixels(layer_id);
    CHECK(pixels.color_tile_count() == (dense ? tiles_a4 : 4u));
    std::size_t populated = 0;
    pixels.visit_storage([&](int col, int row, const auto& tile) {
        if constexpr (std::is_same_v<std::remove_cvref_t<decltype(tile)>, LayerPixels::Tile>) {
            const auto tw = std::min(64, w-col*64), th = std::min(64, h-row*64);
            for (int y = 0; y < 64; ++y) for (int x = 0; x < 64; ++x) {
                const auto p = tile[static_cast<std::size_t>(y*64 + x)];
                if (x >= tw || y >= th) CHECK(p == color::Rgba16{});
                else if (p.a) { ++populated; if (dense) CHECK(p == ink); }
            }
        } else CHECK(false);
    });
    if (dense) CHECK(populated == static_cast<std::size_t>(w)*h);
    else CHECK(populated > 0 && populated < 13000 && pixels.pixel(w-1, h-1) == color::Rgba16{});
    std::cout << "tiles=" << pixels.color_tile_count() << ", populated=" << populated << '\n';
}

static void expect_standard_save_failure(const Document& doc, const fs::path& path) {
    bool failed = false;
    try { checkpoint::save(doc, path); } catch (const std::length_error&) { failed = true; }
    CHECK(failed);
}

static void expect_standard_open_failure(const fs::path& path) {
    bool failed = false;
    try { (void)checkpoint::open(path, 201); } catch (const std::length_error&) { failed = true; }
    CHECK(failed);
}

int main(int argc, char** argv) {
    CHECK(argc == 4);
    const std::string_view action = argv[1], fill = argv[2];
    CHECK(fill == "dense" || fill == "sparse");
    const bool dense = fill == "dense";
    const fs::path path = argv[3];
    const auto capacity = dense ? dense_profile : ColorCapacity::Standard;
    if (action == "default-limit") {
        Document no_history(99, 64, 64, {0, 1}, dense_profile);
        BrushPaint paint; paint.foreground = ink;
        const auto refusal = no_history.ink(no_history.target(),
            {Event::Begin, 1, {12,12,65535,true}}, {}, paint);
        CHECK(refusal.verdict == Verdict::Invalid && refusal.history_limit_exceeded);
        CHECK(!no_history.drawing() && !no_history.layer_pixels(layer_id).is_color());

        Document document(100, w, h, budget);
        draw(document, true, true);
        return 0;
    }
    if (action == "save") {
        const std::array<LayerModel::InitialLayer, 1> metadata{{{{layer_id}, "A4"}}};
        RasterSnapshot snapshot(w, h, metadata, layer_id, layer_id, 600);
        Document document(100, std::move(snapshot), budget, capacity);
        auto at = Clock::now();
        draw(document, dense);
        std::cout << "draw_ms=" << millis(at) << '\n';
        inspect(document, dense);
        if (dense) expect_standard_save_failure(document, path);
        at = Clock::now();
        checkpoint::save(document, path, capacity);
        std::cout << "save_ms=" << millis(at) << ", bytes=" << fs::file_size(path) << '\n';
    } else if (action == "open") {
        if (dense) expect_standard_open_failure(path);
        auto at = Clock::now();
        const auto document = checkpoint::open(path, 200, budget, capacity);
        std::cout << "open_ms=" << millis(at) << ", bytes=" << fs::file_size(path) << '\n';
        CHECK(document->target().document == 200 && !document->undo_depth());
        inspect(*document, dense);
        if (dense) {
            // Continue drawing on the reopened color surface; no new tile
            // allocation and no budget expansion are needed for this edit.
            BrushPaint paint; paint.foreground = {12, 55, 61, 65535};
            const auto target = document->target();
            CHECK(document->ink(target, {Event::Begin, 1, {w-1,h-1,65535,true}}, {}, paint).verdict
                  == Verdict::Ready);
            CHECK(document->ink(target, {Event::End, 1, {}}).committed);
            CHECK(document->layer_pixels(layer_id).pixel(w-1,h-1) == paint.foreground);
            CHECK(document->undo(document->target()).committed);
            CHECK(document->layer_pixels(layer_id).pixel(w-1,h-1) == ink);
        }
    } else CHECK(false);
}
