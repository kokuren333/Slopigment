// SPDX-License-Identifier: Apache-2.0
#include "scratch.hpp"
#include "studio.hpp"
#include "product/gui/export.hpp"
#include <chrono>
#include <fstream>
#include <thread>

namespace uiqa {
using namespace slopigment::studio;
namespace {
void settle(gui::App& app) {
    using namespace std::chrono;
    const auto end = steady_clock::now() + seconds(60);
    while (app.poll()) {
        CHECK(steady_clock::now() < end);
        std::this_thread::sleep_for(milliseconds(1));
    }
    CHECK(!app.reading() && !app.saving());
}
auto read(const gui::Path& file) {
    std::ifstream input(file, std::ios::binary);
    const auto size = std::filesystem::file_size(file);
    CHECK(input && size && size <= psd::default_byte_limit);
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    CHECK(input.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(size)));
    return bytes;
}
} // namespace

void psd_path() {
    Scratch scratch;
    const auto source = scratch.dir / "source.psd", copy = scratch.dir / "edited.psd";
    gui::App app;
    accept_edit(app);
    const auto& doc = app.session().document();
    const auto& layers = doc.layers();
    const auto live = doc.target();
    const auto prior = gui::probe::copy(app);
    const auto proposal = layers.layer_at(3).id;
    CHECK(proposal > 3 && live.layer == 2);
    press(app, gui::FileMenu);
    press(app, gui::Export);
    press(app, gui::WritePsd);
    CHECK(app.picker() == gui::Format::Psd);
    app.picked(source);
    CHECK(app.saving());
    settle(app);
    const auto saved = psd::read_psd(read(source));
    CHECK(saved.width() == gui::App::width && saved.height() == gui::App::height);
    CHECK(saved.can_rewrite() && saved.layers().size() == 3 && !saved.layers().front().visible);
    for (std::size_t i = 0; i < saved.layers().size(); ++i) {
        const auto& layer = saved.layers()[i];
        const auto info = layers.layer_at(i+1);
        CHECK(!layer.x && !layer.y && layer.width == saved.width() && layer.height == saved.height());
        CHECK(layer.id == info.id && layer.file_id == info.id && layer.name == u8"Layer " + gui::number(info.id));
        CHECK(layer.visible == info.visible && layer.opacity == (info.opacity+128)/257);
        const auto& canvas = layers.canvas(info.id);
        std::size_t offset = 0;
        for (int y = 0; y < saved.height(); ++y) for (int x = 0; x < saved.width(); ++x) {
            const auto alpha = static_cast<std::uint8_t>((canvas.alpha(x,y)+128)/257);
            CHECK(layer.pixels.at(offset++) == psd::Rgba8{0, 0, 0, alpha});
        }
    }

    // Reopen the exported bytes. The third displayed layer has a fresh
    // post-Redo ID. Neither its row number nor the live selection is that ID.
    app.key({gui::Key::O, true});
    CHECK(app.picker() == gui::Format::Open);
    app.picked(source);
    settle(app);
    CHECK(app.page() == gui::Page::Inspect && app.opened() && app.opened()->psd);
    CHECK(!action(app, gui::ApplyInk).enabled && gui::probe::contains(app.paint(), u8"統合プレビュー"));
    for (int i = 0; i < 3; ++i) press(app, gui::Next);
    CHECK(gui::probe::contains(app.paint(), u8"ID " + gui::number(proposal)));
    press(app, gui::ApplyInk);
    settle(app);
    CHECK(app.opened() && app.opened()->original && app.opened()->psd);
    CHECK(app.opened()->ink == live.layer && app.opened()->destination == proposal);
    const auto changed = app.opened()->changed;
    CHECK(changed && doc.target() == live);
    press(app, gui::SaveCopy);
    CHECK(app.picker() == gui::Format::Psd);
    app.picked(source);
    CHECK(!app.saving() && app.opened() && app.opened()->changed == changed);
    press(app, gui::SaveCopy);
    app.picked(copy);
    settle(app);
    CHECK(!app.opened() && app.page() == gui::Page::None && app.unsaved());
    const auto edited = psd::read_psd(read(copy));
    CHECK(edited.can_rewrite() && edited.layers().size() == 3 && edited.layers()[2].id == proposal);
    CHECK(edited.layers()[0] == saved.layers()[0] && edited.layers()[1] == saved.layers()[1]);
    const auto& a = saved.layers()[2].pixels;
    const auto& b = edited.layers()[2].pixels;
    const auto& ink = saved.layers()[1].pixels;
    CHECK(a.size() == b.size() && a.size() == ink.size());
    std::size_t count = 0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (ink[i].a) {
            CHECK(!a[i].a && b[i] == ink[i]);
            ++count;
        } else CHECK(a[i] == b[i]);
    }
    CHECK(count == changed && std::ranges::equal(saved.original_bytes(), read(source)));
    CHECK(doc.target() == live && doc.undo_depth() == 3 && gui::probe::copy(app) == prior);
    app.key({gui::Key::Z, true});
    CHECK(layers.layer_count() == 3 && doc.undo_depth() == 2 && doc.redo_depth() == 1);
}
} // namespace uiqa
