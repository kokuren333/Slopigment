// SPDX-License-Identifier: Apache-2.0
#include "product/generation/authoring/model.hpp"
#include "product/generation/livepaint/ink.hpp"
#include "product/gui/draw.hpp"
#include <algorithm>
#include <chrono>
#include <utility>

namespace slopigment::studio::authoring {
Text mode_name(Mode mode) {
    switch (mode) {
    case Mode::Paint: return u8"ブラシ加筆";
    case Mode::Retouch: return u8"範囲修正";
    case Mode::Background: return u8"背景";
    case Mode::Canvas: return u8"全体作画";
    }
    return {};
}

Text layer_order(Mode mode) {
    return mode==Mode::Background ? u8"用紙のすぐ上・既存の全レイヤーの下" : u8"最上段・既存の全レイヤーの上";
}

namespace {
using gui::number;
using surface::Rect;
Text dimensions(int w,int h) { return number(w)+u8"×"+number(h)+u8" px"; }
Text location(Bounds b) {
    return u8"左 "+number(b.left)+u8"　上 "+number(b.top)+u8"　"+dimensions(b.right-b.left,b.bottom-b.top);
}
Rect fit_box(Rect slot,int width,int height,int limit) {
    const int w=std::min(slot.width,limit), h=std::min(slot.height,limit);
    const int dw=std::max(1,std::min(w,h*width/height));
    const int dh=std::max(1,std::min(h,w*height/width));
    return {slot.x+(slot.width-dw)/2,slot.y+(slot.height-dh)/2,dw,dh};
}

// Display the decoded RGBA on a checkerboard. The checker is never sent.
Preview sample(const RgbaImage& image, Rect slot, int limit, Text caption) {
    const auto box=fit_box(slot,image.width,image.height,limit);
    Preview result{box,{},std::move(caption)};
    result.pixels.reserve(std::size_t(box.width)*box.height);
    for (int y=0;y<box.height;++y) for (int x=0;x<box.width;++x) {
        const int u=x*image.width/box.width,v=y*image.height/box.height;
        const auto* p=image.rgba.data()+(std::size_t(v)*image.width+u)*4;
        const auto g=std::uint8_t((x/6+y/6)%2 ? 216 : 242);
        const auto flat=color::source_over(color::from_srgb8({p[0],p[1],p[2],p[3]}),
                                           color::from_srgb8({g,g,g,255}));
        result.pixels.push_back(livepaint::display_rgb(flat,false));
    }
    return result;
}

struct Average {
    std::uint64_t r{},g{},b{},n{};
    void add(std::uint32_t rgb) { r+=rgb>>16; g+=(rgb>>8)&255; b+=rgb&255; ++n; }
    std::uint32_t rgb() const {
        return std::uint32_t((((r+n/2)/n)<<16)|(((g+n/2)/n)<<8)|((b+n/2)/n));
    }
};
} // namespace

// Use every source pixel when reducing a large region, including fine strokes.
// The work is split across idle turns of the modal comparison. A partially
// assembled pair never authorizes acceptance.
bool State::compare(const core::Document& doc) {
    using namespace std::chrono;
    const auto& proposal=*flow.preview();
    const auto& image=proposal.layer.image;
    const auto box=images.front().bounds;
    const auto until=steady_clock::now()+milliseconds(6);
    const auto gray=!generation::has_color(doc);
    while (offset<images.front().pixels.size()) {
        const int i=int(offset%box.width), j=int(offset/box.width);
        const int x0=i*image.width/box.width, y0=j*image.height/box.height;
        const int x1=std::max(x0+1,(i+1)*image.width/box.width);
        const int y1=std::max(y0+1,(j+1)*image.height/box.height);
        Average before,after;
        for (int v=y0;v<y1;++v) for (int u=x0;u<x1;++u) {
            const int x=proposal.layer.x+u,y=proposal.layer.y+v;
            const auto old=generation::composite(doc,x,y);
            const auto next=backend.preview_pixel(doc,proposal,x,y);
            const auto* p=image.rgba.data()+4*(std::size_t(v)*image.width+u);
            const bool ink=!p[3] || (!p[0] && !p[1] && !p[2]);
            before.add(livepaint::display_rgb(old,gray || livepaint::ink_only(doc,old,x,y)));
            after.add(livepaint::display_rgb(next,ink && (gray || livepaint::ink_only(doc,next,x,y))));
        }
        images[0].pixels[offset]=before.rgb();
        images[1].pixels[offset]=after.rgb();
        ++offset;
        if (offset%64==0 && steady_clock::now()>=until) return false;
    }
    return true;
}
} // namespace slopigment::studio::authoring

namespace slopigment::studio::gui {
using namespace authoring;

void App::draw_references() {
    if (!creation_) return;
    for (std::size_t i=0;i<creation_->references.size();++i) {
        const auto button=bounds(assistant_id(aw::Command(Id(aw::Command::Remove1)+i)));
        if (!button.visible()) continue;
        const auto slot=inset({button.x,button.y,button.height,button.height},2);
        const auto thumb=sample(creation_->references[i].small,slot,32,{});
        const auto box=thumb.bounds;
        for (int y=0;y<box.height;++y) for (int x=0;x<box.width;++x)
            fill(ai_commands_,{box.x+x,box.y+y,1,1},thumb.pixels[std::size_t(y)*box.width+x]);
        outline(ai_commands_,inset(box,-1),sky);
    }
}

void App::rebuild_creation() {
    auto& state=*creation_;
    state.displayed=state.comparing=false;
    state.images.clear();
    lines_.clear();
    card_=layout_.client;
    const int w=card_.width,h=card_.height;
    const auto px=[&](int n){ return layout_.px(n); };
    const auto add=[&](Id id,View caption,int x,int width,bool enabled=true) {
        items_.push_back({{id,{x,h-px(56),px(width),px(36)},enabled},Text(caption)});
    };
    add(Back,page_==Page::Consent ? u8"下書きに戻る" : u8"原稿に戻る",px(24),150);
    title_=u8"Codex MCP　作画";
    if (page_==Page::Running) {
        title_+=u8"中";
        message_=u8"依頼中です。原稿に戻って描画できます。原稿の変更で提案は失効します。";
        add(control(C::Cancel),u8"中止",w-px(184),160);
        return;
    }
    if (state.collecting) {
        message_=u8"送信する合成画像を準備中です。まだ送信していません。";
        return;
    }
    const bool review=page_==Page::Results;
    if (review) add(ShareReject,u8"却下",w-px(370),120);
    if (w<px(720) || h<px(390) || state.scope!=creation_scope()) {
        message_=u8"画面サイズと原稿の状態を確認してください。";
        return;
    }
    try {
        if (review) {
            const auto& p=*state.flow.preview();
            title_=mode_name(p.mode)+u8"　原稿と比較　｜　"+layer_order(p.mode)+u8"に新規 1 層";
            message_=location(p.region)+u8"　　採用後も接続を継続　Ctrl+Z で取消";
            for (int i=0;i<2;++i) {
                const Rect slot{i*(w/2)+px(18),px(122),w/2-px(36),h-px(200)};
                const auto box=fit_box(slot,p.layer.image.width,p.layer.image.height,640);
                state.images.push_back({box,std::vector<std::uint32_t>(std::size_t(box.width)*box.height),
                                        i ? u8"採用後の見え方" : u8"現在の原稿"});
            }
            state.offset=0;
            state.comparing=!state.compare(doc());
            add(ShareAccept,u8"新しい層に採用",w-px(230),206,!state.comparing);
        } else {
            const auto& job=*state.flow.confirmation();
            const auto& r=job.request;
            const auto& offer=*ai_->offer();
            title_=u8"送信内容の確認　｜　"+mode_name(job.mode);
            const int count=int(job.references.size())+int(job.context.has_value());
            const int band=count ? std::min(px(212),h/3) : 0;
            const auto image=[&](const RgbaImage& small,const RgbaImage& full,Text name) {
                const int col=int(state.images.size()), cell=(w-px(40))/count;
                const Rect slot{px(24)+col*cell,px(54),cell-px(8),band-px(38)};
                state.images.push_back(sample(small,slot,thumbnail_side,
                    name+u8"　"+dimensions(full.width,full.height)));
            };
            if (job.context) image(state.context_thumb,*job.context,u8"原稿");
            for (std::size_t i=0;i<job.references.size();++i)
                image(state.references.at(i).small,job.references[i],u8"参考 "+number(i+1));
            body_={px(32),px(54)+band,w-px(64),h-px(132)-band};
            Text info=u8"送信先　OpenAI（Codex App Server）　利用枠を消費し、費用が発生する場合があります。\n";
            info+=u8"方法　"+mode_name(job.mode)+(job.mode==Mode::Paint ?
                u8"（ブラシの筆跡・透過）" : u8"（画像生成）");
            info+=u8"　　モデル　"+utf8(offer.name)+u8" ("+utf8(r.model)+u8")　推論強度　"+utf8(r.effort)+u8"\n";
            if (!offer.usage_detail.empty()) info+=utf8(offer.usage_detail)+u8"\n";
            info+=u8"文書 "+number(r.target.document)+u8"　版 "+number(r.target.revision)+
                  u8"　選択層 "+number(r.target.layer)+u8"　　"+(ai_->rectangle() ? u8"指定矩形　" : u8"原稿全体　")+
                  location(r.region)+u8"\n採用時　"+layer_order(job.mode)+u8"に新規 1 層。採用後も接続を継続します。\n";
            info+=job.context ? u8"原稿画像　上記範囲の可視層を白紙に合成" : u8"原稿画像　送信なし";
            info+=u8"　　参考画像 "+number(job.references.size())+u8" 枚　画像は縮小表示。送信は元の画素です。\n";
            info+=u8"この 1 回の作画指示・範囲・添付画像と以下の依頼文を送信します。";
            lines_=wrap(info,body_.width);
            auto prompt=wrap(utf8(r.prompt),body_.width);
            if (lines_.empty() || prompt.empty()) throw Error{};
            lines_.insert(lines_.end(),prompt.begin(),prompt.end());
            rows_=body_.height/line_height();
            if (rows_<=0 || std::ranges::any_of(lines_,[&](const auto& line){
                return measure(line.text)>body_.width;
            })) throw Error{};
            page_count_=(int(lines_.size())+rows_-1)/rows_;
            page_index_=std::clamp(page_index_,0,page_count_-1);
            title_+=u8"　"+number(page_index_+1)+u8" / "+number(page_count_);
            if (page_count_>1) {
                add(Previous,u8"前へ",px(192),100,page_index_>0);
                add(Next,u8"次へ",px(304),100,page_index_+1<page_count_);
            }
            add(SendNow,u8"同意し送信",w-px(226),202,page_index_+1==page_count_);
        }
        if (measure(title_)>w-px(24) || measure(message_)>w-px(24)) throw Error{};
        for (const auto& item:items_) if (measure(item.label)>item.action.bounds.width-4) throw Error{};
        for (const auto& image:state.images)
            if (measure(image.caption)>w/int(state.images.size())-px(12)) throw Error{};
    } catch (...) {
        state.images.clear();
        state.comparing=false;
        lines_.clear();
        std::erase_if(items_,[](const auto& b){ return b.action.id!=Back && b.action.id!=ShareReject; });
        title_=u8"作画　表示を確認できません";
        message_=u8"画面を広げるか、範囲や画像を確認してやり直してください。";
    }
}

void App::draw_creation(Frame& frame) {
    auto& state=*creation_;
    const auto px=[&](int n){ return layout_.px(n); };
    const int w=card_.width;
    auto& list=frame.foreground;
    fill(frame.background,card_,pale);
    fill(list,{0,0,w,px(40)},ink);
    label(list,{0,0,w,px(40)},title_,white);
    if (!message_.empty()) label(list,{0,px(48),w,px(30)},
        state.comparing ? u8"比較画像を準備しています。" : View(message_));
    if (!state.comparing) {
        const int count=int(state.images.size());
        for (int i=0;i<count;++i) {
            const auto& im=state.images[i];
            const int y=page_==Page::Results ? px(84) : body_.y-px(34);
            label(list,{i*w/count,y,w/count,px(28)},im.caption,i ? blue : muted);
            outline(list,inset(im.bounds,-1),sky);
            frame.images.push_back({im.bounds,im.pixels});
        }
    }
    for (const auto& b:items_) button(list,b,true);
    if (!lines_.empty()) {
        fill(list,inset(body_,-px(6)),white);
        frame.left_from=list.size();
        frame.left_px=layout_.font;
        for (int i=0;i<rows_ && page_index_*rows_+i<int(lines_.size());++i) {
            const auto& line=lines_[page_index_*rows_+i];
            label(list,{body_.x,body_.y+i*line_height(),body_.width,line_height()},line.text);
        }
    }
    if (!window_visible_ || state.comparing || state.scope!=creation_scope()) return;
    if (page_==Page::Consent && !lines_.empty()) state.displayed=true;
    if (page_==Page::Results && frame.images.size()==2) {
        state.flow.displayed(state.scope);
        state.displayed=true;
    }
}
} // namespace slopigment::studio::gui
