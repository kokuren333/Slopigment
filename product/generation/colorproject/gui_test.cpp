// SPDX-License-Identifier: Apache-2.0
#include "product/generation/api.hpp"
#include "product/gui/probe.hpp"
#include "product/panels/host/host.hpp"
#include "product/slpj/fixture.hpp"
#include <chrono>
#include <filesystem>
#include <thread>

namespace slopigment::studio::colorproject::test {
using namespace gui;
using namespace gui::probe;
using slpj::test::saved;
using generation::layer_pixel;
namespace fs = std::filesystem;
void compare(const core::Document&, const core::Document&);

namespace {
// Exercise the same writer a docked generation panel receives. Rebinding the
// project must retire that context and supply the replacement to the new dock.
struct Observer final : dockui::Panel {
    integration::Session* owner{};
    workbench::Workspace* ui{};
    Text title() const override { return u8"レイヤー"; }
    dockui::View render(const dockui::Context& c, const dockui::Tools&, Rect, int) override {
        owner = &c.session;
        ui = &c.workspace;
        return {};
    }
    dockui::Result route(dockui::Context&, dockui::Tools&, const dockui::Input&) override { return {}; }
};
void settle(App& app) {
    const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (app.saving() || app.reading()) {
        CHECK(std::chrono::steady_clock::now() < limit);
        app.poll();
        std::this_thread::yield();
    }
}
void load(App& app, const Path& file) {
    app.key({Key::O,true});
    CHECK(app.picker()==Format::Open);
    app.picked(file);
    CHECK(app.reading());
    settle(app);
}
} // namespace

void gui_roundtrip() {
    const Path dir = "color-project-fixture";
    CHECK(fs::create_directory(dir));
    struct Clean {
        Path dir;
        ~Clean() { std::error_code ec; fs::remove_all(dir,ec); }
    } clean{dir};
    const auto file = dir/u8"混在.SlPj", bad = dir/"bad.slpj", original = dir/"original.slpj";
    constexpr auto id = std::uint64_t{93};
    constexpr LayerId hidden = 717, ink = 41, last = 5000;
    const LayerModel::InitialLayer stack[]{{{hidden,false,49123},"原画"}, {{ink,true,57123},"原画"}};
    core::RasterSnapshot base(97,73,stack,ink,last,600);
    base.lock_layer(hidden);
    base.insert_tile(hidden,1,1,{17,1,65535});
    const auto initial = saved(base,id);
    CHECK(projectui::write_file(original,{},initial,{}));

    Observer* panel{};
    Services services;
    services.panels = [&](dockui::Catalog& panels) {
        auto observer = std::make_unique<Observer>();
        panel = observer.get();
        panels[dockui::Kind::Layers] = std::move(observer);
    };
    bool fail{};
    services.files.write = [&](const auto& path, auto expected, auto data, auto previous) {
        return !fail && projectui::write_file(path,expected,data,previous);
    };
    App app(services);
    const auto observe = [&] {
        click(app,dockui::Open);
        CHECK(panel && panel->owner==&app.session() && panel->ui==app.workbench());
        click(app,dockui::Close);
    };
    load(app,original);
    CHECK(!app.unsaved() && app.project_id()==id && app.project_path()==original);
    observe();
    auto& session = *panel->owner;
    const auto& doc = session.document();
    const auto& layout = panel->ui->layout();
    const int u=x(layout.visible), v=y(layout.visible);
    const auto at = layout.pixel_at(u,v);
    CHECK(at);
    pen(app,A::Down,u,v,499);
    pen(app,A::Up,u,v,0,11,false);
    CHECK(app.unsaved() && doc.undo_depth()==1);
    const auto mark = layer_pixel(doc,ink,at->x,at->y);
    CHECK(mark.a && !mark.r && !mark.g && !mark.b);
    const generation::Placement place{doc.target(),at->x,at->y,
        {3,1,{255,0,0,128, 0,255,255,0, 51,153,222,81}}};
    CHECK(generation::accept(session,place).committed);
    CHECK(doc.undo_layer()==last+1 && doc.target().layer==ink);
    CHECK(layer_pixel(doc,ink,at->x,at->y)==mark);
    CHECK(layer_pixel(doc,last+1,at->x,at->y)==color::Rgba16{32896,0,0,32896});
    CHECK(layer_pixel(doc,last+1,at->x+1,at->y)==color::Rgba16{});
    CHECK(session.select_layer(doc.target(),last+1)==Verdict::Ready);
    CHECK(session.set_opacity(doc.target(),45817)==Verdict::Ready);
    panel->ui->sync();
    const auto before = saved(doc,id);
    const color::Rgba16 fine{101,1013,6001,9783};
    generation::set_paint(session,{fine});
    slpj::test::stroke(session,96,72,65535);
    panel->ui->sync();
    CHECK(layer_pixel(doc,last+1,96,72)==fine);
    const auto edited = saved(doc,id);
    app.key({Key::Z,true});
    CHECK(saved(doc,id)==before && doc.redo_depth()==1);
    app.key({Key::Y,true});
    CHECK(saved(doc,id)==edited && !doc.redo_depth());
    const auto key = doc.target();
    app.paint(true);
    const auto pixels = copy(app);
    CHECK(pixels.size()==97*73);
    const auto rgb = pixels[std::size_t(at->y)*97+at->x];
    CHECK(((rgb>>16)&255) > ((rgb>>8)&255));
    app.key({Key::S,true,true});
    CHECK(app.picker()==Format::Slpj);
    app.picked(file);
    CHECK(app.saving());
    settle(app);
    CHECK(!app.unsaved() && doc.target()==key && app.project_path()==file);
    CHECK(edited[4]==3 && projectui::read_file(file,edited.size())==edited);
    CHECK(projectui::read_file(original,initial.size())==initial);
    slpj::Opened expected;
    CHECK(slpj::open(edited,271,expected)==slpj::Error::None);
    compare(doc,expected.session->document());

    // Corruption and a refused save must leave *both* history stacks alive.
    app.key({Key::Z,true});
    const auto old_depth=doc.undo_depth();
    auto corrupt=edited;
    corrupt[corrupt.size()-5]^=0x40;
    CHECK(projectui::write_file(bad,{},corrupt,{}));
    load(app,bad);
    CHECK(app.page()==Page::None && app.unsaved() && &session==&app.session());
    CHECK(app.project_path()==file && doc.undo_depth()==old_depth && doc.redo_depth()==1);
    CHECK(saved(doc,id)==before);
    fail=true;
    app.key({Key::S,true});
    settle(app);
    CHECK(projectui::read_file(file,edited.size())==edited && app.unsaved() && saved(doc,id)==before);
    fail=false;
    load(app,file);
    CHECK(app.page()==Page::Switch && app.focus()==Back);
    app.key({Key::Escape});
    CHECK(&app.session()==&session && saved(doc,id)==before && doc.redo_depth()==1);
    app.key({Key::Y,true});
    CHECK(saved(doc,id)==edited);
    load(app,file);
    CHECK(app.page()==Page::Switch);
    click(app,SwitchDocument);
    CHECK(!app.unsaved() && app.project_id()==id && app.project_path()==file);
    observe();
    const auto& reopened = app.session().document();
    CHECK(reopened.target().document!=key.document && reopened.target().layer==last+1);
    CHECK(!reopened.undo_depth() && !reopened.redo_depth());
    compare(expected.session->document(),reopened);
    CHECK(saved(reopened,id)==edited && copy(app)==pixels);
    app.key({Key::S,true});
    CHECK(!app.picker() && app.saving());
    settle(app);
    CHECK(!app.unsaved() && projectui::read_file(file,edited.size())==edited);

    App standalone({},Presentation::Standalone);
    load(standalone,file);
    CHECK(standalone.project_id()==id && copy(standalone)==pixels);
    compare(standalone.session().document(),reopened);
    standalone.key({Key::S,true});
    settle(standalone);
    CHECK(!standalone.unsaved() && projectui::read_file(file,edited.size())==edited);
}
} // namespace slopigment::studio::colorproject::test
