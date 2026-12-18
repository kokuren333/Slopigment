// SPDX-License-Identifier: Apache-2.0
#include "product/workbench/detail.hpp"

namespace slopigment::studio::workbench {
namespace {
struct Entry {
    Id id;
    Text name,shortcut;
    bool enabled,checked;
};
} // namespace

void Workspace::Impl::overlay() {
    const auto& c=colors;
    const auto anchor=std::find_if(items.begin(),items.end(),[&](const Item& i){return i.action.id==menu;});
    const int left=anchor==items.end()?px(12):anchor->action.bounds.x;
    const int width=px(264), height=px(33);
    std::vector<Entry> rows;
    auto entry=[&](Id id,View name,View key={},bool enabled=true,bool on=false) {
        rows.push_back({id,Text(name),Text(key),enabled,on});
    };
    switch (menu) {
    case gui::FileMenu: {
        if (handled(gui::Save)) entry(gui::Save,u8"SLPJ 保存",u8"Ctrl+S",file_ready());
        if (handled(gui::SaveAs)) entry(gui::SaveAs,u8"SLPJ 別名保存",u8"Ctrl+Shift+S",file_ready());
        if (handled(gui::OpenFile)) entry(gui::OpenFile,u8"開く…",u8"Ctrl+O",file_ready());
        if (handled(gui::WritePng)) entry(gui::WritePng,u8"PNG 書き出し",{},file_ready());
        if (handled(gui::Export)) entry(gui::Export,u8"PSD 書き出し",{},file_ready());
        const auto mode=services.sharing_status ? services.sharing_status().mode : SharingStatus::Off;
        const bool manual=mode==SharingStatus::Manual, codex=mode==SharingStatus::Codex;
        const bool idle=file_ready() && (!services.assistant || services.assistant()!=gui::Page::Running);
        if (handled(gui::McpMenu))
            entry(gui::McpMenu,u8"Codex MCP",codex ? u8"確認・切断" :
                  mode==SharingStatus::Error ? u8"エラー・再接続" : u8"接続…",codex || (!manual && idle));
        if (handled(gui::ShareMenu))
            entry(gui::ShareMenu,manual ? u8"共有を確認・切断" : u8"ローカル共有",u8"MCP / CLI",
                  !codex && (manual || idle));
        entry(DocumentInfo,u8"原稿情報");
        if (handled(gui::Quit)) entry(gui::Quit,u8"閉じる");
        break;
    }
    case gui::EditMenu:
        entry(gui::Undo,u8"元に戻す",u8"Ctrl+Z",undo_ready);
        entry(gui::Redo,u8"やり直す",u8"Ctrl+Y",model.redo);
        entry(control(C::Brush),u8"ブラシ",u8"B",true,model.tool==C::Brush);
        entry(control(C::Eraser),u8"消しゴム",u8"E",true,model.tool==C::Eraser);
        if (ws.item(C::Picker)) entry(control(C::Picker),u8"スポイト",{},true,model.tool==C::Picker);
        if (ws.item(C::Hand)) entry(control(C::Hand),u8"手のひら",{},true,model.tool==C::Hand);
        entry(SwapTone,u8"濃度の交換",u8"X");
        entry(Pressure,u8"筆圧で濃度を変える",{},true,pressure);
        entry(PressureWidth,u8"筆圧で線幅を変える",{},true,pressure_width);
        if (handled(gui::Practice)) entry(gui::Practice,u8"筆圧を調整",u8"P");
        break;
    case gui::LayerMenu:
        entry(gui::NewLayer,u8"新規レイヤー",u8"Ctrl+Shift+N");
        entry(gui::Visibility,selected.visible ? u8"非表示にする":u8"表示する");
        entry(gui::Lock,doc.locked(selected.id)?u8"ロックを解除":u8"ロック");
        for (Id i=0;i<4;++i) entry(gui::Opacity25+i,u8"不透明度 "+number((i+1)*25)+u8"%",
                                   {},true,selected.opacity==alpha(int(i+1)*25));
        break;
    case gui::ViewMenu:
        entry(Fit,u8"全体表示");
        entry(Actual,u8"等倍表示",u8"1:1");
        entry(ZoomIn,u8"拡大",{},l.can_zoom(true));
        entry(ZoomOut,u8"縮小",{},l.can_zoom(false));
        entry(control(C::Panels),model.tucked?u8"パネルを表示":u8"パネルを畳む",u8"Tab");
        if (ws.item(C::LeftHand)) entry(control(C::LeftHand),u8"左利き用の配置",{},true,model.left);
        if (l.inspector.visible())
            entry(control(C::Assistant),services.assistant?u8"AI 欄":u8"AI アシスト",
                  services.assistant?u8"":u8"F8",true,model.open);
        if (services.assistant && handled(gui::FreeText)) entry(gui::FreeText,u8"AI アシスト",u8"F8");
        break;
    default: {
        const bool info=menu==DocumentInfo;
        const int row=px(30), pad=px(18);
        l.popup=centered(l.client,px(418),px(312));
        const auto r=l.popup;
        begin(Area::Popup,r,c.panel);
        line(r,c.track);
        auto content=side(r,pad,r.width-2*pad);
        text(slice(content,px(5),px(40)),info?u8"原稿情報":u8"キーボード操作",c.ink,15);
        fill(slice(content,px(46),1),c.rule);
        int y=px(52);
        auto field=[&](View name,View value) {
            const auto b=slice(content,y,row);
            text(side(b,0,px(185)),name,c.soft);
            text(side(b,px(185),b.width-px(185)),value,c.ink,13,Align::End);
            y+=row;
        };
        if (info) {
            field(u8"原稿サイズ",number(stack.width())+u8" × "+number(stack.height())+u8" px");
            field(u8"インク",stack.has_color() ? u8"カラー・RGBA 16 bit" : u8"黒・16 bit 濃度");
            field(u8"透明レイヤー",number(stack.layer_count()-1));
            field(u8"選択中のレイヤー ID",number(selected.id));
            field(u8"取り消し履歴",number(doc.undo_depth()));
            field(u8"やり直し履歴",number(doc.redo_depth()));
            field(u8"履歴の予約量",number(doc.history_bytes()/1024)+u8" KiB");
        } else {
            field(u8"ブラシ・消しゴム",u8"B / E");
            field(u8"濃度を交換",u8"X");
            field(u8"一時的に手のひら",u8"Space 長押し");
            field(u8"パネルの表示切替",u8"Tab");
            field(u8"前後の項目",u8"Shift+F6 / F6");
            field(u8"メニュー",u8"F10");
            field(u8"決定・取り消し",u8"Enter / Esc");
        }
        const auto& a=add(gui::Back,{right(r)-px(125),bottom(r)-px(44),px(107),px(32)},u8"閉じる");
        fill(a.action.bounds,hover==gui::Back?c.hover:c.head);
        text(a.action.bounds,u8"閉じる",c.ink,13,Align::Middle);
        return;
    }
    }
    const int pad=px(5);
    l.popup={std::min(left,l.client.width-width-pad),bottom(l.menu),width,
             static_cast<int>(rows.size())*height+2*pad};
    begin(Area::Popup,l.popup,c.panel);
    line(l.popup,c.track);
    int y=pad;
    for (const auto& row:rows) {
        const auto box=side(slice(l.popup,y,height),pad,width-2*pad);
        auto& a=add(row.id,box,row.name,{},row.checked,row.enabled);
        if (row.id==gui::Undo) a.binding=C::Undo;
        if (row.id==gui::Redo) a.binding=C::Redo;
        if (row.id==gui::NewLayer) a.binding=Part::Create;
        if (row.id==gui::Visibility) a.binding={Part::Eye,selected.id};
        if (row.id==gui::Lock) a.binding={Part::Lock,selected.id};
        if ((hover==row.id || focus==row.id) && a.action.enabled) fill(box,c.hover);
        if (a.checked) fill({box.x+px(5),mid_y(box)-px(2),px(4),px(4)},c.accent);
        const auto color=a.action.enabled ? c.ink : c.dim;
        text(side(box,px(15),px(130)),row.name,color);
        text(side(box,px(146),box.width-px(155)),row.shortcut,a.action.enabled?c.soft:c.dim,12,Align::End);
        y+=height;
    }
}

void Workspace::Impl::close_popup() {
    if (!menu) return;
    menu=0;
    menu_focus=false;
    focus=std::exchange(restore_focus,0);
    hover=0;
    popup.clear();
}
} // namespace slopigment::studio::workbench
