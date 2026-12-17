// SPDX-License-Identifier: Apache-2.0
#include "product/gui/draw.hpp"
#include "product/gui/export.hpp"

namespace slopigment::studio::gui {
namespace {
bool fits_psd_metadata(const LayerModel& layers) {
    for (std::size_t i=1; i<layers.layer_count(); ++i) {
        const auto id = layers.layer_at(i).id;
        if (id>UINT32_MAX) return false;
        // LayerModel already guarantees UTF-8. PSD names use UTF-16 units.
        unsigned units = 0;
        for (unsigned char c : layers.name(id))
            if ((c&0xc0)!=0x80) units += c>=0xf0 ? 2u : 1u;
        if (units>255) return false;
    }
    return true;
}
} // namespace

void App::show(Page page, int index) {
    page_ = page;
    page_index_ = index;
    ui_.cancel();
    hover_ = 0;
    rebuild();
}

void App::dismiss() {
    if (!overlay_.active()) return;
    if (page_ == Page::Inspect) {
        opened_.reset();
        inspection_ = {};
        inspection_pixels_.clear();
    }
#ifdef SLOPIGMENT_SHAREDSESSION
    if (page_ == Page::ShareReview || page_ == Page::Sharing || page_ == Page::Mcp) {
        review_id_ = 0;
        share_card_seen_ = false;
        share_pixels_ = {};
        share_note_.clear();
    }
#endif
    end_composition();
    overlay_.close();
    focus_ = overlay_.focus();
    hover_ = 0;
    page_ = Page::None;
    items_.clear();
    message_.clear();
    caret_ = {};
    redraw();
}

void App::back() {
#ifdef SLOPIGMENT_SHAREDSESSION
    if (creation_card()) { creation_action(Back); return; }
#endif
    if (page_ == Page::Switch) {
        next_ = {};
        notify(u8"原稿の切替を取り消しました");
    }
    if (page_ == Page::Reading) {
        read_stop_.request_stop();
        if (opened_) {
            inspection_note_ = u8"重ね合わせを取り消しました";
            show(Page::Inspect,page_index_);
            return;
        }
        notify(u8"読み込みを取り消しました");
    }
    if (page_ == Page::Overwrite) {
        pending_path_.clear();
        save_close_ = false;
        notify(u8"保存を取り消しました");
    }
    dismiss();
    complete_request();
}

void App::turn(int delta) {
    if (creation_card() && !creation_ready(delta>0 ? Next : Previous)) return;
    const int next = std::clamp(page_index_+delta, 0, page_count_-1);
    if (next != page_index_) {
        page_index_ = next;
        rebuild();
    }
}

void App::rebuild() {
    // All cards fit the minimum client area. Rebuild invalidates pointer capture
    // and puts focus on an innocuous action, even after resize or page changes.
    if (page_ == Page::None) return;
    if (press_) release();
    items_.clear();
    title_.clear();
    message_.clear();
    page_count_ = 1;
    const auto px = [&](int x) { return layout_.px(x); };
    const int w = layout_.client.width, h = layout_.client.height;
    auto card = [&](View name, int cw, int ch) {
        title_ = name;
        card_ = {(w-px(cw))/2,(h-px(ch))/2,px(cw),px(ch)};
        body_ = inset(card_,px(18));
        body_.y += px(30);
        body_.height -= px(86);
    };
    auto add = [&](Id id, View name, int x, int y, int wid, bool enabled = true,
                   bool on = false, int height = 34) {
        Rect r{card_.x+px(x), card_.y+px(y), px(wid), px(height)};
        items_.push_back({{id,r,enabled},Text(name),on});
    };
    auto list_menu = [&](Id anchor, View name, int n) {
        card(name,300,50+38*n);
        if (workbench_) {
            const auto& l = workbench_->layout();
            card_.x = std::clamp(l.popup.x,0,std::max(0,w-card_.width));
            card_.y = bottom(l.menu);
            return;
        }
        const auto b = std::find_if(bar_.begin(),bar_.end(),[&](const Button& x){return x.action.id == anchor;});
        card_.x = std::max(0,std::min(w-card_.width-px(6),b->action.bounds.x));
        card_.y = px(38);
    };
    auto entry = [&](Id id, View name, bool enabled = true, bool on = false) {
        add(id,name,10,40+38*int(items_.size()),280,enabled,on);
    };
    auto pagination = [&](int count, int per, int y) {
        rows_ = per;
        page_count_ = std::max(1,(count+per-1)/per);
        page_index_ = std::clamp(page_index_,0,page_count_-1);
        if (page_count_ > 1) {
            title_ += u8"　"+number(page_index_+1)+u8" / "+number(page_count_);
            add(Previous,u8"前へ",18,y,84,page_index_ > 0);
            add(Next,u8"次へ",110,y,84,page_index_+1 < page_count_);
        }
    };
    switch (page_) {
#ifdef SLOPIGMENT_SHAREDSESSION
    case Page::Consent: case Page::Running: case Page::Results: rebuild_creation(); break;
    case Page::Sharing: case Page::ShareReview: rebuild_sharing(); break;
    case Page::Mcp: rebuild_mcp(); break;
#endif
    case Page::File: {
        list_menu(FileMenu,u8"ファイル",6);
        entry(Save,u8"SLPJ 保存　Ctrl+S",!saving() && !reading());
        entry(SaveAs,u8"SLPJ 別名保存　Ctrl+Shift+S",!saving() && !reading());
        entry(OpenFile,u8"開く　Ctrl+O",!saving() && !reading());
        entry(WritePng,u8"PNG 書き出し",!saving() && !reading());
        entry(Export,u8"レイヤー付き PSD を書き出す",!saving() && !reading());
        entry(Quit,u8"閉じる");
        break;
    }
    case Page::Inspect: rebuild_inspection(); break;
    case Page::Reading:
        card(opened_ ? u8"選択層を重ねています" : u8"ファイルを読み込んでいます",364,112);
        add(Back,u8"キャンセル",110,55,144);
        break;
    case Page::Edit:
        list_menu(EditMenu,u8"編集",5);
        entry(Undo,u8"元に戻す　Ctrl+Z",can_undo());
        entry(Redo,u8"やり直す　Ctrl+Y",doc().redo_depth() != 0);
        entry(control(C::Brush),u8"ブラシ　B");
        entry(control(C::Eraser),u8"消しゴム　E");
        entry(Practice,u8"筆圧を調整　P");
        break;
    case Page::ViewMenu:
        list_menu(ViewMenu,u8"表示",4);
        entry(control(C::Navigator),u8"倍率と位置を戻す");
        entry(control(C::Panels),u8"パネルの表示切替　Tab");
        entry(control(C::LeftHand),u8"左右を入れ替える",true,workspace().left_handed());
        entry(PixelUI,u8"ドット表示　F6",true,pixel_ui_);
        break;
    case Page::AI:
        list_menu(AiMenu,u8"AI　相談と添削",3);
        entry(FreeText,running() ? u8"処理状況・中止　F8" :
              ai_->page() == aw::Page::Result ? u8"結果を確認　F8" : u8"自由相談・添削　F8");
        entry(control(C::Assistant),workspace().layout().assistant.visible() ? u8"AI 欄を閉じる" : u8"AI 欄を開く");
        entry(ReloadModels,u8"利用モデルを再読込",ai_->page() == aw::Page::Draft && !offers_.valid());
        break;
    case Page::Layers: {
        const auto l = selected();
        card(u8"レイヤー　選択中の層 "+number(l.id),620,354);
        add(Back,u8"閉じる",466,304,136);
        add(NewLayer,u8"新規レイヤー　Ctrl+Shift+N",326,52,276);
        add(Visibility,l.visible ? u8"非表示にする" : u8"表示する",326,96,134);
        add(Lock,doc().locked(l.id) ? u8"ロック解除" : u8"ロック",468,96,134);
        for (int i=0; i<4; ++i)
            add(Opacity25+i,u8"不透明度 "+number(25*(i+1))+u8"%",326+142*(i%2),150+44*(i/2),134,
                true,l.opacity == opacity_value(Opacity25+i));
        const int count = int(layers().layer_count()-1);
        pagination(count,6,304);
        for (int i=0; i<rows_ && i+page_index_*rows_<count; ++i) {
            auto layer = layers().layer_at(count-i-page_index_*rows_);
            const bool on = l.id == layer.id;
            auto name = (on ? u8"選択　層 " : u8"層 ")+number(layer.id)+u8"　"+
                number((layer.opacity*100u+32767)/65535)+u8"%"+(layer.visible ? u8"" : u8"　非表示")+
                (doc().locked(layer.id) ? u8"　ロック" : u8"");
            const auto title = checked_label(layers().name(layer.id));
            if (!title.empty() && measure(title+u8"　"+name)<=px(276)) name=title+u8"　"+name;
            add(Row+i,name,18,48+39*i,288,true,on);
        }
        break;
    }
    default: {
        card(u8"",660,356);
        add(Back,page_ == Page::Help ? u8"閉じる" : u8"キャンセル",212,304,128);
        if (page_ == Page::Unsaved) {
            title_ = u8"未保存の変更があります";
            message_ = u8"閉じる前に SLPJ に保存しますか？\n非表示の層・選択・ロック・色と透明度の 16 bit 値を保ちます。\n編集履歴と AI の依頼・回答は保存されません。";
            if (layers().layer_count()-1 > psd_layer_limit(layers().width(),layers().height()))
                message_ += u8"\nこの原稿は PSD の枚数上限を超えています。";
            if (running()) message_ += u8"\n閉じると進行中の依頼を中止します。";
            add(SaveClose,u8"保存して閉じる",348,304,166,!ai_->preview_id() && !reading());
            add(Discard,u8"保存せず閉じる",522,304,120);
            if (ai_->preview_id()) message_ += u8"\n比較中です。原画に戻してから保存してください。";
        } else if (page_ == Page::Switch) {
            title_ = u8"原稿を切り替えますか？";
            message_ = u8"現在の原稿の未保存の変更、編集履歴、AI の下書きと結果は失われます。\n進行中の依頼は受け取りを中止します。\n";
            if (sharing_) message_ += u8"ローカル共有を解除し、確認待ちの提案を破棄します。\n";
            message_ += u8"\n保存する場合はキャンセルして Ctrl+S を押してください。";
            add(SwitchDocument,u8"保存せずに切り替える",350,304,292);
        } else if (page_ == Page::Export) {
            title_ = u8"レイヤー付き PSD を別名で書き出す";
            const auto count = layers().layer_count()-1;
            const auto limit = psd_layer_limit(layers().width(),layers().height());
            const bool metadata = fits_psd_metadata(layers());
            if (count > limit) {
                message_ = u8"描画層が "+number(count)+u8" 枚あります。\nこの寸法で PSD に書き出せる上限は "+
                           number(limit)+u8" 枚です。非表示の層も含みます。\n\nPNG では表示中の層を統合して保存できます。";
            } else if (!metadata) {
                message_ = u8"PSD の上限を超えるレイヤーがあります。\n層 ID は 32 bit、名前は UTF-16 で 255 単位までです。\n\nCtrl+S で原稿を SLPJ に保存できます。";
            } else message_ = u8"描画層 "+number(count)+
                u8" 枚を RGB 8 bit の通常レイヤーに変換します。\n非表示の層も含み、透明度と不透明度は8ビットになります。\n白い用紙・ロック・DPI・編集履歴は含みません。\n\n新しいファイルのみ作成できます。原稿は変更しません。";
            if (layers().has_color() && count<=limit && metadata)
                message_ += u8"\nロックや DPI のあるカラー原稿、丸めで消える画素や層は書き出せません。";
            add(WritePsd,u8"別名で書き出す",350,304,292,count<=limit && metadata);
        } else if (page_ == Page::Overwrite) {
            title_ = format_ == Format::Slpj ? u8"SLPJ の上書きを確認" : u8"PNG の上書きを確認";
            message_ = u8"このファイルを置き換えますか？\n"+pending_path_.u8string();
            add(Replace,u8"ファイルを置き換える",350,304,292);
        } else if (workbench_) {
            title_ = u8"Slopigment Studio　操作ガイド";
            message_ = u8"ブラシ B　消しゴム E　直前の濃度に戻す X　筆圧調整 P\n"
                u8"Space を押しながらドラッグで移動。ホイールで拡大・縮小。\n"
                u8"ナビゲーターの枠をドラッグで移動。全体表示で中央に戻ります。\n"
                u8"新規レイヤー Ctrl+Shift+N　目で表示、鍵で保護。用紙は固定です。\n"
                u8"太さ・濃度・手ぶれ補正・不透明度はドラッグ、または矢印で調整して Enter。\n"
                u8"元に戻す Ctrl+Z　やり直す Ctrl+Y / Ctrl+Shift+Z\n"
                u8"パネル Tab　メニュー F10　項目移動 F6 / Shift+F6　取消 Esc\n"
                u8"SLPJ 保存 Ctrl+S　別名保存 Ctrl+Shift+S　PNG・PSD は書き出し。\n"
                u8"カラー原稿の PNG は固定用紙を除いた透過画像です。\n"
                u8"Ctrl+O で SLPJ を再開。対応 PNG・PSD は閲覧後に原稿として開けます。\n"
                u8"同じ寸法なら原稿の単色層を重ねて別名保存できます。\n";
            if (!services_.images_only) message_ +=
                u8"F8 で自由相談。既定は文章のみ。例「視線の流れは自然ですか？」\n"
                u8"編集依頼は単色の加筆。選択層全体か「範囲指定」で原稿をドラッグ。\n"
                u8"画像は選択層の濃度を白地に変換します。下の層や層の不透明度は含みません。\n"
                u8"修正線・指摘点の範囲は選択層全体か中央。色の成分は送りません。\n"
                u8"入力中の F8 でモデル再読込。モデルと推論強度は押すたびに切替。\n"
                u8"Ctrl+Enter で送信内容の確認。編集依頼は単色線1本の提案です。\n"
                u8"宛先・範囲・利用枠・指示文と添付画像を確認し、同意した場合だけ送信。\n"
                u8"F8 で中止・結果確認。「提案へ」で比較してから「別層に採用」。\n"
                u8"講評は原稿に入りません。講評を隠して線だけを確認し、採用か却下を選びます。\n"
                u8"採用後は Ctrl+Z で元に戻せます。中止しても利用枠を消費する場合があります。\n"
                u8"端末で codex login 後、F8 で Codex App Server に接続します。\n"
                u8"依頼ごとに新しい会話を使います。失敗した依頼の自動再送はありません。\n";
            if (services_.generate) message_ +=
                u8"F8 の画像生成は端末内の模擬動作専用です。原稿や文章を外部へ送りません。\n"
                u8"依頼文を入力して Ctrl+Enter で確認。全文を読み「同意し実行」で図形を作ります。\n"
                u8"原稿全体か指定した矩形の中央に配置。市松模様は透過部分です。\n"
                u8"F8 で原画と配置後を比較し、新規レイヤーに追加するか却下します。\n"
                u8"採用後は Ctrl+Z で元に戻せます。";
#ifdef SLOPIGMENT_GENERATION_UI
            else message_ += u8"画像生成の模擬動作は --simulate-generation を付けて起動してください。";
#endif
#ifdef SLOPIGMENT_SHAREDSESSION
            if (!services_.images_only) message_ +=
                u8"\n「ファイル」→「Codex MCP」で閲覧を許可すると、F8 で相談できます。\n"
                u8"閲覧と提案を許可すると、ブラシ加筆・範囲修正・背景・全体作画も選べます。\n"
                u8"範囲修正は「範囲指定」で囲み「合成を添付」。参考画像は最大 3 枚です。\n"
                u8"送信は毎回同意が必要です。作画案の比較と採否は F8、切断は「Codex MCP」から。";
            message_ += u8"\n「ファイル」→「ローカル共有」で、この原稿に限り MCP・CLI に許可します。\n"
                u8"提案の比較・採用や切断は「ファイル」→「共有を確認・切断」から。";
#endif
        } else {
            title_ = u8"SlopigmentUI-S1　操作ガイド";
            message_ = u8"ブラシ B　消しゴム E　手のひら Space　拡大縮小 ホイール\n"
                u8"元に戻す Ctrl+Z　やり直す Ctrl+Y / Ctrl+Shift+Z\n"
                u8"新規レイヤー Ctrl+Shift+N　目で表示、鍵で保護。％をドラッグで調整\n"
                u8"筆圧調整 P　パネル Tab　ドット表示 F6　メニュー F10\n"
                u8"項目移動 矢印　決定 Enter　戻る Esc　SLPJ 保存 Ctrl+S\n"
                u8"SLPJ 別名保存 Ctrl+Shift+S　PNG・PSD は「ファイル」から書き出し。\n"
                u8"Ctrl+O で SLPJ を再開。対応 PNG・PSD は閲覧後に原稿として開けます。\n"
                u8"F8 で自由相談。既定は文章のみ。例「視線の流れは自然ですか？」\n"
                u8"モデルと強度は押すたびに切替。候補の再読込は「AI 相談」から。\n"
                u8"修正線・指摘点には選択層全体か中央の単色画像を添付します。\n"
                u8"Ctrl+Enter で確認。宛先・範囲・利用枠を読み、同意した場合だけ送信。\n"
                u8"F8 で中止や結果確認。「提案へ」で比較し、「別層に採用」で反映。\n"
                u8"却下は「講評表示」から。採用後の取消は Ctrl+Z。";
        }
        lines_ = wrap(message_,body_.width);
        // A confirmation is meaningful only if the reviewed information
        // (including a chosen file name) can actually be displayed.
        if (lines_.empty()) {
            lines_.push_back({u8"内容を表示できないため、操作を取り消してください。",body_.width});
            for (auto& b : items_) b.action.enabled = b.action.id == Back;
        }
        pagination(int(lines_.size()), std::max(1,body_.height/line_height()),304);
        break;
    }
    }
    std::vector<surface::Action> actions;
    for (const auto& b : items_) actions.push_back(b.action);
    if (!overlay_.open(std::move(actions),focus_)) { dismiss(); return; }
    redraw();
}

void App::draw_overlay(List& list) {
    const auto px = [&](int x) { return layout_.px(x); };
    fill(list,offset(card_,px(4)),muted);
    fill(list,card_,white);
    fill(list,{card_.x,card_.y,card_.width,px(36)},ink);
    label(list,{card_.x,card_.y,card_.width,px(36)},title_,white);
    outline(list,card_,ink);
    for (const auto& b : items_) button(list,b,true);
    if (page_ == Page::Layers)
        label(list,{card_.x+px(326),card_.y+px(242),px(276),px(36)},u8"白い用紙　固定",muted);
    if (!message_.empty()) {
        for (int i=0; i<rows_ && page_index_*rows_+i<int(lines_.size()); ++i) {
            const auto& line = lines_[page_index_*rows_+i];
            label(list,{body_.x,body_.y+i*line_height(),line.width,line_height()},line.text);
        }
    }
    if (page_ == Page::Sharing || page_ == Page::Mcp) share_card_seen_ = true;
}
} // namespace slopigment::studio::gui
