// SPDX-License-Identifier: Apache-2.0
#include "product/gui/draw.hpp"

namespace slopigment::studio::gui {
void App::build_bar() {
    const auto px = [&](int v) { return layout_.px(v); };
    bar_.clear();
    auto add = [&](Id id, View text, int x, int y, int w, bool enabled = true) {
        const int l = x < 0 ? layout_.bar.width-px(-x) : px(x);
        bar_.push_back({{id,{l,px(y),px(w),px(34)},enabled},Text(text)});
    };
    if (practice_) {
        add(Practice, u8"閉じる Esc", 12,43,122);
        add(ResetTrial, u8"やり直し R", 146,43,128);
        add(DefaultTrial, u8"初期値 D", 286,43,118);
        add(ApplyTrial, u8"このペンに適用 Enter", -212,43,200, trial_.candidate().has_value());
        return;
    }
    add(FileMenu, u8"ファイル", 128,2,86);
    add(EditMenu, u8"編集", 218,2,62);
    add(LayerMenu, u8"レイヤー", 284,2,92);
    add(ViewMenu, u8"表示", 380,2,62);
    add(AiMenu, u8"AI 相談", 446,2,88);
    add(HelpMenu, u8"ヘルプ", 538,2,76);
    for (int i=0; i<6; ++i) add(Size2+i, number(sizes[i]), 68+i*40,43,36);
    add(Practice, u8"筆圧調整 P", 316,43,94);
    add(FreeText, u8"自由入力 F8", 416,43,108);
    add(Undo, u8"戻す", -244,43,62);
    add(Redo, u8"やり直す", -176,43,76);
    add(Save, u8"SLPJ 保存", -94,43,86);
}

void App::button(List& list, const Button& b, bool modal) const {
    const auto [id,r,enabled] = b.action;
    const bool hot = enabled && !ai_->active() && hover_ == id && modal == overlay_.active();
    const bool focused = enabled && !ai_->active() &&
        (modal ? overlay_.focus() == id : !overlay_.active() && focus_ == id);
    const bool pressed = hot && press_ && press_->id == id;
    if (modal && (id == Save || id == Export || id == PixelUI || id == WritePsd)) {
        using namespace theme::glyph;
        auto style = workspace().layout();
        style.text_px = layout_.font;
        style.dot_px = layout_.px(2);
        const auto icon = id == Save ? save : id == PixelUI ? grid : export_file;
        const auto begin = list.size();
        if (skin_.button(list,style,b.action,hot || focused ? id : 0,b.label,icon,b.checked)) {
            for (auto i=begin; i<list.size(); ++i)
                if (list[i].op == surface::Op::Text) return;
            list.resize(begin); // preserve the command name even if only the glyph fit
        }
    }
    const bool accent = pressed || b.checked || (id == Save && enabled);
    const bool plain = (modal && menu(page_)) || (!modal && id <= Size36);
    const Color bg = !enabled ? pale : accent ? blue : hot ? cyan : modal ? white : ice;
    const bool caution = id == Discard || id == Replace || id == SwitchDocument;
    if (accent || hot || !plain) fill(list, r, bg);
    if (modal && !plain && !accent) outline(list,r,sky);
    if (b.checked) {
        const int dot = layout_.px(2);
        fill(list,{r.x+(r.width-6*dot)/2,bottom(r)-3*dot,6*dot,dot},white);
    }
    if (focused) outline(list, inset(r,2), accent ? white : blue);
    label(list, inset(r,2), b.label, !enabled ? muted : accent ? white : caution ? warning : ink);
}

bool App::bar_enabled(const Button& b) const {
    switch (b.action.id) {
    case Undo: return can_undo();
    case Redo: return doc().redo_depth() != 0;
    case Save: return !saving() && !reading();
    default: return b.action.enabled;
    }
}

void App::draw_bar(List& list) {
    const auto px = [&](int v) { return layout_.px(v); };
    fill(list, layout_.bar, ice);
    fill(list, {0,px(38),layout_.bar.width,px(1)}, sky);
    fill(list, {0,layout_.bar.height-px(1),layout_.bar.width,px(1)}, sky);
    label(list, {0,0,px(128),px(38)}, practice_ ? u8"筆圧調整" : u8"Slopigment", blue);
    if (!practice_) {
        label(list, {0,px(43),px(68),px(34)}, u8"太さ px");
        label(list, {layout_.bar.width-px(160),0,px(156),px(38)},
              (dirty_ ? u8"未保存　" : u8"")+number(zoom_)+u8"%", blue);
    }
    for (auto b : bar_) {
        const auto id = b.action.id;
        if (id == FreeText) {
            if (running()) b.label = u8"処理中 F8";
            if (ai_->page() == aw::Page::Result) { b.label = u8"結果あり F8"; b.checked = true; }
        }
        if (id >= Size2 && id <= Size36) b.checked = sizes[id-Size2] == diameter();
        b.action.enabled = bar_enabled(b);
        button(list,b,false);
    }
}

void App::draw_status(List& list) const {
    auto r = layout_.status;
    r.width -= layout_.gauge.width;
    fill(list, r, ice);
    const bool hint = !ai_->active() && !overlay_.active() && !practice_ &&
        ((hover_ && (hover_ <= desktop::control_count || hover_ >= PanelBase)) ||
         (!hover_ && focus_ >= PanelBase));
    const auto help = guide(C::Prompt) ? C::Prompt : C::Results;
    if (hint && hover_ == control(help)) label(list,r,u8"使い方とキーボード操作を表示");
    else label(list,r,hint ? ui_.hint() : View(status_));
}

void App::draw_gauge(List& list) const {
    const auto px = [&](int v) { return layout_.px(v); };
    const auto r = layout_.status;
    fill(list, layout_.gauge, ice);
    label(list, {layout_.gauge.x,r.y,px(108),r.height},u8"筆圧 "+number(pressure_)+u8"%",blue);
    Rect m{r.width-px(126),r.y+px(12),px(110),px(8)};
    fill(list,m,sky);
    m.width = m.width*pressure_/100;
    fill(list,m,blue);
}

void App::panels(Frame& frame) {
    const auto& l = workspace().layout();
    const int top = layout_.bar.height;
    const auto px = [&](int v) { return layout_.px(v); };
    auto& list = frame.foreground;
    const bool modal = overlay_.active() || ai_->active();
    bool dots = false;
    if (pixel_ui_) {
        const auto v = l.viewport;
        panel_pixels_.resize(std::size_t(v.width)*v.height);
        dots = desktop_snapshot(workspace(),doc()).render(panel_pixels_,desktop::Paper::Preserve);
        if (dots) {
            const int left = layout_.view.x, end = right(layout_.view);
            if (left) frame.images.push_back({{0,top,left,v.height},panel_pixels_,v.width,0});
            if (end < v.width)
                frame.images.push_back({{end,top,v.width-end,v.height},panel_pixels_,v.width,end});
            if (!modal && hover_ && hover_ <= control(C::Panels)) outline(list,inset(bounds(hover_),1),blue);
        }
    }

    // The inspector, including mirrored eye/lock targets, slider and page
    // navigation, has exactly one owner in both display modes.
    const auto* color = ui_.find(C::Color);
    const auto* toggle = ui_.find(C::Assistant);
    const auto* prompt = ui_.find(C::Prompt);
    const auto* results = ui_.find(C::Results);
    for (auto& op : ui_.draw()) {
        const auto r = op.bounds;
        if (l.tools.contains(r.x,r.y) || (modal && op.op == surface::Op::Outline)) continue;
        if (op.op == surface::Op::Text) {
            if (color && color->action.bounds.contains(r.x,r.y))
                op.text = (r.width >= px(80) ? u8"濃度 " : u8"")+number(density_)+u8"%";
            if (toggle && toggle->action.bounds.contains(r.x,r.y) && !l.assistant.contains(r.x,r.y)) {
                op.text = l.assistant.visible() ? u8"AI −" : u8"AI +";
                if (ai_->page() == aw::Page::Result) op.text += u8" *";
            }
            if (l.assistant.contains(r.x,r.y)) {
                if (prompt && prompt->action.bounds.contains(r.x,r.y))
                    op.text = guide(C::Prompt) ? u8"使い方" : running() ? u8"状況・中止" : u8"相談・添削";
                else if (results && results->action.bounds.contains(r.x,r.y))
                    op.text = guide(C::Results) ? u8"使い方" : u8"結果を読む";
                else if (!r.y) op.text = running() ? u8"処理中" :
                    ai_->page() == aw::Page::Result ? u8"結果あり" : u8"未送信";
            }
        }
        op.bounds = offset(r,top);
        list.push_back(std::move(op));
    }
    if (dots) return;

    // Only the tool column is narrower than the desktop layout. Draw the
    // theme's glyphs and state marks at the same snapped bounds used for hits.
    fill(list,layout_.tools,panel);
    auto style = l;
    style.text_px = layout_.font;
    style.dot_px = px(2);
    const auto colors = skin_.colors();
    static constexpr View names[]{u8"",u8"ブラシ",u8"消す",u8"移動",u8"採色",u8"太さ",
                                  u8"戻す",u8"進む",u8"表示"};
    for (const auto& item : ui_.items()) {
        const auto c = item.id.control;
        if (c < C::Brush || c > C::Panels) continue;
        const auto r = bounds(item.id);
        const auto id = control(c);
        const bool focused = !modal && (hover_ == id || focus_ == id);
        const bool active = item.checked && c <= C::Picker;
        // The 8x8 glyph needs space for the theme frame even at half scale.
        const int caption = std::min(px(19),r.height-8-2*(std::max(2,style.focus_px)+2));
        auto icon = r;
        icon.height -= caption;
        const auto start = list.size();
        const bool enabled = panel_enabled(item);
        if (skin_.button(list,style,{id,icon,enabled},focused ? id : 0,{},item.glyph,active)) {
            // Keep the idle rail continuous, with just one accent for selection.
            for (auto n=start; n<list.size(); ++n) {
                auto& rgb = list[n].rgb;
                if (rgb == colors.edge || rgb == colors.face || rgb == colors.disabled) rgb = panel;
                else if (rgb == colors.selected) rgb = cyan;
                else if (rgb == colors.ink) rgb = active ? blue : ink;
            }
        }
        const auto title = c == C::Size ? number(diameter())+u8" px" :
            c == C::Panels ? Text(l.inspector.visible() ? u8"畳む" : u8"展開") : Text(names[int(c)]);
        const Rect box{r.x,bottom(r)-caption,r.width,caption};
        if (!skin_.label(list,style,box,title,enabled))
            label(list,box,title,enabled ? ink : muted);
    }
}
} // namespace slopigment::studio::gui
