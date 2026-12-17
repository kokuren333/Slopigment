// SPDX-License-Identifier: Apache-2.0
#include "product/gui/probe.hpp"
#include "product/gui/export.hpp"
#include "test_support.hpp"
#include <chrono>
#include <fstream>
#include <thread>

namespace {
using namespace slopigment::studio::gui;
using namespace probe;
namespace fs = std::filesystem;

// Text sentinels only. The PSD encoder itself is exercised in memory.
bool write(const Path& path, std::string_view value) {
    std::ofstream out(path,std::ios::binary);
    out << value;
    out.close();
    return bool(out);
}
std::string read(const Path& path) {
    std::string s;
    std::ifstream(path,std::ios::binary) >> s;
    return s;
}
void settle(App& app) {
    const auto end = std::chrono::steady_clock::now()+std::chrono::seconds(10);
    while (app.saving() && std::chrono::steady_clock::now() < end) {
        app.poll();
        std::this_thread::yield();
    }
    CHECK(!app.saving());
}
void draw(App& app) {
    const auto r = app.layout().paper;
    mouse(app,A::Down,x(r),y(r));
    mouse(app,A::Up,x(r),y(r),false);
    CHECK(app.unsaved());
}

void files(const Path& dir) {
    auto original = dir/u8"原稿.psd", late = dir/"late.psd", png = dir/"file.PNG";
    CHECK(write(original,"original"));
    const auto complete = [](const Path& p) {return write(p,"complete");};
    CHECK(!publish_file(original,false,complete));
    CHECK(!publish_file(original,true,complete));
    CHECK(read(original) == "original");
    CHECK(!publish_file(late,false,[&](const Path& p) {
        return write(late,"arrived") && write(p,"new");
    }));
    CHECK(read(late) == "arrived");
    CHECK(!publish_file(png,false,[](const Path& p) { write(p,"partial"); return false; }));
    CHECK(!fs::exists(png));
    CHECK(publish_file(png,false,complete) && read(png) == "complete");
    CHECK(!publish_file(png,true,[](const Path& p) {return write(p,"");}));
    CHECK(read(png) == "complete");

    bool fail = true;
    std::vector<std::uint32_t> expected;
    Services services;
    services.png = [&](const Path& path, std::span<const std::uint32_t> pixels, int w, int h) {
        return pixels.size() == std::size_t(w)*h && w == App::width && h == App::height &&
               (expected.empty() || std::ranges::equal(expected,pixels)) && write(path,"new") && !fail;
    };
    services.files.write = [&](const Path& path, auto version, auto bytes, auto previous) {
        return !fail && slopigment::studio::projectui::write_file(path,version,bytes,previous);
    };
    App app(services);
    const auto export_png = [&] {
        click(app,FileMenu);
        click(app,WritePng);
        CHECK(app.picker()==Format::Png);
    };
    click(app,Size2);
    draw(app);
    expected = copy(app);
    click(app,Size20);
    click(app,control(C::Eraser));
    draw(app);
    CHECK(copy(app) != expected);
    click(app,Undo);
    CHECK(copy(app) == expected);
    click(app,control(C::Brush));
    const auto live = app.session().document().target();
    click(app,FileMenu);
    click(app,Export);
    CHECK(app.page() == Page::Export && app.focus() == Back);
    click(app,WritePsd);
    CHECK(app.picker() == Format::Psd);
    app.picked(original);
    CHECK(!app.saving() && read(original) == "original" && app.unsaved());
    CHECK(app.session().document().target() == live);
    export_png();
    app.picked(original);
    CHECK(!app.saving() && read(original) == "original");
    app.key({Key::S,true});
    CHECK(app.picker()==Format::Slpj);
    app.picked(original);
    CHECK(!app.saving() && read(original) == "original");
    const auto unreadable = dir/u8"確認\u202e.png";
    CHECK(write(unreadable,"kept"));
    export_png();
    app.picked(unreadable);
    CHECK(contains(app.paint(),u8"内容を表示できない"));
    click(app,Replace);
    CHECK(!app.saving() && app.focus() == Back && read(unreadable) == "kept");
    app.key({Key::Escape});
    CHECK(fs::remove(unreadable));
    export_png();
    app.picked(png);
    CHECK(app.page() == Page::Overwrite && app.focus() == Back);
    app.key({Key::Enter});
    CHECK(!app.saving() && app.unsaved() && read(png) == "complete");
    export_png();
    app.picked(png);
    click(app,Replace);
    settle(app);
    CHECK(!app.exiting() && app.unsaved() && read(png) == "complete");
    app.close_requested();
    click(app,SaveClose);
    CHECK(app.picker() == Format::Slpj);
    app.picked(dir/"no.slpj");
    settle(app);
    CHECK(!app.exiting() && app.unsaved() && !fs::exists(dir/"no.slpj") && app.project_path().empty());
    fail = false;
    export_png();
    app.picked(png);
    click(app,Replace);
    draw(app); // Version advanced before the detached save reported completion.
    settle(app);
    CHECK(app.unsaved() && read(png) == "new" && !app.exiting());
    CHECK(copy(app) != expected);
    expected.clear();
    export_png();
    app.picked(png);
    click(app,Replace);
    settle(app);
    CHECK(app.unsaved() && read(png) == "new" && app.project_path().empty());
    const auto native = dir/u8"新規.slpj";
    app.key({Key::S,true});
    CHECK(app.picker()==Format::Slpj);
    app.picked(native);
    settle(app);
    CHECK(!app.unsaved() && app.project_path()==native);
    click(app,LayerMenu);
    click(app,Visibility);
    click(app,Back);
    export_png();
    app.picked(png);
    click(app,Replace);
    settle(app);
    CHECK(app.unsaved());
    CHECK(std::distance(fs::directory_iterator(dir),fs::directory_iterator{}) == 4);
    export_png();
    app.picked(dir/u8"新規.png");
    settle(app);
    CHECK(read(dir/u8"新規.png") == "new");
    CHECK(app.unsaved() && app.project_path()==native);
    app.close_requested();
    CHECK(app.page() == Page::Unsaved && !app.exiting());
    click(app,SaveClose);
    CHECK(!app.picker() && app.saving());
    const auto revision = app.session().document().target();
    app.key({Key::N,true,true});
    settle(app);
    CHECK(app.exiting() && !app.unsaved() && app.session().document().target() == revision);
    CHECK(read(native).starts_with("SLPJ") && read(dir/u8"新規.png") == "new");
    CHECK(read(original) == "original" && read(late) == "arrived");
    CHECK(std::distance(fs::directory_iterator(dir),fs::directory_iterator{}) == 5);
}
} // namespace

int main() {
    const Path dir = "gui-save-fixture";
    CHECK(fs::create_directory(dir));
    try { files(dir); }
    catch (...) { fs::remove_all(dir); throw; }
    fs::remove_all(dir);
}
