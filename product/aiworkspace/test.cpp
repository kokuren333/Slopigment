// SPDX-License-Identifier: Apache-2.0
#include "product/aiworkspace/panel.hpp"
#include "test_support.hpp"
#include "codex_preview.hpp"
#include <limits>
#include <type_traits>

namespace {
using namespace slopigment;
using namespace slopigment::studio;
using namespace slopigment::studio::aiworkspace;
using C = Command;
using E = surface::Event;
using Id = surface::Id;

prompt::Catalog offers() {
    return {"Codex CLI", 1, {
        {prompt::Path::CodexDirect, "sketch", "試験用", prompt::Usage::Quota, true,
         {"low", "high"}, "low", {}, "最大1枠"},
        {prompt::Path::CodexDirect, "text", "文章", prompt::Usage::Quota, false,
         {"medium"}, "medium", {}, {}}
    }};
}

surface::Action action(const Panel& ui, C c) {
    for (const auto& a : ui.actions()) if (a.id == Id(c)) return a;
    return {};
}
Update click(Panel& ui, C c) {
    const auto [id, rect, enabled] = action(ui, c);
    CHECK(id);
    surface::Input e{E::Down, rect.x + rect.width / 2, rect.y + rect.height / 2, 9};
    CHECK(ui.route(e).event.consumed);
    e.kind = E::Up;
    auto out = ui.route(e);
    CHECK(out.event.consumed && out.event.invoke == (enabled ? id : 0));
    return out;
}
using Submit = bool (assistant_cli::Job::*)(const api::Request&, const std::wstring&, const std::wstring&, int);
static_assert(std::is_same_v<decltype(&assistant_cli::Job::submit), Submit>);
static_assert(!std::is_copy_constructible_v<Submission>);
constexpr std::string_view question = "構図を維持し、人体のデッサンを修正して厚塗りで仕上げる\n「$ & | \\\"」についても教えて。";

std::u8string visible(const Panel& p) {
    std::u8string text;
    for (const auto& op : p.draw()) if (op.op == surface::Op::Text) text += op.text;
    return text;
}
void stroke(api::Session& s, int x, int y) {
    CHECK(s.mapped_ink({Event::Begin, 1, {x, y, 45000, true}}, {}).verdict == Verdict::Ready);
    CHECK(s.mapped_ink({Event::End, 1, {}}, {}).committed);
}
auto frame(api::Session& s, const Panel& p) {
    std::vector<std::uint16_t> pixels(1920 * 1080);
    CHECK(same(whole, s.render({whole, pixels, 1920}, whole, whole, p.preview_id())));
    return pixels;
}
struct Snapshot {
    Target target;
    std::size_t layers, undo, redo, bytes;
    std::vector<std::uint16_t> pixels;
    bool operator==(const Snapshot&) const = default;
};
Snapshot snapshot(api::Session& s, const Panel& p) {
    const auto& doc = s.document();
    return {doc.target(), doc.layers().layer_count(), doc.undo_depth(), doc.redo_depth(),
            doc.history_bytes(), frame(s, p)};
}

void geometry_and_input() {
    api::Session s(1, 1920, 1080);
    Panel p(s, [](std::string_view unit, int em) { return unit.size() == 1 ? em / 2 : em; });
    CHECK(p.draw().empty() && !p.route({E::Down}).event.consumed && !p.open({0, 800}));
    CHECK(p.open({}, 71) && !action(p, C::Check).enabled);
    CHECK(p.catalog(offers()) && p.editing());
    for (desktop::Viewport v : {desktop::Viewport{320, 240}, {860, 490}, {1600, 900, 144},
                                 {1920, 1080, 192}, {480, 320, 120}, {1, 1}, {1280, 800}}) {
        p.resize(v);
        auto check = [&](surface::Rect r) {
            CHECK(r.visible() && r.x >= 0 && r.y >= 0 &&
                  r.x + r.width <= v.width && r.y + r.height <= v.height);
        };
        for (auto& op : p.draw()) check(op.bounds);
        for (auto& a : p.actions()) {
            check(a.bounds);
            for (auto& b : p.actions()) if (a.id != b.id) {
                auto x = a.bounds, y = b.bounds;
                CHECK(x.x + x.width <= y.x || y.x + y.width <= x.x ||
                      x.y + x.height <= y.y || y.y + y.height <= x.y);
            }
        }
    }
    CHECK(p.route({E::Down, -10, -10, 1}).event.consumed);
    CHECK(p.route({E::Move, 2, 2, 1}).event.consumed);
    CHECK(p.route({E::Up, 30, 30, 1}).event.consumed && !p.id());
    CHECK(p.insert("墨色あいう"));
    const auto field = action(p, C::Text).bounds;
    const int left = field.x + p.text_px() / 3, top = field.y + 8;
    CHECK(p.route({E::Down,left,top,5}).event.consumed);
    CHECK(!p.invoke(C::Check,0).event.invoke && !p.route({E::Move, left, top, 6}).event.invoke);
    CHECK(p.route({E::Move,left+2*p.text_px(),top,5}).event.consumed);
    CHECK(p.editor().selection() == prompt::Selection{0,6});
    CHECK(p.route({E::Up,left+5*p.text_px(),top,5}).event.invoke == Id(C::Text));
    CHECK(p.editor().selection() == prompt::Selection{0,15});
    CHECK(p.insert("は") && p.insert("\u309a") && p.erase(true) && p.editor().text().empty());
    CHECK(p.insert("視点\r\n青𠮟") && p.editor().text() == "視点\n青𠮟");
    CHECK(p.move(prompt::Move::Left) && p.erase(false));
    const auto caret = p.editor().selection();
    CHECK(!p.insert(std::string("a\0b", 3)) && !p.insert("\x80") && !p.insert("\u202e"));
    CHECK(p.editor().selection() == caret && p.editor().text() == "視点\n青");
    CHECK(p.select(0, 6) && !p.select(1, 4));
    CHECK(p.preedit("しせん") && visible(p).find(u8"変換中　しせん") != std::u8string::npos);
    CHECK(!action(p,C::Check).enabled);
    CHECK(!p.route({E::Activate}).send && !p.insert("\n") && !p.commit("\xf0"));
    CHECK(p.route({E::Escape}).event.consumed && p.active() && !p.editor().composing());
    CHECK(p.preedit("視線") && p.commit("視線") && !p.commit("視線"));
    CHECK(p.editor().text() == "視線\n青" && !p.route({E::Activate}).send);
    CHECK(p.editor().text() == "視線\n\n青" && p.select(0, p.editor().text().size()));
    CHECK(p.insert("　 \n") && !click(p, C::Check).send && !p.id());
    CHECK(p.select(0, p.editor().text().size()) && p.insert(question));
    auto rect = action(p, C::Check).bounds;
    surface::Input press{E::Down, rect.x, rect.y, 7};
    auto release = press;
    release.kind = E::Up;
    CHECK(p.preedit("仮") && !p.route(press).send && p.commit("字") && !p.route(release).event.invoke);
    CHECK(!p.id() && p.erase(true) && p.editor().text() == question);
    CHECK(p.route(press).event.consumed);
    CHECK(!p.route({E::Up, rect.x, rect.y, 5}).event.invoke && !p.route({E::Activate}).event.invoke);
    p.resize({1200, 800});
    CHECK(!p.route(release).event.invoke && !p.id());
    CHECK(p.route({E::Previous}).event.consumed && p.focus() == Id(C::Check));
    CHECK(!p.route({E::Activate}).send && p.id() && p.focus() == Id(C::Back));
    CHECK(!p.route({E::Activate}).send && !p.id() && p.page() == Page::Draft);
    CHECK(p.route({E::Escape}).event.dismissed && !p.active() && p.focus() == 71);
    CHECK(!s.document().undo_depth() && !s.document().drawing());
}

void free_advice() {
    api::Session s(2, 1920, 1080);
    Panel p(s);
    stroke(s, 600, 320);
    stroke(s, 900, 260);
    CHECK(s.undo().committed);
    const auto before = snapshot(s, p);
    CHECK(before.undo == 1 && before.redo == 1 && p.catalog(offers()) && p.open({}));
    CHECK(p.insert(question) && !click(p, C::Effort).send);
    CHECK(!click(p, C::Check).send && p.page() == Page::Confirm);
    const auto id = p.id();
    CHECK(id && p.review()->text == question && p.review()->options.effort == "high");
    const auto summary = visible(p);
    for (auto label : {u8"Codex CLI", u8"画像なし", u8"試験用", u8"sketch", u8"high", u8"最大1枠",
                       u8"利用枠を消費", u8"厚塗り", u8"選択層", u8"自由相談"})
        CHECK(summary.find(label) != summary.npos);
    CHECK(!p.invoke(C::Send, id + 1).send && !p.insert("勝手な変更"));
    CHECK(s.proposals().phase() == api::Phase::Prepared);
    auto send = click(p, C::Send);
    CHECK(send.send && send.event.dismissed && !p.active() && !p.invoke(C::Send, id).send);
    const auto& r = send.send->request();
    CHECK(!send.send->line() && r.id == id && r.scope.kind == api::Kind::Advice &&
          !r.scope.region && r.alpha.empty() && r.scope.model == "sketch high");
    for (int topic : {free_topic, 0, 1, 2}) {
        const auto job = plan(r, "sketch", "high", topic, send.send->review()->text, false);
        CHECK(job && job->schema == advice_schema && job->schema.find("points") == job->schema.npos);
        CHECK(job->input.ends_with(question) && !job->region && !job->correction);
        const Point point{20, 20};
        CHECK(!reply(*job, "余計な点", {&point, 1}) && !reply(*job, "　\n"));
    }
    CHECK(!plan(r, "sketch", "high", 9, question, false));
    CHECK(!plan(r, "sketch", "high", free_topic, question, true));
    CHECK(!plan(r, "sketch", "high", free_topic, "", false));
    CHECK(!plan(r, "sketch", "bad", free_topic, question, false));
    auto forged = r;
    forged.scope.kind = api::Kind::Annotation;
    CHECK(!plan(forged, "sketch", "high", free_topic, question, false));
    forged.scope.kind = api::Kind::Edit;
    CHECK(!plan(forged, "sketch", "high", free_topic, question, true));
    forged.scope.kind = api::Kind::Advice;
    forged.alpha = {65535};
    CHECK(!plan(forged, "sketch", "high", free_topic, question, false));
    auto job = *plan(r, "sketch", "high", free_topic, question, false);
    auto result = *reply(job, "肩の傾きに合わせましょう。\r\n次に重心を確認します。");
    CHECK(result.edit.dabs.empty() && !p.receive({id, before.target, result.advice, {{{600, 300, 1, 1}}}}));
    CHECK(!p.receive({id + 1, before.target, result.advice, {}}));
    CHECK(!p.receive({id, {2, 8, 7}, result.advice, {}}));
    CHECK(p.receive(result) && !p.receive(result) && !p.active() && !p.preview_id());
    CHECK(s.preview(id) && std::holds_alternative<api::Advice>(*s.proposals().result(id)));
    CHECK(p.open({}) && p.answer() == "肩の傾きに合わせましょう。\n次に重心を確認します。");
    CHECK(!action(p, C::Compare).id && !action(p, C::Accept).id);
    CHECK(!p.invoke(C::Accept, id).change.committed && !s.accept(id).committed);
    CHECK(click(p, C::Close).event.dismissed && p.open({}));
    CHECK(visible(p).find(u8"重心") != std::u8string::npos && !click(p,C::Back).send);
    CHECK(!p.id() && p.editing() && p.insert("別の相談") && p.editor().text() == "別の相談");
    p.close();
    CHECK(snapshot(s,p) == before && s.redo().committed);
}

void consent_and_cancel() {
    api::Session s(3, 1920, 1080);
    Panel p(s);
    auto offers2 = offers();
    ++offers2.revision;
    CHECK(p.catalog(offers()) && p.open({}) && p.insert(question));
    CHECK(!click(p, C::Model).send && !click(p, C::Layer).send && !action(p, C::Check).enabled);
    CHECK(!click(p, C::TextOnly).send && !click(p, C::Check).send && p.review()->options.model == "text");
    auto old = p.id();
    auto send = action(p,C::Send).bounds;
    CHECK(p.route({E::Down,send.x,send.y,4}).event.consumed);
    p.resize({0,0});
    CHECK(!p.route({E::Up,send.x,send.y,4}).send && p.id()==old);
    CHECK(p.route({E::Down,send.x,send.y,4}).event.consumed);
    CHECK(p.catalog(offers2) && !p.id() && p.page() == Page::Draft);
    const auto replaced = p.last_outcome();
    CHECK(replaced && replaced->request==old && replaced->decision==Decision::Stale &&
          replaced->reason==Reason::CatalogChanged);
    CHECK(!p.route({E::Up,send.x,send.y,4}).event.invoke);
    CHECK(!p.invoke(C::Send, old).send && s.proposals().phase() == api::Phase::Cancelled);
    CHECK(!click(p, C::Check).send && p.id() != old && !p.invoke(C::Send, old).send);
    CHECK(p.route({E::Escape}).event.dismissed && !p.id() && !s.proposals().scope(old));
    auto wrong = offers();
    wrong.destination = "unknown";
    CHECK(!p.catalog(wrong) && p.open({}) && !action(p, C::Check).enabled);
    wrong = offers();
    wrong.models[0].efforts = {"-x"};
    wrong.models[0].default_effort = "-x";
    wrong.models[1].usage = prompt::Usage::Paid;
    CHECK(!p.catalog(wrong) && !click(p,C::Check).send && !p.id());
    CHECK(p.catalog(offers()) && !click(p, C::Check).send);
    stroke(s, 55, 52);
    CHECK(!click(p, C::Send).send && !p.id());
    CHECK(!click(p, C::Check).send && p.id());
    CHECK(s.mapped_ink({Event::Begin, 5, {8, 8, 0, true}}, {}).verdict == Verdict::Ready);
    CHECK(!click(p, C::Send).send && p.page() == Page::Draft && s.capture_lost());
    const auto busy = p.last_outcome();
    CHECK(busy && busy->decision==Decision::Stale && busy->reason==Reason::Drawing);
    CHECK(!click(p, C::Check).send && click(p,C::Send).send);
    old = p.id();
    CHECK(p.open({}) && p.page() == Page::Running);
    auto stop = click(p, C::Stop);
    CHECK(stop.stop == old && !stop.send && stop.event.dismissed && !p.id());
    CHECK(!p.receive({old,s.document().target(),"遅着",{}}) && !p.fail(old));
    CHECK(p.open({}) && p.editor().text() == question && !click(p,C::Check).send);
    CHECK(click(p, C::Send).send && p.id() != old && !p.fail(old));
    CHECK(p.fail(p.id()) && !p.id() && !p.active() && p.open({}));
    CHECK(p.editor().text() == question && visible(p).find(u8"自動再送") != std::u8string::npos);
    CHECK(s.proposals().phase() == api::Phase::Cancelled && s.document().undo_depth() == 1);
    p.close();
}

void pages() {
    api::Session s(4, 1920, 1080);
    Panel p(s);
    CHECK(p.catalog(offers()) && p.open({480, 320}));
    const std::string full = "始" + std::string(prompt::PromptEditor::max_text_bytes - 6, 'a') + "末";
    CHECK(p.insert(full) && !p.insert("x") && p.editor().text() == full);
    CHECK(!click(p,C::Check).send && p.page() == Page::Confirm);
    CHECK(!click(p,C::Send).send && !action(p,C::Send).enabled);
    int pages = 0;
    while (action(p, C::Later).enabled) {
        CHECK(!click(p, C::Later).send && ++pages < 1024);
    }
    CHECK(action(p, C::Send).enabled && visible(p).find(u8"末") != std::u8string::npos);
    CHECK(!click(p,C::Earlier).send && !action(p,C::Send).enabled);
    CHECK(!click(p,C::Later).send && p.focus() == Id(C::Back));
    auto send = click(p,C::Send);
    CHECK(send.send && send.send->review()->text == full && !p.active());
    CHECK(p.fail(p.id()));
}

void review_constraints() {
    api::Session s(9,1920,1080);
    Panel panel(s,[](std::string_view unit,int em) {
        return unit=="幅" ? 4096 : unit.size()==1 ? em/2 : em;
    },true,true);
    auto list = offers();
    CHECK(panel.catalog(list) && panel.open({240,360,96}));
    CHECK(panel.insert("幅の確認") && panel.configure(1,"sketch","high"));
    CHECK(!click(panel,C::Check).send && panel.id());
    while (action(panel,C::Later).enabled) CHECK(!click(panel,C::Later).send);
    CHECK(!action(panel,C::Send).enabled && visible(panel).find(u8"送信不可")!=std::u8string::npos);
    CHECK(!click(panel,C::Send).send && !click(panel,C::Back).send && panel.editing());
    CHECK(panel.select(0,panel.editor().text().size()) && panel.insert("配置の確認"));
    // Replacing a label, strength or image capability under an already
    // bound revision cannot authorize that altered offer.
    for (unsigned i=0;i<3;++i) {
        auto mismatch = list;
        if (!i) mismatch.models.front().accepts_images = false;
        if (i==1) mismatch.models.front().name = "別の表示名";
        if (i==2) mismatch.models.front().default_effort = "high";
        CHECK(panel.catalog(mismatch) && !click(panel,C::Check).send && !panel.id());
    }
    auto next = list;
    ++next.revision;
    next.models.front().default_effort = "high";
    CHECK(panel.catalog(next) && panel.effort()=="high" && !click(panel,C::Check).send);
    CHECK(panel.review() && panel.review()->catalog_revision==2 && panel.review()->options.effort=="high");
    panel.close();
    CHECK(!panel.id() && !s.document().undo_depth());
    for (auto invalid : {".local","two..parts","-flag","white space"}) {
        auto bad = list;
        bad.models.resize(1);
        bad.models.front().id = invalid;
        CHECK(!panel.catalog(bad) && !panel.offer());
    }
}

Reply correction(Panel& p) {
    CHECK(p.open({}) && p.select(0,p.editor().text().size()) && p.insert(question));
    CHECK(!click(p, C::Correct).send && !action(p,C::TextOnly).enabled);
    CHECK(!click(p,C::Center).send && !click(p,C::Check).send);
    CHECK(visible(p).find(u8"960×540") != std::u8string::npos);
    auto send = click(p,C::Send);
    CHECK(send.send && send.send->line() && send.send->review()->options.mode == prompt::Mode::Redline);
    const auto& r = send.send->request();
    CHECK(r.scope.kind == api::Kind::Edit && same(*r.scope.region, center) && r.alpha.size() == 960*540);
    CHECK(!r.alpha[(320-270)*960+600-480] && r.alpha[(320-270)*960+650-480] == 45000);
    auto job = plan(r, "sketch", "low", free_topic, question, true);
    CHECK(job && job->correction && job->schema == correction_schema && !reply(*job,"線が必要"));
    const Point line[]{{100, 90}, {280, 200}, {870, 350}};
    const Point invalid[]{{100, 90}, {100, 90}};
    CHECK(!reply(*job, "同じ点", invalid));
    for (double x : {-1., 9., 11.2, 950., std::numeric_limits<double>::quiet_NaN()}) {
        const Point bad[]{{10, 10},{x, 10}};
        CHECK(!reply(*job, "不正", bad));
    }
    auto result = reply(*job, "肩と腕を結ぶ線です。", line);
    CHECK(result && result->edit.dabs.size() > 2 && result->edit.dabs.size() <= core::Proposal::max_dabs);
    CHECK(result->edit.dabs.front().x == 580 && result->edit.dabs.back().y == 620);
    return std::move(*result);
}

void reversible() {
    api::Session s(5, 1920, 1080);
    const auto& doc = s.document();
    stroke(s,600,320);
    CHECK(s.create_layer(doc.target()) == Verdict::Ready);
    stroke(s,650,320);
    Panel p(s);
    const auto base = snapshot(s,p);
    CHECK(p.catalog(offers()));
    auto result = correction(p);
    CHECK(!p.receive({p.id(),doc.target(),"文章だけ",{}}));
    CHECK(!p.receive({p.id(),doc.target(),"領域外",{{{480,270,4,1},{500,290,4,1}}}}));
    CHECK(p.receive(result) && !p.active() && !p.preview_id() && snapshot(s,p) == base);
    CHECK(p.open({}) && !action(p,C::Accept).enabled && !click(p,C::Accept).change.committed);
    CHECK(!click(p,C::Compare).send && p.preview_id() == result.id && !p.take_damage().empty());
    const auto proposal = frame(s,p);
    CHECK(proposal != base.pixels && doc.target() == base.target && doc.undo_depth() == base.undo);
    CHECK(!click(p,C::Compare).send && !p.preview_id() && snapshot(s,p) == base);
    CHECK(!click(p,C::Compare).send && click(p,C::Close).event.dismissed && !p.preview_id());
    CHECK(p.open({}) && !action(p,C::Accept).enabled && click(p,C::Reject).event.dismissed);
    CHECK(!p.receive(result) && snapshot(s,p) == base);
    auto retry = correction(p);
    CHECK(retry.id != result.id && !p.receive(result) && p.receive(retry) && p.open({}));
    CHECK(!click(p,C::Compare).send && p.preview_id());
    const auto id = p.id();
    CHECK(s.mapped_ink({Event::Begin, 2, {1,1,0,true}}, {}).verdict == Verdict::Ready);
    CHECK(!p.invoke(C::Accept,id).change.committed && s.capture_lost());
    CHECK(!p.invoke(C::Accept,id).change.committed && !click(p,C::Compare).send);
    CHECK(p.preview_id() && !p.invoke(C::Accept,result.id).change.committed);
    auto accept = click(p,C::Accept);
    CHECK(accept.change.committed && !accept.change.damage.empty() && !p.active());
    CHECK(doc.layers().layer_count() == base.layers+1 && doc.target().revision == base.target.revision+1);
    CHECK(doc.undo_depth() == base.undo+1 && !p.receive(retry) && !s.accept(id).committed);
    CHECK(frame(s,p) == proposal && doc.layers().canvas(base.target.layer).alpha(580,360) == 0);
    CHECK(s.undo().committed && frame(s,p) == base.pixels && doc.layers().layer_count() == base.layers);
    CHECK(s.redo().committed && frame(s,p) == proposal && doc.layers().layer_count() == base.layers+1);
}

void ink_priority() {
    api::Session s(6, 1920, 1080);
    Panel p(s);
    CHECK(p.catalog(offers()) && p.open({}) && p.insert("光源をどう置きますか？"));
    CHECK(!click(p,C::Layer).send && !click(p,C::Check).send);
    auto send = click(p,C::Send);
    CHECK(send.send && send.send->request().alpha.size() == 1920 * 1080);
    const auto& r = send.send->request();
    auto job = plan(r, "sketch", "low", free_topic, send.send->review()->text, false);
    CHECK(job && job->region && !job->correction);
    auto response = reply(*job,"逆光でも輪郭が読めるようにします。");
    CHECK(response && response->edit.dabs.empty());
    CHECK(s.mapped_ink({Event::Begin, 77, {1,1,0,true}}, {}).verdict == Verdict::Ready);
    const auto focus = s.workspace().focus();
    CHECK(p.receive(*response) && !p.open({}) && s.workspace().owner()==77 && s.workspace().focus()==focus);
    CHECK(s.mapped_ink({Event::Move,77,{12,15,32768,true}},{}).verdict == Verdict::Ready);
    CHECK(s.mapped_ink({Event::End,77,{}},{}).committed);
    CHECK(s.document().undo_depth()==1 && p.open({}) && click(p,C::Reject).event.dismissed);
    CHECK(p.open({}) && !click(p,C::Correct).send && !click(p,C::Check).send && click(p,C::Send).send);
    const auto t = s.document().target();
    stroke(s,200,200);
    CHECK(p.receive({p.id(), t, "古い案", {{{30,30,4,1},{31,30,4,1}}}}) && p.open({}));
    CHECK(!action(p,C::Compare).enabled && !action(p,C::Accept).enabled && !p.preview_id());
    CHECK(click(p,C::Reject).event.dismissed && s.document().undo_depth()==2);
    CHECK(s.set_visible(s.document().target(), false) == Verdict::Ready);
    CHECK(p.open({}) && !click(p,C::Correct).send && !click(p,C::Check).send && !p.id());
    CHECK(!click(p,C::Consult).send && !click(p,C::Check).send && p.id());
    CHECK(!p.review()->options.context.references.size() && p.review()->options.context.scope == prompt::Scope::TextOnly);
    p.close();
}

void explicit_points() {
    api::Session s(8,1920,1080);
    auto before = s.document().target();
    Panel p(s);
    CHECK(p.catalog(offers()) && p.open({}) && p.insert("気になる場所を一点だけ示して"));
    CHECK(!click(p,C::Points).send && !click(p,C::Center).send && !click(p,C::Check).send);
    CHECK(visible(p).find(u8"指摘点") != std::u8string::npos);
    auto out = click(p,C::Send);
    CHECK(out.send && !out.send->line());
    auto job = *plan(out.send->request(),"sketch","low",free_topic,out.send->review()->text,false);
    CHECK(job.correction && !job.line && !reply(job, "文章だけ"));
    const Point point{10,10};
    auto response = reply(job, "頬のあたりです。", {&point,1});
    CHECK(response && response->edit.dabs.size()==1 && p.receive(*response) && p.open({}));
    CHECK(!click(p,C::Compare).send && p.preview_id());
    CHECK(!click(p,C::Comment).send && click(p,C::Reject).event.dismissed);
    CHECK(s.document().target()==before && !s.document().undo_depth());
    CHECK(p.open({}) && !click(p,C::Check).send && p.review()->options.mode == prompt::Mode::Consult);
    CHECK(p.review()->options.context.scope == prompt::Scope::TextOnly);
}

void legacy() {
    api::Session s(7,1920,1080);
    Workspace w(s);
    CHECK(s.activate(Control::Assistant) == Action::Handled);
    Draft d;
    d.options.target = s.document().target();
    d.options.path = prompt::Path::CodexDirect;
    d.options.model = "sketch";
    d.options.effort = "low";
    d.options.context.scope = prompt::Scope::TextOnly;
    d.text = question;
    for (auto mode : {prompt::Mode::Generate, prompt::Mode::FullRedraw, prompt::Mode::Collaborate, prompt::Mode::PartialEdit}) {
        d.options.mode = mode;
        CHECK(!w.prepare(d,offers()));
    }
    d.options.mode = prompt::Mode::Consult;
    CHECK(w.prepare(d,offers()) && w.consult() && s.activate(Control::Scope)==Action::Handled);
    const auto prior = w.id();
    d.line = true;
    CHECK(!w.prepare(d,offers()) && !w.dispatch(prior,api::Consent::Granted,offers()));
    d.options.mode = prompt::Mode::Redline;
    d.options.context.scope = prompt::Scope::SelectedLayer;
    CHECK(w.prepare(d,offers()) && !w.consult() && w.line());
    auto id = w.id();
    CHECK(!w.dispatch(id,api::Consent::Granted,offers()));
    CHECK(s.activate(Control::Scope)==Action::Handled && !w.dispatch(id,api::Consent::None,offers()));
    auto changed = offers();
    ++changed.revision;
    CHECK(!w.dispatch(id,api::Consent::Granted,changed));
    CHECK(w.dispatch(id,api::Consent::Granted,offers()) && !w.dispatch(id,api::Consent::Granted,offers()));
    CHECK(s.receive(id,d.options.target,api::Edit{{{20,20,1,65535},{21,20,1,65535}}}));
    CHECK(!w.accept(id).committed && w.show(id,true) && !s.take_preview_damage().empty());
    CHECK(w.show(id,false) && !w.accept(id).committed && w.show(id,true));
    CHECK(w.accept(id).committed && !w.accept(id).committed && s.undo().committed && s.redo().committed);
}
} // namespace

int main() {
    geometry_and_input();
    free_advice();
    consent_and_cancel();
    pages();
    review_constraints();
    reversible();
    ink_priority();
    explicit_points();
    legacy();
}
