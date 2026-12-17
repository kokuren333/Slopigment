// SPDX-License-Identifier: Apache-2.0
#include "product/gui/probe.hpp"
#include "product/gui/diagnostics.hpp"
#include "product/workbench/module.hpp"
#include <chrono>
#include <iomanip>
#include <sstream>

namespace slopigment::studio::gui {
#define VERIFY(...) do { if (!(__VA_ARGS__)) return __LINE__; } while (false)

int studio_self_test(App& app) {
    using namespace probe;
    const auto* ui = app.workbench();
    VERIFY(ui && &ui->session() == &app.session());
    const auto& doc = app.session().document();
    const auto first = app.paint(true);
    const auto paper = ui->layout().visible;
    VERIFY(paper.visible() && app.layout().paper == ui->layout().paper);
    VERIFY(std::ranges::any_of(first.images,[&](const auto& b) { return b.bounds == paper; }));
    const auto builds = ui->counters().builds;
    pen(app,A::Down,x(paper),y(paper),0);
    VERIFY(ui->inking() && !doc.drawing());
    pen(app,A::Update,x(paper),y(paper),512);
    const auto region = app.damage()[0];
    const auto patch = app.paint();
    VERIFY(doc.drawing() && region.contains(x(paper),y(paper)) && region != paper);
    VERIFY(patch.images.size() == 1 && patch.images.front().bounds == region);
    VERIFY(patch.foreground.empty() && patch.background.empty() && ui->counters().builds == builds);
    pen(app,A::Up,x(paper),y(paper),0,11,false);
    VERIFY(doc.undo_depth() == 1 && app.unsaved());
    app.key({Key::Z,true});
    VERIFY(!doc.undo_depth() && !doc.layers().canvas(1).tile_count());
    // Drive requests directly. Never open a picker or a provider during diagnostics.
    for (bool as : {false,true}) {
        app.key({Key::S,true,as});
        VERIFY(app.picker()==Format::Slpj);
        app.picked({});
    }
    app.key({Key::O,true});
    VERIFY(app.picker()==Format::Open);
    app.picked({});
    VERIFY(!ui->pending() && !app.reading() && !app.saving() && app.unsaved());

    // Use the controls on this host, including the native --self-test.
    // Compact layouts can fold the brush inspector or hide the menu.
    const auto original=doc.target();
    VERIFY(ui->stabilization()==0);
    if (ui->layout().brushes.visible()) {
        const auto* slider=ui->find(workbench::Stabilization);
        VERIFY(slider && slider->track.visible() && slider->action.enabled);
        const auto track=slider->track;
        for (int strength : {100,0}) {
            const int u=strength ? track.x+track.width-1 : track.x;
            mouse(app,A::Down,u,y(track));
            mouse(app,A::Up,u,y(track),false);
            VERIFY(ui->stabilization()==strength);
        }
    }
    if (ui->layout().menu.visible()) {
        click(app,FileMenu);
        VERIFY(app.page()==Page::File);
        for (Id button : {Save,SaveAs,OpenFile,WritePng,Export})
            VERIFY(app.bounds(button).visible());
#ifdef SLOPIGMENT_SHAREDSESSION
        click(app,ShareMenu);
        VERIFY(app.page()==Page::Sharing && app.focus()==Back && !app.poll());
#endif
        app.key({Key::Escape});
        VERIFY(app.page()==Page::None && !ui->pending());
    }
    VERIFY(doc.target()==original && !doc.undo_depth() && doc.redo_depth()==1);
    return 0;
}

int self_test() {
    using namespace probe;
    App app({},Presentation::Standalone); // retain the original standalone checks
    const auto& session = app.session();
    const auto& doc = session.document();
    const auto& layers = doc.layers();
    const auto& workspace = session.workspace();
    const auto& l = app.layout();
    const auto first = app.paint();
    VERIFY(contains(first,u8"ファイル") && contains(first,u8"レイヤー") && contains(first,u8"自由入力"));
    const auto px = x(l.paper), py = y(l.paper);
    pen(app,A::Update,px,py,512,11,false);
    pen(app,A::Down,px,py,0);
    pen(app,A::Down,px,py,1024,22);
    app.key({Key::F8});
    VERIFY(app.page() == Page::None && !doc.drawing() && !layers.canvas(1).tile_count());
    pen(app,A::Update,px,py,512);
    pen(app,A::Update,px+60,py);
    pen(app,A::Up,px+60,py);
    VERIFY(layers.canvas(1).tile_count() && doc.undo_depth() == 1 && app.unsaved());
    const auto original = copy(app);
    app.key({Key::Z,true});
    VERIFY(!layers.canvas(1).tile_count());
    app.key({Key::Y,true});
    VERIFY(original == copy(app));
    app.key({Key::E});
    VERIFY(app.status().starts_with(u8"消しゴム"));
    pen(app,A::Down,px,py);
    pen(app,A::Up,px,py);
    VERIFY(original != copy(app));
    app.key({Key::Z,true});
    VERIFY(original == copy(app));
    click(app,control(C::LeftHand));
    VERIFY(workspace.left_handed());
    app.key({Key::B});
    app.key({Key::P});
    VERIFY(app.practicing());
    for (int pass=0; pass<2; ++pass) {
        for (int i=0; i<3; ++i) {
            for (int j=0; j<10; ++j)
                pen(app,j ? A::Update : A::Down,l.sheets[0].x+15+j*6,l.sheets[0].y+10+i*15,100+i*300);
            pen(app,A::Up,0,0);
        }
        VERIFY(app.trial().candidate() && original == copy(app));
        const auto f = app.paint();
        VERIFY(f.images.size() == 2);
        for (auto b : f.images) VERIFY(b.pixels[25*b.bounds.width+30] < 0xdcdcdc);
        if (!pass) {
            app.key({Key::R});
            const auto clear = app.paint();
            for (auto b : clear.images) VERIFY(b.pixels[25*b.bounds.width+30] == 0xffffff);
        }
    }
    app.key({Key::Enter});
    VERIFY(!app.practicing() && app.trial().current().apply(400) == 512 && original == copy(app));
    const auto center = x(l.paper);
    app.key({Key::Space});
    mouse(app,A::Down,center,py);
    mouse(app,A::Update,center+10,py);
    mouse(app,A::Up,center+10,py,false);
    app.key({Key::Space,false,false,false,false});
    VERIFY(x(l.paper) == center+10 && original == copy(app));
    app.key({Key::F6});
    const auto dots = app.paint();
    VERIFY(dots.images.size() == 3 && dots.images[0].stride == l.client.width);
    VERIFY(dots.images[1].source_x == l.view.x+l.view.width);
    app.key({Key::F6});
    for (int scale : {100,250}) {
        while (app.zoom() < scale) app.wheel(1);
        app.paint();
        const int u=x(l.view), v=y(l.view)+18;
        pen(app,A::Down,u,v);
        app.paint();
        pen(app,A::Update,u+15,v);
        auto partial = app.paint();
        VERIFY(partial.images.size() == 1 && !app.damage()[0].visible());
        const auto area = partial.images.front().bounds;
        VERIFY(area.contains(u+6,v));
        auto pixels = partial.images.front().pixels;
        VERIFY((pixels[(v-area.y)*area.width+u+6-area.x]&255u) < 100);
        std::vector<std::uint32_t> sample(pixels.begin(),pixels.end());
        auto full = app.paint(true);
        const auto b = full.images.back();
        for (int i=0; i<area.height; ++i) {
            const auto offset = (area.y+i-b.bounds.y)*b.bounds.width+area.x-b.bounds.x;
            VERIFY(std::equal(sample.begin()+i*area.width,sample.begin()+(i+1)*area.width,b.pixels.begin()+offset));
        }
        app.capture_lost();
        VERIFY(!doc.drawing() && original == copy(app));
    }
    while (app.zoom() > 100) app.wheel(-1);
    app.key({Key::N,true,true});
    const auto added = layers.selected_id();
    VERIFY(added != 1);
    click(app,LayerMenu);
    click(app,Visibility);
    VERIFY(doc.check(doc.target()) == Verdict::Invalid);
    click(app,Visibility);
    click(app,Opacity50);
    click(app,Lock);
    VERIFY(doc.locked(added) && layers.layer_at(2).opacity == 32768);
    click(app,Row+1);
    VERIFY(layers.selected_id() == 1 && app.page() == Page::None);

    app.key({Key::F8});
    VERIFY(app.editing() && app.focus() == Field && !app.take_submission());
    VERIFY(contains(app.paint(),u8"利用できるモデルがありません"));
    VERIFY(app.set_catalog(offers()));
    VERIFY(app.text(u8"線を確認\r\n"));
    VERIFY(app.preedit(u8"みぎ") && contains(app.paint(),u8"変換中"));
    app.key({Key::Enter});
    click(app,ApplyText);
    VERIFY(app.composing() && app.input_text() == bytes(u8"線を確認\n"));
    VERIFY(app.commit(u8"右側の輪郭"));
    click(app,Line);
    app.key({Key::Enter,true});
    VERIFY(app.plan().line && app.plan().instruction == bytes(u8"線を確認\n右側の輪郭"));
    VERIFY(!workspace.layout().assistant.visible() && session.proposals().phase() == api::Phase::Prepared);
    VERIFY(!app.take_submission());
    VERIFY(app.page() == Page::Consent && app.focus() == Back && contains(app.paint(),u8"右側の輪郭"));
    const auto previous = app.assistant().id();
    app.key({Key::Enter});
    VERIFY(!app.take_submission() && app.page() == Page::Prompt && !app.assistant().id());
    click(app,ApplyText);
    VERIFY(app.assistant().id() != previous);
    click(app,SendNow);
    auto sent = app.take_submission();
    VERIFY(sent && !app.take_submission() && sent->request.alpha.size() == App::width*App::height);
    app.reply(sent->request.id,sent->request.scope.target,{{{200,150,6,55000},{205,151,6,55000}}},u8"輪郭を比較");
    VERIFY(app.page() == Page::None && workspace.unread() && original == copy(app));
    app.key({Key::F8});
    VERIFY(app.page() == Page::Results && contains(app.paint(),u8"輪郭を比較"));
    click(app,control(C::Compare));
    const auto reviewed = copy(app);
    VERIFY(app.assistant().preview_id() == sent->request.id && original != reviewed);
    click(app,control(C::Accept));
    VERIFY(layers.layer_count() == 4 && reviewed == copy(app));
    app.key({Key::Z,true});
    VERIFY(layers.layer_count() == 3 && original == copy(app));
    app.key({Key::Z,true,true});
    VERIFY(reviewed == copy(app));
    app.close_requested();
    VERIFY(app.page() == Page::Unsaved && app.focus() == Back);
    app.key({Key::Enter});
    VERIFY(!app.exiting() && app.unsaved() && !app.picker());
    return 0;
}
#undef VERIFY
std::string benchmark(App& app, const std::function<void(const Frame&)>& present) {
    using namespace probe;
    using Clock = std::chrono::steady_clock;
    std::ostringstream out;
    for (int scale : {100,250}) {
        if (scale == 100 && app.workbench()) click(app,workbench::Actual);
        for (int n=0; app.zoom() < scale && n<40; ++n) app.wheel(1);
        if (app.zoom() < scale) return {};
        present(app.paint(true));
        const auto* ui = app.workbench();
        const auto initial = ui ? ui->counters() : workbench::Counters{};
        const auto& l = app.layout();
        std::vector<double> times;
        std::size_t full_frames = 0, full_transfers = 0, ink_pixels = 0, bar_frames = 0;
        const auto elapsed = [](Clock::time_point start) {
            return std::chrono::duration<double,std::milli>(Clock::now()-start).count();
        };
        const auto paint = [&] {
            const auto damage = app.damage();
            for (const auto r : damage) full_transfers += r == l.client;
            bar_frames += damage[2].visible();
            auto frame = app.paint();
            if (!ui) full_frames += !frame.background.empty();
            for (const auto& b : frame.images)
                if (!b.stride && l.view.contains(b.bounds.x,b.bounds.y)) ink_pixels += b.pixels.size();
            present(frame);
        };
        double down = 0;
        for (int i=0; i<130; ++i) {
            const auto start = Clock::now();
            pen(app,i ? A::Update : A::Down,x(l.view)+(i-65)*2,y(l.view)+std::abs(i%40-20)*2,328+i*5);
            paint();
            if (!i) down = elapsed(start);
            if (i >= 10) times.push_back(elapsed(start));
        }
        if (!app.session().document().drawing()) return {};
        const auto contact_bars = bar_frames;
        const auto contact = ui ? ui->counters() : workbench::Counters{};
        auto start = Clock::now();
        pen(app,A::Up,0,0);
        paint();
        const auto up = elapsed(start);
        if (ui) full_frames = ui->counters().full_frames-initial.full_frames;
        start = Clock::now();
        app.key({Key::Z,true});
        present(app.paint());
        const auto undo = elapsed(start);
        if (!app.session().document().redo_depth()) return {};
        app.key({Key::Y,true});
        present(app.paint());
        std::sort(times.begin(),times.end());
        out << l.client.width << 'x' << l.client.height << " zoom=" << app.zoom() << " n=" << times.size()
            << std::fixed << std::setprecision(3) << " median=" << times[60] << "ms p95=" << times[113]
            << "ms max=" << times.back() << "ms full_frames=" << full_frames
            << " full_invalidations=" << full_transfers << " ink_pixels=" << ink_pixels
            << " contact_bars=" << contact_bars << " release_bars=" << bar_frames-contact_bars
            << " contact_builds=" << contact.builds-initial.builds
            << " contact_measurements=" << contact.measurements-initial.measurements
            << " contact_thumbnails=" << contact.thumbnails-initial.thumbnails
            << " down=" << down << "ms up=" << up << "ms undo=" << undo << "ms\n";
    }
    return out.str();
}

bool LiveTest::begin(App& app) {
    using namespace probe;
    const auto r = app.layout().paper;
    pen(app,A::Down,x(r),y(r),700);
    pen(app,A::Update,x(r)+50,y(r)-55,845);
    pen(app,A::Update,x(r)+100,y(r)+55,891);
    pen(app,A::Up,0,0);
    target_ = app.session().document().target();
    before_ = copy(app);
    app.key({Key::F8});
    click(app,aw::Command::Correct);
    return app.editing();
}

std::optional<int> LiveTest::check(App& app) {
    using namespace probe;
    const auto& session = app.session();
    const auto& doc = session.document();
    if (doc.drawing() || app.practicing()) return interrupted;
    if (session.proposals().phase() == api::Phase::Applied) {
        if (doc.layers().layer_count() != 3 || reviewed_ != copy(app)) return 44;
        app.key({Key::Z,true});
        if (copy(app) != before_ || doc.layers().layer_count() != 2) return 45;
        app.key({Key::Y,true});
        return copy(app) == reviewed_ ? 0 : 46;
    }
    if (doc.target() != target_) return interrupted;
    if (app.assistant().preview_id() && reviewed_.empty()) {
        reviewed_ = copy(app);
        if (before_ == reviewed_) return 43;
    }
    // Only the user may confirm, compare or adopt, even in this diagnostic.
    if (app.assistant().active() || app.running() || app.assistant().page() == aw::Page::Result) return {};
    return interrupted;
}
} // namespace slopigment::studio::gui
