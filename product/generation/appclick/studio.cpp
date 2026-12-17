// SPDX-License-Identifier: Apache-2.0
#include "product/generation/appclick/connection.hpp"
#include "product/generation/sharedsession/server.hpp"
#include "product/gui/draw.hpp"
#include <limits>

namespace slopigment::studio::gui {
using appclick::State;

View App::mcp_status() const {
    if (!mcp_error_.empty()) return u8"MCP エラー";
    if (!mcp_) return {};
    if (!sharing_) return u8"MCP 切断中";
    if (!mcp_ready_) return u8"MCP 接続中";
    if (running()) return u8"MCP 依頼中";
    if (creation_result() || sharing_->pending()) return u8"MCP 提案あり";
    return u8"MCP 準備完了";
}

void App::rebuild_mcp() {
    const auto px = [&](int n){ return layout_.px(n); };
    const auto client = layout_.client;
    card_ = {(client.width-px(738))/2,(client.height-px(396))/2,px(738),px(396)};
    body_ = {card_.x+px(24),card_.y+px(52),card_.width-px(48),px(278)};
    share_card_seen_ = false;
    auto add = [&](Id id,View label,int x,int width,bool enabled = true) {
        const Rect r{card_.x+px(x),bottom(card_)-px(54),px(width),px(36)};
        items_.push_back({{id,r,enabled},Text(label)});
    };
    add(Back,mcp_ ? u8"原稿に戻る" : u8"キャンセル",24,150);
    if (mcp_) {
        title_ = u8"Codex " + Text(mcp_status());
        if (sharing_) {
            message_ = mcp_->proposals ? u8"この原稿の閲覧と画像提案を許可しています。\n" :
                                         u8"この原稿の閲覧だけを許可しています。\n";
            message_ += mcp_ready_ ?
                u8"同梱助手の 4 操作を照合しました。AI からの回答は保証されません。\n"
                u8"「原稿に戻る」を押し、F8 で依頼文を入力できます。\n"
                u8"外部送信には毎回、内容の確認と同意が必要です。\n" :
                u8"同梱助手と Codex App Server のツール一覧を確認しています。\n";
            message_ += u8"F8 作画の採用以外で原稿や選択層を変更すると、接続と提案は失効します。\n"
                        u8"切断すると進行中の依頼も中止します。送信済みの内容は回収できません。\n\n";
            if (running()) message_ += u8"依頼中です。終了後に提案を比較できます。";
            else if (creation_result()) message_ += u8"作画提案を F8 または「提案を比較」で確認できます。";
            else if (sharing_->pending()) message_ += u8"画像提案があります。原稿と比較してから採否を決めてください。";
            if (mcp_->proposals) add(ShareReview,u8"提案を比較",312,172,
                                      creation_result() || (sharing_->pending() && !running() && !sharing_busy()));
            add(ShareStop,u8"切断して破棄",506,208);
        } else message_ = u8"共有を解除しました。子プロセスの終了を待っています。";
    } else {
        title_ = mcp_error_.empty() ? u8"Codex MCP　この原稿をローカルで共有しますか？" :
                                     u8"Codex MCP　接続エラー";
        if (!mcp_error_.empty()) message_ = mcp_error_ + u8"\n";
        message_ +=
            u8"この窓専用の Codex App Server と同梱助手を起動します。\n"
            u8"同じ OS 利用者のアプリからも接続情報が見える場合があります。\n"
            u8"許可する範囲を選んでください。接続だけで依頼や原稿は送りません。\n\n"
            u8"閲覧　寸法・版・選択層・履歴数と、表示中の可視層を白紙に合成した画像\n"
            u8"　　　各辺 256 px まで繰り返し取得できます。相手は画像を保持できます。\n"
            u8"提案　閲覧に加え、画像の新規層への提案と取り下げ。採用は本人のみ。\n\n"
            u8"OpenAI への送信は F8 で毎回確認します。ファイルから切断できます。\n"
            u8"F8 作画の採用時は接続継続。ほかの原稿・層変更、終了、障害で共有終了。";
        const bool ready = !sharing_ && !sharing_busy();
        if (!ready) message_ += u8"\n処理を終え、F8 の結果があれば回答を破棄してから開き直してください。";
        add(McpView,u8"閲覧のみ許可して接続",216,228,ready);
        add(McpPropose,u8"閲覧と提案を許可して接続",460,254,ready);
    }
    rows_ = body_.height/line_height();
    lines_ = wrap(message_,body_.width);
    if (lines_.empty() || int(lines_.size())>rows_ || card_.width>client.width || card_.height>client.height) {
        lines_ = wrap(u8"内容を表示できません。ウィンドウを広げてください。",body_.width);
        for (auto& b : items_) if (b.action.id!=Back && b.action.id!=ShareStop) b.action.enabled=false;
    }
}

void App::mcp_action(Id id) {
    if (services_.images_only) return;
    if (id==McpMenu && on_workbench() && (!sharing_ || mcp_)) {
        complete_request();
        show(Page::Mcp);
        return;
    }
    if (page_!=Page::Mcp || !sharing_action_ready(id)) return;
    if (mcp_) {
        if (id==ShareStop && sharing_) stop_mcp();
        else if (id==ShareReview && sharing_ && creation_result()) {
            dismiss();
            (void)open_creation();
        }
        else if (id==ShareReview && sharing_ && sharing_->pending() && !running() &&
                 !sharing_busy() && mcp_->state()==State::Ready) show(Page::ShareReview);
        return;
    }
    if (sharing_ || sharing_busy() || (id!=McpView && id!=McpPropose)) return;
    mcp_error_.clear();
    try {
        const bool proposals = id==McpPropose;
        auto listener = std::make_shared<sharedsession::Server>(proposals);
        mcp_ = std::make_shared<appclick::Connection>(listener->id(),doc().target(),proposals);
        sharing_ = std::move(listener);
        init_creation();
        have_models_ = false;
        (void)ai_->catalog({});
        notify(u8"Codex MCP 接続中　ファイルから中止できます");
    } catch (...) {
        stop_mcp(u8"共有を開始できません。利用者と実行時フォルダーの権限を確認してください。");
        return;
    }
    rebuild();
}

void App::stop_mcp(Text error) {
    const bool cancelled = running()!=0;
    reset_creation();
    if (mcp_) mcp_->stop();
    sharing_.reset();
    submission_.reset();
    deferred_reply_.reset();
    mcp_ready_ = have_models_ = false;
    mcp_error_ = std::move(error);
    if (running()) (void)ai_->fail(running(),u8"Codex MCP を切断しました。自動再送はしません。");
    if (ai_->active()) close_ai();
    ai_->set_mcp({});
    (void)ai_->catalog({});
    if (page_==Page::ShareReview || (page_==Page::Mcp && mcp_error_.empty())) dismiss();
    if (page_==Page::Mcp) rebuild();
    notify(!mcp_error_.empty() ? u8"Codex MCP エラー　ファイルから詳細を確認" :
        cancelled ? u8"Codex MCP を切断。送信先の停止は未確認です" : u8"Codex MCP の共有を解除しました");
}

void App::poll_mcp() {
    const auto state = mcp_->state();
    if (state==State::Closing || state==State::Closed) {
        const bool failed = bool(sharing_);
        if (failed) stop_mcp(mcp_->failure());
        if (state==State::Closing) return;
        const bool unconfirmed = mcp_->unconfirmed();
        mcp_.reset();
        if (page_==Page::Mcp) rebuild();
        if (mcp_error_.empty()) notify(unconfirmed ?
            u8"Codex MCP を切断。送信先の停止は確認できませんでした" : u8"Codex MCP を切断しました");
        return;
    }
    if (!sharing_) return; // access already revoked, waiting for child teardown
    if (mcp_->target()!=doc().target() || exit_) {
        stop_mcp();
        notify(u8"原稿または選択層が変わったため Codex MCP を切断しました");
        return;
    }
    if (state==State::Ready && !mcp_ready_) {
        mcp_ready_ = true;
        if (page_==Page::Mcp) rebuild();
        notify(u8"Codex MCP 準備完了　F8 で依頼　ファイルから切断");
    } else if (state==State::Catalog && !workbench_->captured() && !press_) {
        const auto offers = mcp_->take_catalog();
        have_models_ = offers.revision==catalog_revision_ && ai_->catalog(offers);
        if (!have_models_) stop_mcp(u8"モデル一覧を確認できませんでした。");
        else if (ai_->active()) refresh_ai();
    } else if (state==State::Answer && !workbench_->captured() && !press_) {
        const auto answer = mcp_->take_answer();
        if (!answer.id || answer.id!=running() || answer.target!=doc().target()) {
            stop_mcp(u8"依頼の対象が変わったため切断しました。");
            return;
        }
        if (!ai_->receive(answer)) { stop_mcp(u8"回答を確認できず切断しました。"); return; }
        ai_notice(u8"結果が届きました　F8 で確認");
        if (page_==Page::Mcp) rebuild();
    }
}

Bounds App::mcp_visible(Bounds visible) const {
    return running() ? mcp_->allowed(visible) : Bounds{};
}

bool App::open_mcp_prompt() {
    if (!mcp_ready_ || !sharing_ || mcp_->target()!=doc().target()) {
        notify(u8"Codex MCP の接続状態をファイルから確認してください");
        complete_request();
        return false;
    }
    if (ai_->page()==aw::Page::Draft) {
        if (sharing_->pending()) {
            notify(u8"ファイル → Codex MCP で先に画像提案の採否を決めてください");
            complete_request();
            return false;
        }
        ai_->set_mcp(aw::McpScope{visible_document(),mcp_->proposals},bool(creation_));
    }
    return true;
}

void App::load_mcp_models() {
    if (mcp_->state()==State::List || mcp_->state()==State::Catalog) return;
    have_models_ = false;
    (void)ai_->catalog({});
    if (catalog_revision_==std::numeric_limits<std::uint64_t>::max() || !mcp_->refresh(++catalog_revision_)) {
        stop_mcp(u8"モデル一覧を取得できませんでした。");
        return;
    }
    ai_->catalog_note(u8"Codex MCP のモデルを取得中。作品と依頼文は送りません");
}

void App::submit_mcp(aw::Submission job) {
    if (!mcp_ || !sharing_ || !mcp_ready_ || mcp_->target()!=doc().target() || creation_busy() ||
        !job.review() || job.review()->catalog_revision!=catalog_revision_ ||
        job.request().id!=running() || !mcp_->submit(std::move(job)))
        stop_mcp(u8"依頼と接続の範囲が一致しません。送信を中止しました。");
}
} // namespace slopigment::studio::gui
