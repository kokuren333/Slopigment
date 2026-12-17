// SPDX-License-Identifier: Apache-2.0
#include "product/generation/creative.hpp"
#include "product/gui/export.hpp"
#include "product/slpj/module.hpp"
#include "test_support.hpp"
#include <algorithm>
#include <climits>
#include <limits>
#include <utility>

namespace {
using namespace slopigment;
using namespace slopigment::studio;
using color::Rgba16;
using creative::Job;
using creative::Mode;
using creative::Proposal;
using creative::place;
using creative::preview_pixel;
using gui::RgbaImage;
using integration::Session;
using Pixels = std::vector<Rgba16>;
constexpr Rgba16 white{65535, 65535, 65535, 65535};
constexpr Rgba16 black{0, 0, 0, 65535};
constexpr Rgba16 red{65535, 0, 0, 65535};

Job job(const core::Document& doc, Mode mode, Bounds region) {
    Job result;
    result.request.target = doc.target();
    result.request.region = region;
    result.mode = mode;
    result.width = doc.layers().width();
    result.height = doc.layers().height();
    return result;
}

bool same(Bounds a, Bounds b) {
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

struct Plane {
    LayerId id;
    bool visible, locked;
    std::uint16_t opacity;
    std::string name;
    Pixels pixels;
    bool operator==(const Plane&) const = default;
};

std::vector<Plane> art(const core::Document& doc) {
    const auto& layers = doc.layers();
    const auto paper = layers.layer_at(0);
    CHECK(!paper.id && paper.visible && paper.opacity == 65535);
    std::vector<Plane> result;
    for (std::size_t i = 1; i < layers.layer_count(); ++i) {
        const auto info = layers.layer_at(i);
        Plane plane{info.id, info.visible, doc.locked(info.id), info.opacity,
                    std::string(layers.name(info.id)), {}};
        const auto view = doc.layer_pixels(info.id);
        for (int y = 0; y < layers.height(); ++y)
            for (int x = 0; x < layers.width(); ++x)
                plane.pixels.push_back(view.pixel(x, y));
        result.push_back(std::move(plane));
    }
    return result;
}

// Independent opacity and source-over arithmetic on the expected stack.
Pixels flatten(const std::vector<Plane>& stack, Rgba16 paper) {
    auto scale = [](Rgba16 p, unsigned opacity) {
        auto f = [opacity](unsigned v) { return std::uint16_t((v * opacity + 32767) / 65535); };
        return Rgba16{f(p.r), f(p.g), f(p.b), f(p.a)};
    };
    Pixels result(stack.front().pixels.size(), paper);
    for (const auto& plane : stack) {
        if (!plane.visible) continue;
        for (std::size_t i = 0; i < result.size(); ++i) {
            const auto s = scale(plane.pixels[i], plane.opacity);
            const auto d = scale(result[i], 65535 - s.a);
            result[i] = {std::uint16_t(s.r + d.r), std::uint16_t(s.g + d.g),
                         std::uint16_t(s.b + d.b), std::uint16_t(s.a + d.a)};
        }
    }
    return result;
}

Pixels frame(const core::Document& doc, const Proposal* proposal = nullptr) {
    Pixels pixels;
    for (int y = 0; y < doc.layers().height(); ++y)
        for (int x = 0; x < doc.layers().width(); ++x)
            pixels.push_back(proposal ? preview_pixel(doc, *proposal, x, y)
                                      : generation::composite(doc, x, y));
    return pixels;
}

void refused(Session& s, const Proposal& p, Verdict expected = Verdict::Invalid) {
    const auto& doc = s.document();
    const auto before = art(doc);
    const auto target = doc.target();
    const auto last = doc.layers().last_layer_id();
    const auto depth = doc.undo_depth(), redo = doc.redo_depth(), bytes = doc.history_bytes();
    CHECK(frame(doc, &p) == frame(doc));
    const auto result = creative::accept(s, p);
    CHECK(!result.committed && result.verdict == expected && result.damage.empty());
    CHECK(doc.target() == target && s.workspace().target() == target && art(doc) == before);
    CHECK(doc.undo_depth() == depth && doc.redo_depth() == redo && doc.history_bytes() == bytes);
    CHECK(doc.layers().last_layer_id() == last);
}

// Verify every pixel, every pre-existing ID and attribute, and one history
// step each way. Exercise real PNG encoding with and without fixed paper.
void cycle(Session& s, const Proposal& p) {
    const auto& doc = s.document();
    const auto& layers = doc.layers();
    const auto target = doc.target();
    const auto depth = doc.undo_depth();
    const auto original = art(doc);
    const auto before = frame(doc);
    const auto id = layers.last_layer_id() + 1;
    CHECK(p.layer.target == target && p.layer.x == p.region.left && p.layer.y == p.region.top);
    CHECK(p.layer.image.width == p.region.right - p.region.left);
    CHECK(p.layer.image.height == p.region.bottom - p.region.top);
    Plane added{id, true, false, 65535, {}, Pixels(before.size())};
    Bounds damage{};
    std::size_t offset = 0;
    for (int y = p.region.top; y < p.region.bottom; ++y) {
        for (int x = p.region.left; x < p.region.right; ++x, offset += 4) {
            const auto* c = p.layer.image.rgba.data() + offset;
            added.pixels[y * layers.width() + x] = color::from_srgb8({c[0], c[1], c[2], c[3]});
            if (c[3]) damage.include({x, y, x + 1, y + 1});
        }
    }
    auto expected = original;
    const bool background = p.mode == Mode::Background;
    expected.insert(background ? expected.begin() : expected.end(), std::move(added));
    const auto visible = flatten(expected, white);
    const auto transparent = flatten(expected, {});
    CHECK(frame(doc, &p) == visible);
    CHECK(preview_pixel(doc, p, INT_MIN, 0) == Rgba16{} && preview_pixel(doc, p, 0, INT_MAX) == Rgba16{});
    CHECK(doc.target() == target && art(doc) == original && doc.undo_depth() == depth);
    auto check_state = [&](int revisions, std::size_t undo, std::size_t redo) {
        CHECK(doc.target() == Target{target.document, target.revision + revisions, target.layer});
        CHECK(s.workspace().target() == doc.target() && doc.undo_depth() == undo && doc.redo_depth() == redo);
    };
    auto check_adopted = [&] {
        CHECK(art(doc) == expected && frame(doc) == visible);
        CHECK(gui::read_linear_rgba_png(gui::encode_png(doc, gui::PngBackground::WhitePaper)).pixels == visible);
        CHECK(gui::read_linear_rgba_png(gui::encode_png(doc)).pixels == transparent);
        CHECK(gui::read_linear_rgba_png(gui::encode_png(doc, gui::PngBackground::Transparent)).pixels == transparent);
    };
    const auto result = creative::accept(s, p);
    CHECK(result.committed && result.verdict == Verdict::Ready && same(result.damage, damage));
    check_state(1, depth + 1, 0);
    CHECK(doc.undo_layer() == id);
    check_adopted();
    refused(s, p, Verdict::Stale);
    const auto undo = s.undo();
    CHECK(undo.committed && same(undo.damage, damage));
    check_state(2, depth, 1);
    CHECK(art(doc) == original && frame(doc) == before);
    refused(s, p, Verdict::Stale);
    const auto redo = s.redo();
    CHECK(redo.committed && same(redo.damage, damage));
    check_state(3, depth + 1, 0);
    CHECK(doc.undo_layer() == id + 1);
    (background ? expected.front() : expected.back()).id = id + 1;
    check_adopted();
}

void protected_subject() {
    const LayerModel::InitialLayer layers[]{{{17}, "subject"}, {{3, false}, "draft"},
                                             {{8, true, 0}, "muted"}, {{2}, "ink"}};
    core::RasterSnapshot input(5, 3, layers, 2, 42, 300, 7);
    input.insert_tile(17, 0, 0, Canvas::Tile{0, 32768, 65535});
    input.insert_tile(3, 0, 0, Canvas::Tile{65535});
    input.insert_tile(8, 0, 0, Canvas::Tile{65535});
    input.lock_layer(17);
    input.lock_layer(3);
    Session s(10, std::move(input));
    const auto& doc = s.document();
    CHECK(generation::accept(s, {doc.target(), 1, 0, {1, 1, {0, 255, 0, 177}}}).committed);
    CHECK(s.select_layer(doc.target(), 43) == Verdict::Ready);
    CHECK(s.set_opacity(doc.target(), 41234) == Verdict::Ready);
    CHECK(s.set_locked(doc.target(), true) == Verdict::Ready);
    CHECK(s.select_layer(doc.target(), 17) == Verdict::Ready);
    const auto p = place(job(doc, Mode::Background, {0, 0, 5, 3}), {1, 1, {255, 0, 0, 255}});
    CHECK(preview_pixel(doc, p, 0, 0) == red && preview_pixel(doc, p, 2, 0) == black);
    cycle(s, p);
    CHECK(doc.dpi() == 300 && doc.layers().layer_at(1).id == 45 && doc.target().layer == 17);
    // A second background stays below even the first one. Selection can
    // remain on a hidden locked sketch without making it visible.
    CHECK(s.select_layer(doc.target(), 3) == Verdict::Ready);
    cycle(s, place(job(doc, Mode::Background, {1, 1, 4, 3}), {1, 1, {0, 0, 255, 255}}));
    CHECK(doc.layers().layer_at(2).id == 45 && generation::composite(doc, 2, 2) == red);
    CHECK(s.undo().committed && s.undo().committed && doc.layers().layer_at(1).id == 17);
    CHECK(s.redo().committed && s.redo().committed && doc.layers().layer_at(3).id == 17);
    CHECK(generation::composite(doc, 2, 2) == red);
}

void alpha_and_paint() {
    Session s(11, 4, 2);
    const auto& doc = s.document();
    auto j = job(doc, Mode::Background, {0, 0, 4, 2});
    j.request.transparent = true;
    const RgbaImage stripe{4, 1, {20, 30, 255, 0, 0, 0, 255, 127, 255, 255, 255, 255, 0, 0, 0, 255}};
    const auto bg = place(j, stripe);
    CHECK(preview_pixel(doc, bg, 0, 0) == white && preview_pixel(doc, bg, 2, 0) == white);
    cycle(s, bg);
    const auto background = *doc.undo_layer();
    CHECK(generation::layer_pixel(doc, background, 0, 0) == Rgba16{});
    CHECK(generation::layer_pixel(doc, background, 2, 0) == white);
    auto brush = job(doc, Mode::Paint, {1, 0, 4, 2});
    const RgbaImage strokes{3, 2, {1, 2, 3, 0, 33, 111, 2, 1, 90, 90, 90, 0,
                                   255, 0, 0, 98, 0, 255, 0, 255, 255, 0, 0, 0}};
    const auto p = place(brush, strokes);
    CHECK(p.mode == Mode::Paint && p.layer.image.rgba == strokes.rgba && same(p.region, brush.request.region));
    CHECK(rejects([&] { (void)place(brush, stripe); }));
    cycle(s, p);
    CHECK(generation::layer_pixel(doc, *doc.undo_layer(), 0, 1) == Rgba16{});
    CHECK(s.undo().committed && s.undo().committed && !doc.layers().has_color());
    CHECK(!s.undo().committed && s.redo().committed && s.redo().committed);
    CHECK(doc.layers().layer_at(2).id == 1 && doc.layers().layer_at(3).id == doc.undo_layer());
}

void retouch() {
    Session s(12, 67, 66);
    const auto& doc = s.document();
    CHECK(s.mapped_ink({Event::Begin, 1, {63, 63, 65535, true}}, {3}).verdict == Verdict::Ready);
    CHECK(s.mapped_ink({Event::End, 1, {}}, {}).committed);
    auto j = job(doc, Mode::Retouch, {62, 62, 65, 65});
    j.context = RgbaImage{3, 3, std::vector<std::uint8_t>(36, 255)};
    j.request.transparent = true;
    const auto p = place(j, {2, 1, {255, 0, 0, 255, 0, 0, 255, 0}});
    const std::vector<std::uint8_t> row{255, 0, 0, 255, 255, 0, 0, 128, 0, 0, 0, 0};
    CHECK(p.layer.image.rgba.size() == 3 * row.size());
    for (int y = 0; y < 3; ++y)
        CHECK(std::equal(row.begin(), row.end(), p.layer.image.rgba.begin() + y * row.size()));
    CHECK(preview_pixel(doc, p, 63, 63) == Rgba16{32896, 0, 0, 65535});
    CHECK(preview_pixel(doc, p, 64, 63) == black);
    cycle(s, p);
    CHECK(generation::layer_pixel(doc, *doc.undo_layer(), 65, 63) == Rgba16{});
    const auto cover = place(job(doc, Mode::Retouch, j.request.region), {1, 1, {255, 255, 255, 255}});
    CHECK(preview_pixel(doc, cover, 63, 63) == white);
    cycle(s, cover);
    CHECK(doc.layer_pixels(*doc.undo_layer()).color_tile_count() == 4);
    CHECK(s.undo().committed && s.undo().committed && doc.undo_depth() == 1);
    CHECK(generation::composite(doc, 63, 63) == black && s.undo().committed);
    CHECK(generation::composite(doc, 63, 63) == white && doc.undo_depth() == 0);
}

void canvas_and_sampling() {
    Session s(13, 4, 3);
    const auto& doc = s.document();
    const auto full = job(doc, Mode::Canvas, {0, 0, 4, 3});
    const auto p = place(full, {1, 2, {255, 0, 0, 255, 0, 0, 255, 255}});
    CHECK(preview_pixel(doc, p, 3, 0) == red);
    CHECK(preview_pixel(doc, p, 0, 1) == color::from_srgb8({188, 0, 188, 255}));
    CHECK(preview_pixel(doc, p, 3, 2) == Rgba16{0, 0, 65535, 65535});
    cycle(s, p);
    const auto tiny = job(doc, Mode::Retouch, {3, 2, 4, 3});
    const auto edge = place(tiny, {2, 2, {255, 0, 0, 255, 0, 255, 0, 0,
                                          0, 0, 255, 0, 255, 0, 0, 255}});
    CHECK(edge.layer.image.rgba == std::vector<std::uint8_t>({255, 0, 0, 128}));
    cycle(s, edge);
    // Extreme aspect changes must not walk a 32768-square intermediate.
    Session large(14, 32768, 32768);
    for (int w : {1, 32768}) {
        const int h = 32769 - w;
        const auto strip = job(large.document(), Mode::Retouch, {0, 0, w, h});
        const auto q = place(strip, {h, w, std::vector<std::uint8_t>(32768 * 4, 255)});
        CHECK(q.layer.image.width == w && q.layer.image.height == h);
        CHECK(q.layer.image.rgba == std::vector<std::uint8_t>(32768 * 4, 255));
    }
}

void invalid_input() {
    Session s(15, 5, 4);
    const auto& doc = s.document();
    const auto j = job(doc, Mode::Retouch, {1, 1, 4, 3});
    const RgbaImage fill{1, 1, {99, 48, 4, 255}};
    auto invalid = [&](Job bad) { CHECK(rejects([&] { (void)place(bad, fill); })); };
    for (auto bounds : {Bounds{}, Bounds{INT_MIN, 0, INT_MAX, 1}, Bounds{0, -1, 4, 2},
                        Bounds{2, 0, 1, 2}, Bounds{1, 1, 6, 3}, Bounds{1, 1, 3, 5}})
        invalid(job(doc, Mode::Retouch, bounds));
    invalid(job(doc, Mode::Canvas, j.request.region));
    invalid(job(doc, static_cast<Mode>(-1), j.request.region));
    auto bad = j;
    bad.request.target.document = 0;
    invalid(bad);
    bad = j;
    bad.request.target.layer = 0;
    invalid(bad);
    bad = j;
    bad.context = fill;
    invalid(bad);
    bad = j;
    bad.width = bad.height = 32768;
    bad.request.region = {0, 0, 32768, 513};
    invalid(bad);
    for (int n : {INT_MIN, 0, 32769, INT_MAX}) {
        bad = j;
        bad.width = n;
        invalid(bad);
        CHECK(rejects([&] { (void)place(j, {1, n, fill.rgba}); }));
    }
    CHECK(rejects([&] { (void)place(j, {1, 1, {1, 2, 3}}); }));
    CHECK(rejects([&] { (void)place(j, {1, 1, {1, 2, 3, 4, 5}}); }));
    const auto p = place(j, fill);
    auto reject = [&](auto change) {
        auto q = p;
        change(q);
        refused(s, q);
    };
    reject([](auto& q) { q.layer.x = 0; });
    reject([](auto& q) { q.layer.y = INT_MIN; });
    reject([](auto& q) { ++q.region.right; });
    reject([](auto& q) { q.region.left = INT_MIN; });
    reject([](auto& q) { q.layer.image.rgba.pop_back(); });
    reject([](auto& q) { q.layer.image.width = INT_MAX; });
    reject([](auto& q) { q.layer.image.height = -1; });
    reject([](auto& q) { q.layer.target.layer = 0; });
    reject([](auto& q) { q.mode = Mode::Canvas; });
    reject([](auto& q) { q.mode = static_cast<Mode>(97); });
    refused(s, place(job(doc, Mode::Background, j.request.region), {1, 1, {123, 55, 1, 0}}));
    CHECK(s.set_locked(doc.target(), true) == Verdict::Ready);
    refused(s, place(job(doc, Mode::Retouch, j.request.region), fill));
    CHECK(s.set_locked(doc.target(), false) == Verdict::Ready);
    CHECK(s.set_visible(doc.target(), false) == Verdict::Ready);
    refused(s, place(job(doc, Mode::Paint, {0, 0, 1, 1}), fill));
}

void conflicts() {
    Session s(16, 4, 3);
    const auto& doc = s.document();
    CHECK(s.create_layer(doc.target()) == Verdict::Ready);
    CHECK(s.mapped_ink({Event::Begin, 5, {0, 0, 65535, true}}, {}).verdict == Verdict::Ready);
    CHECK(s.mapped_ink({Event::End, 5, {}}, {}).committed && s.undo().committed);
    CHECK(doc.redo_depth() == 1);
    const auto p = place(job(doc, Mode::Background, {0, 0, 4, 3}), {1, 1, {7, 79, 209, 210}});
    auto q = p;
    ++q.layer.target.document;
    refused(s, q, Verdict::Stale);
    q = p;
    q.layer.target.layer = 1;
    refused(s, q, Verdict::Stale);
    q = p;
    --q.layer.target.revision;
    refused(s, q, Verdict::Stale);
    CHECK(s.mapped_ink({Event::Begin, 9, {1, 1, 32768, true}}, {}).verdict == Verdict::Ready);
    refused(s, p, Verdict::Busy);
    CHECK(doc.drawing() && s.capture_lost()->verdict == Verdict::Ready);
    CHECK(doc.target() == p.layer.target && s.redo().committed);
    refused(s, p, Verdict::Stale);
    CHECK(s.undo().committed);
    cycle(s, place(job(doc, Mode::Background, p.region), p.layer.image));
    // A small history budget must fail before allocating an ID or layer.
    core::Document capped(17, 4, 3, {1, 32});
    const auto before = capped.target();
    const auto result = capped.accept_rgba8(before, 0, 0, 4, 3, p.layer.image.rgba,
                                            core::LayerPosition::AbovePaper);
    CHECK(!result.committed && result.history_limit_exceeded && capped.target() == before);
    CHECK(!capped.undo_depth() && capped.layers().last_layer_id() == 1);
}

void native_project() {
    const LayerModel::InitialLayer layers[]{{{81, false, 31111}, "sketch"}, {{2}, "subject"}};
    core::RasterSnapshot input(3, 1, layers, 81, 124, 600);
    input.insert_tile(81, 0, 0, Canvas::Tile{0, 11111, 1});
    input.insert_tile(2, 0, 0, Canvas::Tile{65535, 0, 42137});
    input.lock_layer(81);
    slpj::Buffer file;
    CHECK(slpj::encode(input, 900, file) == slpj::Error::None);
    slpj::Opened opened;
    CHECK(slpj::open(file, 18, opened) == slpj::Error::None);
    auto& s = *opened.session;
    const auto& doc = s.document();
    const auto original = art(doc);
    const auto p = place(job(doc, Mode::Background, {0, 0, 3, 1}), {1, 1, {31, 55, 80, 255}});
    CHECK(creative::accept(s, p).committed && doc.layers().layer_at(1).id == 125);
    const auto saved = file;
    CHECK(slpj::encode(doc, 900, file, {}, project::Structure::Masks) == slpj::Error::Unsupported && file == saved);
    CHECK(slpj::encode(doc, 900, file) == slpj::Error::None && file != saved);
    slpj::Opened colored;
    CHECK(slpj::open(file, 21, colored) == slpj::Error::None);
    const auto& restored_color = colored.session->document();
    CHECK(art(restored_color) == art(doc) && frame(restored_color) == frame(doc));
    CHECK(restored_color.layers().layer_at(1).id == 125 && restored_color.target().layer == 81);
    slpj::Buffer exact;
    CHECK(slpj::encode(restored_color, 900, exact) == slpj::Error::None && exact == file);
    CHECK(s.undo().committed && art(doc) == original);
    CHECK(slpj::encode(doc, 900, file) == slpj::Error::None);
    slpj::Opened reopened;
    CHECK(slpj::open(file, 19, reopened) == slpj::Error::None);
    const auto& restored = reopened.session->document();
    CHECK(art(restored) == original && restored.dpi() == 600 && restored.target().layer == 81);
    CHECK(restored.layers().last_layer_id() == 125);
    refused(*reopened.session, p, Verdict::Stale);
    CHECK(s.redo().committed && doc.layers().layer_at(1).id == 126);

    core::RasterSnapshot exhausted(3, 1, layers, 2, std::numeric_limits<LayerId>::max());
    Session full(20, std::move(exhausted));
    refused(full, place(job(full.document(), Mode::Background, p.region), p.layer.image));
}
} // namespace

int main() {
    protected_subject();
    alpha_and_paint();
    retouch();
    canvas_and_sampling();
    invalid_input();
    conflicts();
    native_project();
}
