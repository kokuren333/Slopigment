// SPDX-License-Identifier: Apache-2.0
#include "product/gui/draw.hpp"
#include "product/gui/export.hpp"
#include <utility>

namespace slopigment::studio::gui {
void App::notify(Text value) {
    status_ = std::move(value);
    if (workbench_ && !practice_) workbench_->notice(status_);
    status_changed_ = true;
}

LayerInfo App::selected() const {
    for (auto i=layers().layer_count(); i>1; --i) {
        const auto layer = layers().layer_at(i-1);
        if (layer.id == layers().selected_id()) return layer;
    }
    return {};
}

void App::sync_panels(bool repaint) {
    if (workbench_) {
        workbench_->sync(Bounds{},ai_->preview_id());
        studio_layout();
        return;
    }
    ui_.sync(*session_);
    drain_preview();
    chrome_ |= repaint;
}

std::optional<LayerId> App::layer_row(Id id) const {
    if (page_ != Page::Layers || id < Row || id-Row >= Id(rows_)) return {};
    const auto index = std::size_t(page_index_)*rows_ + (id-Row);
    if (index >= layers().layer_count()-1) return {};
    return layers().layer_at(layers().layer_count()-1-index).id;
}

// The menu, shortcuts and permanent inspector all use the same checked edits.
void App::layer(Id id) {
    using Edit = ux::Edit;
    const auto target = doc().target();
    const auto current = selected();
    ux::Command command{Edit::Create,target};
    if (id >= Row) {
        const auto row = layer_row(id);
        if (!row) return;
        command = {Edit::Select,target,*row};
    } else if (id == Lock) command = {Edit::Locked,target,current.id,!doc().locked(current.id)};
    else if (id == Visibility) command = {Edit::Visible,target,current.id,!current.visible};
    else if (id >= Opacity25 && id <= Opacity100)
        command = {Edit::Opacity,target,current.id,opacity_value(id)};
    else if (id != NewLayer) return;
    if (ux::apply(*session_,command) == Verdict::Ready) {
        dirty_ |= target != doc().target();
        if (id == Visibility || (id >= Opacity25 && id <= Opacity100)) raster(canvas_bounds());
        notify(u8"選択中の層 "+number(layers().selected_id())+u8"　SLPJ に層を保存できます");
    } else notify(u8"レイヤー操作を完了できませんでした");
    sync_panels();
    if (page_ == Page::Layers) {
        if (id >= Row) dismiss();
        else show(Page::Layers, id == NewLayer ? 0 : page_index_);
    }
}

void App::activate(Id id) {
    if (!id || press_ || blocked() || ai_->active()) return;
    if (overlay_.active()) {
#ifdef SLOPIGMENT_SHAREDSESSION
        if (creation_card()) { creation_action(id); return; }
#endif
        if (id == Back) { back(); return; }
        if (id == Previous || id == Next) { turn(id == Previous ? -1 : 1); return; }
        if (page_ == Page::Layers) { layer(id); return; }
#ifdef SLOPIGMENT_SHAREDSESSION
        if (page_ == Page::Mcp) { mcp_action(id); return; }
        if (page_ == Page::Sharing || page_ == Page::ShareReview) { sharing_action(id); return; }
#endif
        if (page_ == Page::Inspect && id == SaveCopy) {
            if (opened_->writable()) request_file(opened_->psd ? Format::Psd : Format::Png);
            return;
        }
        if (page_ == Page::Inspect && id == ApplyInk) { apply_ink(); return; }
        if (page_ == Page::Inspect && id == ImportFile) { import_image(); return; }
        if (page_ == Page::Switch && id == SwitchDocument) { switch_document(); return; }
        dismiss();
    }
    if (practice_) { practice(id); return; }
    if (id <= desktop::control_count) { choose(static_cast<C>(id-1)); return; }
    if (id >= Size2 && id <= Size36) {
        radius_ = sizes[id-Size2]/2;
        chrome_ = true;
        return;
    }
    switch (id) {
    case FileMenu: show(Page::File); break;
#ifdef SLOPIGMENT_SHAREDSESSION
    case ShareMenu: sharing_action(id); break;
    case McpMenu: mcp_action(id); break;
#endif
    case EditMenu: show(Page::Edit); break;
    case ViewMenu: show(Page::ViewMenu); break;
    case AiMenu: show(Page::AI); break;
    case HelpMenu: show(Page::Help); break;
    case LayerMenu: choose(C::Layers); break;
    case FreeText: case Settings: case ReloadModels: start_prompt(id == ReloadModels); break;
    case Practice: practice(Practice); break;
    case PixelUI: pixel_ui_ = !pixel_ui_; arrange(); break;
    case Undo: case Redo: history(id == Redo); break;
    case Save: case SaveAs: case SaveClose: request_file(Format::Slpj,id == SaveClose,id == SaveAs); break;
    case WritePng: request_file(Format::Png); break;
    case OpenFile: request_file(Format::Open); break;
    case Quit: close_requested(); break;
    case Discard: exit_ = true; break;
    case Export: show(Page::Export); break;
    case WritePsd: request_file(Format::Psd); break;
    case Replace: save_to(std::exchange(pending_path_,{})); break;
    default: break;
    }
    complete_request();
}

void App::close_requested() {
#ifdef SLOPIGMENT_SHAREDSESSION
    if (sharing_) stop_sharing();
#endif
    if (blocked() || page_ == Page::Unsaved) return;
    if (saving()) { notify(u8"書き出し中です。完了後に閉じてください"); return; }
    if (workbench_ && workbench_->inking()) {
        workbench_->end_ink();
        dispatch_request();
    }
    if (press_ && press_->gesture == Gesture::Ink) {
        (void)filter_.cancel();
        if (doc().drawing()) {
            auto result = session_->mapped_ink({Event::End,press_->pointer,{}},{});
            raster(result.damage);
            dirty_ |= result.committed;
        }
        release();
    }
    capture_lost();
    if (ai_->active()) { close_ai(); return; }
    if (overlay_.active()) { back(); return; }
    if (workbench_ && workbench_->menu()) { key({Key::Escape}); return; }
    if (practice_) practice(Back);
    if (unsaved()) show(Page::Unsaved);
    else exit_ = true;
}

void App::choose(C c) {
    if (c == C::Layers) {
        std::size_t index = 0;
        while (index+1 < layers().layer_count() &&
               layers().layer_at(layers().layer_count()-1-index).id != layers().selected_id()) ++index;
        show(Page::Layers,int(index/6));
        return;
    }
    if (c >= C::Color && !workspace().layout().inspector.visible()) {
        session_->activate(C::Panels);
        arrange();
    }
    const auto before = doc().target();
    if (ui_.find(c)) finish_panel(ui_.activate(*session_,c),before);
    else {
        // A menu can reach a desktop action hidden by a compact layer page.
        auto action = session_->activate(c);
        if (action != desktop::Action::Ignored) {
            ui_.sync(*session_);
            finish_panel({{true,control(c)},c,Verdict::Ready,action},before);
        }
    }
}

void App::route_panel(surface::Input event) {
    using E = surface::Event;
    const auto before = doc().target();
    const auto input = local_input(event);
    if (input.kind==E::Down && ui_.hit_test(input.x,input.y)==C::Undo && !can_undo()) {
        release();
        return;
    }
    if (input.kind==E::Activate && ui_.focus()==C::Undo && !can_undo()) return;
    auto result = ui_.route(*session_,input);
    if ((input.kind==E::Next || input.kind==E::Previous) && ui_.focus()==C::Undo && !can_undo())
        result = ui_.route(*session_,input);
    if (!result.event.consumed) return;
    focus_ = panel_id(ui_.focus());
    if (event.kind == surface::Event::Up) release();
    finish_panel(result,before);
}

void App::finish_panel(ux::Result result, Target before) {
    using P = ux::Part;
    chrome_ = true;
    if (result.verdict != Verdict::Ready) {
        notify(u8"現在は実行できません。対象の層を確認してください");
        return;
    }
    if (!result.event.invoke) return;
    // Workspace has already invoked the desktop or layer command. Only the
    // requested follow-up (for example Undo) remains to be performed here.
    const auto id = result.invoked;
    if (id.part != P::Desktop) {
        if (doc().target() != before) {
            dirty_ = true;
            if (id.part == P::Eye || id.part == P::Less || id.part == P::More || id.part == P::Opacity)
                raster(canvas_bounds());
            notify(u8"選択中の層 "+number(layers().selected_id()));
        }
        drain_preview();
        return;
    }
    if (guide(id.control)) {
        if (id.control == C::Prompt) session_->activate(C::Canvas);
        show(Page::Help);
        return;
    }
    switch (result.request) {
    case desktop::Action::Undo: case desktop::Action::Redo:
        history(result.request == desktop::Action::Redo); return;
    case desktop::Action::ChooseColor:
        density_ = next_density(density_);
        notify(u8"ブラシの濃度 "+number(density_)+u8"%"); break;
    case desktop::Action::Navigate: zoom_ = 100; pan_x_ = pan_y_ = 0; arrange(); break;
    case desktop::Action::AdjustSize: radius_ = next_radius(radius_); break;
    case desktop::Action::ReviewResults: start_prompt(); break;
    default: break;
    }
    switch (id.control) {
    case C::Hand: notify(u8"ドラッグで移動　ホイールで拡大・縮小"); break;
    case C::Picker: notify(u8"紙の上から濃度を採取　B でブラシ"); break;
    case C::Brush: notify(u8"ブラシ　B"); break;
    case C::Eraser: notify(u8"消しゴム　E"); break;
    case C::LeftHand: case C::Panels: case C::Assistant: arrange(); break;
    case C::Prompt: start_prompt(); break;
    default: break;
    }
    drain_preview();
}
} // namespace slopigment::studio::gui
