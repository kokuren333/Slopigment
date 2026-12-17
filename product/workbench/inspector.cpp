// SPDX-License-Identifier: Apache-2.0
#include "product/workbench/detail.hpp"
#ifdef SLOPIGMENT_LIVEPAINT_DISPLAY
#include "product/generation/livepaint/display.hpp"
#endif

namespace slopigment::studio::workbench {
void Workspace::Impl::navigator() {
    const auto r=l.navigation;
    const auto& c=colors;
    begin(Area::Navigation,r,c.panel);
    const int head=px(34);
    const Rect title=slice(r,0,head);
    header(title,u8"ナビゲーター",Mark::Navigator);
    if (l.map.visible() || (fold_nav && l.inspector.height-l.assistant.height>=px(340))) {
        const auto area=side(title,r.width-px(33),px(33));
        auto& item=add(FoldNavigator,title,u8"ナビゲーター",fold_nav ? u8"ナビゲーターを表示" : u8"ナビゲーターを畳む");
        icon(area,fold_nav?Mark::Down:Mark::Up,16,symbol(item),c.head);
        if (hover==FoldNavigator) line(title,c.track);
    }
    if (!l.map.visible()) return;
    const auto map=l.map;
    add(control(C::Navigator),map,u8"表示範囲",u8"ドラッグで表示位置を変更　矢印で移動");
#ifdef SLOPIGMENT_LIVEPAINT_DISPLAY
    if (stack.has_color()) livepaint::thumbnail(art,*list,map,0,1);
    else
#endif
    art.thumbnail(*list,map,0,1);
    line(inset(map,-1),c.edge);
    const Rect tools=slice(r,r.height-px(41),px(34));
    const int unit=px(30), last=r.width-px(6);
    button(ZoomOut,side(tools,px(5),unit),Mark::Minus,u8"縮小",u8"縮小　ホイール下",false,
           l.can_zoom(false),17);
    button(ZoomIn,side(tools,px(5)+unit,unit),Mark::Plus,u8"拡大",u8"拡大　ホイール上",false,
           l.can_zoom(true),17);
    const int left=px(5)+2*unit;
    const int end=last-unit-px(33);
    const int per=static_cast<int>(std::lround(1000.*l.magnification()));
    const Text pc=number(per/10)+(per%10 ? u8"."+number(per%10) : Text{})+u8"%";
    if (!text(side(tools,left,end-left),pc,c.ink,13,Align::Middle))
        text(side(tools,left,end-left),number((per+5)/10)+u8"%",c.ink,12,Align::Middle);
    const auto& actual=add(Actual,side(tools,end,px(33)),u8"等倍",u8"原稿の1画素を画面の1画素で表示");
    face(actual,c.panel);
    text(actual.action.bounds,u8"1:1",symbol(actual),12,Align::Middle);
    button(Fit,side(tools,last-unit,unit),Mark::Fit,u8"全体表示",u8"原稿全体を中央に表示",false,true,18);
}

void Workspace::Impl::layers() {
    const auto r=l.layers;
    const auto& c=colors;
    begin(Area::Layers,r,c.panel);
    const int head=px(34), property=px(58), paper=px(46);
    const int available=r.height-head-property-paper;
    const int row=std::clamp(r.width/4,px(50),px(56));
    const auto count=stack.layer_count()-1;
    capacity=static_cast<std::size_t>(std::max(1,available/row));
    first=std::min(first,count-1);
    first-=first%capacity;
    const auto title=slice(r,0,head);
    header(title,u8"レイヤー",Mark::Layers);
    const int last=r.width-px(36);
    button(gui::NewLayer,side(title,last,px(36)),Mark::AddLayer,u8"新規レイヤー",
           u8"透明なレイヤーを追加　Ctrl+Shift+N");
    items.back().binding=Part::Create;
    items.back().edit=ux::Command{ux::Edit::Create,model.target};
    if (count>capacity) {
        const int unit=px(30);
        button(PageUp,side(title,last-2*unit,unit),Mark::Up,u8"上のページ",{},false,first>0,16);
        items.back().binding=Part::PageUp;
        button(PageDown,side(title,last-unit,unit),Mark::Down,u8"下のページ",{},false,first+capacity<count,16);
        items.back().binding=Part::PageDown;
    } else {
        const auto box=side(title,px(92),last-px(102));
        text(box,number(count)+u8" 枚",c.soft,12,Align::End);
    }
    const bool offscreen=selection<first || selection>=first+capacity;
    const auto property_label=offscreen?u8"層 "+number(selected.id)+u8" の不透明度":Text(u8"不透明度");
    slider(Opacity,slice(r,head+px(3),property-px(8)),property_label,amount(selected.opacity),
           selected.opacity,0,65535);
    int y=head+property;
    const int width=r.width, side_w=px(32), pad=px(4);
    const int tw=std::clamp(width/5,px(37),px(48)), th=tw*3/4;
    const int text_x=side_w+tw+3*pad, text_w=width-text_x-side_w;
    const auto thumb=[&](Rect box) {
        const auto area=centered(side(box,side_w+pad,tw),tw,th);
        return aspect(area,stack.width(),stack.height());
    };
    const auto n=std::min(capacity,count-first);
    for (std::size_t k=0;k<n;++k,y+=row) {
        const auto item=stack.layer_at(count-first-k);
        const auto id=item.id;
        const bool current=id==selected.id, locked=doc.locked(id);
        const auto b=slice(r,y,row);
        const auto stored=stack.name(id);
        const Text title_text=stored.empty() || !services.layer_label ? Text{} : services.layer_label(stored);
        const Text name=(title_text.empty() ? u8"レイヤー " : title_text+u8"　ID ")+number(id);
        const auto label=name+u8"　"+amount(item.opacity)+(item.visible?u8"":u8"　非表示")+
            (locked ? u8"　ロック中" : u8"");
        const auto i=static_cast<Id>(k);
        const auto base=current ? c.chosen : c.panel;
        fill(b,base);
        auto& eye=add(Eye+i,side(b,0,side_w),u8"表示 "+name,name+(item.visible ? u8" を隠す":u8" を表示"),
                      item.visible,true,{Part::Eye,id});
        eye.edit=ux::Command{ux::Edit::Visible,model.target,id,!item.visible};
        const auto eb=hover==eye.action.id ? c.hover : base;
        fill(eye.action.bounds,eb);
        icon(eye.action.bounds,item.visible?Mark::Eye:Mark::Hidden,18,item.visible?c.ink:c.dim,eb);
        auto& pick=add(gui::Row+i,side(b,side_w,width-2*side_w),name,label,current,true,{Part::Select,id});
        pick.edit=ux::Command{ux::Edit::Select,model.target,id};
        face(pick,base);
        const auto image=thumb(b);
        const int checker=std::max(1,px(5));
#ifdef SLOPIGMENT_LIVEPAINT_DISPLAY
        livepaint::layer_thumbnail(art,services.color_thumbnails,*list,image,id,checker);
#else
        art.thumbnail(*list,image,id,checker);
#endif
        line(inset(image,-1),c.edge);
        const auto captions=side(b,text_x,text_w);
        const int height=row/2;
        const auto title_color=current ? c.ink : item.visible ? c.ink : c.soft;
        const auto line1=slice(captions,px(3),height-px(1));
        const auto line2=slice(captions,height-px(1),height-px(3));
        if (!title_text.empty() && text(line1,title_text,title_color)) {
            const auto detail=u8"#"+number(id)+u8"　"+amount(item.opacity);
            if (!text(line2,detail,current?c.accent:c.soft,12)) text(line2,number(id),c.soft,12);
        } else if (text(line1,name,title_color)) {
            text(line2,amount(item.opacity),current?c.accent:c.soft,12);
        } else {
            const auto digits=number(id);
            if (text(line1,digits,title_color,12)) text(line2,amount(item.opacity),c.soft,12);
            else {
                const auto mid=(digits.size()+1)/2;
                if (measure(View(digits).substr(0,mid),px(12))<=text_w &&
                    measure(View(digits).substr(mid),px(12))<=text_w) {
                    text(line1,View(digits).substr(0,mid),title_color,12);
                    text(line2,View(digits).substr(mid),title_color,12);
                } else text(captions,u8"レイヤー",title_color,12);
            }
        }
        auto& lock=add(Lock+i,side(b,width-side_w,side_w),u8"ロック "+name,
                       name+(locked?u8" のロックを解除":u8" をロック"),locked,true,{Part::Lock,id});
        lock.edit=ux::Command{ux::Edit::Locked,model.target,id,!locked};
        const auto lb=hover==lock.action.id ? c.hover : base;
        fill(lock.action.bounds,lb);
        icon(lock.action.bounds,locked?Mark::Locked:Mark::Open,17,locked ? c.ink : c.dim,lb);
        if (current) fill(side(b,0,px(3)),c.accent);
        fill(slice(b,0,1),c.edge);
    }
    const auto b=slice(r,y,paper);
    l.fixed_paper=b;
    fill(slice(b,0,1),c.edge);
    fill(slice(b,paper-1,1),c.edge);
    const auto image=thumb(b);
    fill(image,c.white); line(inset(image,-1),c.edge);
    text(side(b,text_x,text_w),u8"白い用紙",c.soft);
    icon(side(b,width-side_w,side_w),Mark::Locked,16,c.dim,c.panel);
}

void Workspace::Impl::assistant() {
    const auto r=l.assistant;
    const auto& c=colors;
    begin(Area::Assistant,r,c.panel);
    const auto bar=slice(r,0,px(34));
    const auto page=services.assistant ? services.assistant() : gui::Page::None;
    const bool running=page==gui::Page::Running, result=page==gui::Page::Results;
    const auto& item=add(control(C::Assistant),bar,u8"AI アシスト",model.open?u8"AI 欄を閉じる":
                         services.assistant?u8"AI 欄を表示　F8 で依頼を開く":u8"AI 欄を表示　F8",model.open);
    const auto bg=hover==item.action.id ? c.hover : c.head;
    fill(bar,bg); fill(slice(bar,0,1),c.edge);
    icon(side(bar,px(8),px(20)),Mark::Assistant,18,c.soft,bg);
    text(side(bar,px(34),r.width-px(88)),running?u8"AI 処理中":result?u8"AI 結果あり":u8"AI アシスト",c.ink);
    if (services.assistant ? result : model.unread) icon(side(bar,r.width-px(52),px(19)),Mark::Dot,7,c.accent,bg);
    icon(side(bar,r.width-px(33),px(33)),model.open?Mark::Down:Mark::Up,16,c.soft,bg);
    if (!model.open) return;
    const auto info=ws.item(C::Progress);
    Text detail=info ? Text(info->detail) : Text{};
    if (info && info->percent) detail+=u8" "+number(*info->percent)+u8"%";
    if (services.assistant) detail=running?u8"応答待ち":result?u8"結果を確認できます":u8"未送信";
    const auto body=side(r,px(12),r.width-2*px(12));
    text(slice(body,bar.height,px(32)),detail,c.soft,12);
    const auto actions=slice(body,bar.height+px(32),px(30));
    if (!can_configure()) {
        text(actions,model.comparing ? u8"提案を比較中" : u8"原稿を編集中",c.soft,12);
        return;
    }
    const bool draft=handled(gui::FreeText), config=handled(gui::Settings) && !running && !result;
    if (!draft && !config) {
        text(actions,model.job ? u8"ここからは送信しません" : u8"外部送信なし",c.soft,12);
        return;
    }
    const int width=actions.width/(draft && config ? 2:1);
    auto show=[&](Id id,View title,int x) {
        const auto& a=add(id,side(actions,x,width),title);
        face(a,c.panel);
        text(a.action.bounds,title,c.ink,12,Align::Middle);
    };
    if (draft) show(gui::FreeText,running?u8"状況・中止 F8":result?u8"結果を読む F8":
                    services.assistant?u8"自由入力 F8":u8"自由入力",0);
    if (config) show(gui::Settings,services.assistant?u8"モデル再読込":u8"依頼設定",draft?width:0);
}

Text Workspace::Impl::help() const {
    if (request) return u8"ダイアログを操作中";
    if (preview) return u8"Enter で確定　Esc で取り消し";
    if (!note.empty() && !hover) return note;
    const auto* item=find(hover ? hover : focus);
    if (item && item->action.id!=control(C::Canvas)) return item->hint;
    if (!note.empty()) return note;
    if (doc.locked(selected.id)) return u8"選択中のレイヤーはロックされています";
    if (!selected.visible) return u8"選択中のレイヤーは非表示です";
    if (!selected.opacity) return u8"選択中のレイヤーの不透明度は 0% です";
    if (model.tool==C::Hand) return u8"ドラッグで移動　ホイールで拡大・縮小";
    if (model.tool==C::Picker) return u8"原稿の濃度を取得　B でブラシに戻る";
    return u8"B  ブラシ　　 E  消しゴム　　 Space  手のひら　　 Tab  パネル";
}

void Workspace::Impl::footer() {
    const auto r=l.status;
    const auto& c=colors;
    begin(Area::Status,r,c.menu);
    fill(slice(r,0,1),c.edge);
    status=help();
    const int right_w=px(245);
    if (!text(side(r,px(14),r.width-right_w-px(20)),status,c.soft,12))
        text(side(r,px(14),r.width-right_w-px(20)),u8"F10  メニュー　 F6  項目移動",c.soft,12);
    const auto mode=side(r,r.width-right_w,px(111));
    const auto shared=services.sharing_status ? services.sharing_status().label : View{};
    if (!shared.empty()) text(mode,shared,c.accent,12,Align::End);
    else text(mode,stack.has_color() ? u8"RGBA 16 bit" : u8"グレー 16 bit",c.soft,12,Align::End);
    fill({right(mode)+px(14),r.y+px(7),1,r.height-2*px(7)},c.rule);
    const auto layer=side(r,r.width-px(111),px(96));
    if (!text(layer,u8"レイヤー "+number(selected.id),c.ink,12,Align::End))
        text(layer,u8"選択層",c.ink,12,Align::End);
}

void Workspace::Impl::paint_focus() {
    if (!keyboard || request) return;
    if (const auto* item=find(focus);item && focus!=control(C::Canvas)) {
        auto& lines=panels[index(item->area)].list.foreground;
        auto r=inset(item->action.bounds,focus==control(C::Navigator) ? -px(3):1);
        const int n=std::max(1,px(1));
        for (int j=0;j<n;++j,r=inset(r,1))
            lines.push_back({surface::Op::Outline,r,colors.focus});
    }
}
} // namespace slopigment::studio::workbench
