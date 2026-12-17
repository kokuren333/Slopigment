// SPDX-License-Identifier: Apache-2.0
#include "product/generation/chroma/test.hpp"
#include <array>
#include <cmath>
#include <set>

namespace slopigment::studio::chroma_test {
namespace {

Rgba16 decode(color::Srgba8 s) {
    auto channel = [s](int v) {
        const auto p = v / 255.0;
        const double light = p <= 0.04045 ? p / 12.92 : std::pow((p + 0.055) / 1.055, 2.4);
        return std::uint16_t(std::lround(light * (s.a * 257)));
    };
    return {channel(s.r), channel(s.g), channel(s.b), std::uint16_t(s.a * 257)};
}

// Reconstruct a small frame from the sparse, unattenuated export view.
// The same code must handle promoted tiles, untouched ink and a hidden sketch.
void visible_stack() {
    Session s(40, 67, 3);
    const auto& d = s.document();
    const auto& layers = d.layers();
    dot(s, 1, 1, 20001);
    dot(s, 65, 1, 19005);
    CHECK(s.set_opacity(d.target(), 40000) == Verdict::Ready);
    set_paint(s, {{1, 551, 27001, 32769}});
    dot(s, 3, 1, 35121);
    CHECK(d.layer_pixels(1).color_tile_count() == 1);
    CHECK(layer_pixel(d, 1, 65, 1) == Rgba16{0, 0, 0, 19005});
    const auto hidden = add(s, {1, 1, {17, 255, 38, 255}}, 55, 0);
    select(s, hidden);
    CHECK(s.set_visible(d.target(), false) == Verdict::Ready);
    select(s, 1);
    const auto top = add(s, {3, 1, {30, 10, 50, 11, 255, 9, 190, 71, 255, 0, 0, 0}}, 63, 1);
    select(s, top);
    CHECK(s.set_opacity(d.target(), 43321) == Verdict::Ready);
    CHECK(s.create_layer(d.target()) == Verdict::Ready);
    set_paint(s, {});
    dot(s, 5, 2, 16383);

    std::vector<Rgba16> frame(67 * 3, white);
    std::size_t exported = 0;
    for (std::size_t index = 1; index < layers.layer_count(); ++index) {
        const auto info = layers.layer_at(index);
        std::vector<Rgba16> plane(frame.size());
        std::set<std::pair<int, int>> visited;
        d.layer_pixels(info.id).visit_tiles([&](int column, int row, const core::LayerPixels::Tile& tile) {
            CHECK(visited.emplace(column, row).second);
            ++exported;
            bool nonempty = false;
            for (int j = 0; j < 64; ++j)
                for (int i = 0; i < 64; ++i) {
                    const auto p = tile[std::size_t(j) * 64 + i];
                    CHECK(p.r <= p.a && p.g <= p.a && p.b <= p.a);
                    const int x = 64 * column + i, y = 64 * row + j;
                    if (x >= 67 || y >= 3) { CHECK(p == Rgba16{}); continue; }
                    nonempty |= p.a != 0;
                    plane[std::size_t(y) * 67 + x] = p;
                }
            CHECK(nonempty);
        });
        CHECK(raw(d, info.id) == plane);
        if (!info.visible) continue;
        for (std::size_t i = 0; i < frame.size(); ++i) frame[i] = over(plane[i], frame[i], info.opacity);
    }
    CHECK(exported == 6);
    for (int y = 0; y < 3; ++y)
        for (int x = 0; x < 67; ++x)
            CHECK(composite(d, x, y) == frame[std::size_t(y) * 67 + x]);
    CHECK(composite(d, 55, 0) == white && layer_pixel(d, hidden, 55, 0) == decode({17, 255, 38, 255}));
    CHECK(layer_pixel(d, top, 65, 1) == Rgba16{});

    // Existing alpha-only proposal requests read actual coverage even in
    // a promoted tile. Sending a detached request here performs no I/O.
    select(s, 1);
    const auto req = s.prepare({d.target(), integration::Kind::Edit, "local", "test", Bounds{3, 1, 4, 2}});
    CHECK(req);
    const auto data = s.dispatch(req, integration::Consent::Granted);
    CHECK(data && data->alpha == std::vector<std::uint16_t>{layer_pixel(d, 1, 3, 1).a});
    CHECK(s.cancel(req));
}

void normal_over() {
    Session s(41, 3, 1);
    const auto& d = s.document();
    const auto base = add(s, {3, 1, {220, 161, 108, 255, 220, 161, 108, 255, 220, 161, 108, 255}});
    const auto shadow = add(s, {3, 1, {131, 30, 171, 255, 131, 30, 171, 97, 131, 30, 171, 0}});
    const auto skin = decode({220, 161, 108, 255});
    const auto solid = decode({131, 30, 171, 255});
    const auto thin = decode({131, 30, 171, 97});
    CHECK(composite(d, 0, 0) == solid);
    CHECK(composite(d, 1, 0) == over(thin, skin));
    CHECK(composite(d, 2, 0) == skin);
    select(s, shadow);
    CHECK(s.set_opacity(d.target(), 21000) == Verdict::Ready);
    CHECK(layer_pixel(d, base, 0, 0) == skin && layer_pixel(d, shadow, 1, 0) == thin);
    CHECK(composite(d, 1, 0) == over(thin, skin, 21000));
    CHECK(composite(d, 0, 0) == over(solid, skin, 21000));

    // An edge with hidden, saturated RGB is downsampled before placement.
    Session edge(42, 1, 1);
    const auto t = edge.document().target();
    const auto p = generation::fit({t, {0, 0, 1, 1}, {}, {}, {}, true},
                                   {2, 1, {255, 30, 0, 255, 0, 10, 255, 0}}, 1, 1);
    CHECK(accept(edge, p).committed);
    CHECK(layer_pixel(edge.document(), 2, 0, 0) == decode({255, 30, 0, 128}));
}

void background_contrast() {
    Session s(43, 6, 1);
    const auto& d = s.document();
    dot(s, 1, 0, 65535, {2});
    const auto id = add(s, {4, 1, {255, 230, 148, 255, 255, 140, 14, 121,
                                    255, 230, 148, 255, 255, 140, 14, 121}}, 1, 0);
    const auto hot = decode({255, 230, 148, 255});
    const auto rim = decode({255, 140, 14, 121});
    CHECK(layer_pixel(d, id, 1, 0) == layer_pixel(d, id, 3, 0));
    CHECK(composite(d, 0, 0) == black && composite(d, 5, 0) == white);
    CHECK(composite(d, 1, 0) == hot && composite(d, 3, 0) == hot);
    CHECK(composite(d, 2, 0) == over(rim, black));
    CHECK(composite(d, 4, 0) == over(rim, white));
    // The core remains tinted over white. Compare numerical linear-light
    // contrast only, without predicting visibility on a device.
    const auto light = [](Rgba16 p) { return 2126 * p.r + 7152 * p.g + 722 * p.b; };
    CHECK(light(hot) < light(white) && light(hot) > light(white) - light(hot));
    CHECK(composite(d, 4, 0).g < 65535);
}

void tone_steps() {
    Session s(44, 4, 2);
    const auto& d = s.document();
    gui::RgbaImage fields{4, 2, {}}, bands{4, 2, {}};
    for (std::uint8_t v : {24, 232}) {
        for (std::uint8_t level : {54, 122, 183, 249}) {
            fields.rgba.insert(fields.rgba.end(), {v, v, v, 255});
            bands.rgba.insert(bands.rgba.end(), {level, level, level, 255});
        }
    }
    const auto ground = add(s, fields);
    const auto gray = add(s, bands);
    select(s, gray);
    CHECK(s.set_opacity(d.target(), 16384) == Verdict::Ready);
    for (int y = 0; y < 2; ++y) {
        int last = -1, byte = -1;
        for (int x = 0; x < 4; ++x) {
            const auto p = composite(d, x, y);
            CHECK(p == over(layer_pixel(d, gray, x, y), layer_pixel(d, ground, x, y), 16384));
            CHECK(p.a == 65535 && p.r == p.g && p.r == p.b);
            CHECK(p.r > last && color::to_srgb8(p).r > byte);
            last = p.r;
            byte = color::to_srgb8(p).r;
        }
    }
}

void ordered_layers() {
    Session a(45, 1, 1), b(46, 1, 1);
    const gui::RgbaImage pale{1, 1, {245, 245, 245, 160}};
    const gui::RgbaImage dark{1, 1, {36, 36, 36, 160}};
    add(a, pale);
    add(a, dark);
    add(b, dark);
    add(b, pale);
    const auto low = composite(a.document(), 0, 0);
    const auto high = composite(b.document(), 0, 0);
    const auto top = decode({245, 245, 245, 160}), bottom = decode({36, 36, 36, 160});
    CHECK(low == over(bottom, over(top, white)));
    CHECK(high == over(top, over(bottom, white)));
    CHECK(low.g < 32768 && high.g > 32768);
    CHECK(a.undo().committed && composite(a.document(), 0, 0) == over(top, white));
    CHECK(a.redo().committed && composite(a.document(), 0, 0) == low);
}

void gray_exact() {
    Session s(47, 5, 3);
    const auto& d = s.document();
    for (const auto v : {1, 32766, 32769, 65534}) {
        dot(s, 2, 1, std::uint16_t(v));
        CHECK(s.set_opacity(d.target(), 45293) == Verdict::Ready);
        CHECK(s.create_layer(d.target()) == Verdict::Ready);
    }
    CHECK(!has_color(d) && d.snapshot());
    const auto compare = [&] {
        for (int y = 0; y < 3; ++y)
            for (int x = 0; x < 5; ++x) {
                const auto g = d.layers().sample_gray(x, y);
                CHECK(composite(d, x, y) == Rgba16{g, g, g, 65535});
            }
    };
    compare();
    const auto gray = composite(d, 2, 1);
    const auto id = add(s, {1, 1, {240, 31, 71, 72}});
    CHECK(has_color(d) && composite(d, 2, 1) == gray);
    select(s, id);
    CHECK(s.set_visible(d.target(), false) == Verdict::Ready && composite(d, 2, 1) == gray);
    CHECK(s.set_visible(d.target(), true) == Verdict::Ready && s.undo().committed);
    compare();
}

} // namespace
void composition_checks() {
    visible_stack();
    normal_over();
    background_contrast();
    tone_steps();
    ordered_layers();
    gray_exact();
}
} // namespace slopigment::studio::chroma_test
