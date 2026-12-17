// SPDX-License-Identifier: Apache-2.0
#include "product/generation/sharedsession/server.hpp"
#include "product/gui/draw.hpp"
#ifdef SLOP_PANEL_host
#include "product/panels/host/host.hpp"
#endif

namespace slopigment::studio::gui {
workbench::SharingStatus App::sharing_status() const {
    using Status = workbench::SharingStatus;
    if (mcp_) return {Status::Codex,mcp_status()};
    if (sharing_) return {Status::Manual,sharing_->pending() ? u8"共有中・提案あり" : u8"ローカル共有中"};
    if (!mcp_error_.empty()) return {Status::Error,mcp_status()};
    return {};
}

Bounds App::visible_document() const {
    const auto& l = workbench_->layout();
    const auto view = l.visible, p = l.paper;
    if (!view.visible() || !p.visible() || l.document_width!=layers().width() ||
        l.document_height!=layers().height()) return {};
    // Only fully visible document pixels. Never expand a requested crop
    // for interpolation, include the navigator, or expose off-screen pixels.
    const auto start = [](int n,int from,int to) { return int((std::int64_t(n)*to+from-1)/from); };
    const auto end = [](int n,int from,int to) { return int(std::int64_t(n)*to/from); };
    return {start(view.x-p.x,p.width,l.document_width),start(view.y-p.y,p.height,l.document_height),
            end(right(view)-p.x,p.width,l.document_width),end(bottom(view)-p.y,p.height,l.document_height)};
}

bool App::sharing_busy() const {
    if (blocked() || creation_busy() || !workbench_ || practice_ || press_ || doc().drawing() || workspace().drawing() ||
        workbench_->captured() || workbench_->adjusting() || workbench_->menu() || workbench_->pending() || pending_size_ ||
        saving() || reading() || composing() || ai_->active() || (!mcp_ && ai_->page()!=aw::Page::Draft) ||
        submission_ || in_flight_ || image_worker_.valid() || offers_.valid() || workspace().comparing()) return true;
#ifdef SLOP_PANEL_host
    if (dock_ && (dock_->captured() || dock_->layout().exclusive)) return true;
#endif
    return false;
}

void App::poll_sharing(bool window_visible) {
    using sharedsession::Update;
    const bool busy = !window_visible || sharing_busy();
    // A receipt may arrive while the user is opening the sharing card.
    // Allow that delivery without serving any new request behind the card.
    const bool defer = busy || (overlay_.active() && page_!=Page::Sharing && page_!=Page::Mcp);
    auto visible = busy || overlay_.active() ? Bounds{} : visible_document();
    if (mcp_) visible = mcp_visible(visible);
    switch (sharing_->poll(doc(),visible,defer)) {
    case Update::None: break;
    case Update::Arrived:
        if (page_==Page::Sharing || page_==Page::Mcp) rebuild();
        notify(mcp_ ? u8"提案が届きました　依頼完了後にファイル → Codex MCP で比較" :
                      u8"提案が届きました　ファイル → 共有を確認・切断 → 提案を比較");
        break;
    case Update::Cancelled: notify(u8"ローカルの提案が取り下げられました"); break;
    case Update::Stale:
        if (page_==Page::ShareReview) dismiss();
        if (page_==Page::Sharing) rebuild();
        notify(u8"原稿が変わったため、古い提案を破棄しました");
        break;
    case Update::Offline:
        if (mcp_) { stop_mcp(u8"ローカル接続が終了しました。"); break; }
        stop_sharing();
        notify(u8"ローカル接続が終了しました。共有を解除しました");
        break;
    }
}

void App::stop_sharing() {
    if (mcp_) { stop_mcp(); return; }
    if (page_==Page::Sharing || page_==Page::ShareReview) dismiss();
    sharing_.reset(); // cancels a partial read/write and destroys any pending proposal
    notify(u8"ローカル共有を解除しました");
}

void App::sharing_action(Id id) {
    if (!sharing_action_ready(id) || (mcp_ && page_!=Page::ShareReview)) return;
    if (id==ShareMenu && on_workbench()) {
        complete_request();
        share_note_.clear();
        show(Page::Sharing);
        return;
    }
    if (id==ShareStop && sharing_) { stop_sharing(); return; }
    if (page_==Page::Sharing) {
        if (id==ShareStart && !sharing_ && !sharing_busy()) {
            try {
                sharing_ = std::make_shared<sharedsession::Server>();
                mcp_error_.clear();
                share_note_.clear();
                notify(u8"ローカル共有中　ファイルから確認・切断");
            } catch (...) {
                share_note_ = u8"専用の接続先を作成できません。利用者と権限を確認してください。";
            }
            rebuild();
        } else if (id==ShareCopy && sharing_ && services_.copy) {
            bool copied{};
            try { copied = services_.copy(utf8(sharing_->id())); } catch (...) {}
            share_note_ = copied ? u8"接続 ID をコピーしました。" : u8"コピーできませんでした。";
            rebuild();
        } else if (id==ShareReview && sharing_ && sharing_->pending() && !sharing_busy()) {
            show(Page::ShareReview);
        }
        return;
    }
    if (mcp_ && id==ShareAccept) poll_mcp(); // a failed connection also revokes a painted proposal
    if (page_!=Page::ShareReview || !sharing_) return;
    const auto* proposal = sharing_->pending();
    if (!proposal) { dismiss(); return; }
    if (id==ShareReject) {
        sharing_->discard();
        dismiss();
        notify(u8"提案を却下しました。原稿は変更していません");
        return;
    }
    if (id!=ShareAccept || !review_id_ || review_id_!=proposal->id || sharing_busy()) return;
    // The only write path. Recheck both the reviewed ID and the live document
    // on this very GUI event. Neither IPC nor any provider can invoke this.
    core::Result change{};
    if (proposal->placement.target==doc().target()) {
        try { change = generation::accept(*session_,proposal->placement); }
        catch (const std::exception&) { /* no partial edit on allocation failure */ }
    }
    sharing_->discard();
    dismiss();
    if (!change.committed) {
        notify(u8"採用できません。原稿の版・層の保護・履歴容量を確認してください");
        return;
    }
    dirty_ = true;
    if (mcp_) stop_mcp();
    workbench_->sync(change.damage);
    studio_layout();
    notify(u8"提案を新しいレイヤーに追加しました　Ctrl+Z で取消");
}

void App::rebuild_sharing() {
    const auto px = [&](int n) { return layout_.px(n); };
    const int w = layout_.client.width, h = layout_.client.height;
    const auto* proposal = sharing_ ? sharing_->pending() : nullptr;
    review_id_ = 0;
    share_card_seen_ = false;
    auto add = [&](Id id, View name, int x, int size, bool enabled = true) {
        Rect r{card_.x+px(x),bottom(card_)-px(54),px(size),px(36)};
        items_.push_back({{id,r,enabled},Text(name)});
    };
    if (page_==Page::Sharing) {
        card_ = {(w-px(710))/2,(h-px(360))/2,px(710),px(360)};
        body_ = {card_.x+px(24),card_.y+px(52),card_.width-px(48),px(244)};
        title_ = sharing_ ? u8"この原稿をローカル共有中" : u8"この原稿をローカルで共有しますか？";
        add(Back,sharing_ ? u8"原稿に戻る" : u8"キャンセル",22,132);
        if (sharing_) {
            message_ = u8"接続 ID　"+utf8(sharing_->id())+u8"\n"
                u8"slopigment_assistant --session <ID> --mcp\n"
                u8"この画面を閉じると、接続先が原稿を参照できます。\n"
                u8"同じ利用者のアプリだけに ID を渡してください。\n"
                u8"切断すると ID は失効し、確認待ちの提案も破棄します。\n\n";
            if (proposal) message_ += u8"提案 "+number(proposal->id)+u8" を受信しました。採用前に原稿と比較してください。";
            else message_ += u8"確認待ちの提案はありません。";
            add(ShareCopy,u8"ID をコピー",166,138,bool(services_.copy));
            add(ShareReview,u8"提案を比較",316,170,proposal && !sharing_busy());
            add(ShareStop,u8"切断して破棄",498,190);
        } else {
            message_ = u8"同じ OS 利用者のローカルアプリに、次の操作を許可します。\n\n"
                u8"・この原稿の寸法、版、選択層 ID、履歴数、表示範囲の参照\n"
                u8"・画面内の可視層を白紙に合成し、各辺 256 px まで繰り返し取得\n"
                u8"・RGBA 画像の新規レイヤー提案と取り下げ\n\n"
                u8"採用は比較後にご本人が行います。外部サービスへは送りません。\n"
                u8"接続相手は画像を保持できます。信頼できる場合だけ許可してください。\n"
                u8"「ファイル」からいつでも切断できます。終了時に許可は失効します。";
            add(ShareStart,u8"この原稿の共有を許可",454,234,!sharing_busy());
        }
        if (!share_note_.empty()) message_ += u8"\n"+share_note_;
        lines_ = wrap(message_,body_.width);
        rows_ = body_.height/line_height();
        if (lines_.empty() || int(lines_.size())>rows_ || card_.width>w || card_.height>h) {
            lines_ = wrap(u8"内容を表示できません。ウィンドウを広げてください。",body_.width);
            for (auto& b : items_) if (b.action.id!=Back && b.action.id!=ShareStop) b.action.enabled=false;
        }
        return;
    }
    card_ = layout_.client;
    add(Back,u8"原稿に戻る",20,146);
    add(ShareStop,u8"切断して破棄",178,148);
    if (!proposal) return;
    const auto& placement = proposal->placement;
    const int sw = placement.image.width, sh = placement.image.height;
    title_ = u8"ローカル提案 "+number(proposal->id)+u8"　版 "+number(placement.target.revision)+
        u8"　選択層 "+number(placement.target.layer)+u8"　最上段に新規レイヤー";
    message_ = u8"左上 ("+number(placement.x)+u8", "+number(placement.y)+u8")　"+
        number(sw)+u8" × "+number(sh)+u8" px　　採用後は Ctrl+Z で取消";
    const int space = h-px(174);
    const int scale = std::min({(w/2-px(28))/sw,space/sh,512/std::max(sw,sh),64});
    const bool ready = scale>0 && w>=px(778) && placement.target==doc().target() && !sharing_busy() &&
        doc().check(placement.target)==Verdict::Ready && measure(title_)<=w-px(12) && measure(message_)<=w-px(12);
    add(ShareReject,u8"却下",460,104);
    add(ShareAccept,u8"新しい層に採用",576,202,ready);
    share_images_ = {};
    if (!ready) { message_ = u8"原稿の状態と表示サイズを確認して、比較を開き直してください。"; return; }
    const int dw = sw*scale, dh = sh*scale;
    for (int i=0; i<2; ++i) {
        const auto& source = i ? proposal->after : proposal->before;
        auto& dst = share_pixels_[i];
        dst.resize(std::size_t(dw)*dh);
        for (int y=0; y<dh; ++y) for (int x=0; x<dw; ++x)
            dst[std::size_t(y)*dw+x] = source[std::size_t(y/scale)*sw+x/scale];
        share_images_[i] = {i*(w/2)+(w/2-dw)/2,px(104)+(space-dh)/2,dw,dh};
    }
}

void App::draw_share_review(Frame& frame) {
    const auto px = [&](int n) { return layout_.px(n); };
    const int w = card_.width;
    fill(frame.background,card_,pale);
    auto& list = frame.foreground;
    fill(list,{0,0,w,px(38)},ink);
    label(list,{0,0,w,px(38)},title_,white);
    label(list,{0,px(40),w,px(28)},message_);
    for (int i=0; i<2; ++i) {
        label(list,{i*(w/2),px(70),w/2,px(28)},i ? u8"採用後の見え方" : u8"現在の原稿",i ? blue : muted);
        const auto r = share_images_[i];
        if (!r.visible()) continue;
        outline(list,inset(r,-1),sky);
        frame.images.push_back({r,share_pixels_[i]});
    }
    for (const auto& b : items_) button(list,b,true);
    if (frame.images.size()==2 && sharing_ && sharing_->pending()) review_id_=sharing_->pending()->id;
}
} // namespace slopigment::studio::gui
