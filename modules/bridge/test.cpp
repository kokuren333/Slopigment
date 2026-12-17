// SPDX-License-Identifier: Apache-2.0
#include "modules/bridge/module.hpp"
#include "modules/core/module.hpp"
#include "modules/integration/module.hpp"
#include "modules/recording/module.hpp"
#include "test_support.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>

namespace {
using namespace slopigment;
using namespace slopigment::studio;
using namespace slopigment::studio::bridge;

static_assert(std::bit_cast<std::array<std::uint8_t, 4>>(Rgba8{1, 2, 3, 4}) ==
              std::array<std::uint8_t, 4>{1, 2, 3, 4});
static_assert(Planes::paper == Rgba8{255, 255, 255, 255});

template<class Exception, class Operation>
void expect_error(Operation operation) {
    try { operation(); }
    catch (const Exception&) { return; }
    throw std::runtime_error("expected conversion failure");
}

void point(core::Document& doc, int x, int y, std::uint16_t alpha) {
    const auto target = doc.target();
    CHECK(doc.ink(target, {Event::Begin, 1, {x, y, alpha, true}}).verdict == Verdict::Ready);
    CHECK(doc.ink(target, {Event::End, 1, {}}).committed);
}

void independent_layers() {
    core::Document doc(9, 7, 5);
    point(doc, 3, 2, 32768);
    CHECK(doc.set_opacity(doc.target(), 12345) == Verdict::Ready);
    CHECK(doc.create_layer(doc.target()) == Verdict::Ready);
    point(doc, 3, 2, 2570);
    CHECK(doc.set_visible(doc.target(), false) == Verdict::Ready);
    CHECK(doc.create_layer(doc.target()) == Verdict::Ready);
    point(doc, 3, 2, 65535);
    CHECK(doc.set_opacity(doc.target(), 0) == Verdict::Ready);
    CHECK(doc.set_locked(doc.target(), true) == Verdict::Ready);

    const auto original = capture(doc).value();
    CHECK(original.target == doc.target() && original.layers.size() == 3);
    CHECK(original.layers[0].name == "Layer 1" && original.layers[2].name == "Layer 3");
    const auto planes = to_planes(original);
    CHECK(planes.width == 7 && planes.height == 5 && planes.target == original.target);
    CHECK(planes.layers.size() == doc.layers().layer_count() - 1);
    for (std::size_t i = 0; i < planes.layers.size(); ++i) {
        const auto info = doc.layers().layer_at(i + 1);
        const auto& p = planes.layers[i];
        CHECK(p.id == info.id && p.name == original.layers[i].name);
        CHECK(p.opacity == info.opacity && p.visible == info.visible);
        CHECK(p.locked == doc.locked(info.id) && p.pixels.size() == 35);
        CHECK(p.pixels.front() == Rgba8{});
        const auto& ink = doc.layers().canvas(info.id);
        for (int y = 0; y < 5; ++y)
            for (int x = 0; x < 7; ++x)
                CHECK(original.layers[i].pixels[static_cast<std::size_t>(7 * y + x)] == ink.alpha(x, y));
    }
    constexpr std::size_t center = 2 * 7 + 3;
    CHECK(planes.layers[0].pixels[center] == Rgba8{0, 0, 0, 128});
    CHECK(planes.layers[1].pixels[center] == Rgba8{0, 0, 0, 10});
    CHECK(planes.layers[2].pixels[center] == Rgba8{0, 0, 0, 255});

    LayerNames names{doc.target().document, {{3, "線画"}, {1, "線画"}, {2, "下塗り"}}};
    auto named = capture(doc, names).value();
    std::swap(named.layers[0], named.layers[2]);
    const auto before = to_planes(named);
    auto edited = before;
    CHECK(edited.layers[0].name == "線画" && edited.layers[0].id == original.target.layer);
    CHECK(edited.layers[2].name == "線画" && edited.layers[2].id == original.layers[0].id);
    edited.layers[0].name = "修正";
    edited.layers[0].pixels[center].a = 29;
    auto restored = from_planes(edited);
    CHECK(restored.layers[0].pixels[center] == 29 * 257);
    CHECK(named.layers[0].pixels[center] == 65535 && named.layers[0].name == "線画");
    CHECK(edited.layers[1] == before.layers[1] && edited.layers[2] == before.layers[2]);
    CHECK(restored.layers[1].name == "下塗り" && restored.layers[2].name == "線画");
    CHECK(restored.layers[2].pixels[center] == 128 * 257);
    CHECK(to_planes(restored) == edited);
    restored.layers[0].pixels.clear();
    CHECK(edited.layers[0].pixels[center].a == 29);
    names.by_id[edited.layers[0].id] = edited.layers[0].name;
    const auto renamed = capture(doc, names).value();
    CHECK(renamed.layers[0].name == "線画" && renamed.layers[2].name == "修正");
    CHECK(renamed.layers[2].pixels[center] == 65535);
    CHECK(capture(doc) == original && doc.undo_depth() == 3);
}

void committed_only() {
    core::Document doc(17, 11, 5);
    const auto initial = capture(doc).value();
    CHECK(initial.layers.size() == 1 && initial.layers[0].pixels.size() == 55);
    CHECK(to_planes(initial).layers[0].pixels == std::vector<Rgba8>(55));
    const auto start = doc.target();
    CHECK(doc.ink(start, {Event::Begin, 7, {1, 2, 0, true}}).verdict == Verdict::Ready);
    CHECK(!capture(doc));
    CHECK(doc.ink(start, {Event::Move, 7, {3, 2, 65535, true}}).verdict == Verdict::Ready);
    CHECK(doc.layers().canvas(start.layer).alpha(3, 2) == 65535);
    CHECK(doc.target() == start && !capture(doc));
    CHECK(doc.ink(start, {Event::Move, 7, {5, 2, 0, true}}).verdict == Verdict::Ready);
    CHECK(!capture(doc));
    CHECK(doc.ink(start, {Event::Cancel, 7, {}}).verdict == Verdict::Ready);
    CHECK(capture(doc) == initial && !doc.undo_depth());

    point(doc, 3, 2, 65535);
    const auto first = capture(doc).value();
    CHECK(first.target.revision == 1 && first.layers[0].pixels[25] == 65535);
    CHECK(initial.layers[0].pixels[25] == 0);
    const core::Dab dabs[]{{8, 2, 1, 257}};
    const auto proposal = doc.validate_proposal(doc.target(), {0, 0, 11, 5}, dabs);
    CHECK(proposal && capture(doc) == first);
    CHECK(doc.accept(*proposal).committed);
    const auto accepted = capture(doc).value();
    CHECK(accepted.layers.size() == 2 && accepted.target.layer == start.layer);
    CHECK(accepted.layers[0] == first.layers[0] && accepted.layers[1].pixels[30] == 257);
    const LayerNames names{start.document, {{start.layer, "原画"}, {accepted.layers[1].id, "別案"}}};
    CHECK(capture(doc, names).value().layers[1].name == "別案");
    CHECK(doc.undo(doc.target()).committed);
    const auto undone = doc.target();
    const auto bytes = doc.history_bytes();
    CHECK(capture(doc).value().layers == first.layers);
    CHECK(doc.target() == undone && doc.history_bytes() == bytes);
    CHECK(doc.undo_depth() == 1 && doc.redo_depth() == 1);
    CHECK(doc.redo(undone).committed);
    const auto redone = capture(doc, names).value();
    CHECK(redone.layers.size() == 2 && redone.layers[0].name == "原画");
    CHECK(redone.layers[1].id != accepted.layers[1].id);
    CHECK(redone.layers[1].name == "Layer " + std::to_string(redone.layers[1].id));
    CHECK(redone.layers[1].pixels == accepted.layers[1].pixels);
    const auto planes = to_planes(redone);
    CHECK(to_planes(from_planes(planes)) == planes);
}

void all_alpha_values() {
    constexpr auto id = std::numeric_limits<LayerId>::max();
    Snapshot source{256, 256, {1, 0, id}, {{id, "濃度", 32891, true, false, {}},
                                          {2, "隠し層", 65535, false, true, {}}}};
    for (auto& layer : source.layers)
        for (unsigned a = 0; a <= 65535; ++a)
            layer.pixels.push_back(static_cast<std::uint16_t>(a));
    const auto report = inspect_copy(source);
    CHECK(report.size() == 2 && !report[0].locked && report[1].locked);
    for (const auto& item : report)
        CHECK(item.rounded == 65280 && item.lost == 128 && item.name_fits);
    const auto planes = to_planes(source);
    const auto restored = from_planes(planes);
    CHECK(restored.target == source.target && restored.layers.size() == 2);
    for (std::size_t i = 0; i < source.layers.size(); ++i) {
        const auto& input = source.layers[i];
        const auto& output = restored.layers[i];
        CHECK(output.id == input.id && output.name == input.name);
        CHECK(output.opacity == input.opacity && output.visible == input.visible);
        CHECK(output.locked == input.locked);
        int worst = 0;
        unsigned exact = 0;
        for (unsigned a = 0; a <= 65535; ++a) {
            const auto byte = static_cast<std::uint8_t>((a * 255u + 32767u) / 65535u);
            CHECK(planes.layers[i].pixels[a] == Rgba8{0, 0, 0, byte});
            const auto expanded = output.pixels[a];
            CHECK(expanded == byte * 257u);
            CHECK((a == expanded) == (a % 257 == 0));
            if (a == expanded) ++exact;
            worst = std::max(worst, std::abs(static_cast<int>(a) - expanded));
        }
        CHECK(worst == 128 && exact == 256);
    }
    CHECK(to_planes(restored) == planes);
}

template<class Stack, class Convert>
void malformed(const Stack& good, Convert convert) {
    const auto saved = convert(good);
    auto reject = [&](auto mutate) {
        auto bad = good;
        mutate(bad);
        const auto before = bad;
        auto output = saved;
        CHECK(rejects([&]{ output = convert(bad); }));
        CHECK(output == saved && bad == before);
    };
    reject([](auto& s){ s.width = 0; });
    reject([](auto& s){ s.height = -1; });
    reject([](auto& s){ s.width = 32769; });
    reject([](auto& s){ s.height = std::numeric_limits<int>::max(); });
    reject([](auto& s){ s.layers.clear(); });
    reject([](auto& s){ s.layers.back().pixels.pop_back(); });
    reject([](auto& s){ s.layers.back().pixels.emplace_back(); });
    reject([](auto& s){ s.layers[0].id = LayerModel::paper_id; });
    reject([](auto& s){ s.layers[0].id = s.layers[1].id; });
    reject([](auto& s){ s.layers[0].name.clear(); });
    reject([](auto& s){ s.layers[1].name.push_back('\0'); });
    reject([](auto& s){ s.target.document = 0; });
    reject([](auto& s){ s.target.layer = 0; });
    reject([](auto& s){ s.target.layer = 3; });
}

void invalid_inputs() {
    core::Document doc(23, 2, 3);
    CHECK(doc.create_layer(doc.target()) == Verdict::Ready);
    CHECK(doc.set_visible(doc.target(), false) == Verdict::Ready);
    const auto ink = capture(doc, 12).value();
    const auto rgba = to_planes(ink, 12);
    CHECK(from_planes(rgba, 12) == ink);
    malformed(ink, [](const auto& s){ return to_planes(s); });
    malformed(rgba, [](const auto& s){ return from_planes(s); });
    expect_error<std::length_error>([&]{ (void)capture(doc, 11); });
    expect_error<std::length_error>([&]{ (void)to_planes(ink, 11); });
    expect_error<std::length_error>([&]{ (void)from_planes(rgba, 11); });
    core::Document oversized(24, 32768, 32768);
    expect_error<std::length_error>([&]{ (void)capture(oversized); });
    CHECK(oversized.layers().canvas(1).tile_count() == 0);

    for (std::size_t i = 0; i < rgba.layers.size(); ++i) {
        for (auto alpha : std::array<std::uint8_t, 4>{0, 1, 128, 255}) {
            for (auto color : {Rgba8{1, 0, 0, alpha}, Rgba8{0, 1, 0, alpha}, Rgba8{0, 0, 1, alpha}}) {
                auto colored = rgba;
                colored.layers[i].pixels.back() = color;
                const auto before = colored;
                auto output = ink;
                expect_error<std::domain_error>([&]{ output = from_planes(colored); });
                CHECK(output == ink && colored == before);
            }
        }
    }
    CHECK(capture(doc) == ink);
}

void labels() {
    core::Document doc(37, 1, 1);
    const auto id = doc.target().layer;
    const auto original = capture(doc).value();
    CHECK(rejects([&]{ (void)capture(doc, LayerNames{38, {{id, "別文書"}}}); }));
    CHECK(rejects([&]{ (void)capture(doc, LayerNames{37, {{0, "紙"}}}); }));
    LayerNames names{37, {{id, "彩色・é・e\u0301・\U0001F7E6"}}};
    const auto snapshot = capture(doc, names).value();
    CHECK(from_planes(to_planes(snapshot)).layers[0].name == names.by_id.at(id));
    for (const auto* label : {"", "\x80", "\xc0\x80", "\xe0\x9f\x80", "\xed\xa0\x80",
                              "\xf0\x8f\xbf\xbf", "\xf4\x90\x80\x80", "\xf5\x80\x80\x80",
                              "\xe3\x81", "\xf0\x90\x80", "\xe3\x81X"}) {
        names.by_id[id] = label;
        CHECK(rejects([&]{ (void)capture(doc, names); }));
        auto planes = to_planes(snapshot);
        planes.layers[0].name = label;
        CHECK(rejects([&]{ (void)from_planes(planes); }));
    }
    CHECK(capture(doc) == original);
}

void corners(int width, int height) {
    core::Document doc(32, width, height);
    point(doc, 0, 0, 257);
    point(doc, width - 1, 0, 32896);
    point(doc, 0, height - 1, 65278);
    point(doc, width - 1, height - 1, 65535);
    const auto& ink = doc.layers().canvas(doc.target().layer);
    Planes planes;
    {
        // Verify the dense input and release it before allocating the reverse copy.
        const auto source = capture(doc).value();
        std::size_t i = 0;
        for (int y = 0; y < height; ++y)
            for (int x = 0; x < width; ++x)
                CHECK(source.layers[0].pixels[i++] == ink.alpha(x, y));
        planes = to_planes(source);
    }
    const auto restored = from_planes(planes);
    CHECK(restored.width == width && restored.height == height);
    const auto& pixels = planes.layers[0].pixels;
    const auto stride = static_cast<std::size_t>(width);
    CHECK(pixels.size() == stride * static_cast<std::size_t>(height));
    CHECK(pixels.front().a == 1 && pixels[stride - 1].a == 128);
    CHECK(pixels[pixels.size() - stride].a == 254 && pixels.back().a == 255);
    std::size_t i = 0;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x, ++i) {
            const auto alpha = ink.alpha(x, y);
            CHECK(std::abs(alpha - restored.layers[0].pixels[i]) <= 128);
            if (!alpha) CHECK(pixels[i] == Rgba8{});
        }
    }
}

using Bytes = std::vector<std::uint8_t>;

color::Srgba8 pixel(const project::Layer& layer, std::size_t index) {
    const auto& b = layer.rgba;
    CHECK(index < b.size() / 4);
    return {b[4 * index], b[4 * index + 1], b[4 * index + 2], b[4 * index + 3]};
}

void mapped_stroke(integration::Session& session, std::span<const Sample> input, Brush brush) {
    CHECK(!input.empty());
    auto phase = Event::Begin;
    for (auto p : input) {
        CHECK(session.mapped_ink({phase, 7, p}, brush).verdict == Verdict::Ready);
        CHECK(!capture(session.document()));
        phase = Event::Move;
    }
    CHECK(session.mapped_ink({Event::End, 7, {}}, brush).committed);
}

// Check the existing writer's raw composite at known positions, independently
// of the project reload. This is not an importer.
color::Srgba8 merged_at(const Bytes& psd, std::size_t area, std::size_t i) {
    CHECK(psd.size() > area * 4 && i < area);
    const auto at = psd.size() - area * 4 + i;
    return {psd[at], psd[at + area], psd[at + 2 * area], psd[at + 3 * area]};
}

// Optional host I/O smoke test, run from the source root after building.
// Exclusive creation protects any existing file. Keep paths out of the library.
Bytes round_trip(Bytes bytes, const char* path, bool files) {
    if (!files) return bytes;
    Bytes readback(bytes.size());
    auto* out = std::fopen(path, "wbx");
    CHECK(out);
    const auto written = std::fwrite(bytes.data(), 1, bytes.size(), out);
    const auto closed = std::fclose(out);
    auto* in = std::fopen(path, "rb");
    const auto count = in ? std::fread(readback.data(), 1, readback.size(), in) : 0;
    const bool exact = in && std::fgetc(in) == EOF && std::feof(in);
    const bool done = in && std::fclose(in) == 0;
    CHECK(std::remove(path) == 0);
    CHECK(written == bytes.size() && !closed && exact && done);
    CHECK(count == bytes.size() && readback == bytes);
    return readback;
}

void layered_drawing_loop(bool files) {
    constexpr int width = 257, height = 129;
    constexpr std::size_t area = width * height;
    constexpr std::size_t middle = 64 * width + 64;
    constexpr Sample line[]{{0, 32, 65535, true}, {80, 32, 65535, true},
                            {160, 32, 28000, true}, {256, 32, 65535, true}};
    constexpr Sample colour[]{{60, 64, 65535, true}, {72, 64, 65535, true}};
    constexpr color::Srgba8 ochre{237, 140, 22, 255}, blue{11, 69, 221, 255};
    constexpr PsdOptions output{.allow_omit_dpi = true};
    Bytes saved, exported;
    project::Project original;
    {
        integration::Session session(101, width, height);
        const auto& doc = session.document();
        const Sample draft[]{{0, 0, 65535, true}, {10, 9, 10000, true}};
        mapped_stroke(session, draft, {});
        CHECK(session.set_visible(doc.target(), false) == Verdict::Ready);
        CHECK(session.create_layer(doc.target()) == Verdict::Ready);
        const auto fill_id = doc.target().layer;
        CHECK(session.set_opacity(doc.target(), 32896) == Verdict::Ready);
        CHECK(session.create_layer(doc.target()) == Verdict::Ready);
        mapped_stroke(session, line, {2});
        CHECK(session.undo().committed && session.redo().committed);
        CHECK(session.select_layer(doc.target(), fill_id) == Verdict::Ready);
        const LayerNames names{101, {{1, "下描き"}, {2, "彩色"}, {3, "線\U0001F319"}}};
        const auto ink = capture(doc, names).value();
        auto copy = RasterCopy::create(to_planes(ink), {102, 700, 9, 300});
        CHECK(copy.view().target == Target{102, 0, fill_id});
        CHECK(copy.paint(copy.view().target, colour, ochre, {3}).committed);
        saved = round_trip(copy.save(), "build-local/bridge-first.slpj", files);
        exported = round_trip(copy.export_psd(output), "build-local/bridge-first.psd", files);
        CHECK(project::decode(saved, original) == project::Error::None);
        CHECK(original == copy.view().project && original.project_id == 700);
        CHECK(original.width == width && original.height == height && original.dpi == 300);
        CHECK(original.selected_id == fill_id && original.next_layer_id() == 10);
        CHECK(original.layers.size() == 3 && original.layers[1].opacity == 32896);
        for (std::size_t i = 0; i < 3; ++i) {
            const auto& layer = original.layers[i];
            const auto& source = ink.layers[i];
            CHECK(layer.id == source.id && layer.name == source.name);
            CHECK(layer.visible == source.visible && layer.opacity == source.opacity);
            if (i == 1) continue;
            for (std::size_t j = 0; j < area; ++j) {
                const auto a = static_cast<std::uint8_t>((source.pixels[j] + 128u) / 257u);
                CHECK(pixel(layer, j) == color::Srgba8{0, 0, 0, a});
            }
        }
        CHECK(pixel(original.layers[0], 0).a == 255 && !original.layers[0].visible);
        CHECK(pixel(original.layers[1], middle) == ochre);
        CHECK(merged_at(exported, area, 0) == color::Srgba8{255, 255, 255, 0});
        CHECK(merged_at(exported, area, 32 * width) == color::Srgba8{0, 0, 0, 255});
        CHECK(merged_at(exported, area, middle) == color::Srgba8{246, 197, 138, 128});
        CHECK(capture(doc, names) == ink && doc.undo_depth() == 2);
    }
    // The drawing session and all borrowed inputs have been destroyed.
    auto reopened = RasterCopy::open(saved, 103);
    CHECK(reopened.view().target == Target{103, 0, 2});
    CHECK(reopened.view().project == original && reopened.save() == saved);
    CHECK(reopened.export_psd(output) == exported);
    const Sample correction[]{{64, 64, 65535, true}};
    const auto edit = reopened.paint(reopened.view().target, correction, blue);
    CHECK(edit.committed && edit.damage.left == 63 && edit.damage.right == 66);
    CHECK(edit.damage.top == 63 && edit.damage.bottom == 66);
    const auto second_save = round_trip(reopened.save(), "build-local/bridge-second.slpj", files);
    const auto second_psd = round_trip(reopened.export_psd(output), "build-local/bridge-second.psd", files);
    CHECK(second_save != saved && second_psd != exported);
    auto revised = RasterCopy::open(second_save, 104);
    CHECK(revised.view().project == reopened.view().project);
    CHECK(revised.export_psd(output) == second_psd);
    CHECK(merged_at(second_psd, area, middle) == color::Srgba8{133, 162, 238, 128});
    const auto& layers = revised.view().project.layers;
    CHECK(layers[0] == original.layers[0] && layers[2] == original.layers[2]);
    CHECK(pixel(layers[1], middle) == blue);
    std::size_t changed = 0;
    for (std::size_t i = 0; i < area; ++i) {
        if (pixel(layers[1], i) == pixel(original.layers[1], i)) continue;
        const auto dx = static_cast<int>(i % width) - 64;
        const auto dy = static_cast<int>(i / width) - 64;
        CHECK(std::abs(dx) <= 1 && std::abs(dy) <= 1);
        // The radius-one brush has a half-pixel antialias band. It also
        // covers the diagonals, with 1/8 of full pressure.
        const int strength = dx && dy ? 8192 : dx || dy ? 40959 : 65535;
        const auto over = color::mix_swatches({}, color::from_srgb8(blue), strength);
        CHECK(pixel(layers[1], i) ==
              color::to_srgb8(color::source_over(over, color::from_srgb8(ochre))));
        ++changed;
    }
    CHECK(changed == 9);
    const auto unchanged = RasterCopy::open(saved, 105);
    CHECK(unchanged.view().project == original);
    std::printf("bridge C++ (%s) 257x129, 3 layers, %zu changed pixels, "
                "SLPJ %zu/%zu B, PSD %zu/%zu B\n", files ? "files" : "memory", changed,
                saved.size(), second_save.size(), exported.size(), second_psd.size());
}

void replay_and_conflict() {
    constexpr Brush brush{3, 2};
    constexpr Sample samples[]{{4, 9, 0, true}, {5, 9, 257, true}, {18, 13, 65535, true},
                               {19, 13, 0, true}, {63, 29, 128, true}, {73, 30, 61000, true}};
    constexpr color::Srgba8 black{0, 0, 0, 255};
    integration::Session session(51, 74, 31);
    auto copy = RasterCopy::create(to_planes(capture(session.document()).value()), {52, 70, 1});
    const auto blank = copy.save();
    const auto before = copy.view().target;
    recording::CommandQueue history;
    CHECK(history.start(10, {before.document, 1, 1, std::size(samples)}));
    CHECK(history.push(14, {before, Origin::Automation, recording::Action::Stroke,
                            brush, samples, 8}) == recording::Push::Stored);
    CHECK(history.stop(16));
    mapped_stroke(session, samples, brush);
    CHECK(copy.paint(before, samples, black, brush).committed);
    const auto committed = copy.save();
    const auto reference = to_planes(capture(session.document()).value());
    const auto& layer = copy.view().project.layers.front();
    for (std::size_t i = 0; i < reference.layers[0].pixels.size(); ++i)
        CHECK(pixel(layer, i) == color::Srgba8{0, 0, 0, reference.layers[0].pixels[i].a});
    CHECK(pixel(layer, 13 * 74 + 36).a == 0);
    CHECK(copy.paint(before, samples, black, brush).verdict == Verdict::Stale);
    CHECK(copy.rename(before, "競合").verdict == Verdict::Stale);
    CHECK(copy.save() == committed && copy.view().target.revision == 1);

    auto replay = RasterCopy::open(blank, 53);
    CHECK(history.front() && history.front()->item.stroke_id == 8);
    const auto& action = history.front()->item;
    CHECK(action.samples.data() != samples);
    CHECK(replay.paint(action.target, action.samples, black, action.brush).verdict == Verdict::Stale);
    CHECK(replay.save() == blank);
    // Rebind only on the verified blank copy. The queue stores no colour.
    CHECK(replay.paint(replay.view().target, action.samples, black, action.brush).committed);
    CHECK(history.pop());
    CHECK(replay.save() == committed && replay.export_psd() == copy.export_psd());
}

Planes name_fixture() {
    return {2, 1, {60, 4, 7},
            {{42, "案", 32896, false, false, {{9, 2, 3, 255}, {85, 6, 7, 0}}},
             {7, "案", 65535, true, false, {{1, 2, 3, 1}, {20, 30, 40, 200}}}}};
}

void psd_name_boundaries() {
    auto copy = RasterCopy::create(name_fixture(), {61, 71, 83});
    const auto initial = copy.inspect_psd();
    CHECK(initial.dimensions_fit && !initial.omits_dpi && initial.layers.size() == 2);
    CHECK(initial.layers[0].duplicate_name && initial.layers[1].duplicate_name);
    CHECK(initial.layers[0].id == 42 && initial.layers[1].id == 7);
    // Independently supply the two full, straight layers to the existing writer.
    // A hidden, partially opaque layer has colour even at alpha zero.
    const psd::Rgba8 lower[]{{9, 2, 3, 255}, {85, 6, 7, 0}};
    const psd::Rgba8 upper[]{{1, 2, 3, 1}, {20, 30, 40, 200}};
    const auto direct = [&](std::u8string_view name) {
        const psd::Layer layers[]{{u8"案", 0, 0, 2, 1, lower, false, 128},
                                  {name, 0, 0, 2, 1, upper, true, 255}};
        return psd::write_psd({2, 1, layers});
    };
    auto exported = copy.export_psd();
    CHECK(exported == direct(u8"案"));
    const auto original = copy.view().project;
    std::uint64_t next = 1000;
    auto trial = [&](std::string_view name, std::u8string_view expected,
                     std::size_t scalars, std::size_t units) {
        CHECK(copy.rename(copy.view().target, name).committed);
        CHECK(!copy.rename(copy.view().target, name).committed);
        const auto stored = copy.save();
        auto reopened = RasterCopy::open(stored, ++next);
        CHECK(reopened.view().project == copy.view().project);
        const auto& layers = reopened.view().project.layers;
        CHECK(layers[0] == original.layers[0] && layers[1].rgba == original.layers[1].rgba);
        CHECK(layers[1].name == name && layers[1].id == 7);
        const auto report = reopened.inspect_psd();
        const auto item = report.layers[1];
        CHECK(item.scalars == scalars && item.utf16_units == units && !item.duplicate_name);
        CHECK(item.name_fits == (units <= 255));
        if (item.name_fits) {
            exported = reopened.export_psd();
            CHECK(exported == direct(expected) && exported == copy.export_psd());
        } else {
            const auto previous = exported;
            CHECK(rejects([&]{ exported = reopened.export_psd(); }));
            CHECK(rejects([&]{ (void)direct(expected); }));
            CHECK(previous == exported);
        }
        CHECK(reopened.save() == stored);
    };
    for (std::size_t length : {3u, 4u, 80u, 255u, 256u}) {
        trial("n7" + std::string(length - 2, 'a'), u8"n7" + std::u8string(length - 2, u8'a'),
              length, length);
        std::string label = "n7";
        std::u8string unicode = u8"n7";
        for (std::size_t i = 2; i < length; ++i) {
            label += "庭";
            unicode += u8"庭";
        }
        trial(label, unicode, length, length);
    }
    trial("芽\U0001F33F", u8"芽\U0001F33F", 2, 3);
    constexpr std::uint8_t name_block[]{'8','B','I','M','l','u','n','i', 0,0,0,12, 0,0,0,3,
                                        0x82,0xbd,0xd8,0x3c,0xdf,0x3f,0,0};
    CHECK(!std::ranges::search(exported, name_block).empty());
    CHECK(!std::ranges::search(exported, std::string_view("Layer #2")).empty());
    trial("芽\U0001F33FZ", u8"芽\U0001F33FZ", 3, 4);
    trial("Layer #1", u8"Layer #1", 8, 8);
    for (std::size_t n : {253u, 254u})
        trial(std::string(n, 'q') + "\U0001F33F", std::u8string(n, u8'q') + u8"\U0001F33F",
              n + 1, n + 2);
    CHECK(copy.select(copy.view().target, 42).committed);
    CHECK(copy.rename(copy.view().target, "控").committed);
    CHECK(!copy.inspect_psd().layers[1].name_fits);
    CHECK(copy.select(copy.view().target, 7).committed);
    CHECK(copy.rename(copy.view().target, "彩").committed);
    CHECK(!copy.export_psd().empty());
}

void untouched_colours() {
    constexpr Rgba8 hidden{39, 51, 131, 0}, faint{1, 2, 3, 1};
    Planes planes{5, 5, {301, 5, 1}, {{1, "薄色", 65535, true, false,
                                      std::vector<Rgba8>(25, hidden)}}};
    planes.layers[0].pixels[4] = faint;
    planes.layers[0].pixels[12] = {255, 0, 0, 255};
    auto source = RasterCopy::create(planes, {302, 700, 1});
    const auto original = source.save();
    auto copy = RasterCopy::open(original, 303);
    // A full Surface round trip alone would lose both of these RGB triples.
    color::Surface control(5, 5);
    control.import_srgb8(copy.view().project.layers[0].rgba);
    CHECK(color::to_srgb8(control.pixel(0, 0)) == color::Srgba8{});
    CHECK(color::to_srgb8(control.pixel(4, 0)) != pixel(copy.view().project.layers[0], 4));
    const Sample tiny[]{{0, 0, 1, true}};
    const Sample stamp[]{{2, 2, 65535, true}};
    const auto start = copy.view().target;
    CHECK(!copy.paint(start, tiny, {20, 30, 40, 255}).committed);
    CHECK(copy.save() == original && copy.view().target == start);
    CHECK(copy.paint(start, stamp, {0, 0, 255, 128}, {2}).committed);
    const auto result = RasterCopy::open(copy.save(), 304);
    const auto& colour = result.view().project.layers[0];
    for (auto i : {0u, 4u, 20u, 24u})
        CHECK(pixel(colour, i) == pixel(source.view().project.layers[0], i));
    CHECK(pixel(colour, 12) == color::Srgba8{187, 0, 188, 255});
    CHECK(source.save() == original);
}

template<class F>
void expect_project_error(project::Error code, F operation) {
    try { operation(); }
    catch (const ProjectError& e) { CHECK(e.code == code); return; }
    throw std::runtime_error("expected project failure");
}

void failure_boundaries() {
    auto planes = name_fixture();
    constexpr CopyInfo info{62, 84, 42, 72};
    CHECK(rejects([&]{ (void)RasterCopy::create(planes, {60, 84, 42}); }));
    CHECK(rejects([&]{ (void)RasterCopy::create(planes, {62, 0, 42}); }));
    CHECK(rejects([&]{ (void)RasterCopy::create(planes, {62, 84, 41}); }));
    planes.layers[0].locked = true;
    expect_error<std::domain_error>([&]{ (void)RasterCopy::create(planes, info); });
    planes.layers[0].locked = false;
    planes.layers[0].opacity = 128;
    planes.layers[1].opacity = 129;
    auto copy = RasterCopy::create(planes, info);
    const auto report = copy.inspect_psd();
    CHECK(report.omits_dpi && report.layers[0].opacity == 0 && report.layers[1].opacity == 1);
    CHECK(report.layers[0].opacity_rounded && report.layers[1].opacity_rounded);
    expect_error<std::domain_error>([&]{ (void)copy.export_psd({false, true}); });
    expect_error<std::domain_error>([&]{ (void)copy.export_psd({true, false}); });
    auto psd = copy.export_psd({true, true});
    const auto original = psd;
    CHECK(copy.export_psd({true, true, psd.size()}) == psd);
    for (auto limit : {std::size_t{0}, psd.size() - 1}) {
        expect_error<std::length_error>([&]{ psd = copy.export_psd({true, true, limit}); });
        CHECK(psd == original);
    }
    auto stored = copy.save();
    const auto budget = stored.size();
    CHECK(copy.save(budget) == stored);
    expect_project_error(project::Error::LimitExceeded, [&]{ stored = copy.save(budget - 1); });
    expect_project_error(project::Error::LimitExceeded,
                         [&]{ (void)RasterCopy::open(stored, 63, budget - 1); });
    CHECK(rejects([&]{ (void)RasterCopy::open(stored, 0); }));
    auto bad = stored;
    bad.back() ^= 1;
    expect_project_error(project::Error::ChecksumMismatch, [&]{ (void)RasterCopy::open(bad, 64); });
    bad.pop_back();
    expect_project_error(project::Error::Truncated, [&]{ (void)RasterCopy::open(bad, 65); });
    const auto target = copy.view().target;
    CHECK(copy.select(target, 0).verdict == Verdict::Invalid);
    CHECK(copy.select(target, 9).verdict == Verdict::Invalid);
    CHECK(copy.rename({62, 0, 42}, "古い選択").verdict == Verdict::Stale);
    for (const auto& label : {std::string("a\0b", 3), std::string("\xed\xa0\x80"),
                              std::string(1025, 'x')})
        CHECK(copy.rename(target, label).verdict == Verdict::Invalid);
    const Sample stroke[]{{0, 0, 65535, true}};
    const Sample outside[]{{0, 0, 65535, true}, {2, 0, 65535, true}};
    const Sample hover[]{{0, 0, 65535, false}};
    const color::Srgba8 ink{244, 0, 4, 255};
    for (const auto brush : {Brush{0}, Brush{1, 2}, Brush{1, 1, true}})
        CHECK(copy.paint(target, stroke, ink, brush).verdict == Verdict::Invalid);
    CHECK(copy.paint(target, {}, ink).verdict == Verdict::Invalid);
    CHECK(copy.paint(target, outside, ink).verdict == Verdict::Invalid);
    CHECK(copy.paint(target, hover, ink).verdict == Verdict::Invalid);
    CHECK(copy.view().target == target && copy.save() == stored);
    CHECK(copy.select(target, 42).committed);
    CHECK(copy.paint(copy.view().target, stroke, ink).verdict == Verdict::Invalid);
    CHECK(copy.select(copy.view().target, 7).committed);
    CHECK(copy.save() == stored && copy.export_psd({true, true}) == original);
    CHECK(copy.rename(copy.view().target, std::string(1024, 'x')).committed);
    CHECK(!copy.inspect_psd().layers[1].name_fits);
    CHECK(copy.rename(copy.view().target, "").committed);
    const auto empty = RasterCopy::open(copy.save(), 66);
    CHECK(empty.view().project.layers[1].name.empty());
    planes.layers[1].opacity = 0;
    auto transparent = RasterCopy::create(planes, {67, 79, 42});
    CHECK(transparent.paint(transparent.view().target, stroke, ink).verdict == Verdict::Invalid);
}

void copy_preflight() {
    Snapshot source{2, 1, {311, 1, 6}, {{6, "主線", 32768, true, false, {128, 129}},
                                        {2, "控", 65535, false, true, {257, 0}}}};
    const auto report = inspect_copy(source);
    CHECK(report[0].id == 6 && report[0].rounded == 2 && report[0].lost == 1);
    CHECK(report[1].id == 2 && report[1].rounded == 0 && report[1].locked);
    auto planes = to_planes(source);
    CHECK(planes.layers[0].pixels[0].a == 0 && planes.layers[0].pixels[1].a == 1);
    CHECK(planes.layers[1].pixels[0].a == 1);
    expect_error<std::domain_error>([&]{ (void)RasterCopy::create(planes, {312, 8, 7}); });
    CHECK(source.layers[1].locked && source.layers[0].pixels[0] == 128);
    source.layers[0].name.assign(1025, 'a');
    CHECK(!inspect_copy(source)[0].name_fits);
    expect_error<std::length_error>([&]{ (void)inspect_copy(source, 3); });
    expect_error<std::length_error>([&]{ (void)RasterCopy::create(to_planes(source), {313, 8, 7}); });
}

void format_limits() {
    Planes planes{30000, 1, {501, 0, 1}, {{1, "横長", 65535, true, false,
                                          std::vector<Rgba8>(30000)}}};
    auto at_limit = RasterCopy::create(planes, {502, 8, 1});
    CHECK(at_limit.inspect_psd().dimensions_fit && !at_limit.export_psd().empty());
    ++planes.width;
    planes.layers[0].pixels.emplace_back();
    auto wider = RasterCopy::create(planes, {503, 8, 1});
    CHECK(!wider.inspect_psd().dimensions_fit && rejects([&]{ (void)wider.export_psd(); }));
    const auto layered = RasterCopy::open(wider.save(), 504);
    CHECK(layered.view().project == wider.view().project);
    planes.width = 1;
    planes.layers[0].pixels.resize(1);
    for (LayerId id = 2; id <= project::max_layers; ++id)
        planes.layers.push_back({id, "同名", 65535, true, false, {{}}});
    const auto last = std::numeric_limits<LayerId>::max();
    auto many = RasterCopy::create(planes, {505, 9, last});
    auto reopened = RasterCopy::open(many.save(), 506);
    CHECK(!reopened.view().project.next_layer_id());
    CHECK(reopened.inspect_psd().layers.size() == project::max_layers);
    CHECK(reopened.export_psd() == many.export_psd());
    planes.layers.push_back({last, "過多", 65535, true, false, {{}}});
    expect_error<std::length_error>([&]{ (void)RasterCopy::create(planes, {507, 9, last}); });
}

std::string_view example(std::string_view operation, std::string_view field) {
    const auto* entry = lookup(operation, 1);
    CHECK(entry);
    const auto arg = std::ranges::find(entry->arguments, field, &Argument::name);
    CHECK(arg != entry->arguments.end());
    return arg->example;
}

template<class T>
T paint_example(std::string_view field) {
    const auto value = example("bridge.paint", field);
    T number{};
    const auto end = value.data() + value.size();
    const auto parsed = std::from_chars(value.data(), end, number);
    CHECK(parsed.ec == std::errc{} && parsed.ptr == end);
    return number;
}

void operation_parity() {
    const auto entries = operations();
    std::array<unsigned, std::variant_size_v<Binding>> exercised{};
    CHECK(entries.size() == exercised.size());
    for (const auto& op : entries) {
        CHECK(!op.id.empty() && !op.purpose.empty() && !op.arguments.empty());
        CHECK(!op.result.empty() && !op.failure_and_recovery.empty());
        CHECK(lookup(op.id, 1) == &op && !lookup(op.id, 2));
        for (const auto& arg : op.arguments) {
            CHECK(!arg.name.empty() && !arg.type.empty() && !arg.range.empty() && !arg.example.empty());
            if (arg.name == "pixel_limit") CHECK(arg.default_value == std::to_string(default_pixel_limit));
            if (arg.name == "byte_limit") {
                const auto limit = op.id == "bridge.export_psd" ? psd::default_byte_limit
                                                                : project::default_byte_limit;
                CHECK(arg.default_value == std::to_string(limit));
            }
        }
    }
    CHECK(!lookup("bridge.unknown", 1));
    auto bind = [&]<class F>(std::string_view id, F symbol) {
        const auto* op = lookup(id, 1);
        CHECK(op && std::holds_alternative<F>(op->call));
        const auto fn = std::get<F>(op->call);
        CHECK(fn == symbol);
        ++exercised[op->call.index()];
        return fn;
    };
    core::Document doc(11, 5, 5);
    CHECK(doc.create_layer(doc.target()) == Verdict::Ready);
    const auto plain = bind("bridge.capture", static_cast<Capture>(&capture))(doc, 50);
    const LayerNames names{11, {{2, "線"}}};
    const auto ink = bind("bridge.capture_named", static_cast<NamedCapture>(&capture))(doc, names, 50);
    CHECK(plain && ink && plain->layers[1].name != ink->layers[1].name);
    CHECK(bind("bridge.inspect_copy", &inspect_copy)(*ink, 50)[1].rounded == 0);
    const auto planes = bind("bridge.to_planes", &to_planes)(*ink, 50);
    CHECK(bind("bridge.from_planes", &from_planes)(planes, 50) == *ink);
    auto copy = bind("bridge.create", &RasterCopy::create)(planes, {12, 91, 2});
    const auto view = bind("bridge.view", static_cast<ReadView>(&RasterCopy::view));
    CHECK(std::invoke(view, copy).target == Target{12, 0, 2});
    const auto select = bind("bridge.select", &RasterCopy::select);
    const auto rename = bind("bridge.rename", &RasterCopy::rename);
    const auto paint = bind("bridge.paint", &RasterCopy::paint);
    const Sample samples[]{{paint_example<int>("samples[].x"), paint_example<int>("samples[].y"),
                            paint_example<std::uint16_t>("samples[].pressure"),
                            example("bridge.paint", "samples[].contact") == "true"}};
    const color::Srgba8 ink_colour{paint_example<std::uint8_t>("ink.r"), paint_example<std::uint8_t>("ink.g"),
                                  paint_example<std::uint8_t>("ink.b"), paint_example<std::uint8_t>("ink.a")};
    const Brush brush{paint_example<int>("brush.radius"), paint_example<int>("brush.spacing"),
                      example("bridge.paint", "brush.eraser") != "false"};
    CHECK(std::invoke(select, copy, Target{12, 0, 2}, LayerId{1}).committed);
    CHECK(std::invoke(rename, copy, Target{12, 1, 1}, example("bridge.rename", "name")).committed);
    CHECK(std::invoke(paint, copy, Target{12, 2, 1}, std::span<const Sample>(samples),
                      ink_colour, brush).committed);
    const auto saved = std::invoke(bind("bridge.save", &RasterCopy::save), copy, 4096);
    auto reopened = bind("bridge.open", &RasterCopy::open)(saved, 13, 4096);
    CHECK(reopened.view().target == Target{13, 0, 1});
    const auto check = std::invoke(bind("bridge.inspect_psd", &RasterCopy::inspect_psd), reopened);
    CHECK(check.layers[0].name_fits && !check.layers[0].opacity_rounded);
    const auto output = std::invoke(bind("bridge.export_psd", &RasterCopy::export_psd),
                                    reopened, PsdOptions{false, false, 4096});
    CHECK(std::ranges::all_of(exercised, [](auto n){ return n == 1; }));

    auto direct = RasterCopy::create(to_planes(*capture(doc, names)), {14, 91, 2});
    CHECK(direct.select(direct.view().target, 1).committed);
    CHECK(direct.rename(direct.view().target, "彩色").committed);
    const Sample dot[]{{2, 3, 65535, true}};
    CHECK(direct.paint(direct.view().target, dot, {12, 34, 56, 255}).committed);
    CHECK(pixel(reopened.view().project.layers[0], 17) == color::Srgba8{12, 34, 56, 255});
    CHECK(direct.save() == saved && direct.export_psd() == output);
}

} // namespace

int main(int argc, char** argv) {
    const bool files = argc == 2 && std::string_view(argv[1]) == "--files";
    CHECK(argc == 1 || files);
    layered_drawing_loop(files);
    replay_and_conflict();
    psd_name_boundaries();
    untouched_colours();
    failure_boundaries();
    copy_preflight();
    format_limits();
    operation_parity();
    independent_layers();
    committed_only();
    all_alpha_values();
    invalid_inputs();
    labels();
    corners(257, 129);
    corners(1920, 1080);
    corners(4096, 4096);
    std::puts("Not covered: 16-bit project restore, PSD import, GUI, CLI, MCP, hardware.");
}
