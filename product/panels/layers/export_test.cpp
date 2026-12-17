// SPDX-License-Identifier: Apache-2.0
#include "product/panels/layers/tests.hpp"
#include "product/gui/export.hpp"

namespace slopigment::studio::dockui::layers::tests {
void export_psd() {
    Rig rig;
    for (int i = 0; i < 3; ++i) {
        if (i) rig.apply(op::create);
        rig.dab(10+i*6,10,5);
    }
    rig.apply(op::opacity,2,128*257);
    rig.apply(op::visible,3,0);
    rig.apply(op::select,2);
    rig.draw();
    const auto original = bridge::capture(rig.doc);
    CHECK(original && original->layers.size() == 3);
    const auto encoded = gui::encode_psd(*original);
    const auto decoded = psd::read_psd(encoded);
    CHECK(decoded.can_rewrite() && decoded.warnings().empty() && decoded.layers().size() == 3);

    // Compare the actual panel order with the bottom-first decoded records.
    // The GUI encoder writes the names, not stable IDs for re-import.
    std::size_t n = decoded.layers().size();
    for (const auto& item : rig.view.controls) {
        if (item.operation != op::select) continue;
        CHECK(n > 0);
        const auto command = rig.panel.binding(item.hit.id);
        const auto& row = decoded.layers()[--n];
        const auto& src = original->layers[n];
        CHECK(command && command->layer == src.id);
        CHECK(row.name == gui::utf8(src.name) && row.visible == src.visible);
        CHECK(row.opacity == src.opacity/257);
        for (std::size_t i = 0; i < row.pixels.size(); ++i)
            CHECK(row.pixels[i].a == (src.pixels[i]+128)/257);
    }
    CHECK(n == 0);
    CHECK(decoded.preview()[10*32+10].r == 0);
    CHECK(decoded.preview()[10*32+16].r == 127);
    CHECK(decoded.preview()[10*32+22].r == 255);
    rig.click(rig.find(op::source));
    rig.click(rig.find(op::mode,0,1));
    rig.click(rig.find(op::clip));
    rig.click(rig.find(op::mask,0,4));
    CHECK(rig.panel.preview() == Preview{Source::InkPair,blend::Mode::Multiply,Mask::FourOpenings,true});
    CHECK(bridge::capture(rig.doc) == original);
    const auto after = gui::encode_psd(*bridge::capture(rig.doc));
    CHECK(encoded == after);
    const auto check = psd::read_psd(after);
    CHECK(std::ranges::equal(decoded.layers(),check.layers()));
    CHECK(psd::compare_previews(decoded,check).different == 0);

    // Never turn a normal-only export into a claim of round-trip support.
    psd::Layer unsupported{u8"描画層",0,0,32,20,decoded.layers()[1].pixels};
    const auto attempt = [&] { (void)psd::write_psd({32,20,{&unsupported,1}}); };
    unsupported.blend = psd::BlendMode::Multiply;
    CHECK(rejects(attempt));
    unsupported.blend = psd::BlendMode::Normal;
    unsupported.has_mask = true;
    CHECK(rejects(attempt));
    unsupported.has_mask = false;
    unsupported.clipped = true;
    CHECK(rejects(attempt));
    std::cout << "PSD: row order, visibility, opacity, pixels, preview isolation and rejection checked\n";
}
} // namespace slopigment::studio::dockui::layers::tests
