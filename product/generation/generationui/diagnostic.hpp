// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "product/gui/probe.hpp"
#include <chrono>
#include <thread>

namespace slopigment::studio::gui::probe {
// An opaque red and a fully transparent blue. This fixture is the only
// image available to the native self-test, even on a connected computer.
inline RgbaImage synthetic_png() {
    constexpr std::uint8_t file[]{
        137,80,78,71,13,10,26,10,0,0,0,13,73,72,68,82,0,0,0,2,0,0,0,1,8,6,0,0,0,
        244,34,127,138,0,0,0,13,73,68,65,84,120,156,99,248,207,192,0,70,0,14,250,2,254,245,30,76,169,
        0,0,0,0,73,69,78,68,174,66,96,130};
    return read_rgba_png(file);
}

inline generation::Reply offline_image(const generation::Request& q,std::stop_token stop) {
    if (stop.stop_requested() || !q.transparent || q.prompt!="合成画素") return {{},"入力エラー"};
    return {synthetic_png(),{}};
}

// Call only from the offline self-test, on the same Studio that received
// the native keyboard input. Leave the accepted pixel for renderer readback.
inline bool image_self_test(App& app) {
    using Command=aw::Command;
    const auto& doc=app.session().document();
    const auto before=doc.target();
    if (!app.set_catalog(offers())) return false;
    app.key({Key::F8});
    click(app,Command::Generate);
    app.key({Key::A,true});
    if (!app.assistant().image_mode() || !app.text(u8"合成画素")) return false;
    click(app,Command::Transparent);
    app.key({Key::Enter,true});
    if (app.page()!=Page::Consent || app.running()) return false;
    for (int i=0;i<100;++i) {
        const auto& buttons=app.assistant().actions();
        if (std::ranges::none_of(buttons,[](const auto& a) {
            return a.id==Id(Command::Later) && a.enabled;
        })) break;
        app.key({Key::PageDown});
    }
    click(app,Command::Send);
    if (!app.running() || app.take_packet()) return false;
    const auto limit=std::chrono::steady_clock::now()+std::chrono::seconds(5);
    while (app.poll()) {
        if (std::chrono::steady_clock::now()>=limit) return false;
        std::this_thread::yield();
    }
    app.key({Key::F8});
    if (app.page()!=Page::Results || app.paint().images.size()!=2 || doc.target()!=before) return false;
    click(app,Command::ImageAccept);
    return app.page()==Page::None && generation::has_color(doc) && doc.undo_layer() &&
        generation::layer_pixel(doc,*doc.undo_layer(),959,539)==color::Rgba16{65535,0,0,65535} &&
        generation::layer_pixel(doc,*doc.undo_layer(),960,539)==color::Rgba16{};
}
} // namespace slopigment::studio::gui::probe
