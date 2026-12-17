// SPDX-License-Identifier: Apache-2.0
#include "product/gui/draw.hpp"
#ifdef SLOPIGMENT_SHAREDSESSION
#include "product/generation/appclick/connection.hpp"
#endif
#include "product/panels/provider/presentation.hpp"
#ifdef SLOP_PANEL_host
#include "product/panels/host/host.hpp"
#endif
#include <chrono>
#include <limits>
#include <set>
#include <utility>

namespace slopigment::studio::gui {
using AI = aw::Command;
using Step = aw::Page;
namespace {
bool defer_delivery(const workbench::Workspace* ui) {
    // The inspector's status button changes meaning when a result arrives.
    // ai_notice retires just that press before it can become a review click.
    return ui && ui->captured() && (ui->inking() ||
        (ui->focus()!=FreeText && ui->focus()!=Settings));
}
}

App::~App() {
    read_stop_.request_stop();
    retire_assistant();
}

void App::retire_assistant() noexcept {
#ifdef SLOPIGMENT_SHAREDSESSION
    // Revoke the old document before installing its replacement. Keep
    // polling the stopped process until it closes, without reusing its offers.
    reset_creation();
    if (mcp_) mcp_->stop();
    mcp_ready_ = false;
    mcp_error_.clear();
#endif
    sharing_.reset();
    catalog_stop_.request_stop();
    pull_stop_.request_stop();
    stop_.request_stop();
    image_stop_.request_stop();
    image_preview_ = {};
    image_modal_ = false;
    if (in_flight_ && services_.cancel) {
        try { (void)services_.cancel(in_flight_); } catch (...) {}
    }
    // A worker may still own a detached submission. Drain its terminal event
    // in poll() without joining on the drawing thread. IDs are process-wide.
    cancelling_ = 0;
    submission_.reset();
    deferred_reply_.reset();
    plan_ = {};
    line_choice_ = false;
    ai_commands_.clear();
    lines_.clear();
    ai_box_ = area_box_ = caret_ = {};
}

Page App::page() const {
    if (on_workbench()) {
        switch (workbench_->menu()) {
        case FileMenu: return Page::File;
        case EditMenu: return Page::Edit;
        case LayerMenu: return Page::Layers;
        case ViewMenu: return Page::ViewMenu;
        case HelpMenu: case workbench::DocumentInfo: return Page::Help;
        default: return Page::None;
        }
    }
    if (!ai_->active()) return page_;
    switch (ai_->page()) {
    case Step::Draft: return Page::Prompt;
    case Step::Confirm: return Page::Consent;
    case Step::Running: return Page::Running;
    case Step::Result: return Page::Results;
    }
    return Page::None;
}

api::RequestId App::running() const {
#ifdef SLOPIGMENT_SHAREDSESSION
    if (auto id=creation_running()) return id;
#endif
    return ai_->page() == Step::Running ? ai_->id() : 0;
}
#ifndef SLOPIGMENT_SHAREDSESSION
bool App::creation_ready(Id) const { return false; }
#endif

void App::start_prompt(bool reload) {
    if (press_ || practice_ || overlay_.active() || blocked() || ai_->active()) return;
#ifdef SLOPIGMENT_SHAREDSESSION
    if (open_creation()) return;
    if (mcp_ && !open_mcp_prompt()) return;
#endif
    ui_.cancel();
    session_->key(desktop::Key::Hand,false);
    const auto client = layout_.client;
    const int dpi = workbench_ ? workbench_->layout().viewport.dpi : layout_.dpi;
    if (!ai_->open({client.width,client.height,dpi},focus_)) return;
    hover_ = 0;
    if (ai_->page() == Step::Draft && (!have_models_ || reload)) load_catalog();
    if (ai_->page() == Step::Result && workspace().unread()) session_->activate(C::Results);
    refresh_ai();
}

void App::load_catalog() {
#ifdef SLOPIGMENT_SHAREDSESSION
    if (mcp_) { load_mcp_models(); return; }
#endif
    if (offers_.valid() || (!services_.discover && !services_.offers && !services_.models)) return;
    have_models_ = false;
    (void)ai_->catalog({}); // no old offers or consent while a refresh is pending
    if (catalog_revision_ == std::numeric_limits<std::uint64_t>::max()) {
        ai_->catalog_note(u8"モデル一覧の更新上限です。保存してから開き直してください");
        return;
    }
    const auto revision = ++catalog_revision_;
    if (services_.discover) ai_->catalog_note(u8"Codex App Server でモデルを取得中。作品と依頼文は送りません");
    try {
        catalog_stop_ = std::stop_source{};
        offers_ = std::async(std::launch::async,
            [revision, read = services_.offers, legacy = services_.models,
             discover = services_.discover, stop = catalog_stop_.get_token()] {
                if (discover) return discover(revision,stop);
                if (read) return read(revision);
                // Preserve the original injectable model service. Never invent
                // a default offer when no service or local catalog is available.
                aiprompt::Catalog offers{std::string(aw::destination),revision,{}};
                std::set<std::string> names;
                for (auto m : legacy()) {
                    std::erase_if(m.efforts,[&](const auto& effort) {
                        return !aw::identifier(effort) || m.name.size()+1+effort.size() > 128;
                    });
                    if (!aw::identifier(m.name) || m.efforts.empty() || !names.insert(m.name).second) continue;
                    offers.models.push_back({aiprompt::Path::CodexDirect,m.name,m.name,
                        aiprompt::Usage::Quota,true,std::move(m.efforts),{},{}});
                }
                return offers;
            });
    } catch (...) { ai_->catalog_note(u8"取得を開始できません。F8 で再読込してください"); }
}

bool App::set_catalog(const aiprompt::Catalog& offers) {
    if (mcp_ || !offers.revision || offers.revision < catalog_revision_ ||
        (offers.revision == catalog_revision_ && have_models_))
        return false;
    catalog_revision_ = offers.revision;
    if (press_ && (press_->gesture == Gesture::Assistant || press_->gesture == Gesture::Area))
        capture_lost();
    have_models_ = ai_->catalog(offers);
#ifdef SLOPIGMENT_GENERATION_UI
    if (ai_->image_review()) poll_image();
    else image_preview_ = {};
#endif
    if (!have_models_ && services_.assistant_error) {
        try { ai_->catalog_note(services_.assistant_error()); } catch (...) {}
    }
    if (ai_->active()) refresh_ai();
    return have_models_;
}

// The panel owns text layout. Use the caret primitive from that very list for
// IME placement so wrapping, selection and measurement share the same stops.
void App::refresh_ai() {
    const Rect previous = ai_box_;
    if (!ai_->image_.candidate) image_preview_ = {};
    // The other host cards have a minimum of 800 DIP. The assistant measures
    // its own narrow layout, so it can keep the actual display scale.
    if (workbench_ && ai_->active()) {
        // The modal assistant covers the client, including the side dock.
        auto viewport = workbench_->layout().viewport;
#ifdef SLOP_PANEL_host
        if (dock_) viewport = dock_->layout().viewport;
#endif
        if (ai_->viewport() != viewport) ai_->resize(viewport);
    }
    const auto style = workbench_ ? dockui::provider::colors() :
        aw::Panel::Colors{panel,white,white,sky,ink,ink,muted,cyan,blue,ink};
    ai_commands_ = ai_->draw(style);
#ifdef SLOPIGMENT_SHAREDSESSION
    if (ai_->creating() && ai_->active() && !ai_->selecting()) draw_references();
#endif
    ai_box_ = ai_commands_.empty() ? Rect{} : ai_commands_.front().bounds;
    caret_ = {};
    const auto field = bounds(Field);
    if (editing()) for (const auto& op : ai_commands_)
        if (op.op == surface::Op::Fill && op.rgb == style.focus &&
            op.bounds.width == 1 && field.contains(op.bounds.x,op.bounds.y)) caret_ = op.bounds;
    const bool was_modal = std::exchange(image_modal_,reviewing_image());
    if (ai_box_ != previous || was_modal != image_modal_) redraw();
    else overlay_changed_ = true;
}

void App::close_ai() {
    ai_->close();
    update_ai({{true,0,true}});
}

void App::select_area(input::PointerInput p) {
    const auto& l = workbench_->layout();
    if (p.action == input::Action::Down)
        press_ = Press{Gesture::Area,p.pointer,p.source,0,p.x,p.y};
    const auto from = l.pixel_at(press_->x,press_->y);
    const auto to = l.pixel_at(p.x,p.y);
    area_box_ = {};
    const bool valid = from && to && !ai_box_.contains(p.x,p.y);
    if (p.action == input::Action::Up) {
        release();
        if (valid) {
            // Workbench owns zoom/pan mapping. Include both endpoint pixels,
            // then freeze the M2 selection in half-open document coordinates.
            Bounds area{std::min(from->x,to->x),std::min(from->y,to->y),
                        std::max(from->x,to->x)+1,std::max(from->y,to->y)+1};
            (void)ai_->set_area(area);
            refresh_ai();
        }
    } else if (valid) {
        const auto left = std::min(press_->x,p.x), top = std::min(press_->y,p.y);
        area_box_ = {left,top,std::max(press_->x,p.x)-left+1,std::max(press_->y,p.y)-top+1};
    }
    redraw();
}

void App::update_ai(aw::Update update) {
    if (!update.event.consumed) return;
#ifdef SLOPIGMENT_GENERATION_UI
    if (update.launch_image) launch_image();
    if (update.stop_image) {
        image_stop_.request_stop();
        notify(u8"画像生成の模擬処理を中止しました");
    }
#endif
#ifdef SLOPIGMENT_SHAREDSESSION
    if (mcp_ && creation_ && ai_->page()==Step::Draft) {
        if (update.event.dismissed) reset_creation();
        else if (update.event.invoke) creation_draft(AI(update.event.invoke));
    }
#endif
    if (update.stop) {
        submission_.reset();
        deferred_reply_.reset();
        pull_stop_.request_stop();
        bool confirmed = true;
        if (update.stop == in_flight_) {
            stop_.request_stop();
            if (services_.cancel) {
                try { confirmed = services_.cancel(update.stop); }
                catch (...) { confirmed = false; }
            }
        }
#ifdef SLOPIGMENT_SHAREDSESSION
        if (mcp_) stop_mcp();
        else
#endif
        if (confirmed && update.stop == in_flight_ && services_.discover && services_.assistant_error) {
            cancelling_ = update.stop;
            notify(u8"受け取りを中止しました。送信先の停止を確認中");
        } else notify(confirmed ? u8"この依頼の受け取りを中止しました"
                                : u8"応答を破棄します。送信先の停止は確認できませんでした");
    }
    if (update.event.invoke == Id(AI::Correct)) line_choice_ = true;
    if (update.event.invoke == Id(AI::Consult) || update.event.invoke == Id(AI::Points) ||
        update.event.invoke == Id(AI::Edit))
        line_choice_ = false;
    if (update.event.invoke == Id(AI::Generate)) plan_ = {};
    if (update.event.invoke == Id(AI::Check) && ai_->review()) {
        const auto& r = *ai_->review();
        plan_ = {r.options.model,r.options.effort,r.text,aw::free_topic,
                 r.options.context.scope != aiprompt::Scope::Rectangle,
                 r.options.mode == aiprompt::Mode::Redline && line_choice_};
    }
    if (update.send) {
        plan_.line = update.send->line();
        notify(u8"処理中　F8 で状況の確認・中止　描画を続けられます");
#ifdef SLOPIGMENT_SHAREDSESSION
        if (mcp_ || update.send->mcp()) submit_mcp(std::move(*update.send));
        else
#endif
        submission_ = std::move(update.send);
    }
    if (update.change.committed) {
        dirty_ = true;
        notify(update.event.invoke == Id(AI::ImageAccept)
            ? u8"生成画像を新規レイヤーに追加しました　Ctrl+Z で取消"
            : u8"提案を新しい層に追加しました　Ctrl+Z で取消");
    } else if (update.event.invoke == Id(AI::ImageReject)) {
        notify(u8"生成画像を却下しました");
    } else if (update.event.invoke == Id(AI::Reject)) notify(u8"結果を破棄しました");
    if (workbench_ && update.event.invoke == Id(AI::Compare) && ai_->preview_id()) {
        // The modal panel and the controller's approval now own the review.
        // Finish the presentation request before adoption changes the target,
        // so Workbench can retain all pixels outside the reported damage.
        if (auto r = workbench_->pending(); r && r->command == FreeText) workbench_->complete(r->token);
    }
    auto damage = ai_->take_damage();
    damage.include(update.change.damage);
    raster(damage);
    if (update.event.dismissed) {
        if (offers_.valid() && services_.discover) catalog_stop_.request_stop();
        focus_ = ai_->focus();
        if (workspace().focus() == C::Prompt) session_->activate(C::Canvas);
        hover_ = 0;
        if (workbench_) complete_request();
        else sync_panels();
    }
    refresh_ai();
}

// Compatibility pull interface. The interactive worker takes the move-only
// submission directly and never copies a full layer through this adapter.
bool App::submission_current() {
    if (!submission_ || picker_ || overlay_.active() || doc().drawing() ||
        (workbench_ && workbench_->captured())) return false;
    if (submission_->request().scope.target != doc().target() ||
        submission_->review()->catalog_revision != catalog_revision_) {
        failed(submission_->request().id);
        return false;
    }
    return true;
}

std::optional<aiprovider::Packet> App::take_packet(std::stop_token* cancellation) {
    if (!submission_current()) return {};
    auto packet = std::move(*submission_).take_packet();
    if (packet) {
        submission_.reset();
        if (cancellation) {
            pull_stop_ = std::stop_source{};
            *cancellation = pull_stop_.get_token();
        }
    }
    return packet;
}

bool App::progress(api::RequestId id, int percent) {
    if (mcp_ || ai_->image_mode() || !id || id != running() || id == in_flight_ || submission_ || deferred_reply_ ||
        ai_->review()->catalog_revision != catalog_revision_ ||
        (workbench_ && workbench_->captured()) || !ai_->progress(id,percent)) return false;
    if (ai_->active()) refresh_ai();
    return true;
}

std::optional<Submission> App::take_submission() {
    if (!submission_current()) return {};
    Submission out{submission_->request(),plan_};
    submission_.reset();
    return out;
}

void App::ai_notice(Text message) {
    // A running button may turn into a different action while held. Invalidate
    // just that contact, never a stroke or an unrelated layer adjustment.
    if (workbench_ && workbench_->captured() &&
        (workbench_->focus() == FreeText || workbench_->focus() == Settings))
        workbench_->capture_lost();
    if (press_ && (press_->gesture == Gesture::Assistant || press_->id == FreeText ||
        press_->id == control(C::Prompt) || press_->id == control(C::Results))) capture_lost();
    submission_.reset();
    deferred_reply_.reset();
    pull_stop_ = std::stop_source{std::nostopstate};
    notify(std::move(message));
    if (ai_->active()) refresh_ai();
    if (page_ == Page::AI) rebuild();
    if (workbench_) return; // notice() queues a refresh without dismissing a menu
    if (!press_) sync_panels();
    else if (press_->gesture == Gesture::Ink) refresh_after_ink_ = true;
}

void App::failed(api::RequestId id) {
    if (mcp_ || ai_->image_mode() || !id || id != running()) return;
    if (id == in_flight_) {
        stop_.request_stop();
        if (services_.cancel) {
            try { (void)services_.cancel(id); } catch (...) {}
        }
    }
    const bool stale = ai_->review()->options.target != doc().target() ||
                       ai_->review()->catalog_revision != catalog_revision_;
    Text reason;
    if (stale) reason = u8"原稿・選択層・モデル候補が変わったため、古い依頼を破棄しました";
    else if (services_.assistant_error) {
        try { reason = services_.assistant_error(); } catch (...) {}
    }
    if (reason.empty()) reason = u8"依頼に失敗しました。自動再送はしません。F8 で内容を確認できます";
    if (ai_->fail(id,reason)) {
        pull_stop_.request_stop();
        ai_notice(std::move(reason));
    }
}

void App::reply(api::RequestId id, Target target, const api::Edit& edit, View advice) {
    // A public pull reply cannot answer a job still owned by a worker.
    if (mcp_ || ai_->image_mode() || !id || id != running() || id == in_flight_ || submission_ || deferred_reply_ ||
        target != ai_->review()->options.target) return;
    if (advice.size() > 4096 || edit.dabs.size() > core::Proposal::max_dabs) {
        failed(id);
        return;
    }
    // Public pull clients can deliver while a dry or active pen owns the
    // canvas. Keep only one bounded envelope until the next idle turn.
    if (defer_delivery(workbench_.get())) {
        deferred_reply_.emplace(aw::Reply{id,target,bytes(advice),edit});
        return;
    }
    if (!ai_->receive({id,target,bytes(advice),edit})) { failed(id); return; }
    ai_notice(u8"結果が届きました　F8 で確認");
}

bool App::poll([[maybe_unused]] bool window_visible) {
    using namespace std::chrono;
#ifdef SLOPIGMENT_SHAREDSESSION
    window_visible_=window_visible;
    if (mcp_) poll_mcp();
    if (creation_) poll_creation();
    if (sharing_) poll_sharing(window_visible);
#endif
    const bool local = mcp_ || sharing_
#ifdef SLOPIGMENT_SHAREDSESSION
        || creation_busy()
#endif
        ;
    // Wait through the first dry packets as well as the whole stroke.
    // A press on the status button itself can be retired on delivery.
    if (defer_delivery(workbench_.get()) ||
        (press_ && (press_->gesture == Gesture::Ink || press_->gesture == Gesture::Trial)))
        return local || saving() || reading() || offers_.valid() || image_worker_.valid() || in_flight_ || deferred_reply_ ||
               (submission_ && (services_.launch || services_.review));
    if (auto queued = std::exchange(deferred_reply_,{}))
        reply(queued->id,queued->target,queued->edit,utf8(queued->advice));
    const bool file_busy = saving() || reading();
    if (load_.valid()) poll_project();
    else if (read_.valid()) poll_open();
#ifdef SLOP_PANEL_host
    else if (read_preset_.valid()) poll_preset();
#endif
    if (saving()) poll_save();
    // Cancel can dismiss a read before its worker retires. A menu opened in
    // that interval must regain its file actions without a second visit.
    if (file_busy && !saving() && !reading()) {
        if (page_==Page::File || page_==Page::Unsaved) rebuild();
        if (on_workbench() && workbench_->menu()==FileMenu) workbench_->notice(status_);
        chrome_ = true;
    }
    if (offers_.valid() && offers_.wait_for(seconds(0)) == std::future_status::ready) {
        try {
            auto offers = offers_.get();
            if (catalog_stop_.stop_requested()) {
                if (ai_->active() && ai_->page() == Step::Draft && !have_models_) load_catalog();
            } else if (offers.revision == catalog_revision_) (void)set_catalog(offers);
            else if (!have_models_) {
                ai_->catalog_note(u8"モデル一覧の版が一致しません。F8 で再読込");
                if (ai_->active()) refresh_ai();
            }
        } catch (...) {
            if (!catalog_stop_.stop_requested()) {
                ai_->catalog_note(u8"モデル一覧を読み込めませんでした。F8 で再読込");
                if (ai_->active()) refresh_ai();
            }
        }
    }
    // A captured packet and a connected worker have the same validity window.
    // A stale delivery cannot be used by a later request, even after Undo.
#ifdef SLOPIGMENT_GENERATION_UI
    if (ai_->image_review() || image_worker_.valid()) poll_image();
#endif
    if (const auto id = running(); id && !mcp_ && !ai_->image_mode() && (workbench_ || services_.discover) &&
        (ai_->review()->options.target != doc().target() ||
         ai_->review()->catalog_revision != catalog_revision_)) failed(id);
    if (in_flight_) {
        const auto active = in_flight_;
        try {
            if (worker_.valid()) {
                if (worker_.wait_for(seconds(0)) != std::future_status::ready) return true;
                const auto r = worker_.get();
                in_flight_ = 0;
                if (!ai_->image_mode() && active == running() && r.target != ai_->review()->options.target) failed(active);
                else reply(active,r.target,r.edit,r.advice);
            } else {
                aw::Reply r{};
                const int state = services_.poll(r);
                if (!state) return true;
                // A duplicate terminal event for the retired document cannot
                // complete or fail a newer request. Both IDs are monotone.
                if (state>0 && r.id && r.id<active && r.target.document &&
                    r.target.document<doc().target().document) return true;
                in_flight_ = 0;
                if (cancelling_ == active) {
                    // The local stop is immediate. The server's terminal
                    // status arrives later and must not replace a newer job.
                    if (!running() && !offers_.valid()) {
                        auto reason = services_.assistant_error();
                        notify(reason.empty() ? u8"この依頼の受け取りを中止しました" : std::move(reason));
                    }
                } else if (state < 0 || r.id != active ||
                    (!ai_->image_mode() && active == running() && r.target != ai_->review()->options.target)) failed(active);
                else reply(r.id,r.target,r.edit,utf8(r.advice));
            }
        } catch (...) { failed(active); }
        cancelling_ = in_flight_ = 0;
    }
    if (submission_ && !picker_ && !overlay_.active() && (services_.launch || services_.review)) {
        // Receiving a completed result can cancel a status press. Starting
        // another job must wait until the contact has actually ended.
        if (workbench_ && workbench_->captured()) return true;
        const auto id = submission_->request().id;
        try {
            if (submission_->request().scope.target != doc().target() ||
                submission_->review()->catalog_revision != catalog_revision_) {
                failed(id); // the previous worker was still stopping when consent was given
            } else if (services_.launch) {
                auto job = std::exchange(submission_,{});
                if (services_.poll && services_.cancel && services_.launch(std::move(*job))) in_flight_ = id;
                else failed(id);
            } else {
                auto job = take_submission();
                if (!job) { failed(id); return sharing_ || image_worker_.valid() || saving() || reading() || offers_.valid(); }
                stop_ = std::stop_source{};
                worker_ = std::async(std::launch::async,services_.review,std::move(*job),stop_.get_token());
                in_flight_ = id;
            }
        } catch (...) { failed(id); }
    }
    return local || image_worker_.valid() || in_flight_ || saving() || reading() || offers_.valid();
}
} // namespace slopigment::studio::gui
