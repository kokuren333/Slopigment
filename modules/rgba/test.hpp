// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "modules/rgba/module.hpp"
#include "test_support.hpp"
#include <vector>

#ifdef NDEBUG
#error The RGBA transaction tests must keep assertions enabled.
#endif

namespace slopigment::studio::rgba::test {
using color::Dab;
using color::Overlap;
using color::Phase;
using color::Pressure;
using color::Rgba16;
using color::RoundBrush;
using color::StrokeKey;
using color::Surface;
using Status = color::PaintStatus;

constexpr Target initial{91, 12, (LayerId{1} << 45) + 17};
constexpr Rgba16 red{65535, 0, 0, 65535}, blue{0, 0, 65535, 65535};
constexpr Rgba16 tint{263, 35001, 293, 41113};

constexpr Dab point(int x, int y, std::uint16_t pressure = 65535) {
    return {{x, y, pressure, true}};
}

inline Result stroke(StrokeEditor& editor, RoundBrush brush, std::span<const Dab> dabs,
                     Origin origin = Origin::Human) {
    const auto s = editor.state().paint;
    return editor.paint({{s.target, origin, 0, s.last.id + 1}, brush, dabs});
}

inline Result tap(StrokeEditor& editor, RoundBrush brush, Dab dab) {
    return stroke(editor, brush, std::span(&dab, 1));
}

inline std::vector<Rgba16> read(const Surface& surface) {
    std::vector<Rgba16> result;
    result.reserve(static_cast<std::size_t>(surface.width() * surface.height()));
    for (int y = 0; y < surface.height(); ++y)
        for (int x = 0; x < surface.width(); ++x)
            result.push_back(surface.pixel(x, y));
    return result;
}

void check_dirty(const Surface&, const std::vector<Rgba16>& before, const Result&);
void precision();
void allocations();
} // namespace slopigment::studio::rgba::test
