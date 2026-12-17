// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "product/generation/api.hpp"
#include "test_support.hpp"
#include <utility>
#include <vector>

namespace slopigment::studio::chroma_test {
using color::Rgba16;
using integration::Session;
using generation::accept;
using generation::composite;
using generation::has_color;
using generation::layer_pixel;
using generation::set_paint;
using generation::Paint;
using generation::Placement;

constexpr Rgba16 white{65535, 65535, 65535, 65535};
constexpr Rgba16 black{0, 0, 0, 65535};
constexpr Rgba16 red{65535, 0, 0, 65535};
constexpr Rgba16 green{0, 65535, 0, 65535};
constexpr Rgba16 blue{0, 0, 65535, 65535};

inline bool same(Bounds a, Bounds b) {
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

inline void refused(core::Result result, Verdict verdict = Verdict::Invalid) {
    CHECK(result.verdict == verdict && !result.committed && result.damage.empty());
}

inline void select(Session& s, LayerId id) {
    CHECK(s.select_layer(s.document().target(), id) == Verdict::Ready);
    CHECK(s.workspace().target() == s.document().target());
}

inline LayerId add(Session& s, gui::RgbaImage image, int x = 0, int y = 0) {
    const auto& doc = s.document();
    const auto before = doc.target();
    const auto count = doc.layers().layer_count();
    const auto r = accept(s, {before, x, y, std::move(image)});
    CHECK(r.committed && r.verdict == Verdict::Ready && !r.damage.empty());
    CHECK(s.workspace().target() == doc.target());
    CHECK(doc.target() == Target{before.document, before.revision + 1, before.layer});
    CHECK(doc.layers().layer_count() == count + 1);
    CHECK(has_color(doc) && doc.undo_layer() == doc.layers().layer_at(count).id);
    return *doc.undo_layer();
}

inline void dot(Session& s, int x, int y, std::uint16_t pressure = 65535, Brush brush = {}) {
    const auto b = s.mapped_ink({Event::Begin, 5, {x, y, pressure, true}}, brush);
    CHECK(b.verdict == Verdict::Ready && !b.committed && !b.damage.empty());
    CHECK(s.mapped_ink({Event::End, 5, {}}, {}).committed);
}

// Independent fixed-point reference. Round layer opacity before source-over.
inline Rgba16 scale(Rgba16 p, std::uint32_t level) {
    auto component = [level](std::uint16_t c) { return std::uint16_t((c * level + 32767u) / 65535u); };
    return {component(p.r), component(p.g), component(p.b), component(p.a)};
}

inline Rgba16 over(Rgba16 p, Rgba16 d, unsigned opacity = 65535) {
    const auto s = scale(p, opacity);
    const auto rest = scale(d, 65535 - s.a);
    return {std::uint16_t(s.r + rest.r), std::uint16_t(s.g + rest.g),
            std::uint16_t(s.b + rest.b), std::uint16_t(s.a + rest.a)};
}

inline std::vector<Rgba16> raw(const core::Document& d, LayerId id) {
    std::vector<Rgba16> result;
    for (int y = 0; y < d.layers().height(); ++y)
        for (int x = 0; x < d.layers().width(); ++x)
            result.push_back(layer_pixel(d, id, x, y));
    return result;
}

void composition_checks();
void pen_checks();
void allocation_checks();

} // namespace slopigment::studio::chroma_test
