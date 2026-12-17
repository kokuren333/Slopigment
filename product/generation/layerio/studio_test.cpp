// SPDX-License-Identifier: Apache-2.0
#include "product/generation/api.hpp"
#include "product/gui/export.hpp"
#include "product/gui/probe.hpp"
#include "product/panels/host/host.hpp"
#include "test_support.hpp"
#include <atomic>
#include <chrono>
#include <fstream>
#include <thread>

namespace {
using namespace slopigment::studio;
using namespace gui;
using namespace gui::probe;
namespace fs = std::filesystem;

// Observe the host's existing writer through the normal panel contract.
// No alternate document, CLI process, provider or GUI routing changes.
struct Observer final : dockui::Panel {
    integration::Session* session{};
    workbench::Workspace* workspace{};
    Text title() const override { return u8"試験"; }
    dockui::View render(const dockui::Context& c, const dockui::Tools&, Rect, int) override {
        session=&c.session;
        workspace=&c.workspace;
        return {};
    }
    dockui::Result route(dockui::Context&, dockui::Tools&, const dockui::Input&) override { return {}; }
};

std::vector<std::uint8_t> load(const Path& file) {
    std::ifstream in(file,std::ios::binary);
    CHECK(in && fs::is_regular_file(file));
    std::vector<std::uint8_t> data(static_cast<std::size_t>(fs::file_size(file)));
    CHECK(in.read(reinterpret_cast<char*>(data.data()),std::streamsize(data.size())));
    return data;
}
void settle(App& app) {
    const auto limit = std::chrono::steady_clock::now()+std::chrono::seconds(30);
    while ((app.saving() || app.reading()) && std::chrono::steady_clock::now()<limit) {
        app.poll();
        std::this_thread::yield();
    }
    CHECK(!app.saving() && !app.reading());
}
void export_png(App& app) {
    click(app,FileMenu);
    click(app,WritePng);
    CHECK(app.picker()==Format::Png);
}
void export_dialog(App& app) {
    click(app,FileMenu);
    click(app,Export);
    CHECK(app.page()==Page::Export);
    click(app,WritePsd);
    CHECK(app.picker()==Format::Psd);
}
void exercise(const Path& dir) {
    Observer* observer = nullptr;
    std::atomic<int> legacy_calls{};
    Services config;
    config.panels = [&](dockui::Catalog& slots) {
        auto panel = std::make_unique<Observer>();
        observer = panel.get();
        slots[dockui::Kind::Layers]=std::move(panel);
    };
    config.png = [&](const Path&,std::span<const std::uint32_t>,int,int) {
        ++legacy_calls;
        return false;
    };
    App app(std::move(config));
    click(app,dockui::Open);
    CHECK(observer && observer->session==&app.session() && observer->workspace==app.workbench());
    click(app,dockui::Close);
    auto& s = *observer->session;
    auto& ui = *observer->workspace;
    const auto& doc = s.document();
    // This branch's thumbnail view still reads black-only canvases.
    if (ui.layout().inspector.visible()) click(app,workbench::FoldInspector);
    CHECK(!ui.layout().inspector.visible());
    constexpr auto y = App::height-1; // bottom row of the last partial tile
    constexpr auto row = std::size_t(y)*App::width;
    CHECK(s.mapped_ink({Event::Begin,3,{1,y,65535,true}},{}).verdict==Verdict::Ready);
    CHECK(s.mapped_ink({Event::End,3,{}},{}).committed);
    const generation::Placement placement{doc.target(),1,y,
        {3,1,{255,0,0,128, 0,0,0,0, 0,255,0,64}}};
    CHECK(generation::accept(s,placement).committed);
    ui.sync();
    CHECK(app.unsaved() && doc.undo_depth()==2);
    const auto key = doc.target();
    const auto path = dir/"ink.png";
    const auto layered = dir/"ink.psd";
    app.key({Key::S,true});
    CHECK(app.picker()==Format::Slpj);
    app.picked({});
    CHECK(app.unsaved() && doc.target()==key && !app.saving());
    export_png(app);
    CHECK(app.picker()==Format::Png);
    app.picked(path);
    CHECK(app.saving());
    settle(app);
    CHECK(!legacy_calls && app.unsaved() && doc.target()==key);
    {
        const auto img = read_linear_rgba_png(load(path));
        CHECK(img.width==App::width && img.height==App::height);
        CHECK(img.pixels[row+1]==color::Rgba16{32896,0,0,65535});
        CHECK(img.pixels[row+3]==color::Rgba16{0,16448,0,16448});
        CHECK(img.pixels.back()==color::Rgba16{});
    }
    app.key({Key::O,true});
    app.picked(path);
    settle(app);
    ui.idle();
    CHECK(!app.opened() && app.unsaved() && doc.target()==key);
    CHECK(app.status().find(u8"カラーや透過")!=View::npos);
    export_dialog(app);
    app.picked(layered);
    CHECK(app.saving());
    // A later commit must not alter the detached layers or the file.
    CHECK(s.undo().committed && !generation::has_color(doc));
    ui.sync();
    settle(app);
    CHECK(app.unsaved() && doc.undo_depth()==1 && !legacy_calls);
    {
        const auto file = psd::read_psd(load(layered));
        CHECK(file.can_rewrite() && file.layers().size()==2);
        CHECK(file.layers()[0].file_id==1 && file.layers()[1].file_id==2);
        CHECK(file.layers()[1].pixels[row+1]==psd::Rgba8{255,0,0,128});
        CHECK(file.preview()[row+3]==psd::Rgba8{0,255,0,64});
    }
    CHECK(s.redo().committed);
    ui.sync();
    export_dialog(app);
    app.picked(layered);
    CHECK(!app.saving() && app.unsaved());
    CHECK(psd::read_psd(load(layered)).layers()[1].file_id==2);

    // The legacy inspector asks for ink even to enable its overlay command.
    // A host selecting a color layer while a file is being read must not
    // cause the dialog to acquire a black-only canvas from that layer.
    const auto manual = doc.target().layer;
    CHECK(doc.undo_layer() && *doc.undo_layer()!=manual);
    const auto color_id = *doc.undo_layer();
    app.key({Key::O,true});
    app.picked(layered);
    CHECK(s.select_layer(doc.target(),color_id)==Verdict::Ready);
    settle(app);
    CHECK(!app.opened() && doc.target().layer==color_id);
    CHECK(s.select_layer(doc.target(),manual)==Verdict::Ready);
    ui.idle();
    CHECK(app.status().find(u8"選択中のカラー層")!=View::npos);

    // With a stable color selection, the same layered file is inspectable.
    // Only the command requiring a raw ink Canvas must remain unavailable.
    CHECK(s.select_layer(doc.target(),color_id)==Verdict::Ready);
    ui.sync();
    const auto inspect_target = doc.target();
    app.key({Key::O,true});
    CHECK(app.picker()==Format::Open);
    app.picked(layered);
    settle(app);
    CHECK(app.opened() && app.opened()->writable() && app.opened()->psd);
    for (const auto& action : app.actions())
        if (action.action.id==ApplyInk) CHECK(!action.action.enabled);
    click(app,ApplyInk);
    CHECK(app.opened() && !app.opened()->original && !app.reading());
    app.key({Key::Escape});
    CHECK(!app.opened() && app.unsaved() && doc.target()==inspect_target);
    CHECK(s.select_layer(doc.target(),manual)==Verdict::Ready);
    ui.sync();

    // The inspector's separate Save Copy must retain the straight preview
    // profile and IDs of the opened file, including the retired live ID.
    app.key({Key::O,true});
    CHECK(app.picker()==Format::Open);
    app.picked(layered);
    settle(app);
    CHECK(app.opened() && app.opened()->writable());
    CHECK(app.opened()->psd->merged_image()==psd::MergedImage::StraightSrgb);
    click(app,SaveCopy);
    CHECK(app.picker()==Format::Psd);
    app.picked(dir/"copy.psd");
    settle(app);
    CHECK(!app.opened() && app.unsaved() && load(dir/"copy.psd")==load(layered));

    // Fail before capture for an unsupported setting and on the worker
    // for a sub-byte mark. Neither path may publish a partial PSD.
    const auto rejected = dir/"rejected.psd";
    CHECK(s.set_locked(doc.target(),true)==Verdict::Ready);
    ui.sync();
    export_dialog(app);
    app.picked(rejected);
    ui.idle();
    CHECK(!app.saving() && !fs::exists(rejected) && app.unsaved());
    CHECK(app.status().find(u8"ロック")!=View::npos);
    CHECK(s.set_locked(doc.target(),false)==Verdict::Ready);
    CHECK(s.mapped_ink({Event::Begin,4,{7,1,1,true}},{}).verdict==Verdict::Ready);
    CHECK(s.mapped_ink({Event::End,4,{}},{}).committed);
    ui.sync();
    const auto fine = doc.target();
    // Radius one covers the pixel above the pen centre first in row order.
    CHECK(generation::layer_pixel(doc,1,7,0).a==1 && generation::layer_pixel(doc,1,7,1).a==1);
    CHECK(generation::layer_pixel(doc,1,6,0)==color::Rgba16{});
    export_dialog(app);
    app.picked(rejected);
    CHECK(app.saving());
    settle(app);
    ui.idle();
    CHECK(!fs::exists(rejected) && app.unsaved() && doc.target()==fine);
    CHECK(app.status().find(u8"8 ビット")!=View::npos);
    CHECK(app.status().find(u8"Layer 1 (7, 0)")!=View::npos);

    export_png(app);
    app.picked(path);
    CHECK(app.page()==Page::Overwrite);
    app.key({Key::Escape});
    CHECK(!app.saving() && !read_linear_rgba_png(load(path)).pixels[App::width+7].a);
    export_png(app);
    app.picked(path);
    click(app,Replace);
    CHECK(app.saving());
    CHECK(s.undo().committed);
    ui.sync();
    settle(app);
    CHECK(!legacy_calls && app.unsaved() && doc.target()!=fine);
    CHECK(read_linear_rgba_png(load(path)).pixels[App::width+7].a==1);
    CHECK(generation::layer_pixel(doc,1,7,1)==color::Rgba16{});
    CHECK(std::distance(fs::directory_iterator(dir),fs::directory_iterator{})==3);

    // The file dialog must explain why a recognized format is rejected
    // without sending the path or any bytes supplied by the file to the UI.
    const psd::Rgba8 pixel{20,35,90,255};
    const psd::Layer sample{u8"A",0,0,1,1,{&pixel,1}};
    auto incompatible=psd::write_psd({1,1,{&sample,1}});
    incompatible[25]=4; // CMYK
    const auto original=doc.target();
    {
        std::ofstream file(rejected,std::ios::binary);
        CHECK(file.write(reinterpret_cast<const char*>(incompatible.data()),
                         std::streamsize(incompatible.size())));
    }
    app.key({Key::O,true});
    app.picked(rejected);
    settle(app);
    ui.idle();
    CHECK(!app.opened() && app.unsaved() && doc.target()==original && load(rejected)==incompatible);
    CHECK(app.status().find(u8"CMYK")!=View::npos && app.status().find(u8"色版")!=View::npos);
    CHECK(app.status().find(u8"rejected.psd")==View::npos);
}
} // namespace

void studio_checks() {
    const Path dir="image-layerio-files";
    CHECK(fs::create_directory(dir));
    try { exercise(dir); }
    catch (...) { fs::remove_all(dir); throw; }
    fs::remove_all(dir);
}
