// SPDX-License-Identifier: Apache-2.0
#include "product/generation/api.hpp"
#include <stdexcept>

namespace slopigment::studio::integration {

core::Result Session::accept_layer(const generation::Placement& placement, core::LayerPosition position) {
    const auto& image = placement.image;
    auto result = document_.accept_rgba8(placement.target, placement.x, placement.y,
                                         image.width, image.height, image.rgba, position);
    if (result.committed) {
        sync_target();
        result.damage.include(take_preview_damage());
    }
    return result;
}

} // namespace slopigment::studio::integration

namespace slopigment::studio::generation {

core::Result accept(integration::Session& session, const Placement& placement) {
    return session.accept_layer(placement, core::LayerPosition::Top);
}

void set_paint(integration::Session& session, Paint paint) {
    const auto p = paint.foreground;
    if (p.r > p.a || p.g > p.a || p.b > p.a || paint.pickup < 0 || paint.pickup > 65535 ||
        paint.deposit < 0 || paint.deposit > 65535)
        throw std::invalid_argument("invalid brush paint");

    // An in-flight stroke keeps the paint captured on Begin.
    session.paint_ = {p, static_cast<std::uint16_t>(paint.pickup),
                      static_cast<std::uint16_t>(paint.deposit), paint.wet};
}

} // namespace slopigment::studio::generation
