// SPDX-License-Identifier: Apache-2.0
#include "product/gui/draw.hpp"
#include "product/gui/export.hpp"

namespace slopigment::studio::gui {
bool App::can_apply_ink() const {
    const auto layer = selected();
    const int w = layers().width(), h = layers().height();
    if (!opened_->writable() || opened_->width()!=w || opened_->height()!=h ||
        !layer.visible || !layer.opacity || doc().layer_pixels(layer.id).is_color() ||
        !layers().canvas(layer.id).tile_count()) return false;
    if (!opened_->psd) return true;
    if (!page_index_) return false;
    const auto& dest = opened_->psd->layers()[page_index_-1];
    return !dest.x && !dest.y && dest.width==w && dest.height==h;
}

// Only a copy is changed. Capture one sparse canvas on its owner thread.
// Conversion, normal blending and PSD re-encoding run on detached storage.
void App::apply_ink() {
    if (reading()) return;
    inspection_note_.clear();
    if (opened_->original) {
        opened_ = opened_->original;
        rebuild();
        return;
    }
    if (!can_apply_ink()) return;
    const auto layer = selected();
    read_stop_ = std::stop_source{};
    try {
        read_ = std::async(std::launch::async,[source=opened_,index=page_index_,layer,
                canvas=layers().canvas(layer.id),stop=read_stop_.get_token()]() -> std::shared_ptr<const Opened> {
            auto copy = std::make_shared<Opened>();
            copy->original = source;
            copy->ink = layer.id;
            std::vector<psd::Rgba8> rgba;
            if (source->psd) {
                const auto& dest = source->psd->layers()[index-1];
                copy->destination = dest.id;
                rgba = dest.pixels;
            } else copy->png = source->png;
            const int w = source->width(), h = source->height();
            for (int y=0; y<h; ++y) {
                if (stop.stop_requested()) return {};
                for (int x=0; x<w; ++x) {
                    const auto a = std::uint16_t((canvas.alpha(x,y)*std::uint32_t(layer.opacity)+32767)/65535);
                    if (!a) continue;
                    const auto i = std::size_t(y)*w+x;
                    if (source->psd) {
                        auto& p = rgba[i];
                        const auto bg = color::from_srgb8({p.r,p.g,p.b,p.a});
                        const auto out = color::to_srgb8(color::source_over({0,0,0,a},bg));
                        if (!out.a) continue; // preserve hidden RGB if the addition rounded away
                        const psd::Rgba8 next{out.r,out.g,out.b,out.a};
                        copy->changed += p != next;
                        p = next;
                    } else {
                        auto& p = copy->png.gray[i];
                        const auto next = color::source_over({0,0,0,a},{p,p,p,65535}).r;
                        copy->changed += p != next;
                        p = next;
                    }
                }
            }
            if (source->psd && copy->changed) {
                const auto data = psd::replace_layer_pixels(*source->psd,copy->destination,rgba);
                copy->psd = psd::read_psd(data,{},stop);
                if (!copy->writable() || copy->psd->layers().size()!=source->psd->layers().size() ||
                    copy->psd->layers()[index-1].pixels!=rgba) return {};
            }
            return copy;
        });
        show(Page::Reading,page_index_);
    } catch (const std::exception&) { save_failed(u8"重ね合わせのための容量が不足しています"); }
}

// A separate surface for decoded bytes. Moving between layers never selects,
// unlocks or makes a layer visible in the live document.
void App::rebuild_inspection() {
    const auto& file = *opened_;
    const auto stack = file.psd ? file.psd->layers() : std::span<const psd::DecodedLayer>{};
    page_count_ = int(stack.size()) + 1;
    const auto* layer = page_index_ ? &stack[page_index_-1] : nullptr;
    const auto px = [&](int v) { return layout_.px(v); };
    card_ = layout_.client;
    const int w = card_.width, h = card_.height;
    auto add = [&](Id id, View name, int x, int width, bool enabled = true) {
        items_.push_back({{id,{x,h-px(52),px(width),px(36)},enabled},Text(name)});
    };
    add(Back,u8"原稿に戻る　Esc",px(12),132);
    if (!stack.empty()) {
        add(Previous,u8"前へ",px(150),66,page_index_ > 0);
        add(Next,u8"次へ",px(222),66,page_index_+1 < page_count_);
    }
    add(ApplyInk,file.original ? u8"重ねる前に戻す" : u8"選択層を重ねる",px(294),136,
        file.original || can_apply_ink());
    add(ImportFile,u8"原稿として開く",px(436),148,file.editable);
    add(SaveCopy,u8"別名で保存して戻る",w-px(204),192,file.writable());
    title_ = (file.psd ? u8"PSD　" : u8"PNG　")+number(file.width())+u8" × "+number(file.height())+
             u8" px　　原稿とは別に表示";
    if (file.psd) title_ += u8"　　"+number(stack.size())+u8" 層";
    message_ = file.psd ? u8"統合プレビュー" : u8"グレースケール";
    if (layer) {
        const auto name = checked_label(bytes(layer->name));
        message_ = number(page_index_)+u8" / "+number(stack.size())+u8"　ID "+number(layer->id)+
            (layer->visible ? u8"　表示" : u8"　非表示")+u8"　不透明度 "+number(layer->opacity)+
            u8" / 255　　"+(name.empty() ? u8"名称を表示できません" : name);
    }

    // Show local straight pixels on a checkerboard, including hidden layers.
    // The stored composite is already matted. Never matte it twice.
    const int sw = layer ? layer->width : file.width(), sh = layer ? layer->height : file.height();
    const int max_w = std::clamp(w-px(32),1,1920), max_h = std::clamp(h-px(180),1,1080);
    inspection_ = {};
    if (sw <= 0 || sh <= 0) return;
    const int dw = std::clamp(sw*max_h/sh,1,max_w), dh = std::clamp(sh*max_w/sw,1,max_h);
    inspection_pixels_.resize(std::size_t(dw)*dh);
    for (int y=0; y<dh; ++y) for (int x=0; x<dw; ++x) {
        const auto i = std::size_t(y*sh/dh)*sw + x*sw/dw;
        auto& dst = inspection_pixels_[std::size_t(y)*dw+x];
        if (!file.psd) dst = ((file.png.gray[i]+128u)/257)*0x10101u;
        else {
            const auto c = layer ? layer->pixels[i] : file.psd->preview()[i];
            const unsigned alpha = layer ? c.a : 255;
            const unsigned bg = ((x/10+y/10)&1) ? 210 : 245;
            const auto blend = [&](unsigned v) { return (v*alpha+bg*(255-alpha)+127)/255; };
            dst = (blend(c.r)<<16) | (blend(c.g)<<8) | blend(c.b);
        }
    }
    inspection_ = {{(w-dw)/2,(h-dh-px(12))/2,dw,dh},inspection_pixels_};
}

void App::draw_inspection(Frame& frame) const {
    const auto px = [&](int v) { return layout_.px(v); };
    const auto w = card_.width, h = card_.height;
    fill(frame.background,card_,pale);
    if (inspection_.bounds.visible()) frame.images.push_back(inspection_);
    auto& list = frame.foreground;
    fill(list,{0,0,w,px(38)},ink);
    label(list,{0,0,w,px(38)},title_,white);
    label(list,{px(12),px(40),w-px(24),px(30)},message_);
    const bool can_save = opened_->writable();
    Text note;
    if (!inspection_note_.empty()) note = inspection_note_;
    else if (!can_save) {
        const auto warnings = opened_->psd->warnings();
        note = u8"閲覧専用　";
        if (warnings.empty()) note += u8"編集可能な層がありません";
        else note += Text(warnings.front().message())+u8"　警告 "+number(warnings.size())+u8" 件";
    }
    else if (opened_->original) {
        note = u8"原稿の層 "+number(opened_->ink)+(opened_->psd ? u8" → PSD 層 "+number(opened_->destination) : u8" → PNG")+
               u8"　変更 "+number(opened_->changed)+u8" 画素　別名で保存するまで反映されません";
    } else if (!opened_->editable) note = u8"この画像は単色原稿への取り込みに対応していません。元のファイルは変更しません。";
    else if (can_apply_ink()) note = u8"原稿の選択層 "+number(layers().selected_id())+
            (opened_->psd ? u8" を表示中の PSD 層だけに重ねて確認できます" : u8" を重ねて確認できます。保存は 16 bit グレー画素のみ");
    else if (opened_->psd && !page_index_) note = u8"次へ進むと各層を確認できます。元のファイルは変更しません。";
    else note = u8"重ね合わせには同寸の画像と、描画済みで表示中の選択層が必要です。";
    label(list,{0,h-px(90),w,px(30)},note,can_save && (inspection_note_.empty() || saving()) ? muted : warning);
    for (const auto& b : items_) button(list,b,true);
}
} // namespace slopigment::studio::gui
