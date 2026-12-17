// SPDX-License-Identifier: Apache-2.0
#include "product/gui/draw.hpp"
#ifdef SLOPIGMENT_COLORPROJECT
#include "product/generation/api.hpp"
#endif
#ifdef SLOP_PANEL_host
#include "product/panels/host/host.hpp"
#endif
#include <utility>

namespace slopigment::studio::gui {
using Action = input::Action;
using Source = input::Source;
using E = surface::Event;

Id App::panel_id(ux::Id id) const {
    const auto* item = ui_.find(id);
    if (!item) return 0;
    return id.part == ux::Part::Desktop ? control(id.control) : PanelBase + item->action.id;
}

Rect App::bounds(ux::Id id) const {
    if (workbench_) {
#ifdef SLOP_PANEL_host
        if (dock_ && dock_->layout().exclusive) return {};
#endif
        const auto* item = on_workbench() ? workbench_->find(id) : nullptr;
        return item ? item->action.bounds : Rect{};
    }
    const auto* item = ui_.find(id);
    if (!item) return {};
    if (id == C::Canvas) return layout_.view;
    auto r = offset(item->action.bounds,layout_.bar.height);
    if (id.control >= C::Brush && id.control <= C::Panels) {
        const auto tools = workspace().layout().tools;
        r.x += layout_.tools.x-tools.x;
        r.width -= tools.width-layout_.tools.width;
    }
    return r;
}

// Inverse of the thin tool-column layout. A release in reclaimed paper space
// must never hit the wider desktop button beneath that space.
surface::Input App::local_input(surface::Input e) const {
    const auto tools = workspace().layout().tools;
    if (layout_.view.contains(e.x,e.y)) {
        const auto canvas = ui_.canvas();
        e.x = std::clamp(e.x,canvas.x,right(canvas)-1);
    } else if (layout_.tools.contains(e.x,e.y)) {
        const int pad = (tools.width-workspace().layout().bounds(C::Brush).width)/2;
        if (e.x >= right(layout_.tools)-pad) e.x += right(tools)-right(layout_.tools);
        else e.x += tools.x-layout_.tools.x;
    }
    e.y -= layout_.bar.height;
    return e;
}

Rect App::bounds(Id id) const {
    if (ai_->active()) {
        for (auto a : ai_->actions()) if (assistant_id(aw::Command(a.id)) == id) return a.bounds;
        return {};
    }
    if (on_workbench()) {
#ifdef SLOP_PANEL_host
        if (dock_ && dock_->available()) {
            if (id>=dockui::Open) return dock_->bounds(id);
            if (dock_->layout().exclusive) return {};
        }
#endif
        if (id && id <= desktop::control_count) return bounds(ux::Id{C(id-1)});
        return workbench_->bounds(id);
    }
    const auto& buttons = overlay_.active() ? items_ : bar_;
    for (const auto& b : buttons) if (b.action.id == id) return b.action.bounds;
    if (!overlay_.active() && !practice_) {
        if (id && id <= desktop::control_count) return bounds(ux::Id{static_cast<C>(id-1)});
        if (id >= PanelBase) for (const auto& item : ui_.items())
            if (item.action.id == id-PanelBase) return bounds(item.id);
    }
    return {};
}

Id App::hit(int x, int y) const {
    const auto& buttons = overlay_.active() ? items_ : bar_;
    for (const auto& b : buttons)
        if (b.action.bounds.contains(x,y))
            return (overlay_.active() ? b.action.enabled : bar_enabled(b)) ? b.action.id : 0;
    if (overlay_.active() || practice_ || layout_.view.contains(x,y)) return 0;
    const auto e = local_input({E::Move,x,y});
    return panel_id(ui_.hit_test(e.x,e.y));
}

bool App::mouse_captured() const {
#ifdef SLOP_PANEL_host
    if (dock_ && dock_->mouse_captured()) return true;
#endif
    return (press_ && press_->source == Source::Mouse) || (workbench_ && workbench_->mouse_captured());
}

void App::release() {
    const bool ink = press_ && press_->gesture == Gesture::Ink;
    press_.reset();
    if (pressure_) status_changed_ = true;
    pressure_ = 0;
    if (ink) {
        if (pending_size_) resize(*std::exchange(pending_size_,{}));
        else {
            // Keep the inspector's command target current after every stroke.
            // Repaint the rails only if their visible state changed.
            const auto* undo = ui_.find(C::Undo);
            const auto* redo = ui_.find(C::Redo);
            sync_panels(refresh_after_ink_ || !undo || !redo ||
                        undo->action.enabled != can_undo() ||
                        redo->action.enabled != (doc().redo_depth() != 0));
        }
        refresh_after_ink_ = false;
    }
}

void App::capture_lost(std::optional<std::uint32_t> pointer) {
#ifdef SLOP_PANEL_host
    if (dock_ && dock_->captured()) {
        dock_->capture_lost(pointer);
        return;
    }
#endif
    if (workbench_ && workbench_->captured()) {
        workbench_->capture_lost(pointer);
        if (!workbench_->captured()) dispatch_request();
        return;
    }
    if (!press_ || (pointer && press_->pointer != pointer)) return;
    const auto p = *press_;
    if (p.gesture == Gesture::Ink) {
        (void)filter_.cancel();
        if (doc().drawing()) raster(session_->mapped_ink({Event::Cancel,p.pointer,{}},{}).damage);
    } else if (p.gesture == Gesture::Trial) {
        measure_trial({Source::Pen, p.pointer, Action::Cancel}, device_);
        if (trial_.busy()) { // a stamped session rejects the unstamped cancel
            trial_.reset();
            notify(u8"試し書きを中断しました。弱い筆圧から再測定してください");
        }
    } else if (p.gesture == Gesture::Panel) {
        ui_.cancel();
    } else if (ai_->active()) {
        if (p.gesture == Gesture::Area) { area_box_ = {}; redraw(); }
        (void)ai_->route({E::Cancel});
        ai_->resize({layout_.client.width,layout_.client.height,layout_.dpi});
        refresh_ai();
    } else if (overlay_.active()) {
        overlay_.route({E::Cancel});
        rebuild(); // restore a safe focus even when a destructive press was lost
    }
    release();
    hover_ = 0;
    chrome_ = true;
}

void App::focus_lost() {
    capture_lost();
    end_composition();
    if (workbench_) {
        workbench_->focus_lost();
        studio_layout();
    } else {
        session_->key(desktop::Key::Hand, false);
        ui_.cancel();
        sync_panels();
    }
    hover_ = 0;
    if (overlay_.active()) rebuild();
    if (ai_->active() && ai_->page() != aw::Page::Draft) {
        ai_->resize({layout_.client.width,layout_.client.height,layout_.dpi});
        refresh_ai();
    }
    chrome_ = true;
}

void App::pointer(input::PointerInput p, input::TrialDevice dev) {
    if (p.source != Source::Pen && p.source != Source::Mouse) return;
    if (workbench_ && (!on_workbench() || blocked())) {
        workbench_->retire(p);
#ifdef SLOP_PANEL_host
        if (dock_) dock_->retire(p);
#endif
    }
    if (blocked()) return;
    if (p.source == Source::Pen) {
        if (p.action == Action::Disconnect) axes_.erase(dev);
        else if (p.pressure || p.pressure_expected) axes_.insert(dev);
        else p.pressure_expected = axes_.contains(dev);
    }
    if (on_workbench()) { studio_pointer(p,dev); return; }
    if (press_ && ((p.action != Action::Disconnect && press_->pointer != p.pointer) ||
                   press_->source != p.source ||
                   (p.source == Source::Pen && dev != press_device_))) return;
    if (p.action == Action::Cancel || p.action == Action::Disconnect) {
        if (press_ && press_->gesture == Gesture::Ink) stroke(p);
        else if (press_ && press_->gesture == Gesture::Trial) measure_trial(p,dev);
        else if (!press_ && p.action == Action::Disconnect) (void)filter_.process(p);
        else capture_lost();
        return;
    }
    const bool down = p.action == Action::Down, up = p.action == Action::Up;
    const bool in_range = p.source == Source::Mouse || p.in_range;
    if (down && (press_ || !p.contact || !in_range)) return;
    if (down) press_device_ = dev;
    // Off-client drags may carry negative or very distant device positions.
    p.x = std::clamp(p.x,-1048576,1048576);
    p.y = std::clamp(p.y,-1048576,1048576);
    if (press_ && (press_->gesture == Gesture::Ink || press_->gesture == Gesture::Trial)) {
        if (press_->gesture == Gesture::Trial) measure_trial(p, dev);
        else stroke(p);
        return;
    }
    if (press_ && !up && (!p.contact || !in_range)) {
        capture_lost();
        return;
    }
    if (press_ && press_->gesture == Gesture::Pan) {
        if (up) { release(); return; }
        pan_x_ += p.x-press_->x;
        pan_y_ += p.y-press_->y;
        press_->x = p.x;
        press_->y = p.y;
        arrange();
        return;
    }
    const auto edge = down ? E::Down : up ? E::Up : E::Move;
    if (ai_->active()) {
        if (composing() || (!down && !press_)) return;
        if (ai_->selecting() && workbench_ &&
            ((press_ && press_->gesture == Gesture::Area) ||
             (down && !ai_box_.contains(p.x,p.y) && workbench_->layout().visible.contains(p.x,p.y)))) {
            select_area(p);
            return;
        }
        if (down) press_ = Press{Gesture::Assistant,p.pointer,p.source};
        auto result = ai_->route({edge,p.x,p.y,p.pointer});
        if (up) {
            release();
            if (!result.event.invoke && ai_->page() != aw::Page::Draft)
                ai_->resize({layout_.client.width,layout_.client.height,layout_.dpi});
        }
        update_ai(std::move(result));
        return;
    }
    const auto id = in_range || up ? hit(p.x,p.y) : 0;
    const bool prior_chrome = chrome_;
    const bool changed = id != hover_;
    if (changed) {
        hover_ = id;
        if (overlay_.active()) overlay_changed_ = true;
        else chrome_ = true;
    }
    if (overlay_.active()) {
        if (down) {
            // A press begun before the consent or comparison frame was
            // presented cannot become a confirmation on a later release.
            if (!sharing_action_ready(id)) return;
            press_ = Press{Gesture::Overlay,p.pointer,p.source,id,p.x,p.y};
            overlay_.route({E::Down,p.x,p.y,p.pointer});
            overlay_changed_ = true;
        } else if (press_) {
            const auto result = overlay_.route({edge,p.x,p.y,p.pointer});
            if (!up) return;
            const auto held = *press_;
            release();
            overlay_changed_ = true;
            if (result.invoke) activate(result.invoke);
            else if (menu(page_) && !card_.contains(held.x,held.y) && !card_.contains(p.x,p.y))
                dismiss();
            else if (held.id) rebuild();
        }
        return;
    }
    if (press_ && press_->gesture == Gesture::Panel) {
        route_panel({edge,p.x,p.y,p.pointer});
        return;
    }
    if (press_) {
        if (up) {
            const auto original = press_->id;
            release();
            chrome_ = true;
            if (id == original) activate(id);
        }
        return;
    }
    if (!down) {
        if (changed && !practice_) (void)ui_.route(*session_,local_input({E::Move,p.x,p.y,p.pointer}));
        return; // hover and orphaned releases cannot start a gesture
    }
    menu_focus_ = false;
    if (!practice_ && p.y >= layout_.view.y && p.y < bottom(layout_.view)) {
        if (!layout_.view.contains(p.x,p.y)) {
            if (p.x < 0 || p.x >= layout_.client.width) return;
            press_ = Press{Gesture::Panel,p.pointer,p.source,id};
            route_panel({E::Down,p.x,p.y,p.pointer});
            return;
        }
        (void)ui_.route(*session_,local_input({E::Down,p.x,p.y,p.pointer}));
    } else ui_.cancel();
    if (id) {
        focus_ = id;
        press_ = Press{Gesture::Button, p.pointer, p.source, id};
        chrome_ = true;
        return;
    }
    if (practice_) {
        if (p.source == Source::Pen && layout_.sheets[0].contains(p.x,p.y)) {
            press_ = Press{Gesture::Trial, p.pointer, p.source};
            measure_trial(p,dev);
        }
        return;
    }
    if (!layout_.view.contains(p.x,p.y)) return;
    const bool old_focus = focus_ != control(C::Canvas);
    focus_ = control(C::Canvas);
    if (workspace().tool() == C::Hand) {
        press_ = Press{Gesture::Pan, p.pointer, p.source, 0, p.x,p.y};
        return;
    }
    const auto r = layout_.paper;
    if (!r.contains(p.x,p.y)) return;
    if (workspace().tool() == C::Picker) {
        const auto x = int(std::int64_t(p.x-r.x)*layers().width()/r.width);
        const auto y = int(std::int64_t(p.y-r.y)*layers().height()/r.height);
        int gray;
#ifdef SLOPIGMENT_COLORPROJECT
        if (layers().has_color()) {
            const auto c = generation::composite(doc(),x,y);
            gray = (2126*c.r+7152*c.g+722*c.b+5000)/10000;
        } else
#endif
        gray = layers().sample_gray(x,y);
        density_ = std::max(1, ((65535-gray)*100+32767)/65535);
        notify(u8"採取した濃度 "+number(density_)+u8"%");
        chrome_ = true;
        return;
    }
    if (doc().check(doc().target()) != Verdict::Ready) {
        notify(u8"層のロックまたは非表示を解除してください");
        return;
    }
    if (p.source == Source::Pen) {
        trial_.change_device(dev);
        device_ = dev;
        notify(p.pressure || p.pressure_expected ? u8"ペン入力　筆圧で濃さを調整" : u8"ペン入力　固定濃度");
    } else notify(u8"マウス　固定濃度");
    const auto curve = trial_.current();
    if (curve.points != filter_curve_.points || curve.fixed != filter_curve_.fixed) {
        filter_curve_ = curve;
        filter_ = input::InputFilter(curve);
    }
    press_ = Press{Gesture::Ink, p.pointer, p.source};
    // A tip may jump straight from hovering a tool to touching paper. Clear
    // that highlight at release without delaying the first dab or dropping
    // any redraw that was already queued before the contact.
    chrome_ = prior_chrome;
    refresh_after_ink_ = old_focus || changed;
    stroke(p);
}

void App::wheel(int steps) {
    const auto v = layout_.view;
    wheel(steps,v.x+v.width/2,v.y+v.height/2);
}

void App::wheel(int steps, int x, int y) {
    if (!steps || blocked() || press_ || composing()) return;
    if (ai_->active()) { ai_key({steps > 0 ? Key::PageUp : Key::PageDown}); return; }
    if (overlay_.active()) { turn(steps > 0 ? -1 : 1); return; }
    if (on_workbench()) {
#ifdef SLOP_PANEL_host
        if (dock_ && (dock_->captured() || dock_->contains(x,y))) {
            if (y<dock_->layout().body.y) dock_->wheel(steps);
            return;
        }
#endif
        workbench_->wheel(steps,x,y);
        studio_layout();
        return;
    }
    if (!practice_) {
        zoom_ = std::clamp(zoom_+(steps > 0 ? 25 : -25), 25, 400);
        arrange();
    }
}

void App::key(Keys k) {
    if (blocked()) return;
#ifdef SLOP_PANEL_host
    if (on_workbench() && dock_ && dock_->key(k)) {
        if (!workbench_->captured()) studio_layout();
        return;
    }
#endif
    if (on_workbench()) {
        workbench_->key(k);
        dispatch_request();
        return;
    }
    if (ai_->active()) {
        if (k.down && !press_) ai_key(k);
        else if (k.down && k.key == Key::Escape && !k.repeat) capture_lost();
        return;
    }
    if (!k.down) {
        if (k.key == Key::Space && session_->key(desktop::Key::Hand,false) != desktop::Action::Ignored &&
            !press_) sync_panels();
        return;
    }
    if (composing()) return;
    if (k.key == Key::Escape) {
        if (k.repeat) return;
        if (press_) { capture_lost(); return; }
        if (overlay_.active()) back();
        else if (practice_) practice(Back);
        else {
            menu_focus_ = false;
            focus_ = control(C::Canvas);
            route_panel({E::Escape});
        }
        return;
    }
    if (press_) return;
    if (overlay_.active()) {
        if (k.key == Key::PageUp || k.key == Key::PageDown) {
            turn(k.key == Key::PageUp ? -1 : 1);
            return;
        }
        if (k.key == Key::Enter || k.key == Key::Space) {
            if (!k.repeat) activate(overlay_.route({E::Activate}).invoke);
            return;
        }
        const bool prev = k.key == Key::Left || k.key == Key::Up || (k.key == Key::Tab && k.shift);
        if (prev || k.key == Key::Tab || k.key == Key::Right || k.key == Key::Down) {
            overlay_.route({prev ? E::Previous : E::Next});
            overlay_changed_ = true;
        }
        return;
    }
    if (practice_) {
        if (k.key == Key::R) practice(ResetTrial);
        if (k.key == Key::D) practice(DefaultTrial);
        if (k.key == Key::Enter) practice(ApplyTrial);
        return;
    }
    if (k.repeat && !(k.ctrl && (k.key == Key::Z || k.key == Key::Y))) return;
    if (k.key == Key::F10) {
        menu_focus_ = !menu_focus_;
        focus_ = menu_focus_ ? Id(FileMenu) : control(C::Canvas);
        chrome_ = true;
        return;
    }
    if (menu_focus_) {
        if (k.key == Key::Left || (k.key == Key::Tab && k.shift))
            focus_ = focus_ <= FileMenu ? Id(HelpMenu) : focus_-1;
        else if (k.key == Key::Right || k.key == Key::Tab)
            focus_ = focus_ >= HelpMenu ? Id(FileMenu) : focus_+1;
        else if (k.key == Key::Down || k.key == Key::Enter || k.key == Key::Space) activate(focus_);
        else menu_focus_ = false;
        chrome_ = true;
        if (menu_focus_) return;
    }
    if (k.ctrl) {
        if (auto id = history_shortcut(k)) history(id == Redo);
        else if (k.key == Key::S) activate(k.shift ? SaveAs : Save);
        else if (k.key == Key::O) activate(OpenFile);
        else if (k.key == Key::N && k.shift) layer(NewLayer);
        return;
    }
    switch (k.key) {
    case Key::F6: activate(PixelUI); break;
    case Key::F8: start_prompt(); break;
    case Key::P: practice(Practice); break;
    case Key::Space: session_->key(desktop::Key::Hand); sync_panels(); break;
    case Key::Up: case Key::Left: route_panel({E::Previous}); break;
    case Key::Down: case Key::Right: route_panel({E::Next}); break;
    case Key::Enter: route_panel({E::Activate}); break;
    case Key::B: choose(C::Brush); break;
    case Key::E: choose(C::Eraser); break;
    case Key::Tab: choose(C::Panels); break;
    default: break;
    }
}
} // namespace slopigment::studio::gui
