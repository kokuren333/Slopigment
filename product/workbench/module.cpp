// SPDX-License-Identifier: Apache-2.0
#include "product/workbench/detail.hpp"
#include <stdexcept>

namespace slopigment::studio::workbench {
Workspace::Impl::Impl(Session& s,Services config,const Impl* old,bool imported)
    : session(s),ws(s.workspace()),doc(s.document()),stack(doc.layers()),
      services(std::move(config)),art(s,stats) {
    if (services.high_contrast) {
        colors.menu=0x141414; colors.panel=0x202020; colors.rail=0x191919;
        colors.head=0x292929; colors.context=0x252525; colors.edge=0x090909;
        colors.ink=0xffffff; colors.soft=0xeeeeee; colors.dim=0xb7b7b7;
        colors.track=0x989898; colors.rule=0x717171; colors.accent=0xffcc93;
        colors.focus=0xffffee; colors.chosen=0x493421;
    }
    items.reserve(80);
    damage.reserve(12);
    if (old) {
        size=old->size;
        density=old->density;
        previous=old->previous;
        pressure=old->pressure;
        pressure_width=old->pressure_width;
        shape=old->shape;
        grain=old->grain;
        deposition=old->deposition;
        spacing=old->spacing;
        stabilization=old->stabilization;
        services.curve=old->services.curve;
        fold_brush=old->fold_brush;
        fold_inspector=old->fold_inspector;
        fold_nav=old->fold_nav;
        capture=old->capture;
        capture.release();
        generation=old->generation;
        serial=old->serial;
        unsaved=imported;
    }
    resize(old ? old->l.viewport : ws.layout().viewport);
}

bool Workspace::Impl::can_configure() const {
    using Phase=desktop::Phase;
    return model.phase!=Phase::Running && model.phase!=Phase::Ready && model.phase!=Phase::Applying &&
           model.phase!=Phase::Interrupted && model.phase!=Phase::Recovering;
}

bool Workspace::Impl::handled(gui::Command id) const {
    const auto& bound=services.handled;
    return std::find(bound.begin(),bound.end(),id)!=bound.end();
}

const Item* Workspace::Impl::find(Id id) const {
    for (const auto& i:active()) if (i.action.id==id) return &i;
    return nullptr;
}
const Item* Workspace::Impl::find(ux::Id id) const {
    if (id!=ux::Id{}) for (const auto& i:active()) if (i.binding==id) return &i;
    return nullptr;
}
const Item* Workspace::Impl::at(int x,int y) const {
    if (!request) for (const auto& i:active()) if (i.action.bounds.contains(x,y)) return &i;
    return nullptr;
}

bool Workspace::Impl::stale() const { return model!=snapshot(); }

void Workspace::Impl::change(Bounds b,LayerId id) {
    art.invalidate(b,id);
}

void Workspace::Impl::notify(Text message) {
    note=std::move(message);
}

void Workspace::Impl::sync(std::optional<Bounds> changed) {
    if ((press && press->gesture==Gesture::Stroke) || doc.drawing()) {
        external=true;
        return;
    }
    const bool different_size=model.size!=ws.layout().viewport;
    cancel();
    close_popup();
    auto b=art.clip(changed.value_or(art.all));
    b.include(pen_damage);
    if (doc.target()!=model.target || !b.empty()) art.known.clear();
    change(b);
    for (auto& [id,thumb]:art.thumbs) thumb.dirty.include(b);
    change(session.take_preview_damage());
    if (doc.target()!=model.target) unsaved=true;
    refresh=external=false;
    pen_damage={};
    if (different_size) resize(ws.layout().viewport);
    else rebuild();
}

bool Workspace::Impl::idle() {
    if (press && press->gesture!=Gesture::Stroke && deferred && !doc.drawing()) {
        rebuild();
        return true;
    }
    if (press || doc.drawing()) return false;
    if (!(refresh || external || resize_later)) {
        if (!deferred) return false;
        rebuild();
        return true;
    }
#ifdef SLOPIGMENT_LIVEPAINT
    if (refresh && !services.brush.matches(doc.target())) external=true;
#endif
    if (!pen_damage.empty()) {
        art.map.dirty.include(pen_damage);
        if (auto a=art.known.find(model.target.layer);a!=art.known.end()) a->second.include(pen_damage);
        const auto it=art.thumbs.find(model.target.layer);
        if (it!=art.thumbs.end()) it->second.dirty.include(pen_damage);
        pen_damage={};
    }
    if (invalid_ink) notify(u8"描画できません。レイヤーと履歴の容量を確認してください");
    invalid_ink=refresh=false;
    const bool synced=external;
    if (synced) sync(std::nullopt);
    if (resize_later) {
        const auto size_next=*resize_later;
        resize_later.reset();
        resize(size_next);
    } else if (!synced) rebuild();
    return true;
}

void Workspace::Impl::set_tone(int value) {
    value=std::clamp(value,1,100);
    if (density!=value) previous=std::exchange(density,value);
}

Verdict Workspace::Impl::set_stabilization(Target expected,int value) {
    const dockui::brush_panel::SetStabilization command{expected,value};
    const auto status=command.check(doc.target(),
        press || menu || request || doc.drawing() || ws.drawing());
    if (status!=Verdict::Ready) return status;
    // A rebuild must not adopt an unrelated session edit without
    // invalidating the retained paper. Finish pending ink as usual first.
    if (refresh || external || resize_later) idle();
    if (stale()) { sync(std::nullopt); return Verdict::Stale; }
    stabilization=command.value;
    if (focus==Stabilization) preview.reset();
    return Verdict::Ready;
}

Result Workspace::Impl::edit(Item item) {
    Result r{{true,item.action.id},item.binding};
    if (!item.edit) return {{true},{},Verdict::Invalid};
    auto command=*item.edit;
    if (item.action.id==Opacity && preview) command.value=*preview;
    preview.reset();
    r.verdict=ux::apply(session,command);
    r.committed=r.verdict==Verdict::Ready && doc.target()!=command.expected;
    if (r.committed) {
        if (command.edit!=ux::Edit::Select) unsaved=true;
        if (command.edit==ux::Edit::Visible || command.edit==ux::Edit::Opacity)
            r.damage=art.footprint(command.layer);
    }
    r.damage.include(session.take_preview_damage());
    change(r.damage);
    if (r.verdict!=Verdict::Ready) notify(u8"レイヤーを変更できませんでした");
    return r;
}

Result Workspace::Impl::history(bool redo) {
    const auto c=redo ? C::Redo : C::Undo;
    if (redo ? !model.redo : !undo_ready) return {{true},c,Verdict::Invalid};
    const auto action=session.activate(c);
    if (action!=Action::Redo && action!=Action::Undo) return {{true},c,Verdict::Invalid};
    const auto result=redo ? session.redo() : session.undo();
    unsaved|=result.committed;
    change(result.damage);
    // A redo may predate this adapter and affect a nonselected layer.
    if (redo) for (auto& entry:art.known) entry.second.include(result.damage);
    for (auto& entry:art.thumbs) entry.second.dirty.include(result.damage);
    if (!result.committed) notify(u8"対象のレイヤーまたは履歴を確認してください");
    return {{true,redo?Id(gui::Redo):Id(gui::Undo)},c,result.verdict,action,result.damage,result.committed};
}

Result Workspace::Impl::desktop_action(C c) {
    // AI consent, dispatch, recovery and acceptance stay in the host's
    // existing confirmation flow. They have no activation route here.
    if (c>C::Assistant || c==C::Count) return {{true},{},Verdict::Invalid};
    if (c==C::Undo || c==C::Redo) return history(c==C::Redo);
    const auto action=session.activate(c);
    if (action==Action::Ignored) return {{true},c,Verdict::Invalid};
    if (action==Action::ChooseColor && preview) set_tone(*preview);
    if (action==Action::AdjustSize && preview) size=*preview;
    if (action==Action::Navigate) {
        if (l.map.visible()) center_on(mid_x(l.map),mid_y(l.map));
    }
    if (c==C::Assistant) fold_inspector=false;
    if (c==C::Panels && model.tucked && fold_brush && fold_inspector)
        fold_inspector=fold_brush=false;
    if (action==Action::ChooseLayer) {
        fold_inspector=false;
        first=selection;
    }
    if (c==C::Brush || c==C::Eraser || c==C::Hand || c==C::Picker ||
        c==C::Canvas || c==C::Panels) focus=control(C::Canvas);
    const auto region=session.take_preview_damage();
    change(region);
    preview.reset();
    return {{true,control(c)},c,Verdict::Ready,action,region};
}

Result Workspace::Impl::execute(Item item) {
    const Id id=item.action.id;
    if (!item.action.enabled) return {{true},{},Verdict::Invalid};
    note.clear();
    if (menu) close_popup();
    Result r{{true,id},item.binding};
    if (id==gui::FileMenu || id==gui::EditMenu || id==gui::LayerMenu ||
        id==gui::ViewMenu || (id==gui::HelpMenu && !handled(gui::HelpMenu)) || id==DocumentInfo) {
        if (id==gui::LayerMenu && ws.item(C::Layers)) r.request=session.activate(C::Layers);
        menu=id;
        restore_focus=focus;
        hover=focus=0;
        menu_focus=false;
        preview.reset();
    } else if (id==gui::Back) {
        r.event.dismissed=true;
    } else if (id==gui::Undo || id==gui::Redo) {
        r=history(id==gui::Redo);
    } else if (id==gui::NewLayer || id==gui::Visibility || id==gui::Lock ||
               (id>=gui::Opacity25 && id<=gui::Opacity100)) {
        const auto t=model.target;
        if (id==gui::NewLayer) {
            item.binding=Part::Create;
            item.edit=ux::Command{ux::Edit::Create,t};
        } else if (id==gui::Visibility) {
            item.binding={Part::Eye,t.layer};
            item.edit=ux::Command{ux::Edit::Visible,t,t.layer,!selected.visible};
        } else if (id==gui::Lock) {
            item.binding={Part::Lock,t.layer};
            item.edit=ux::Command{ux::Edit::Locked,t,t.layer,!doc.locked(t.layer)};
        } else {
            item.binding={Part::Opacity,t.layer};
            item.edit=ux::Command{ux::Edit::Opacity,t,t.layer,alpha(int(id-gui::Opacity25+1)*25)};
        }
        r=edit(item);
    } else if (item.edit) {
        r=edit(item);
    } else if (id>0 && id<=desktop::control_count) {
        r=desktop_action(C(id-1));
    } else if (id>=gui::Size2 && id<=gui::Size36) {
        size=gui::sizes[id-gui::Size2];
    } else if (id>=Tone && id<Tone+std::size(tones)) {
        set_tone(tones[id-Tone]);
    } else if (id==SwapTone) {
        std::swap(density,previous);
    } else if (id==Pressure) {
        pressure=!pressure;
    } else if (id==PressureWidth) {
        pressure_width=!pressure_width;
    } else if (id==Stabilization && preview) {
        r.verdict=set_stabilization(model.target,*preview);
    } else if (id==Fit || id==Actual) {
        scale=id==Fit ? 0. : 1.;
        pan_x=pan_y=0;
    } else if (id==ZoomIn || id==ZoomOut) {
        zoom(id==ZoomIn ? 1.25:.8,mid_x(l.view),mid_y(l.view));
    } else if (id==FoldBrush) {
        fold_brush=!fold_brush;
    } else if (id==FoldInspector) {
        fold_inspector=!fold_inspector;
    } else if (id==FoldNavigator) {
        fold_nav=!fold_nav;
    } else if (id==PageUp || id==PageDown) {
        if (id==PageUp) first-=std::min(first,capacity);
        else first+=capacity;
    } else if ((id==gui::Save || id==gui::SaveAs || id==gui::OpenFile || id==gui::WritePng ||
                id==gui::Export || id==gui::ShareMenu || id==gui::McpMenu || id==gui::Quit || id==gui::FreeText ||
                id==gui::Settings || id==gui::Practice || id==gui::HelpMenu) && handled(gui::Command(id))) {
        if (((id==gui::Save || id==gui::SaveAs || id==gui::OpenFile || id==gui::WritePng ||
              id==gui::Export) && !file_ready()) ||
            ((id==gui::Settings || id==gui::FreeText) && !can_configure()))
            return {{true},{},Verdict::Invalid};
        request=Request{++serial,gui::Command(id),model.target};
        hover=0;
    } else return {{true},{},Verdict::Invalid};
    rebuild();
    return r;
}

Result Workspace::Impl::activate(Id id) {
    if (request || press || doc.drawing()) return {{true},{},Verdict::Busy};
    idle();
    if (stale()) { sync(std::nullopt); return {{true},{},Verdict::Stale}; }
    const auto* item=find(id);
    if (!item || !item->action.enabled) return {{true},{},Verdict::Invalid};
    if (!menu) {
        if (id!=focus) preview.reset();
        focus=id;
    }
    if (item->track.visible() && !preview) {
        preview=item->value;
        rebuild();
        return {{true}};
    }
    return execute(*item);
}

Result Workspace::Impl::command(gui::Command cmd) {
    if (request || press || doc.drawing()) return {{true},{},Verdict::Busy};
    idle();
    if (stale()) { sync(std::nullopt); return {{true},{},Verdict::Stale}; }
    if (cmd<gui::FileMenu || cmd>=gui::CommandEnd) return {{true},{},Verdict::Invalid};
    if (!menu && cmd==gui::AiMenu) return key({Key::F8});
    if (menu || find(Id(cmd))) return activate(Id(cmd));
    // Do not require panels to be visible for common keyboard commands.
    switch (cmd) {
    case gui::Visibility: case gui::Lock: case gui::NewLayer:
    case gui::Opacity25: case gui::Opacity50: case gui::Opacity75: case gui::Opacity100:
    case gui::Size2: case gui::Size4: case gui::Size8: case gui::Size12:
    case gui::Size20: case gui::Size36:
    case gui::Undo: case gui::Redo:
    case gui::Save: case gui::SaveAs: case gui::OpenFile: case gui::WritePng: case gui::Export: case gui::Quit:
    case gui::Practice: case gui::Settings: case gui::FreeText:
        preview.reset();
        return execute({{cmd,{},true},{},{},Area::Menu,{},{}});
    default: return {{true},{},Verdict::Invalid};
    }
}

Workspace::Workspace(Session& s,Services config) : impl_(std::make_unique<Impl>(s,std::move(config))) {}
Workspace::Workspace(Session& s,Services config,const Workspace& old,bool imported)
    : impl_(std::make_unique<Impl>(s,std::move(config),old.impl_.get(),imported)) {}
Workspace::~Workspace() {
    if (inking()) impl_->cancel();
}
void Workspace::resize(desktop::Viewport v) { impl_->resize(v); }
void Workspace::sync(std::optional<Bounds> b,integration::RequestId preview) {
    impl_->art.preview=preview;
    impl_->sync(b);
}
bool Workspace::idle() {
    auto& ui = *impl_;
    // A dock may have changed the target while a host dialog was up. Catch
    // that change at the public idle boundary, without replaying stale input
    // or bypassing the internal pointer and command epoch checks.
    if (!ui.press && !ui.doc.drawing() && !ui.refresh && ui.model.target!=ui.doc.target()) {
        ui.sync(std::nullopt);
        return true;
    }
    return ui.idle();
}
const Layout& Workspace::layout() const { return impl_->l; }
std::span<const Item> Workspace::items() const {
    return impl_->request ? std::span<const Item>{} : std::span<const Item>{impl_->active()};
}
const Item* Workspace::find(Id id) const { return impl_->request?nullptr:impl_->find(id); }
const Item* Workspace::find(ux::Id id) const { return impl_->request?nullptr:impl_->find(id); }
Rect Workspace::bounds(Id id) const {
    const auto* i=find(id);
    return i ? i->action.bounds : Rect{};
}
Id Workspace::hit_test(int x,int y) const {
    const auto* i=impl_->at(x,y);
    return i && i->action.enabled ? i->action.id : 0;
}
Id Workspace::focus() const { return impl_->request?0:impl_->focus; }
Id Workspace::hover() const { return impl_->hover; }
Id Workspace::menu() const { return impl_->menu; }
bool Workspace::captured() const { return impl_->press.has_value(); }
bool Workspace::adjusting() const { return impl_->preview.has_value(); }
bool Workspace::inking() const { return captured() && impl_->press->gesture==Gesture::Stroke; }
bool Workspace::mouse_captured() const { return captured() && impl_->press->source==input::Source::Mouse; }
std::uint64_t Workspace::epoch() const { return impl_->generation; }
View Workspace::hint() const { return impl_->status; }
const Session& Workspace::session() const { return impl_->session; }
int Workspace::diameter() const { return impl_->size; }
int Workspace::density() const { return impl_->density; }
int Workspace::stabilization() const { return impl_->stabilization; }
Verdict Workspace::set_stabilization(Target expected,int value) {
    auto& ui=*impl_;
    const bool repaint=ui.stabilization!=value || (ui.focus==Stabilization && ui.preview);
    const auto status=ui.set_stabilization(expected,value);
    if (status==Verdict::Ready && repaint) ui.rebuild();
    return status;
}
bool Workspace::pressure_enabled() const { return impl_->pressure; }
bool Workspace::pressure_width_enabled() const { return impl_->pressure_width; }
double Workspace::zoom() const { return impl_->l.magnification(); }
bool Workspace::unsaved() const {
    return impl_->unsaved || impl_->project_changed();
}
std::optional<Request> Workspace::pending() const { return impl_->request; }
bool Workspace::complete(std::uint64_t token,bool saved) {
    auto& ui=*impl_;
    if (!ui.request || ui.request->token!=token) return false;
    const auto old=std::exchange(ui.request,{});
    const bool changed=old->target!=ui.doc.target();
    if (saved && (old->command==gui::Save || old->command==gui::SaveAs) &&
        !changed && !ui.doc.drawing()) {
        ui.unsaved=false;
        ui.saved_target=old->target;
    }
    ui.sync(changed ? std::nullopt : std::optional<Bounds>{Bounds{}});
    return true;
}
bool Workspace::saved(Target target) {
    if (inking() || impl_->doc.drawing() || target!=impl_->doc.target()) return false;
    impl_->saved_target=target;
    impl_->unsaved=false;
    impl_->rebuild();
    return true;
}
void Workspace::title(Text title) {
    impl_->services.title=std::move(title);
    impl_->deferred=true;
}
void Workspace::notice(Text message) {
    impl_->notify(std::move(message));
    // A host edit may still be about to report its damage. Let sync observe
    // the old target before a notification refreshes the displayed model.
    impl_->deferred=true;
}
bool Workspace::calibrate(PressureCurve curve) {
    if (captured() || !curve.valid()) return false;
    impl_->services.curve=curve;
    return true;
}
Result Workspace::activate(Id id) { return impl_->activate(id); }
Result Workspace::activate(ux::Id id) {
    if (impl_->request || captured() || impl_->doc.drawing()) return {{true},{},Verdict::Busy};
    // Resolve after any reflow. A numeric slot can now refer to another layer.
    impl_->idle();
    if (auto i=find(id)) return impl_->activate(i->action.id);
    return {{true},{},Verdict::Invalid};
}
Result Workspace::apply(ux::Command command) {
    auto& ui=*impl_;
    if (ui.menu || ui.request || ui.press || ui.doc.drawing()) return {{true},{},Verdict::Busy};
    ui.idle();
    if (ui.stale()) { ui.sync(std::nullopt); return {{true},{},Verdict::Stale}; }
    Part part;
    switch (command.edit) {
    case ux::Edit::Create: part=Part::Create; break;
    case ux::Edit::Select: part=Part::Select; break;
    case ux::Edit::Locked: part=Part::Lock; break;
    case ux::Edit::Visible: part=Part::Eye; break;
    case ux::Edit::Opacity: part=Part::Opacity; break;
    default: return {{true},{},Verdict::Invalid};
    }
    ui.preview.reset();
    const ux::Id binding{part,command.layer};
    const auto* current=ui.find(binding);
    const auto key=current ? current->action.id:0;
    auto result=ui.edit({{key,{},true},binding,command,Area::Layers,{},{}});
    ui.rebuild();
    return result;
}
Result Workspace::activate(Id id,std::uint64_t generation) {
    if (generation!=epoch() || impl_->refresh || impl_->external || impl_->resize_later) return {{true},{},Verdict::Stale};
    return activate(id);
}
Result Workspace::command(gui::Command id) { return impl_->command(id); }
bool Workspace::needs_paint() const {
    const auto& ui=*impl_;
    if (ui.clear_view || ui.presented_popup!=ui.l.popup || ui.presented_window!=ui.l.window ||
        ui.art.project(ui.l).visible()) return true;
    if (ui.deferred && !ui.refresh && !ui.doc.drawing() &&
        (!ui.press || ui.press->gesture!=Gesture::Stroke)) return true;
    return std::any_of(ui.dirty.begin(),ui.dirty.end(),[](bool b) { return b; });
}
Frame Workspace::paint(bool force) { return impl_->paint(force); }
std::span<const Rect> Workspace::damage() const { return impl_->damage; }
std::span<const std::uint16_t> Workspace::composite() {
    if (impl_->stack.has_color()) throw std::invalid_argument("Gray16 readback cannot preserve color");
    impl_->art.update();
    return impl_->art.gray;
}
const Counters& Workspace::counters() const { return impl_->stats; }
} // namespace slopigment::studio::workbench
