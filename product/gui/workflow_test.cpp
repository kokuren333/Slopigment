// SPDX-License-Identifier: Apache-2.0
#include "product/gui/diagnostics.hpp"
#include "product/gui/probe.hpp"
#include "product/gui/export.hpp"
#include "product/codexlive/service.hpp"
#include "product/workbench/tests/check.hpp"
#include "codex_preview.hpp"
#include "test_support.hpp"
#include <atomic>
#include <chrono>
#include <fstream>
#include <iostream>
#include <thread>

namespace {
using namespace slopigment;
using namespace slopigment::studio;
using namespace slopigment::studio::gui;
using namespace slopigment::studio::gui::probe;
using AI = aw::Command;
namespace fs = std::filesystem;
namespace host = aihost;
namespace provider = aiprovider;

bool enabled(const App& app, AI command) {
    for (const auto& a : app.assistant().actions())
        if (a.id == Id(command)) return a.enabled;
    return false;
}

void write_prompt(App& app, gui::View text) {
    app.key({Key::F8});
    CHECK(app.editing() && app.workbench()->pending() && app.workbench()->pending()->command == FreeText);
    app.key({Key::A,true});
    CHECK(app.text(text) && app.input_text() == bytes(text));
}

provider::Packet send(App& app, std::stop_token* cancellation = nullptr) {
    app.key({Key::Enter,true});
    CHECK(app.page() == Page::Consent && app.focus() == Back && !app.running());
    const auto& studio = *app.assistant().studio();
    const auto id = studio.id();
    CHECK(id && studio.status().phase == host::Phase::Prepared && !app.take_packet());
    const auto frame = app.paint();
    CHECK(contains(frame,u8"送信先") && contains(frame,u8"CodexCLI") && contains(frame,u8"利用枠"));
    while (enabled(app,AI::Later)) {
        CHECK(!enabled(app,AI::Send));
        click(app,AI::Later);
    }
    CHECK(enabled(app,AI::Send));
    click(app,AI::Send);
    CHECK(app.running() == id && !app.workbench()->pending() && app.page() == Page::None);
    auto packet = app.take_packet(cancellation);
    CHECK(packet && packet->key.id == id && packet->key.target == app.session().document().target());
    CHECK(packet->destination == "CodexCLI" && packet->mask.empty() && packet->workflow.empty());
    CHECK(studio.status().phase == host::Phase::Running && !app.take_packet() && !app.take_submission());
    return std::move(*packet);
}

void consultation() {
    App app;
    CHECK(app.workbench() && app.assistant().studio());
    const auto& studio = *app.assistant().studio();
    CHECK(studio.controller().session() == &app.session() && &app.workbench()->session() == &app.session());
    const auto& doc = app.session().document();
    click(app,app.layout().paper);
    app.key({Key::Z,true});
    const auto target = doc.target();
    CHECK(doc.redo_depth() == 1);
    click(app,control(C::Assistant));
    click(app,FreeText);
    CHECK(app.editing() && app.text(u8"余白を") && app.preedit(u8"かくにん"));
    app.key({Key::Enter,true});
    CHECK(app.composing() && !app.running() && app.input_text() == bytes(u8"余白を"));
    CHECK(app.commit(u8"確認") && app.text(u8"\n「視線」の流れは自然？"));
    app.key({Key::Enter,true});
    CHECK(app.page() == Page::Prompt && contains(app.paint(),u8"利用できるモデルがありません"));
    CHECK(!app.take_packet() && app.set_catalog(offers()));
    click(app,AI::Effort);
    const auto p = send(app);
    CHECK(p.key.output == provider::Output::Text && p.alpha.empty() && !p.region);
    CHECK(p.json.find("advice") != p.json.npos && p.json.find("high") != p.json.npos);
    CHECK(p.json.find(bytes(u8"余白を確認\\u000a「視線」の流れは自然？")) != p.json.npos);
    CHECK(app.progress(p.key.id,30) && !app.progress(p.key.id,29));
    app.key({Key::F8});
    CHECK(app.page() == Page::Running && contains(app.paint(),u8"30%"));
    app.key({Key::Escape});
    app.reply(p.key.id+1,target,{},u8"別の依頼");
    auto wrong = target;
    ++wrong.layer;
    app.reply(p.key.id,wrong,{},u8"別の層");
    CHECK(app.running() == p.key.id);
    app.reply(p.key.id,target,{},u8"余白は十分です。\n右の線を確認してください。");
    CHECK(!app.running() && app.page() == Page::None);
    app.reply(p.key.id,target,{},u8"二重応答");
    app.key({Key::F8});
    CHECK(app.page() == Page::Results && contains(app.paint(),u8"右の線"));
    CHECK(!app.bounds(assistant_id(AI::Accept)).visible());
    click(app,AI::Reject);
    CHECK(doc.target() == target && !doc.undo_depth() && doc.redo_depth() == 1);
    CHECK(studio.status().phase == host::Phase::Rejected);
}

Bounds select_area(App& app, int cx, int cy) {
    const auto& l = app.workbench()->layout();
    const auto a = *l.pixel_at(cx-32,cy-27);
    const auto b = *l.pixel_at(cx+43,cy+28);
    click(app,AI::SelectArea);
    CHECK(app.assistant().selecting() && !app.editing() && contains(app.paint(),u8"ドラッグ"));
    mouse(app,A::Down,cx+43,cy+28);
    mouse(app,A::Update,cx-32,cy-27);
    CHECK(app.mouse_captured() && !app.session().document().drawing());
    const auto frame = app.paint();
    CHECK(std::ranges::any_of(frame.foreground,[&](const auto& draw) {
        return draw.op == surface::Op::Outline && draw.bounds == Rect{cx-32,cy-27,76,56};
    }));
    mouse(app,A::Up,cx-32,cy-27,false);
    CHECK(!app.assistant().selecting() && app.editing() && !app.mouse_captured());
    return {a.x,a.y,b.x+1,b.y+1};
}


void consultation_scope() {
    App app;
    CHECK(app.set_catalog(offers()));
    click(app,app.layout().paper);
    const auto& doc = app.session().document();
    click(app,ux::Id(ux::Part::Eye,1));
    write_prompt(app,u8"構図の相談");
    click(app,AI::Layer);
    CHECK(!enabled(app,AI::Check) && contains(app.paint(),u8"非表示"));
    click(app,AI::TextOnly);
    CHECK(enabled(app,AI::Check));
    app.key({Key::Escape});
    click(app,ux::Id(ux::Part::Eye,1));
    click(app,ux::Id(ux::Part::Lock,1));
    app.key({Key::F8});
    click(app,AI::Edit);
    CHECK(!enabled(app,AI::Check) && contains(app.paint(),u8"ロック中"));
    app.key({Key::Escape});
    click(app,ux::Id(ux::Part::Lock,1));
    app.resize({800,440,192});
    const auto target = doc.target();
    const auto before = copy(app);
    const auto paper = app.layout().paper;
    write_prompt(app,u8"中央の空間が狭く見える理由は？");
    click(app,AI::Consult);
    const auto area = select_area(app,x(paper),y(paper));
    CHECK(!enabled(app,AI::Correct) && !enabled(app,AI::Points));
    const auto packet = send(app);
    CHECK(packet.key.output == provider::Output::Text && packet.region && aw::same(*packet.region,area));
    CHECK(std::ranges::any_of(packet.alpha,[](auto a) { return a!=0; }));
    app.reply(packet.key.id,target,{},u8"余白を少し増やすと視線を誘導できます。");
    app.key({Key::F8});
    CHECK(app.page()==Page::Results && !enabled(app,AI::Compare));
    click(app,AI::Reject);
    CHECK(doc.target()==target && copy(app)==before && doc.undo_depth()==1);
}

void edits_and_undo() {
    App app;
    CHECK(app.set_catalog(offers()));
    const auto& wb = *app.workbench();
    const auto& studio = *app.assistant().studio();
    const auto& doc = app.session().document();
    const auto& layers = doc.layers();
    const int cx=x(wb.layout().paper), cy=y(wb.layout().paper);
    const auto original = *wb.layout().pixel_at(cx-75,cy);
    click(app,Size8);
    pen(app,A::Down,cx-75,cy,523);
    pen(app,A::Up,cx-75,cy,0,11,false);
    CHECK(doc.undo_depth() == 1 && layers.canvas(1).alpha(original.x,original.y));
    click(app,NewLayer);
    CHECK(layers.selected_id() == 2 && layers.layer_count() == 3);
    app.wheel(3,cx,cy);
    const auto marked = *wb.layout().pixel_at(cx,cy);
    pen(app,A::Down,cx,cy,619);
    pen(app,A::Up,cx,cy,0,11,false);
    const auto alpha = layers.canvas(2).alpha(marked.x,marked.y);
    const auto before = copy(app);
    const auto target = doc.target();
    CHECK(alpha && doc.undo_depth() == 2);
    constexpr auto instruction = u8"構図を維持し、人体のデッサンを修正して厚塗りで仕上げる";
    write_prompt(app,instruction);
    click(app,AI::Edit);
    CHECK(enabled(app,AI::Layer) && !enabled(app,AI::TextOnly));
    const auto whole = send(app);
    CHECK(whole.key.output == provider::Output::Tools && whole.region && aw::same(*whole.region,App::whole));
    CHECK(whole.key.target.layer == 2 && whole.alpha.size() == App::width*App::height);
    CHECK(whole.json.find("direct") != whole.json.npos && whole.json.find("new_layer") != whole.json.npos);
    CHECK(whole.json.find(bytes(instruction)) != whole.json.npos);
    CHECK(whole.alpha[original.y*App::width+original.x] == 0);
    CHECK(whole.alpha[marked.y*App::width+marked.x] == alpha);
    const api::Edit mark{{{marked.x+24,marked.y,7,55000}}};
    app.reply(whole.key.id,target,mark,u8"輪郭を加筆");
    CHECK(!app.running() && studio.status().phase == host::Phase::Received);
    CHECK(copy(app) == before && doc.target() == target && doc.undo_depth() == 2);
    app.key({Key::F8});
    CHECK(!enabled(app,AI::Accept));
    click(app,AI::Accept);
    CHECK(doc.target() == target && layers.layer_count() == 3);
    click(app,AI::Compare);
    CHECK(app.assistant().preview_id() == whole.key.id && enabled(app,AI::Accept));
    CHECK(contains(app.paint(),u8"原画へ") && enabled(app,AI::Reject));
    const auto candidate = copy(app);
    CHECK(candidate != before && studio.status().phase == host::Phase::Reviewed);
    click(app,AI::Compare);
    CHECK(copy(app) == before && !enabled(app,AI::Accept));
    click(app,AI::Compare);
    CHECK(copy(app) == candidate && doc.target() == target);
    click(app,AI::Reject);
    CHECK(studio.status().phase == host::Phase::Rejected && copy(app) == before);
    CHECK(doc.target() == target && doc.undo_depth() == 2 && layers.layer_count() == 3);

    write_prompt(app,u8"指定範囲の右側だけに加筆");
    click(app,AI::Edit);
    const auto area = select_area(app,cx,cy);
    auto region = send(app);
    CHECK(region.region && aw::same(*region.region,area) && region.key.id > whole.key.id);
    CHECK(region.alpha.size() == std::size_t(area.right-area.left)*(area.bottom-area.top));
    std::size_t i=0;
    for (int yy=area.top; yy<area.bottom; ++yy)
        for (int xx=area.left; xx<area.right; ++xx)
            CHECK(region.alpha[i++] == layers.canvas(2).alpha(xx,yy));
    app.reply(region.key.id,target,mark,{});
    app.key({Key::F8});
    CHECK(app.page() == Page::Results && contains(app.paint(),u8"加筆の候補"));
    click(app,AI::Compare);
    CHECK(copy(app) == candidate);
    const auto frame = app.paint(true);
    CHECK(std::ranges::any_of(frame.images,[&](const Bitmap& image) {
        return image.bounds == wb.layout().visible;
    }));
    workbench::tests::Retained display(wb.layout().client);
    display.apply(frame);
    const auto pixels = wb.counters().source_pixels;
    // A completed Workbench request must never let input leak through the
    // modal comparison. Only the panel can authorize the change.
    pen(app,A::Down,cx,cy,650);
    pen(app,A::Up,cx,cy,0,11,false);
    CHECK(doc.target() == target && !wb.captured() && app.assistant().preview_id() == region.key.id);
    click(app,AI::Accept);
    display.apply(app.paint());
    CHECK(wb.counters().source_pixels-pixels < App::width*App::height/4);
    display.compare(app);
    CHECK(studio.status().phase == host::Phase::Applied && app.page() == Page::None);
    CHECK(layers.layer_count() == 4 && doc.undo_depth() == 3 && app.unsaved());
    const auto added = layers.layer_at(3).id;
    CHECK(layers.selected_id() == target.layer);
    CHECK(added != target.layer && copy(app) == candidate && layers.canvas(2).alpha(marked.x,marked.y) == alpha);
    CHECK(layers.canvas(added).alpha(marked.x+24,marked.y) == 55000);
    app.reply(region.key.id,target,mark,u8"遅延");
    CHECK(doc.undo_depth() == 3);
    click(app,Row);
    CHECK(layers.selected_id() == added);
    click(app,Rect{cx+65,cy,1,1});
    const auto hand = copy(app);
    CHECK(doc.undo_depth() == 4 && hand != candidate);
    app.key({Key::Z,true});
    CHECK(copy(app) == candidate && layers.selected_id() == added);
    app.key({Key::Z,true});
    CHECK(layers.layer_count() == 3 && doc.undo_depth() == 2 && copy(app) == before);
    app.key({Key::Z,true});
    CHECK(doc.undo_depth() == 1 && !layers.canvas(2).alpha(marked.x,marked.y));
    app.key({Key::Y,true});
    CHECK(copy(app) == before);
    app.key({Key::Y,true});
    CHECK(layers.layer_at(3).id != added && copy(app) == candidate);
    app.key({Key::Y,true});
    CHECK(doc.undo_depth() == 4 && !doc.redo_depth() && copy(app) == hand);
}

void settle(App& app) {
    const auto end = std::chrono::steady_clock::now()+std::chrono::seconds(90);
    while (app.poll()) {
        CHECK(std::chrono::steady_clock::now() < end);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(!app.saving() && !app.reading());
}

std::vector<std::uint8_t> load(const Path& path) {
    std::ifstream in(path,std::ios::binary);
    CHECK(in);
    std::vector<std::uint8_t> data(static_cast<std::size_t>(fs::file_size(path)));
    CHECK(in.read(reinterpret_cast<char*>(data.data()),std::streamsize(data.size())));
    return data;
}

void files() {
    const Path dir = "studio-workflow-fixture";
    CHECK(fs::create_directory(dir));
    struct Clean {
        Path dir;
        ~Clean() { std::error_code ec; fs::remove_all(dir,ec); }
    } clean{dir};
    const auto png = dir/u8"原稿.PNG", psd_file = dir/u8"原稿.PsD";
    App app;
    const auto file_action=[&](Id id, bool enabled) {
        const auto items=app.actions();
        const auto it=std::ranges::find_if(items,[&](const auto& i){return i.action.id==id;});
        CHECK(it!=items.end() && it->route==button_route(id));
        CHECK(it->action.enabled==enabled && it->action.bounds==app.bounds(id));
        for (const auto& i:items) CHECK(i.route && i.route->access!=Access::Reserved);
    };
    const auto& wb = *app.workbench();
    const auto& doc = app.session().document();
    const auto& layers = doc.layers();
    const int cx = x(wb.layout().paper), cy = y(wb.layout().paper);
    const auto at = *wb.layout().pixel_at(cx,cy);
    pen(app,A::Down,cx,cy,603);
    pen(app,A::Up,cx,cy,0,11,false);
    const auto ink = layers.canvas(1).alpha(at.x,at.y);
    CHECK(ink && ink % 257);
    app.wheel(2,cx,cy);
    app.key({Key::S,true});
    CHECK(app.picker() == Format::Slpj);
    app.picked(dir/u8"原稿.slpj");
    settle(app);
    CHECK(!app.unsaved() && app.project_id());
    click(app,FileMenu);
    click(app,WritePng);
    CHECK(app.picker() == Format::Png);
    app.picked(png);
    CHECK(app.saving());
    settle(app);
    CHECK(!app.unsaved() && fs::is_regular_file(png));
    const auto encoded = load(png);
    click(app,FileMenu);
    click(app,WritePng);
    CHECK(app.picker()==Format::Png && app.actions().empty());
    app.picked(png);
    CHECK(app.page()==Page::Overwrite && app.focus()==Back);
    file_action(Replace,true);
    app.key({Key::Escape});
    CHECK(!app.saving() && !app.unsaved() && load(png)==encoded);
    const auto gray = read_png(encoded);
    CHECK(gray.width == App::width && gray.height == App::height);
    CHECK(gray.gray[at.y*App::width+at.x] == 65535-ink);
    {
        std::vector<std::uint16_t> rendered(gray.gray.size());
        CHECK(aw::same(app.session().render({App::whole,rendered,App::width},App::whole,App::whole),App::whole));
        CHECK(rendered == gray.gray);
    }
    click(app,NewLayer);
    click(app,Rect{cx+37,cy,1,1});
    click(app,LayerMenu);
    click(app,Opacity50);
    click(app,ux::Id(ux::Part::Eye,1));
    click(app,ux::Id(ux::Part::Lock,1));
    CHECK(!layers.layer_at(1).visible && doc.locked(1) && layers.selected_id()==2);
    CHECK(layers.layer_at(2).opacity == 32768);
    const auto depth = doc.undo_depth();
    const auto manuscript = copy(app);
    click(app,FileMenu);
    const auto menu = app.paint(true);
    CHECK(contains(menu,u8"SLPJ 保存") && contains(menu,u8"PNG 書き出し") && contains(menu,u8"開く…"));
    click(app,Export);
    CHECK(app.page()==Page::Export && app.focus()==Back);
    click(app,WritePsd);
    CHECK(app.picker()==Format::Psd);
    app.picked(psd_file);
    CHECK(app.saving());
    const auto later = *wb.layout().pixel_at(cx-56,cy);
    pen(app,A::Down,cx-56,cy,650);
    CHECK(doc.drawing() && app.poll());
    pen(app,A::Up,cx-56,cy,0,11,false);
    settle(app);
    CHECK(app.unsaved() && fs::is_regular_file(psd_file));
    const auto saved = psd::read_psd(load(psd_file));
    CHECK(saved.can_rewrite() && saved.layers().size()==2 && saved.width()==App::width && saved.height()==App::height);
    CHECK(layers.canvas(2).alpha(later.x,later.y) && !saved.layers()[1].pixels[later.y*App::width+later.x].a);
    app.key({Key::Z,true});
    CHECK(doc.undo_depth()==depth && copy(app)==manuscript);
    const auto target = doc.target();
    for (std::size_t i=0;i<2;++i) {
        const auto& l = saved.layers()[i];
        const auto src = layers.layer_at(i+1);
        CHECK(l.id == src.id && l.file_id == src.id && l.visible == src.visible);
        CHECK(l.name == u8"Layer "+number(src.id) && l.opacity == (src.opacity+128)/257);
        const auto& canvas = layers.canvas(src.id);
        for (int yy=0; yy<App::height; ++yy) for (int xx=0; xx<App::width; ++xx) {
            const auto a = (canvas.alpha(xx,yy)+128)/257;
            CHECK(l.pixels[yy*App::width+xx] == psd::Rgba8{0,0,0,static_cast<std::uint8_t>(a)});
        }
    }
    click(app,FileMenu);
    click(app,OpenFile);
    CHECK(app.picker() == Format::Open);
    app.picked(psd_file);
    CHECK(app.reading() && app.page()==Page::Reading);
    settle(app);
    CHECK(app.page()==Page::Inspect && app.opened()->psd && app.focus()==Back);
    file_action(SaveCopy,true);
    file_action(ApplyInk,false);
    CHECK(contains(app.paint(),u8"統合プレビュー"));
    click(app,Next);
    const auto hidden = app.paint();
    CHECK(contains(hidden,u8"非表示") && contains(hidden,u8"Layer 1") && hidden.images.size()==1);
    app.key({Key::PageDown});
    CHECK(contains(app.paint(),u8"Layer 2"));
    click(app,SaveCopy);
    CHECK(app.picker()==Format::Psd);
    app.picked(psd_file);
    CHECK(!app.saving() && app.page()==Page::Inspect);
    click(app,SaveCopy);
    app.picked(dir/"copy.psd");
    settle(app);
    CHECK(!app.opened() && app.page()==Page::None);
    {
        const auto again = psd::read_psd(load(dir/"copy.psd"));
        CHECK(std::ranges::equal(saved.layers(),again.layers()) && !psd::compare_previews(saved,again).different);
    }

    app.key({Key::O,true});
    app.picked(png);
    settle(app);
    CHECK(app.page()==Page::Inspect && app.opened()->png.gray == gray.gray);
    CHECK(contains(app.paint(),u8"グレースケール"));
    click(app,SaveCopy);
    CHECK(app.picker()==Format::Png);
    app.picked(dir/"copy.png");
    settle(app);
    CHECK(read_png(load(dir/"copy.png")).gray == gray.gray);
    CHECK(load(png) == encoded && app.unsaved());
    app.key({Key::O,true});
    app.picked(psd_file);
    app.key({Key::Escape});
    settle(app);
    CHECK(!app.opened() && app.page()==Page::None);
    const psd::Rgba8 samples[]{{45,32,130,0},{42,95,7,127},{23,40,51,255}};
    const psd::Layer named[]{{u8"色の検査",0,0,3,1,samples}};
    auto incompatible = psd::write_psd({3,1,named});
    incompatible[incompatible.size()-12] ^= 32; // stored preview disagrees with layer data
    const auto warned = dir/"warning.psd";
    std::ofstream(warned,std::ios::binary).write(reinterpret_cast<const char*>(incompatible.data()),
                                                 std::streamsize(incompatible.size()));
    app.key({Key::O,true});
    app.picked(warned);
    settle(app);
    CHECK(app.opened() && !app.opened()->writable() && contains(app.paint(),u8"閲覧専用"));
    click(app,Next);
    CHECK(contains(app.paint(),u8"色の検査") && app.opened()->psd->layers()[0].pixels[0] == samples[0]);
    click(app,SaveCopy);
    CHECK(!app.picker() && !app.saving() && load(warned)==incompatible);
    app.key({Key::Escape});
    for (const auto& path : {dir/"short.png",dir/"short.psd"}) {
        std::ofstream(path,std::ios::binary) << "bad";
        app.key({Key::O,true});
        app.picked(path);
        settle(app);
        CHECK(!app.opened() && app.page()==Page::None && app.unsaved());
    }
    CHECK(doc.target()==target && doc.undo_depth()==depth && copy(app)==manuscript);
    app.key({Key::Z,true});
    CHECK(doc.undo_depth()==depth-1 && copy(app)!=manuscript);
    app.key({Key::Y,true});
    CHECK(doc.undo_depth()==depth && copy(app)==manuscript);

    // Continue drawing, then apply just that layer to the two reopened
    // copies. Check every output sample and keep both original files intact.
    click(app,NewLayer);
    const auto next = layers.selected_id();
    pen(app,A::Down,cx-48,cy+28,512);
    pen(app,A::Up,cx-48,cy+28,0,11,false);
    const auto live = doc.target();
    const auto& extra = layers.canvas(next);
    CHECK(extra.tile_count() && doc.undo_depth() == depth+1);
    app.key({Key::O,true});
    app.picked(psd_file);
    settle(app);
    click(app,Next);
    click(app,Next);
    file_action(ApplyInk,true);
    click(app,ApplyInk);
    CHECK(app.page()==Page::Reading);
    settle(app);
    CHECK(app.opened()->changed && app.opened()->ink == next && app.opened()->destination == 2);
    CHECK(contains(app.paint(),u8"重ねる前に戻す"));
    const auto changed = app.opened()->changed;
    const auto* reviewed = app.opened();
    click(app,SaveCopy);
    app.picked(dir/"missing"/"edited.psd");
    CHECK(app.saving() && contains(app.paint(),u8"再検証"));
    app.key({Key::Escape});
    settle(app);
    CHECK(app.page()==Page::Inspect && app.opened()==reviewed && app.opened()->changed==changed);
    CHECK(contains(app.paint(),u8"書き出せませんでした") && !fs::exists(dir/"missing"));
    click(app,SaveCopy);
    app.picked(dir/"edited.psd");
    settle(app);
    const auto edited = psd::read_psd(load(dir/"edited.psd"));
    CHECK(edited.layers()[0] == saved.layers()[0] && edited.layers()[1].opacity == 128);
    CHECK(edited.layers()[1].id == 2 && edited.layers()[1].name == saved.layers()[1].name);
    CHECK(psd::compare_previews(saved,edited).different == changed);
    CHECK(std::ranges::equal(load(psd_file),saved.original_bytes()));
    app.key({Key::O,true});
    app.picked(png);
    settle(app);
    click(app,ApplyInk);
    settle(app);
    CHECK(app.opened()->changed == changed);
    click(app,ApplyInk);
    CHECK(!app.opened()->original && app.opened()->png.gray == gray.gray);
    click(app,ApplyInk);
    settle(app);
    click(app,SaveCopy);
    app.picked(dir/"edited.png");
    settle(app);
    const auto composite = read_png(load(dir/"edited.png"));
    std::size_t changes = 0;
    for (int yy=0; yy<App::height; ++yy) for (int xx=0; xx<App::width; ++xx) {
        const auto i = yy*App::width+xx;
        const auto a = extra.alpha(xx,yy);
        if (a) {
            ++changes;
            CHECK(composite.gray[i] == 65535-a);
            CHECK(edited.layers()[1].pixels[i].a == (a+128)/257);
        } else {
            CHECK(composite.gray[i] == gray.gray[i]);
            CHECK(edited.layers()[1].pixels[i] == saved.layers()[1].pixels[i]);
        }
    }
    CHECK(changes==changed && load(png)==encoded && doc.target()==live && app.unsaved());
    app.key({Key::Z,true});
    CHECK(doc.undo_depth()==depth && copy(app)==manuscript);

    // Include hidden layers and the composite when checking the PSD budget.
    constexpr auto limit = psd_layer_limit(App::width,App::height);
    for (auto count=layers.layer_count()-1; count<=limit; ++count) app.key({Key::N,true,true});
    CHECK(layers.layer_count()==limit+2);
    click(app,FileMenu);
    click(app,Export);
    CHECK(contains(app.paint(),u8"上限") && app.bounds(WritePsd).visible());
    click(app,WritePsd);
    CHECK(!app.picker() && app.page()==Page::Export && app.unsaved());
    app.key({Key::Escape});
    app.close_requested();
    CHECK(app.page()==Page::Unsaved && contains(app.paint(),u8"上限"));
    app.key({Key::Escape});
    CHECK(!app.exiting() && app.unsaved());
}

void cancellation_and_stale_replies() {
    App app;
    CHECK(app.set_catalog(offers()));
    const auto& wb = *app.workbench();
    const auto& doc = app.session().document();
    const auto& studio = *app.assistant().studio();
    const int cx=x(wb.layout().visible), cy=y(wb.layout().visible);
    const api::Edit proposal{{{960,540,6,40000}}};
    write_prompt(app,u8"追加の線を提案");
    click(app,AI::Edit);
    std::stop_token cancelled;
    auto first = send(app,&cancelled);
    CHECK(cancelled.stop_possible() && !cancelled.stop_requested());
    app.key({Key::F8});
    click(app,AI::Stop);
    CHECK(cancelled.stop_requested() && !app.running() && studio.status().phase == host::Phase::Cancelled);
    app.reply(first.key.id,first.key.target,proposal,u8"中止後");
    CHECK(!app.running() && !app.assistant().id() && !app.unsaved());

    write_prompt(app,u8"この範囲に収めてください");
    click(app,AI::Edit);
    const auto box = select_area(app,cx,cy);
    auto bad = send(app);
    app.reply(first.key.id,first.key.target,proposal,u8"取り消した依頼");
    CHECK(app.running() == bad.key.id && !app.progress(first.key.id,40));
    app.reply(bad.key.id,bad.key.target,{{{box.left,box.top+10,6,60000}}},u8"境界を越える筆");
    CHECK(!app.running() && !app.assistant().id() && !doc.undo_depth() && !app.unsaved());

    write_prompt(app,u8"描画中に着信");
    CHECK(enabled(app,AI::Check));
    std::stop_token expired;
    const auto pending = send(app,&expired);
    CHECK(pending.region && aw::same(*pending.region,box));
    app.paint();
    const auto before = wb.counters();
    pen(app,A::Down,cx,cy,0);
    CHECK(wb.inking() && !doc.drawing());
    app.reply(pending.key.id,pending.key.target,proposal,u8"保留");
    CHECK(app.running() == pending.key.id && app.poll() && !app.assistant().preview_id());
    for (int i=0; i<32; ++i) {
        pen(app,A::Update,cx+i*2,cy,550+i);
        CHECK(doc.drawing() && app.poll());
        auto frame = app.paint();
        CHECK(frame.images.size()==1 && frame.foreground.empty() && frame.background.empty());
    }
    const auto after = wb.counters();
    CHECK(after.ink_packets == before.ink_packets+33 && before.builds == after.builds);
    CHECK(before.full_frames == after.full_frames && before.measurements == after.measurements);
    pen(app,A::Up,cx+62,cy,0,11,false);
    const auto drawn = copy(app);
    CHECK(doc.undo_depth()==1 && doc.target()!=pending.key.target);
    CHECK(!app.poll() && !app.running() && !app.assistant().id() && copy(app)==drawn);
    CHECK(expired.stop_requested());
    const auto stale_outcome = app.assistant().last_outcome();
    CHECK(stale_outcome && stale_outcome->request==pending.key.id &&
          stale_outcome->decision==aw::Decision::Stale && stale_outcome->reason==aw::Reason::DocumentChanged);
    app.key({Key::F8});
    CHECK(app.editing() && !enabled(app,AI::Check) && contains(app.paint(),u8"範囲を指定し直して"));
    app.key({Key::Enter,true});
    CHECK(app.page()==Page::Prompt && !app.take_packet());
    click(app,AI::Layer);
    const auto stale = send(app);
    app.reply(stale.key.id,stale.key.target,{{{600,400,6,62000}}},u8"別の位置");
    app.key({Key::F8});
    click(app,AI::Compare);
    CHECK(enabled(app,AI::Accept));
    app.key({Key::Escape});
    CHECK(copy(app)==drawn && !app.assistant().preview_id());
    app.key({Key::Z,true});
    app.key({Key::Y,true});
    CHECK(copy(app)==drawn && doc.target()!=stale.key.target);
    app.key({Key::F8});
    CHECK(!enabled(app,AI::Compare) && !enabled(app,AI::Accept));
    click(app,AI::Accept);
    click(app,AI::Reject);
    CHECK(doc.undo_depth()==1 && doc.layers().layer_count()==2 && copy(app)==drawn);
    write_prompt(app,u8"層が変わった場合");
    click(app,AI::Edit);
    app.key({Key::Enter,true});
    click(app,AI::Send);
    CHECK(app.running());
    click(app,NewLayer);
    CHECK(!app.take_packet() && !app.running() && doc.layers().layer_count()==3);
    CHECK(copy(app)==drawn && !doc.redo_depth());
}

// Reference zlib streams for small numeric rows. Fixed Huffman, filters
// 0..4, a dynamic tree, overlapping matches, and a split RGB IDAT.
void png_profiles() {
    using Bytes = std::vector<std::uint8_t>;
    auto data = [](int w, int h, const Bytes& chunks, const Bytes& header = {}) {
        auto file = encode_png(std::vector<std::uint16_t>(w*h),w,h);
        if (!header.empty()) std::copy(header.begin(),header.end(),file.begin()+8);
        file.erase(file.begin()+33,file.end()-12);
        file.insert(file.begin()+33,chunks.begin(),chunks.end());
        return file;
    };
    const Bytes fixed{0,0,0,25,73,68,65,84,120,156,99,96,100,98,102,97,101,99,132,80,76,
                      16,138,25,66,177,64,40,0,7,133,0,116,133,206,26,158};
    auto file = data(3,5,fixed);
    CHECK(read_png(file).gray == std::vector<std::uint16_t>{
        258,772,1286,258,1030,2316,516,1802,3602,516,1803,3860,774,2575,5146});
    for (std::size_t n=0;n<file.size();++n)
        CHECK(rejects([&] { read_png(std::span(file).first(n)); }));
    file[42]^=1;
    CHECK(rejects([&] { read_png(file); })); // IDAT CRC
    const Bytes dynamic{0,0,0,31,73,68,65,84,120,156,237,193,49,1,0,0,0,194,160,245,79,109,
                        8,95,160,0,0,0,0,0,0,0,0,62,3,32,128,0,1,179,230,98,99};
    CHECK(read_png(data(32,128,dynamic)).gray == std::vector<std::uint16_t>(4096));
    CHECK(rejects([&] { read_png(data(32,127,dynamic)); })); // expansion beyond IHDR
    const Bytes rgb{0,0,0,13,73,72,68,82,0,0,0,2,0,0,0,1,8,2,0,0,0,123,64,232,221};
    Bytes parts{0,0,0,5,73,68,65,84,120,156,99,80,85,153,147,33,141,0,0,0,10,73,68,65,
                84,85,221,176,97,3,0,6,82,2,128,114,202,147,232};
    CHECK(read_png(data(2,1,parts,rgb)).gray == std::vector<std::uint16_t>{37*257,176*257});
    parts.resize(25);
    parts.insert(parts.end(),{83,221,176,97,3,0,6,87,2,129,14,24,17,210});
    CHECK(rejects([&] { read_png(data(2,1,parts,rgb)); })); // R != G
    CHECK(rejects([] { encode_png({},-1,1); }));
}

void handoff_and_cancel() {
    // A positive revision now performs real discovery. Exercise the offline
    // rejection here. codex_transport covers discovery with a local fixture.
    CHECK(!assistant_cli::catalog(0).revision);
    assistant_cli::Job offline;
    CHECK(!offline.submit({},L"test-ink",L"low",aw::free_topic));
    std::promise<void> entered, stopped;
    auto enter = entered.get_future(), stop = stopped.get_future();
    assistant_cli::Worker worker([&](aw::Submission data, std::stop_token token) -> std::optional<aw::Reply> {
        const auto packet = std::move(data).take_packet();
        if (!packet || packet->key.output!=provider::Output::Text) return {};
        std::stop_callback cancel(token,[&] { stopped.set_value(); });
        entered.set_value();
        // Deliberately race a late reply with cancellation. No external I/O.
        if (stop.wait_for(std::chrono::seconds(5)) != std::future_status::ready) return {};
        return aw::Reply{packet->key.id,packet->key.target,"late",{}};
    });
    unsigned launches{}, cancellations{};
    Services services;
    services.launch = [&](aw::Submission job) { ++launches; return worker.launch(std::move(job)); };
    services.poll = [&](aw::Reply& reply) { return worker.poll(reply); };
    services.cancel = [&](api::RequestId id) { ++cancellations; return worker.cancel(id); };
    App app(services);
    CHECK(app.set_catalog(offers()));
    write_prompt(app,u8"接続の確認");
    app.key({Key::Enter,true});
    CHECK(!app.poll() && !launches);
    click(app,AI::Back);
    CHECK(!app.running() && !launches && !app.poll());
    app.key({Key::Enter,true});
    click(app,AI::Send);
    CHECK(app.poll() && launches==1 && app.running());
    CHECK(enter.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
    CHECK(!worker.cancel(app.running()+1));
    const auto id = app.running();
    app.reply(id,app.session().document().target(),{},u8"別経路の応答");
    CHECK(app.running()==id && !app.progress(id,70) && app.assistant().answer().empty());
    app.key({Key::F8});
    click(app,AI::Stop);
    CHECK(!app.running() && cancellations==1);
    settle(app);
    CHECK(launches==1 && !app.unsaved() && app.assistant().answer().empty());
}

// Exercise the normal Workbench callbacks and worker. No CLI lookup,
// installation, user data or network. Read the counts only after settling.
struct Offline final : codex::Service {
    unsigned discoveries{},sends{};
    aiprompt::Catalog models(std::uint64_t revision,std::stop_token stop) override {
        CHECK(!stop.stop_requested());
        ++discoveries;
        auto list = offers(discoveries==1 ? revision+1 : revision);
        std::ranges::reverse(list.models);
        return list;
    }
    std::optional<aw::Reply> submit(aw::Submission data,std::stop_token stop) override {
        ++sends;
        const auto& req = data.request();
        const auto& r = *data.review();
        CHECK(!stop.stop_requested() && r.catalog_revision==2 && r.options.target==req.scope.target);
        CHECK(r.options.mode==aiprompt::Mode::Collaborate && data.line());
        CHECK(r.options.model=="test-ink" && r.options.effort=="high" && r.text=="輪郭を整理");
        CHECK(req.alpha.size()==1920*1080 && std::ranges::any_of(req.alpha,[](auto a){return a!=0;}));
        const auto job = aw::plan(req,r.options.model,r.options.effort,aw::free_topic,r.text,data.line());
        const aw::Point points[]{{875,525},{894,546}};
        CHECK(job && job->line && job->input.ends_with(r.text));
        return aw::reply(*job,"線を加えました。",points);
    }
    codex::Error error() const override { return codex::Error::None; }
    codex::Evidence evidence() const override { return {}; }
};

void connected_studio() {
    auto fake = std::make_shared<Offline>();
    Services services;
    codex::connect(services,fake);
    App app(std::move(services));
    const auto& doc = app.session().document();
    click(app,app.layout().paper);
    click(app,control(C::Assistant));
    CHECK(app.bounds(Settings).visible() && !app.poll() && !fake->discoveries);
    click(app,Settings);
    CHECK(app.editing() && app.text(u8"輪郭を") && app.preedit(u8"せいり"));
    settle(app);
    CHECK(fake->discoveries==1 && app.composing() && !enabled(app,AI::Check));
    app.key({Key::F8}); // the IME owns this key while composing
    CHECK(app.commit(u8"整理") && app.input_text()=="輪郭を整理" && !app.poll());
    CHECK(contains(app.paint(),u8"版が一致しません"));
    app.key({Key::F8});
    settle(app);
    CHECK(fake->discoveries==2 && app.input_text()=="輪郭を整理");
    CHECK(app.assistant().selected(AI::TextOnly) && app.assistant().offer()->id=="test-text");
    click(app,AI::Layer);
    CHECK(!enabled(app,AI::Check));
    click(app,AI::Model);
    click(app,AI::Effort);
    click(app,AI::Edit);
    app.resize({480,720,192});
    CHECK(app.assistant().text_px()==24 && enabled(app,AI::Check));
    const auto original = copy(app);
    const auto target = doc.target();
    app.key({Key::Enter,true});
    CHECK(app.page()==Page::Consent && app.focus()==Back && !enabled(app,AI::Send));
    CHECK(contains(app.paint(),u8"送信画像"));
    const auto last_page = [&] {
        while (enabled(app,AI::Later)) {
            CHECK(!enabled(app,AI::Send));
            app.key({Key::PageDown});
        }
        CHECK(enabled(app,AI::Send) && app.focus()==Back);
    };
    last_page();
    const auto dropped = [&](AI c) {
        const auto r = app.bounds(assistant_id(c));
        CHECK(r.visible());
        mouse(app,A::Down,x(r),y(r));
        CHECK(app.mouse_captured());
        app.capture_lost(77);
        CHECK(app.mouse_captured());
        app.capture_lost(0);
        mouse(app,A::Up,x(r),y(r),false);
        CHECK(!app.mouse_captured() && doc.target()==target && doc.undo_depth()==1);
    };
    dropped(AI::Send);
    CHECK(!app.running() && !app.poll() && !fake->sends);
    last_page();
    app.key({Key::Tab,false,true});
    CHECK(app.focus()==assistant_id(AI::Send));
    app.key({Key::Enter});
    const auto id = app.running();
    CHECK(id && app.poll());
    settle(app);
    CHECK(fake->sends==1 && !app.running() && app.assistant().answer()=="線を加えました。");
    CHECK(doc.target()==target && copy(app)==original);
    app.key({Key::F8});
    CHECK(!enabled(app,AI::Accept));
    click(app,AI::Compare);
    const auto preview = copy(app);
    CHECK(preview!=original && enabled(app,AI::Accept) && doc.target()==target);
    dropped(AI::Accept);
    CHECK(app.assistant().preview_id()==id && copy(app)==preview);
    click(app,AI::Comment);
    CHECK(!enabled(app,AI::Accept) && copy(app)==preview);
    click(app,AI::Comment);
    click(app,AI::Accept);
    CHECK(doc.undo_depth()==2 && doc.layers().layer_count()==3 && copy(app)==preview);
    app.key({Key::Z,true});
    CHECK(doc.undo_depth()==1 && copy(app)==original && doc.layers().layer_count()==2);
    app.key({Key::Y,true});
    CHECK(copy(app)==preview && fake->sends==1 && !app.poll());
}

void inspector_contact() {
    std::atomic<unsigned> launches{};
    Services host;
    host.review = [&](Submission data,std::stop_token) {
        ++launches;
        return gui::Reply{data.request.scope.target,{},u8"余白を少し広げる案です。"};
    };
    App app(std::move(host));
    CHECK(app.set_catalog(offers()));
    click(app,control(C::Assistant));
    click(app,FreeText);
    CHECK(app.text(u8"余白について"));
    click(app,AI::SelectArea);
    const auto paper = app.layout().paper;
    mouse(app,A::Down,x(paper),y(paper));
    CHECK(app.mouse_captured() && app.set_catalog(offers(2)) && !app.mouse_captured());
    mouse(app,A::Up,x(paper)+40,y(paper)+40,false);
    CHECK(app.assistant().selecting() && !app.assistant().selected(AI::SelectArea));
    app.key({Key::Escape});
    CHECK(app.editing() && app.assistant().selected(AI::TextOnly));
    app.key({Key::Enter,true});
    click(app,AI::Send);
    CHECK(app.running());
    const auto r = app.bounds(FreeText);
    CHECK(r.visible());
    mouse(app,A::Down,x(r),y(r));
    CHECK(app.mouse_captured() && app.poll() && !launches);
    app.capture_lost();
    CHECK(app.poll());
    mouse(app,A::Down,x(r),y(r));
    CHECK(app.mouse_captured());
    settle(app);
    CHECK(!app.mouse_captured() && !app.running() && launches==1);
    mouse(app,A::Up,x(r),y(r),false);
    CHECK(app.page()==Page::None && !app.unsaved());
    click(app,FreeText);
    CHECK(app.page()==Page::Results && contains(app.paint(),u8"余白を少し広げる"));
}

void redline_during_contact() {
    for (bool commit : {false,true}) {
        App app;
        const auto& doc = app.session().document();
        CHECK(app.set_catalog(offers()));
        write_prompt(app,u8"線の向きを確認");
        click(app,AI::Correct);
        click(app,AI::Check);
        click(app,AI::Send);
        const auto job = app.take_submission();
        CHECK(job && job->plan.line);
        const auto& req = job->request;
        const auto paper = app.layout().paper;
        pen(app,A::Down,x(paper),y(paper),0);
        CHECK(app.workbench()->inking() && !doc.drawing());
        app.reply(req.id,req.scope.target,{{{540,360,4,51000},{545,360,4,51000}}},u8"修正案");
        CHECK(app.running()==req.id && app.poll() && app.assistant().answer().empty());
        if (commit) {
            pen(app,A::Update,x(paper)+24,y(paper),820);
            CHECK(app.poll() && doc.drawing());
            pen(app,A::Up,x(paper)+24,y(paper),0,11,false);
        } else app.capture_lost();
        CHECK(!app.poll() && !app.running() && !app.assistant().preview_id());
        CHECK(doc.undo_depth()==std::size_t(commit) && doc.layers().layer_count()==2);
        if (commit) {
            const auto record = app.assistant().last_outcome();
            CHECK(record && record->request==req.id && record->decision==aw::Decision::Stale);
            CHECK(!app.assistant().id() && app.assistant().answer().empty());
        } else {
            CHECK(app.assistant().answer()=="修正案");
            app.key({Key::F8});
            CHECK(enabled(app,AI::Compare) && !enabled(app,AI::Accept));
            click(app,AI::Reject);
            const auto record = app.assistant().last_outcome();
            CHECK(record && record->request==req.id && record->decision==aw::Decision::Rejected &&
                  record->reason==aw::Reason::Unspecified);
        }
    }
}

// Opt in only. Reuse the standard Workbench input and presentation trace.
// The delivery turn is inside the measured contact on the first scale.
void profile() {
    for (int mode=0; mode<4; ++mode) {
        App app;
        if (mode) CHECK(app.set_catalog(offers()));
        provider::Key key{};
        if (mode>=2) {
            write_prompt(app,u8"輪郭を確認");
            click(app,AI::Edit);
            key = send(app).key;
        }
        unsigned contact{};
        const auto report = benchmark(app,[&](const Frame&) {
            if (mode==3 && app.session().document().drawing() && ++contact==64)
                app.reply(key.id,key.target,{{{700,450,8,45000}}},u8"加筆");
            (void)app.poll();
        });
        CHECK(!report.empty());
        if (mode==3) CHECK(contact>=64 && !app.running() && !app.assistant().id());
        std::cout << "mode=" << mode << '\n' << report;
    }
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc==2 && std::string_view(argv[1])=="--bench-assistant") {
            profile();
            return 0;
        }
        consultation();
        consultation_scope();
        edits_and_undo();
        files();
        cancellation_and_stale_replies();
        png_profiles();
        handoff_and_cancel();
        connected_studio();
        inspector_contact();
        redline_during_contact();
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
