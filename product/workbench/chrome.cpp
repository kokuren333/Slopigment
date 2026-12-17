// SPDX-License-Identifier: Apache-2.0
#include "product/workbench/detail.hpp"

namespace slopigment::studio::workbench {
namespace {
int estimate(View value,int em) {
    // Width in hundredths of an em. A host can supply real run advances.
    int n=0;
    for (auto c:value) {
        if ((c&0xc0)==0x80) continue;
        if (c>=128) n+=100;
        else if (c==u8' ' || c==u8'i' || c==u8'l' || c==u8'.' || c==u8':') n+=32;
        else if (c==u8'%' || c==u8'm' || c==u8'w') n+=90;
        else if (c>=u8'A' && c<=u8'Z') n+=68;
        else n+=59;
    }
    return (n*em+99)/100;
}

constexpr View tool_name(C c) {
    switch (c) {
    case C::Brush: return u8"ブラシ";
    case C::Eraser: return u8"消しゴム";
    case C::Picker: return u8"スポイト";
    case C::Hand: return u8"手のひら";
    default: return {};
    }
}
constexpr Mark tool_mark(C c) {
    switch (c) {
    case C::Eraser: return Mark::Eraser;
    case C::Picker: return Mark::Picker;
    case C::Hand: return Mark::Hand;
    default: return Mark::Brush;
    }
}
} // namespace

void Workspace::Impl::begin(Area a,Rect r,Pixel background) {
    zone=a;
    auto& panel=panels[index(a)];
    panel.bounds=r;
    list=&panel.list;
    fill(r,background);
}

void Workspace::Impl::fill(Rect r,Pixel rgb) {
    if (r.visible()) {
        auto& out=zone==Area::Popup ? list->foreground : list->background;
        out.push_back({surface::Op::Fill,r,rgb});
    }
}
void Workspace::Impl::line(Rect r,Pixel rgb,int n) {
    for (int j=0;j<n && r.visible();++j,r=inset(r,1))
        list->foreground.push_back({surface::Op::Outline,r,rgb});
}
void Workspace::Impl::stamp(Rect r,Mark mark,Pixel fg,Pixel bg,int value) {
    if (r.visible()) list->images.push_back({r,sprites.get(stats,mark,r,fg,bg,value)});
}
void Workspace::Impl::icon(Rect r,Mark m,int dip,Pixel fg,Pixel bg,int value) {
    const int size_px=std::min({px(dip),r.width,r.height});
    stamp(centered(r,size_px,size_px),m,fg,bg,value);
}
int Workspace::Impl::measure(View value,int em) {
    if (!services.measure) return estimate(value,em);
    const auto key=std::pair{em,Text(value)};
    if (auto pos=widths.find(key);pos!=widths.end()) return pos->second;
    ++stats.measurements;
    const int result=std::clamp(services.measure(value,em),0,32768);
    if (widths.size()>=2048) widths.clear();
    return widths.emplace(key,result).first->second;
}
bool Workspace::Impl::text(Rect box,View value,Pixel color,int dip,Align align) {
    if (value.empty() || !box.visible() || value.size()>2048 ||
        value.find_first_of(u8"\r\n\0",0,3)!=value.npos) return false;
    const int em=px(dip);
    const int w=measure(value,em);
    if (em>box.height || w<=0 || w>box.width) return false;
    Rect r=centered(box,w,em);
    if (align==Align::Start) r.x=box.x;
    if (align==Align::End) r.x=right(box)-w;
    list->foreground.push_back({surface::Op::Text,r,color,Text(value)});
    return true;
}

Item& Workspace::Impl::add(Id id,Rect r,View label,View hint,bool checked,bool enabled,ux::Id binding) {
    if (id>0 && id<=desktop::control_count) binding=C(id-1);
    if (binding.control!=C::Count) {
        const auto info=ws.item(binding.control);
        enabled=enabled && info && info->focusable();
        if (info && !info->enabled()) hint=info->unavailable;
    }
    auto& target=zone==Area::Popup ? popup : items;
    target.push_back({{id,r,enabled},binding,{},zone,Text(label),Text(hint.empty()?label:hint),checked});
    return target.back();
}

Pixel Workspace::Impl::face(const Item& i,Pixel base) {
    const bool active=(zone==Area::Popup)==bool(menu) && !request;
    const bool hot=active && hover==i.action.id && i.action.enabled;
    const bool down=hot && press && press->id==i.action.id;
    const auto bg=down ? colors.active : i.checked ? colors.chosen : hot ? colors.hover : base;
    if (bg!=base) fill(i.action.bounds,bg);
    return bg;
}

Pixel Workspace::Impl::symbol(const Item& i) const {
    if (!i.action.enabled) return colors.dim;
    return i.checked ? colors.accent : hover==i.action.id ? colors.ink : colors.soft;
}

void Workspace::Impl::button(Id id,Rect r,Mark m,View title,View hint,bool checked,bool enabled,int dip) {
    auto& i=add(id,r,title,hint,checked,enabled);
    const auto base=zone==Area::Rail ? colors.rail : zone==Area::Context ? colors.context
        : zone==Area::Layers ? colors.head : colors.panel;
    const auto bg=face(i,base);
    icon(r,m,dip,symbol(i),bg);
}

void Workspace::Impl::header(Rect r,View title,Mark m) {
    fill(r,colors.head);
    fill(slice(r,0,1),colors.edge);
    icon(side(r,px(8),px(20)),m,17,colors.soft,colors.head);
    text(side(r,px(34),r.width-px(38)),title,colors.ink);
}

void Workspace::Impl::slider(Id id,Rect r,View title,Text value,int n,int low,int high) {
    const bool editing=preview && focus==id;
    if (editing) {
        n=*preview;
        value=id==Opacity ? amount(n) : number(n)+(id==control(C::Size)?u8" px":u8"%");
    }
    const int pad=px(13), track_h=px(24);
    const Rect top{r.x+pad,r.y,r.width-2*pad,r.height-track_h};
    const Rect grip{top.x,bottom(top),top.width,track_h};
    const auto label=side(top,0,top.width-px(57));
    if (!text(label,title,colors.soft) && id==Opacity) text(label,u8"選択層の不透明度",colors.soft,12);
    text(side(top,top.width-px(57),px(57)),value,editing?colors.accent:colors.ink,13,Align::End);
    auto& i=add(id,grip,title,u8"ドラッグで調整　矢印で微調整　Enter で確定");
    if (id==Stabilization) {
        i.panel_route=&dockui::brush_panel::stabilization;
        i.hint=u8"手ぶれ補正　0 でオフ　ブラシと消しゴムに適用";
    } else if (id==Opacity) {
        i.hint=u8"レイヤー "+number(selected.id)+u8" の不透明度　矢印で微調整　Enter で確定";
        i.binding={Part::Opacity,selected.id};
        i.edit=ux::Command{ux::Edit::Opacity,model.target,selected.id,n};
    }
    i.value=n; i.minimum=low; i.maximum=high;
    const int radius=px(5), thin=std::max(2,px(2));
    const Rect track{grip.x+radius,mid_y(grip)-thin/2,grip.width-2*radius,thin};
    i.track=track;
    const int pos=id==Stabilization ? (n*(track.width-1)+high/2)/high : mul(n-low,track.width-1,high-low);
    fill(track,colors.track);
    fill(side(track,0,pos+1),colors.accent);
    const Rect handle{track.x+pos-radius,mid_y(grip)-radius,2*radius,2*radius};
    stamp(handle,Mark::Dot,(hover==id || editing)?colors.accent:colors.ink,colors.panel);
}

void Workspace::Impl::top() {
    const auto& c=colors;
    const auto w=l.client.width;
    auto r=l.menu;
    begin(Area::Menu,r,c.menu);
    icon(side(r,px(9),px(22)),Mark::Brand,22,c.accent,c.menu);
    // Reserve all five menu hit targets before sizing the wordmark.
    constexpr View brand=u8"Slopigment";
    const int left=px(37), gap=px(6);
    const int available=w-left-gap-px(8)-2*px(76)-2*px(52)-px(64)-px(4);
    int dip=14;
    while (dip>10 && measure(brand,px(dip))>available) --dip;
    const int width=std::min(available,measure(brand,px(dip)));
    text(side(r,left,width),brand,c.ink,dip);
    int x=std::max(px(132),left+width+gap);
    fill({x,r.y+px(8),1,r.height-2*px(8)},c.rule);
    x+=px(8);
    const auto entry=[&](Id id,View title,int width) {
        const auto rect=side(r,x,px(width));
        const auto& i=add(id,rect,title);
        const auto bg=face(i,c.menu);
        if (menu==id) fill(rect,c.hover);
        text(rect,title,bg==c.menu?c.soft:c.ink,13,Align::Middle);
        x+=rect.width;
    };
    entry(gui::FileMenu,u8"ファイル",76);
    entry(gui::EditMenu,u8"編集",52);
    entry(gui::LayerMenu,u8"レイヤー",76);
    items.back().binding=C::Layers;
    entry(gui::ViewMenu,u8"表示",52);
    entry(gui::HelpMenu,u8"ヘルプ",64);
    if (w-x>=px(262)) {
        const auto dimensions=number(stack.width())+u8" × "+number(stack.height())+u8" px";
        const int em=px(12), extent=measure(dimensions,em), end=w-px(16);
        text(side(r,end-extent,extent),dimensions,c.soft,12,Align::End);
        const int split=end-extent-px(13);
        fill({split,r.y+px(10),1,r.height-2*px(10)},c.rule);
        const int space=split-x-px(55);
        const auto title=services.title.empty() || services.title.size()>512 ||
            measure(services.title,px(13))>space ? View(u8"原稿") : View(services.title);
        const int start=split-px(12)-measure(title,px(13));
        if (start>x+px(26)) {
            if (unsaved || project_changed()) icon(side(r,start-px(18),px(14)),Mark::Dot,6,c.accent,c.menu);
            else icon(side(r,start-px(22),px(17)),Mark::Document,15,c.soft,c.menu);
            text(side(r,start,split-start),title,c.ink);
        }
    }
    r=l.context;
    begin(Area::Context,r,c.context);
    fill(slice(r,0,1),c.edge);
    fill(slice(r,r.height-1,1),c.edge);
    auto cell=[&](int left,int width) {return Rect{px(left),r.y+px(3),px(width),r.height-2*px(3)};};
    auto divider=[&](int left) {fill({px(left),r.y+px(9),1,r.height-2*px(9)},c.rule);};
    button(control(C::Panels),cell(4,36),Mark::Panels,u8"パネルの表示切替",u8"パネルの表示切替　Tab",model.tucked);
    divider(44);
    button(gui::Undo,cell(51,34),Mark::Undo,u8"元に戻す",undo_ready?u8"元に戻す　Ctrl+Z":u8"元に戻せる操作がありません",false,undo_ready);
    items.back().binding=C::Undo;
    button(gui::Redo,cell(86,34),Mark::Redo,u8"やり直す",u8"やり直す　Ctrl+Y",false,model.redo);
    items.back().binding=C::Redo;
    divider(128);
    icon(cell(139,25),tool_mark(model.tool),19,c.accent,c.context);
    text(cell(169,63),tool_name(model.tool),c.ink);
    if (model.tool==C::Hand || model.tool==C::Picker) {
        text(cell(237,240),model.tool==C::Hand ? u8"ドラッグで移動" : u8"原稿から濃度を取得",c.soft,12);
    } else {
        text(cell(233,62),number(size)+u8" px",c.soft,13);
        if (model.tool==C::Brush) {
            const auto chip=centered(cell(293,20),px(16),px(16));
            fill(chip,tone(density)); line(chip,c.dim);
            text(cell(319,96),u8"濃度 "+number(density)+u8"%",c.soft,13);
        }
        if (w>=px(708)) {
            divider(418);
            auto& a=add(Pressure,cell(428,90),u8"筆圧",u8"筆圧による濃度の変化を切り替える",pressure);
            const auto bg=hover==Pressure ? c.hover : c.context;
            fill(a.action.bounds,bg);
            icon(cell(432,22),Mark::Pressure,18,symbol(a),bg);
            text(cell(460,32),u8"筆圧",c.ink);
            const auto check=centered(cell(492,20),px(14),px(14));
            if (pressure) icon(check,Mark::Check,14,c.menu,c.accent);
            else line(check,c.soft,std::max(1,px(1)));
        }
    }
    const bool can_change=!model.tucked && w>=px(678) && l.view.height>=px(362);
    if (can_change) {
        const int end=w-px(8);
        const auto slot=[&](int n){return Rect{end-px(35*n),r.y+px(3),px(34),r.height-2*px(3)};};
        button(control(C::LeftHand),slot(3),Mark::SwapSides,u8"左右入替",u8"道具とレイヤーの左右を入れ替える",model.left);
        if (w>=px(848) && l.view.height>=px(464))
            button(FoldBrush,slot(model.left ? 1:2),model.left!=fold_brush?Mark::FoldRight:Mark::FoldLeft,
                   fold_brush?u8"ブラシ欄を表示":u8"ブラシ欄を畳む");
        button(FoldInspector,slot(model.left ? 2:1),model.left!=fold_inspector?Mark::FoldLeft:Mark::FoldRight,
               fold_inspector?u8"レイヤー欄を表示":u8"レイヤー欄を畳む");
    }
}

void Workspace::Impl::tools() {
    const auto r=l.rail;
    const auto& c=colors;
    begin(Area::Rail,r,c.rail);
    const auto slot=[&](int y){return Rect{r.x+px(4),r.y+px(y),r.width-2*px(4),px(36)};};
    const auto tool=[&](C type,int y,View hint) {
        if (!ws.item(type)) return;
        const auto b=slot(y);
        const bool selected_tool=model.tool==type;
        button(control(type),b,tool_mark(type),tool_name(type),hint,selected_tool,true,23);
        if (selected_tool) fill(side(b,0,px(2)),c.accent);
    };
    tool(C::Brush,8,u8"ブラシ　B");
    tool(C::Eraser,48,u8"消しゴム　E");
    tool(C::Picker,88,u8"スポイト　原稿から濃度を取得");
    fill({r.x+px(9),r.y+px(132),r.width-2*px(9),1},c.rule);
    tool(C::Hand,141,u8"手のひら　Space 長押しで一時切替");
    if (!l.map.visible() && r.height>=px(350)) {
        button(Fit,slot(181),Mark::Fit,u8"全体表示");
        button(ZoomOut,slot(221),Mark::Minus,u8"縮小",{},false,l.can_zoom(false));
        button(ZoomIn,slot(261),Mark::Plus,u8"拡大",{},false,l.can_zoom(true));
    }
    const Rect tones_box{r.x+px(3),bottom(r)-px(49),r.width-2*px(3),px(42)};
    const auto& i=add(SwapTone,tones_box,u8"濃度を交換",u8"現在の濃度と直前の濃度を交換　X");
    const auto bg=face(i,c.rail);
    const Rect top{tones_box.x+px(3),tones_box.y+px(4),px(21),px(21)};
    const Rect back{top.x+px(11),top.y+px(12),top.width,top.height};
    fill(back,tone(previous));
    fill(inset(top,-1),bg); fill(top,tone(density));
    line(top,c.soft);
    icon({right(top),top.y,px(12),px(12)},Mark::Swap,12,c.soft,bg);
}

void Workspace::Impl::brushes() {
    const auto r=l.brushes;
    const auto& c=colors;
    begin(Area::Brushes,r,c.panel);
    const int head=px(34), h=r.height;
    const int properties=std::clamp(h/4,px(136),px(176));
    const int palette=std::clamp(h/5,px(86),px(130));
    const int strips=std::min(h-3*head-properties-palette,px(335));
    int y=0;
    header(slice(r,0,head),u8"ブラシサイズ",Mark::Diameters);
    text(side(slice(r,0,head),r.width-px(38),px(24)),u8"px",c.soft,12,Align::End);
    y+=head;
    for (int n=0;n<6;++n) {
        const int value=gui::sizes[n];
        const auto a=slice(r,y+strips*n/6,strips*(n+1)/6-strips*n/6);
        const Text title=number(value)+u8" px";
        auto& item=add(gui::Size2+static_cast<Id>(n),a,title,u8"太さを "+title+u8" に変更",size==value);
        const auto bg=face(item,c.panel);
        const auto fg=item.checked ? c.accent : c.ink;
        if (item.checked) fill(side(a,0,px(3)),c.accent);
        const int width=a.width-px(56);
        const int height=std::min(a.height-px(4),width*82/384);
        stamp(centered(side(a,px(11),width),width,height),Mark::Sample,fg,bg,value);
        text(side(a,a.width-px(43),px(29)),number(value),fg,13,Align::End);
        if (!item.checked) fill({a.x+px(12),bottom(a)-1,a.width-px(24),1},c.head);
    }
    y+=strips;
    header(slice(r,y,head),u8"ツール設定",Mark::Tune);
    y+=head;
    const int third=properties/3;
    slider(control(C::Size),slice(r,y+px(3),third-px(4)),u8"太さ",number(size)+u8" px",size,2,64);
    slider(control(C::Color),slice(r,y+third,third-px(1)),u8"インク濃度",
           number(density)+u8"%",density,1,100);
    slider(Stabilization,slice(r,y+2*third,properties-2*third-px(4)),
           dockui::brush_panel::stabilization_label,number(stabilization)+u8"%",stabilization,
           0,dockui::brush_panel::max_stabilization);
    y+=properties;
    header(slice(r,y,head),u8"濃度見本",Mark::Swatches);
    y+=head;
    const int pad=px(12), row=std::min((h-y-px(41))/2,(r.width-2*pad)/6);
    for (int n=0;n<12;++n) {
        const int col=n%6, width=r.width-2*pad, left=width*col/6;
        const auto b=Rect{r.x+pad+left,r.y+y+px(10)+row*(n/6),width*(col+1)/6-left,row};
        const int value=tones[n];
        const auto title=u8"インク濃度 "+number(value)+u8"%";
        const auto& item=add(Tone+static_cast<Id>(n),b,title,title,value==density);
        const auto paint=tone(value);
        fill(inset(b,1),paint);
        if (item.checked) {
            line(b,c.accent,std::max(2,px(2)));
            icon(inset(b,px(3)),Mark::Check,15,value>50?c.white:0x161616,paint);
        } else if (hover==item.action.id) line(b,c.ink);
    }
    const int label_y=y+px(12)+2*row;
    const auto chip=centered(side(slice(r,label_y,px(27)),pad,px(20)),px(18),px(14));
    fill(chip,tone(density)); line(chip,c.dim);
    constexpr auto digits=u8"0123456789ABCDEF";
    const auto v=tone(density)&255u;
    Text hex=u8"#";
    for (int n=0;n<3;++n) { hex+=digits[v>>4]; hex+=digits[v&15u]; }
    text(side(slice(r,label_y,px(27)),pad+px(26),px(73)),hex,c.soft,12);
    text(side(slice(r,label_y,px(27)),r.width-pad-px(43),px(43)),number(density)+u8"%",c.soft,12,Align::End);
}
} // namespace slopigment::studio::workbench
