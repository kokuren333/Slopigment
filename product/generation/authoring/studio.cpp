// SPDX-License-Identifier: Apache-2.0
#include "product/generation/authoring/model.hpp"
#include "product/generation/appclick/connection.hpp"
#include "product/generation/sharedsession/server.hpp"
#include "product/gui/draw.hpp"
#include <chrono>
#include <utility>

namespace slopigment::studio::gui {
using AI=aw::Command;
using creative::Phase;
using creative::Mode;

void App::init_creation() {
    const auto* backend=services_.creation ? services_.creation.get() : authoring::linked_backend();
    if (mcp_->proposals && backend && backend->available())
        creation_=std::make_shared<authoring::State>(*backend);
    else creation_.reset();
}

bool App::creation_busy() const { return creation_ && creation_->busy(); }
bool App::creation_result() const { return creation_ && creation_->flow.preview(); }
api::RequestId App::creation_running() const {
    return creation_ && creation_->flow.phase()==Phase::Running ? creation_->request : 0;
}

creative::Scope App::creation_scope() const {
    if (!creation_ || !mcp_ || !sharing_ || !mcp_ready_ || !mcp_->proposals ||
        mcp_->state()!=appclick::State::Ready || mcp_->target()!=doc().target() ||
        sharing_->pending() || exit_ || !have_models_ || !ai_->offer() ||
        ai_->editor().catalog().revision!=catalog_revision_ ||
        (creation_->catalog && creation_->catalog!=catalog_revision_) ||
        ai_->page()!=aw::Page::Draft || submission_ || in_flight_ || offers_.valid() ||
        doc().check(doc().target())!=Verdict::Ready || workspace().drawing()) return {};
    return {doc().target(),mcp_->identity,true};
}

void App::reset_creation() {
    if (!creation_) return;
    if (picker_==Format::Reference) picker_.reset();
    if (creation_card()) {
        if (press_) release();
        dismiss();
        complete_request();
    }
    creation_->reset();
}

// Reopen the one pending operation instead of starting another draft. Returning
// to the canvas is always possible, including while a worker is stopping.
bool App::open_creation() {
    if (!creation_busy()) return false;
    if (creation_->draining()) {
        notify(u8"作画の中止処理中です。完了後に F8 で依頼できます");
        complete_request();
        return true;
    }
    if (creation_scope()!=creation_->scope) {
        reset_creation();
        complete_request();
        notify(u8"接続または原稿が変わったため、作画の依頼を破棄しました");
        return true;
    }
    show(creation_result() ? Page::Results : Page::Running);
    return true;
}

void App::resume_draft(Text note) {
    auto& state=*creation_;
    state.reset(true);
    if (creation_card()) dismiss();
    if (!ai_->active()) {
        const auto size=layout_.client;
        if (!ai_->open({size.width,size.height,workbench_->layout().viewport.dpi},focus_)) {
            reset_creation();
            complete_request();
            return;
        }
    }
    ai_->reference_status(state.references.size(),false,std::move(note));
    refresh_ai();
}

void App::creation_draft(AI command) {
    auto& state=*creation_;
    if (command==AI::Consult) {
        state.reset();
        ai_->reference_status(0,state.reading.valid());
        return;
    }
    if (!ai_->creating() || !ai_->active() || state.busy()) return;
    if (command>=AI::Remove1 && command<=AI::Remove3) {
        const auto index=Id(command)-Id(AI::Remove1);
        if (index<state.references.size()) state.references.erase(state.references.begin()+index);
        ai_->reference_status(state.references.size(),false);
        return;
    }
    if (command!=AI::Attach && command!=AI::Check) return;
    const auto grant=creation_scope();
    if (!window_visible_ || !grant.connection || saving() || reading() || composing() || blocked()) {
        ai_->reference_status(state.references.size(),false,u8"原稿・接続・モデルの状態を確認してください。");
        return;
    }
    if (command==AI::Attach) {
        if (state.references.size()<3) request_file(Format::Reference);
        return;
    }
    Mode mode;
    switch (ai_->mode()) {
    case AI::Paint: mode=Mode::Paint; break;
    case AI::Retouch: mode=Mode::Retouch; break;
    case AI::Background: mode=Mode::Background; break;
    case AI::Canvas: mode=Mode::Canvas; break;
    default: return;
    }
    try {
        state.begin({mode,std::string(input_text()),ai_->rectangle(),ai_->include_composite()},
                    doc(),grant,visible_document(),*ai_->offer(),ai_->effort(),catalog_revision_);
        (void)state.collect(doc(),visible_document());
        ai_->close(); // leave the Workbench request suspended for consent or Back
        show(Page::Consent);
    } catch (const authoring::Error& e) {
        resume_draft(e.message);
    } catch (...) {
        resume_draft(u8"作画条件を確認してください。画像・範囲・依頼文の上限を超えた可能性があります。");
    }
}

void App::reference_chosen(Path path) {
    if (!creation_ || !ai_->active() || !ai_->creating() || creation_busy()) return;
    auto& state=*creation_;
    if (path.empty()) return;
    if (!window_visible_ || !creation_scope().connection || state.references.size()>=3) {
        ai_->reference_status(state.references.size(),false,u8"接続と添付枚数を確認してください。");
    } else try {
        state.stop=std::stop_source{};
        state.reading=std::async(std::launch::async,[file=std::move(path),backend=state.backend,
                                                     stop=state.stop.get_token()] {
            return authoring::read_reference(backend,file,stop);
        });
        ai_->reference_status(state.references.size(),true);
    } catch (...) {
        ai_->reference_status(state.references.size(),false,u8"参考画像の読み込みを開始できません。");
    }
    refresh_ai();
}

void App::poll_creation() {
    using namespace std::chrono_literals;
    auto& state=*creation_;
    if (!state.busy()) return;
    if (!window_visible_ && state.displayed) {
        state.displayed=false;
        redraw();
    }
    if (press_ || doc().drawing() || workbench_->captured() || workbench_->adjusting()) return;
    try {
        if (state.reading.valid()) {
            if (state.reading.wait_for(0s)!=std::future_status::ready) return;
            auto file=state.reading.get();
            if (!state.stop.stop_requested() && ai_->active() && ai_->creating() &&
                creation_scope().connection && file.error.empty() && state.references.size()<3)
                state.references.push_back(std::move(file.reference));
            if (mcp_ && ai_->active()) {
                ai_->reference_status(state.references.size(),false,
                    state.stop.stop_requested() ? Text{} : std::move(file.error));
                refresh_ai();
            }
            return;
        }
        if (state.draining()) {
            if (state.worker.wait_for(0s)==std::future_status::ready) (void)state.worker.get();
            return;
        }
        const auto now=creation_scope();
        if (state.scope!=now) {
            reset_creation();
            notify(u8"接続・原稿・モデルの変更により作画を破棄しました。");
            return;
        }
        if (state.collecting) {
            if (window_visible_ && state.collect(doc(),visible_document())) rebuild();
            return;
        }
        if (state.comparing) {
            if (window_visible_ && state.compare(doc())) {
                state.comparing=false;
                std::vector<surface::Action> actions;
                for (auto& button:items_) {
                    if (button.action.id==ShareAccept) button.action.enabled=true;
                    actions.push_back(button.action);
                }
                (void)overlay_.open(std::move(actions));
                overlay_changed_=true;
            }
            return;
        }
        if (!state.worker.valid() || state.worker.wait_for(0s)!=std::future_status::ready) return;
        if (!state.receive(now)) {
            reset_creation();
            notify(u8"作画結果を確認できません。原稿は変更せず、自動再送もしません。");
        } else {
            notify(u8"作画提案が届きました　F8 で比較・採否を確認");
            if (page_==Page::Running) show(Page::Results);
        }
        if (page_==Page::Mcp || page_==Page::File) rebuild();
    } catch (const authoring::Error& e) {
        resume_draft(e.message);
    } catch (...) {
        if (state.collecting) resume_draft(u8"作画の準備に失敗しました。条件を確認してください。");
        else {
            reset_creation();
            notify(u8"作画を中止しました。原稿は変更していません。");
        }
    }
}

bool App::creation_ready(Id id) const {
    if (!id) return false; // a disabled button must not capture a future click
    if (id!=SendNow && id!=ShareAccept && id!=Next && id!=Previous) return true;
    return creation_ && creation_->displayed && window_visible_ && creation_->scope==creation_scope();
}

void App::creation_action(Id id) {
    if (!creation_ || !creation_ready(id)) return;
    auto& state=*creation_;
    if (id==Previous || id==Next) { turn(id==Previous ? -1 : 1); return; }
    if (id==Back) {
        if (page_==Page::Consent) resume_draft();
        else {
            state.displayed=state.comparing=false;
            state.images.clear();
            dismiss();
            complete_request();
        }
        return;
    }
    if (id==control(C::Cancel) && page_==Page::Running) {
        reset_creation();
        notify(u8"作画の受け取りを中止しました。送信先での停止は未確認です。");
        return;
    }
    if (id==ShareReject && page_==Page::Results) {
        reset_creation();
        notify(u8"作画提案を却下しました。原稿は変更していません。");
        return;
    }
    const auto now=creation_scope();
    if (!now.connection || now!=state.scope || !window_visible_ || saving() || reading()) return;
    if (id==SendNow && page_==Page::Consent && page_index_+1==page_count_) {
        const auto* job=state.flow.confirmation();
        if (!job || ((job->context || ai_->rectangle()) &&
                     !authoring::contains(visible_document(),job->request.region))) {
            resume_draft(u8"表示範囲が変わりました。対象を確認してください。");
            return;
        }
        try {
            if (state.send(now)) {
                dismiss();
                complete_request();
                notify(u8"作画中　F8 で状況確認・中止　原稿変更で依頼は失効します");
                return;
            }
        } catch (...) {}
        reset_creation();
        notify(u8"作画を開始できません。自動再送はしません。");
    } else if (id==ShareAccept && page_==Page::Results) {
        std::optional<core::Result> change;
        try { change=state.flow.adopt(*session_,now,state.backend.accept); } catch (...) {}
        reset_creation();
        if (!change || !change->committed) {
            notify(u8"採用できません。原稿の版・層の保護・履歴容量を確認してください。");
            return;
        }
        dirty_=true;
        workbench_->sync(change->damage);
        studio_layout();
        if (!mcp_->adopted(now.target,doc().target())) stop_mcp();
        notify(u8"作画提案を新しい層に採用しました　Ctrl+Z で取消");
    }
}
} // namespace slopigment::studio::gui
