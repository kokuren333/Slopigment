// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "product/codexlive/service.hpp"
#include "product/gui/probe.hpp"
#include "product/workbench/module.hpp"
#include <chrono>
#include <random>
#include <thread>

namespace slopigment::studio::codex::synthetic {
using namespace gui;
using namespace gui::probe;
using AI = aiworkspace::Command;

inline bool enabled(const App& app, AI command) {
    for (const auto& a : app.assistant().actions())
        if (a.id == Id(command)) return a.enabled;
    return false;
}

inline bool settle(App& app) {
    const auto end = std::chrono::steady_clock::now()+std::chrono::seconds(160);
    while (app.poll()) {
        if (std::chrono::steady_clock::now() >= end) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return true;
}

inline bool confirm(App& app) {
    for (int i=0; i<64 && enabled(app,AI::Later); ++i) {
        if (enabled(app,AI::Send)) return false;
        click(app,AI::Later);
    }
    if (!enabled(app,AI::Send)) return false;
    click(app,AI::Send);
    return app.running() != 0;
}

inline void area(App& app, int radius = 24) {
    const auto paper = app.layout().paper;
    click(app,AI::SelectArea);
    mouse(app,A::Down,x(paper)-radius,y(paper)-radius);
    mouse(app,A::Up,x(paper)+radius,y(paper)+radius,false);
}

inline bool japanese(std::string_view text) {
    // JSON decoding already checked UTF-8. Require Japanese kana in the
    // short explanation, not just punctuation or a JSON envelope.
    for (std::size_t i=0; i+2<text.size(); ++i)
        if (text.substr(i,3) >= "ぁ" && text.substr(i,3) <= "ヺ") return true;
    return false;
}

inline constexpr int no_evidence = 9;

// One fresh Workbench, two synthetic prompts, no file picker or clipboard. The
// offline test runs the same trace and must fail the final provenance check.
inline int exercise(const std::shared_ptr<Service>& service, std::size_t& count) {
    Services services;
    connect(services,service);
    App app(std::move(services));
    const auto& doc = app.session().document();
    if (!app.workbench() || doc.undo_depth() || doc.layers().layer_count()!=2) return 3;
    const auto r = app.layout().paper;
    click(app,Size4);
    pen(app,A::Down,x(r)-13,y(r)+6,700);
    pen(app,A::Update,x(r),y(r)-10,900);
    pen(app,A::Update,x(r)+13,y(r)+6,700);
    pen(app,A::Up,x(r)+13,y(r)+6,0,11,false);
    if (doc.undo_depth()!=1 || !doc.layers().canvas(doc.target().layer).tile_count()) return 3;
    const auto before = copy(app);
    const auto target = doc.target();

    app.key({Key::F8});
    if (!settle(app) || !app.editing()) return 4;
    const auto& models = app.assistant().editor().catalog().models;
    count = models.size();
    const auto found = std::ranges::find_if(models,[](const auto& model) {
        return model.accepts_images && std::ranges::find(model.efforts,"low") != model.efforts.end();
    });
    if (found == models.end()) return 4;
    const auto model = *found;
    for (auto i=models.begin(); i!=found; ++i) click(app,AI::Model);
    auto effort = std::ranges::find(model.efforts,model.default_effort);
    if (effort == model.efforts.end()) effort = model.efforts.begin();
    while (*effort != "low") {
        click(app,AI::Effort);
        if (++effort == model.efforts.end()) effort = model.efforts.begin();
    }
    // A recorded or canned answer cannot provide evidence for a new run.
    const auto check = std::to_string(100000u + std::random_device{}() % 900000u);
    const auto question = u8"合成した山形の線と余白について、日本語で具体的な助言を一文だけください。"
                          u8"adviceの末尾に確認番号を半角数字で添えてください。確認番号 " + utf8(check);
    for (bool edit : {false,true}) {
        if (edit) app.key({Key::F8});
        app.key({Key::A,true});
        if (!app.text(edit ? u8"山形の線の下の余白に、短い水平線を1本加える案。解説は日本語で一文。"
                           : question))
            return 5;
        click(app,edit ? AI::Edit : AI::Consult);
        area(app);
        app.key({Key::Enter,true});
        const auto* review = app.assistant().review();
        if (!review || app.page()!=Page::Consent || !contains(app.paint(),u8"送信画像") ||
            review->options.model != model.id ||
            review->options.effort != "low" || review->options.target != target ||
            review->options.context.scope != aiprompt::Scope::Rectangle ||
            review->options.mode != (edit ? aiprompt::Mode::PartialEdit : aiprompt::Mode::Consult)) return 5;
        const auto b = review->options.context.region;
        if (!aiworkspace::valid_crop(b,true) || b.right-b.left > 160 || b.bottom-b.top > 160) return 5;
        bool ink{};
        for (int y=b.top; y<b.bottom; ++y)
            for (int x=b.left; x<b.right; ++x)
                ink |= doc.layers().canvas(target.layer).alpha(x,y) != 0;
        if (!ink) return 5;
        if (!confirm(app) || !settle(app) || app.running() ||
            !japanese(app.assistant().answer()) || doc.target()!=target || doc.undo_depth()!=1 ||
            copy(app)!=before) return edit ? 7 : 6;
        app.key({Key::F8});
        if (app.page()!=Page::Results || enabled(app,AI::Accept)) return 7;
        if (!edit) {
            if (enabled(app,AI::Compare)) return 6;
            if (app.assistant().answer().find(check) == std::string_view::npos) return no_evidence;
            click(app,AI::Reject);
            continue;
        }
        click(app,AI::Compare);
        const auto proposed = copy(app);
        if (!app.assistant().preview_id() || proposed == before || doc.target()!=target ||
            !enabled(app,AI::Accept)) return 8;
        click(app,AI::Accept);
        if (doc.undo_depth()!=2 || doc.layers().layer_count()!=3 || proposed!=copy(app)) return 8;
        app.key({Key::Z,true});
        if (doc.undo_depth()!=1 || doc.layers().layer_count()!=2 || before!=copy(app)) return 8;
    }
    const auto e = service->evidence();
    if (!e.installed || !e.servers || !e.pages || e.threads!=2 || e.attempts!=2 ||
        e.consultations!=1 || e.edits!=1 || e.usage_reports!=2 ||
        !e.input_tokens || !e.output_tokens || service->error()!=Error::None) return no_evidence;
    return 0;
}
} // namespace slopigment::studio::codex::synthetic
