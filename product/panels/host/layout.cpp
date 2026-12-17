// SPDX-License-Identifier: Apache-2.0
#include "product/panels/host/host.hpp"
#include "modules/docking/module.hpp"
#include "product/workbench/detail.hpp"
#include "tools/assistant/json.hpp"
#include <algorithm>
#include <utility>

namespace slopigment::studio::dockui {
namespace {
using gui::Text;
using surface::Op;
using workbench::bottom;
using workbench::centered;
using workbench::inset;
using workbench::number;
using workbench::right;
using workbench::side;
using workbench::slice;
constexpr workbench::Palette colors;
constexpr int reserve=420, divider=docking::splitter_dip;
constexpr gui::View short_names[]{u8"ブラシ",u8"色",u8"レイヤー",u8"選択",u8"ドット",u8"コマ割り",u8"時間軸"};

// Only the clip is trusted. An off-client draw or hit may extend past int.
Rect clipped(Rect r, Rect clip) {
    if (!r.visible() || !clip.visible()) return {};
    const int x=std::max(clip.x,r.x), y=std::max(clip.y,r.y);
    const auto w=std::min<std::int64_t>(right(clip),std::int64_t(r.x)+r.width)-x;
    const auto h=std::min<std::int64_t>(bottom(clip),std::int64_t(r.y)+r.height)-y;
    return w>0 && h>0 ? Rect{x,y,int(w),int(h)} : Rect{};
}

bool readable(gui::View value) {
    return !value.empty() && value.size()<=2048 && value.find_first_of(u8"\0\r\n",0,3)==value.npos &&
           assistant::valid_utf8(gui::bytes(value));
}
} // namespace

int Host::width_limit() const {
    const auto v=layout_.viewport;
    return std::min(max_width,v.width*96/v.dpi-reserve-divider);
}

void Host::resize(desktop::Viewport v) {
    if (v.width<=0 || v.height<=0 || workspace_.inking()) return;
    capture_lost();
    v.width=std::min(v.width,32768);
    v.height=std::min(v.height,32768);
    v.dpi=std::clamp(v.dpi,48,768);
    auto& l=layout_;
    l={};
    l.viewport=v;
    l.client={0,0,v.width,v.height};
    const auto px=[&](int n){return l.px(n);};
    auto work=v;
    if (state_.open) {
        l.exclusive=width_limit()<min_width;
        if (l.exclusive) focused_=true;
        const int width=l.exclusive ? v.width : px(std::min(state_.width_dip,width_limit()));
        const int grip=l.exclusive ? 0 : px(divider);
        l.strip={v.width-width-grip,0,width+grip,v.height};
        if (!l.exclusive) {
            work.width=l.strip.x;
            l.grip=side(l.strip,0,grip);
        }
        const int rows=tabs_.empty() ? 0 : tabs_.size()>4 ? 2 : 1;
        // Compact clients keep the close target on the same lower edge as
        // the opener. The command bar never takes a hit from the feature.
        const int top=l.exclusive ? 0 : px(38);
        const int bottom_bar=l.exclusive ? px(40) : 0;
        const int y=std::min(v.height,top+rows*px(32));
        l.body={v.width-width,y,width,std::max(0,v.height-y-px(28)-bottom_bar)};
    } else if (v.dpi>=72 && v.width>=px(872) && v.height>=px(576)) {
        // The extent of the wordmark (and hence Help) depends on the
        // platform font. Reserve the document metadata at the far right.
        if (workspace_.layout().viewport!=work) workspace_.resize(work);
        const auto help=workspace_.bounds(gui::HelpMenu);
        const int end=v.width-px(262);
        const int width=std::min(px(204),end-right(help)-px(8));
        if (help.visible() && width>=px(130))
            l.strip=l.opener={end-width,0,width,help.height};
    }
    if (!state_.open && !l.opener.visible()) {
        // A paper-only workbench has no menu. Give the opener its own row
        // outside the input surface instead of floating it over the drawing.
        const int h=std::min(px(40),v.height);
        l.strip={0,v.height-h,v.width,h};
        const int width=std::min(v.width,px(222));
        l.opener={v.width-width,v.height-h,width,h};
        work.height=std::max(1,v.height-h);
    }
    if (workspace_.layout().viewport!=work) workspace_.resize(work);
    full_=true;
    sync_tools();
    rebuild();
}

void Host::draw_panel(Context& ctx) {
    const Rect body=layout_.body;
    if (!body.visible()) return;
    auto& panel=*catalog_[state_.active];
    if (!panel.supports_pixels(ctx)) {
        // rebuild() already cleared hits for the previous revision. Keep
        // color tools, the timeline and compatible custom panels available.
        message_=u8"カラー層のプレビューは未対応です";
        const auto em=layout_.px(13);
        if (body.width>=em*15 && body.height>=em*4) {
            const auto line=centered(body,em*15,em);
            paint_.push_back({Op::Text,line,colors.soft,
                state_.active==Kind::Layers ? u8"層の操作は原稿のレイヤー欄で" : u8"単色層を選択してください"});
        }
        return;
    }
    auto view=panel.render(ctx,tools_,body,layout_.viewport.dpi);
    for (auto& d:view.paint) {
        auto b=clipped(d.bounds,body);
        if (!b.visible()) continue;
        if (d.op==Op::Text) {
            if (!readable(d.text)) continue;
            // App's measured run uses the rectangle height as the em. A
            // feature can also return a full button as its text container.
            b=centered(b,b.width,std::min(b.height,layout_.px(14)));
        }
        d.bounds=b;
        d.rgb&=0xffffff;
        paint_.push_back(std::move(d));
    }
    // Ambiguous IDs cannot be safely invoked by keyboard or by name.
    std::map<Id,int> ids;
    for (const auto& c:view.controls) ++ids[c.hit.id];
    for (auto& c:view.controls) {
        auto b=clipped(c.hit.bounds,body);
        if (!b.visible() || !c.hit.id || ids.at(c.hit.id)!=1 || !readable(c.label) ||
            c.operation.empty() || c.operation.find_first_of("\0\r\n",0,3)!=c.operation.npos ||
            !assistant::valid_utf8(c.operation)) continue;
        const auto key=std::pair{state_.active,c.hit.id};
        const auto entry=keys_.try_emplace(key,FirstControl+static_cast<Id>(keys_.size())).first;
        items_.push_back({{entry->second,b,c.hit.enabled},std::move(c.label),
                          std::move(c.operation),c.selected,c.hit.id});
    }
}

void Host::rebuild() {
    auto ctx=context();
    rendered_=ctx.target;
    rendered_busy_=ctx.busy;
    density_=workspace_.density();
    pressure_=workspace_.pressure_enabled();
    ++epoch_;
    dirty_=true;
    paint_.clear();
    items_.clear();
    const auto& l=layout_;
    const auto px=[&](int n){return l.px(n);};
    const auto draw=[&](Rect r,std::uint32_t rgb,Op op=Op::Fill) {
        const auto b=clipped(r,l.strip);
        if (b.visible()) paint_.push_back({op,b,rgb});
    };
    const auto text=[&](Rect r,gui::View value,std::uint32_t rgb,int dip=13,bool left=false) {
        const int em=px(dip);
        const auto box=clipped(r,l.strip);
        if (box.height<em || !box.visible() || !readable(value)) return false;
        int width=measure_ ? measure_(value,em) : 0;
        if (width<=0) {
            int units=0;
            for (auto c:value) if ((c&192)!=128) units+=c<128 ? 6 : 10;
            width=(units*em+9)/10;
        }
        if (width>box.width) return false;
        Rect b=centered(box,width,em);
        if (left) b.x=box.x;
        paint_.push_back({Op::Text,b,rgb,Text(value)});
        return true;
    };
    const auto add=[&](Id id,Rect r,gui::View label,std::string op,bool selected=false) {
        if (auto b=clipped(r,l.strip); b.visible())
            items_.push_back({{id,b,true},Text(label),std::move(op),selected});
    };
    const auto& c=colors;
    const auto current=state_.active;
    const auto title=[&](Kind k) {
        const auto value=catalog_[k]->title();
        return readable(value) ? value : Text(short_names[static_cast<std::size_t>(k)]);
    };
    if (!state_.open) {
        draw(l.strip,c.menu);
        auto r=l.opener;
        auto label=Text(u8"制作パネル");
        if (current!=Kind::None) label+=u8" "+title(current);
        add(Open,r,label+u8"を開く　Ctrl+D","dock.open");
        draw(r,c.context);
        draw(slice(r,r.height-std::max(1,px(2)),std::max(1,px(2))),c.accent);
        const auto icon=centered(side(r,px(5),px(22)),px(16),px(13));
        draw(icon,c.accent,Op::Outline);
        draw(side(inset(icon,px(2)),icon.width-2*px(2)-px(4),px(4)),c.accent);
        const auto caption=side(r,px(26),r.width-px(30));
        if (!text(caption,label+u8" Ctrl+D",c.ink,12)) {
            const Text compact=current==Kind::None ? u8"パネル Ctrl+D" :
                u8"パネル "+Text(short_names[static_cast<std::size_t>(current)]);
            if (!text(caption,compact,c.ink,12)) text(caption,u8"制作パネル",c.ink,12);
        }
        if (r.x>l.strip.x+px(90)) {
            const auto hint=side(l.strip,px(12),r.x-l.strip.x-px(18));
            if (!text(hint,u8"B ブラシ　E 消しゴム　Space 移動",c.soft,12,true))
                text(hint,u8"B ブラシ",c.soft,12,true);
        }
        return;
    }

    draw(l.strip,c.panel);
    const auto area=side(l.strip,l.grip.width,l.strip.width-l.grip.width);
    const int bar_height=l.exclusive ? px(40) : px(38);
    const auto header=slice(area,l.exclusive ? area.height-bar_height : 0,bar_height);
    draw(header,c.menu);
    const int close_w=std::min(header.width,px(78));
    const auto close=side(header,header.width-close_w,close_w);
    const auto reset=side(header,header.width-close_w-px(68),px(68));
    const auto name=side(header,px(10),reset.x-header.x-px(12));
    text(name,u8"制作パネル",c.ink,13,true);
    const auto divider_line=[&](Rect b) {
        draw({b.x,b.y+px(9),std::max(1,px(1)),b.height-2*px(9)},c.rule);
    };
    divider_line(reset);
    text(reset,u8"既定配置",c.soft,12);
    divider_line(close);
    if (!text(close,u8"閉じる Esc",c.accent,12)) text(close,u8"閉じる",c.accent,12);
    if (l.grip.visible()) {
        draw(l.grip,c.edge);
        draw(centered(l.grip,std::max(1,px(2)),px(48)),c.track);
    }

    const int count=static_cast<int>(tabs_.size());
    const int first_row=count>4 ? (count+1)/2 : count;
    for (int i=0;i<count;++i) {
        const Kind k=tabs_[static_cast<std::size_t>(i)];
        const bool selected=k==current;
        const int columns=i<first_row ? first_row : count-first_row;
        const int col=i%first_row;
        const int x=area.width*col/columns;
        const auto row=slice(area,(l.exclusive ? 0 : header.height)+i/first_row*px(32),px(32));
        const auto b=side(row,x,area.width*(col+1)/columns-x);
        auto label=title(k);
        add(tab(k),b,label,"dock.select",selected);
        draw(b,selected ? c.chosen : c.context);
        if (selected) draw(slice(b,b.height-px(2),px(2)),c.accent);
        if (!text(inset(b,px(2)),label,selected ? c.accent : c.soft,12))
            text(b,short_names[static_cast<std::size_t>(k)],selected ? c.accent : c.soft,12);
    }
    if (current!=Kind::None) {
        draw_panel(ctx);
    } else {
        const auto card=side(l.body,px(16),l.body.width-2*px(16));
        text(slice(card,px(20),px(26)),u8"追加パネルは未登録です",c.ink,14,true);
        text(slice(card,px(48),px(24)),u8"閉じると原稿に戻ります",c.soft,12,true);
        draw(slice(card,px(88),std::max(1,px(1))),c.rule);
        text(slice(card,px(100),px(26)),u8"現在の原稿",c.accent,12,true);
        const auto type=generation::has_color(session_.document()) ? u8"　RGBA 16 bit" : u8"　単色 16 bit";
        text(slice(card,px(130),px(24)),u8"レイヤー "+number(ctx.target.layer)+type,c.ink,13,true);
        text(slice(card,px(154),px(24)),u8"ブラシ半径 "+number(diameter_/2)+u8" px　濃度 "+
             number(density_)+u8"%",c.soft,12,true);
        text(slice(card,px(200),px(24)),u8"Ctrl+Shift+D　既定配置",c.soft,12,true);
    }
    const auto footer=slice(area,area.height-(l.exclusive ? header.height : 0)-px(28),px(28));
    draw(footer,c.menu);
    const auto hint=inset(footer,px(4));
    if (message_.empty() || !text(hint,message_,c.ink,12)) {
        if (current==Kind::None) text(hint,u8"Ctrl+D　制作パネルの開閉",c.soft,12);
        else if ((current==Kind::Color || current==Kind::Brush) && !tools_.foreground.a)
            text(hint,u8"前景色は透明です",c.soft,12);
        else if ((current==Kind::Color || current==Kind::Brush) && !tools_.deposit)
            text(hint,u8"塗布量が 0% です",c.soft,12);
        else if (current==Kind::Color) text(hint,u8"選択色で原稿に描画",c.soft,12);
        else if (current==Kind::Brush && tools_.wet)
            text(hint,tools_.pickup ? u8"混色は選択層の色を拾います" : u8"拾う量を上げると混色します",c.soft,12);
        else text(hint,u8"原稿の筆　半径 "+number(diameter_/2)+u8" px",c.soft,12);
    }
    if (l.grip.visible()) add(Grip,l.grip,u8"パネル幅　左右キーで調整　Enter で標準幅","dock.width");
    add(Reset,reset,u8"既定配置に戻して閉じる　Ctrl+Shift+D","dock.reset");
    add(Close,close,u8"制作パネルを閉じる　Esc","dock.close");
    if (const auto* item=find(focus_); !item || !item->action.enabled)
        focus_=tabs_.empty() ? Close : tab(current);
}

Rect Host::damage() const {
    return dirty_ && !workspace_.inking() ? layout_.strip : Rect{};
}

void Host::paint(gui::Frame& frame,bool force) {
    if (!force && !damage().visible()) {
        // A workbench menu refresh can cover the opener in the retained
        // buffer. Reuse its existing commands only when the two intersect.
        if (state_.open || std::ranges::none_of(workspace_.damage(),[&](Rect r) {
                return clipped(r,layout_.opener).visible();
            })) return;
    }
    auto& out=frame.foreground;
    out.insert(out.end(),paint_.begin(),paint_.end());
    const auto line=[&](Rect b,std::uint32_t rgb) {
        if (b.visible()) out.push_back({Op::Outline,b,rgb});
    };
    if (focused_ && available()) line(inset(bounds(focus_),1),colors.focus);
    if (press_) line(bounds(press_->id),colors.accent);
    if (preview_width_) {
        const auto& l=layout_;
        const auto b=clipped({l.body.x,0,l.px(90),l.px(38)},l.strip);
        out.push_back({Op::Fill,b,colors.menu});
        out.push_back({Op::Text,centered(b,b.width,std::min(b.height,l.px(12))),
                       colors.accent,number(*preview_width_)+u8" DIP"});
    }
    frame.measured=out.size();
    dirty_=full_=false;
}
} // namespace slopigment::studio::dockui
