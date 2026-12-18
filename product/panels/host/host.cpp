// SPDX-License-Identifier: Apache-2.0
#include "product/panels/host/host.hpp"
#include "modules/docking/module.hpp"
#include "product/presets/module.hpp"
#include <algorithm>
#include <cstdlib>
#include <stdexcept>
#include <utility>

namespace slopigment::studio::dockui {
namespace {
using A=input::Action;
using E=surface::Event;
using K=gui::Key;
using C=desktop::Control;

Result reject(Verdict why) {
    return {true,false,why,why==Verdict::Stale ? u8"対象が変わりました。再度選択してください" :
                           why==Verdict::Busy ? u8"操作が終わってから再度選択してください" :
                                                u8"現在は選べません"};
}

} // namespace

Host::Host(integration::Session& session, workbench::Workspace& workspace, Catalog catalog,
           std::function<int(gui::View,int)> measure, const Host* previous)
    : session_(session), workspace_(workspace), catalog_(std::move(catalog)), measure_(std::move(measure)) {
    if (&workspace.session()!=&session) throw std::invalid_argument("panel session mismatch");
    for (std::size_t i=0;i<names.size();++i)
        if (catalog_.panels[i]) tabs_.push_back(static_cast<Kind>(i));
    state_=defaults();
    if (previous) {
        // The old catalog can contain document-specific selections and previews.
        // Retain the user's brush and placement, never the panel objects or focus.
        if (std::ranges::find(tabs_,previous->state_.active)!=tabs_.end()) state_=previous->state_;
        tools_=previous->tools_;
        capture_=previous->capture_;
        capture_.release();
        epoch_=previous->epoch_;
    }
    sync_tools();
    if (workspace_.select_paint(session_.document().target(),tools_)!=Verdict::Ready)
        throw std::invalid_argument("cannot attach dock during an active input");
    resize(previous ? previous->layout_.viewport : workspace_.layout().viewport);
}

State Host::defaults() const {
    State value;
    if (!tabs_.empty()) value.active=tabs_.front();
    return value;
}

bool Host::available() const { return !workspace_.menu() && !workspace_.pending(); }

Context Host::context() const {
    const auto& doc=session_.document();
    return {session_,workspace_,doc.target(),!available() || workspace_.captured() ||
            doc.drawing() || session_.workspace().drawing()};
}
bool Host::busy() const { return captured() || context().busy; }
bool Host::mouse_captured() const { return press_ && press_->source==input::Source::Mouse; }

const Item* Host::find(Id id) const {
    for (const auto& i:items_) if (i.action.id==id) return &i;
    return nullptr;
}
Rect Host::bounds(Id id) const {
    const auto* item=find(id);
    return item ? item->action.bounds : Rect{};
}
Id Host::hit(int x,int y) const {
    for (auto it=items_.rbegin();it!=items_.rend();++it)
        if (it->action.bounds.contains(x,y)) return it->action.enabled ? it->action.id : 0;
    return 0;
}

void Host::sync_tools() {
    tools_.stabilization=workspace_.stabilization();
    tools_.pressure_width=workspace_.pressure_width_enabled();
    tools_.pressure_opacity=workspace_.pressure_enabled();
    if (diameter_!=workspace_.diameter()) {
        diameter_=workspace_.diameter();
        tools_.radius_px=diameter_/2;
        tools_.spacing_px=std::min(tools_.spacing_px,tools_.radius_px);
    }
}

void Host::refresh() {
    // No panel rendering, layout or text measurement while ink owns input.
    if (workspace_.inking() || busy()) return;
    const bool brush_changed=diameter_!=workspace_.diameter() ||
                             tools_.stabilization!=workspace_.stabilization() ||
                             tools_.pressure_width!=workspace_.pressure_width_enabled() ||
                             tools_.pressure_opacity!=workspace_.pressure_enabled();
    sync_tools();
    if (!state_.open) return;
    if (brush_changed || rendered_busy_ || rendered_!=session_.document().target() ||
        density_!=workspace_.density() || pressure_!=workspace_.pressure_enabled()) {
        message_.clear();
        rebuild();
    }
}

Result Host::import_preset(Target expected, const presets::Preset& file) {
    if (busy()) return reject(Verdict::Busy);
    if (context().target != expected) return reject(Verdict::Stale);
    const bool apply_brush = file.brush.has_value(), load_colors = !file.colors.empty();
    if ((!apply_brush && !load_colors) ||
        (apply_brush && !catalog_[Kind::Brush]) ||
        (load_colors && (!catalog_[Kind::Color] || file.colors.size() > palette_limit)))
        return reject(Verdict::Invalid);

    // Workbench shortcuts may commit before the dock next paints. Store the
    // actual active pen, not its last rendered settings.
    sync_tools();
    auto accepted = tools_;
    bool already_registered = false;
    if (apply_brush) {
        const auto registered = accepted.pens.registry.register_preset(file);
        if (!registered.record) {
            if (registered.status == presets::RegistrationStatus::Full)
                return {true,false,Verdict::Invalid,
                        u8"登録できるブラシは" + gui::number(presets::custom_limit) +
                        u8"本までです。今の登録内容と色見本は変更していません"};
            return reject(Verdict::Invalid);
        }
        already_registered = registered.status == presets::RegistrationStatus::Existing;
        const auto chosen = accepted.pens.choose(registered.record->id,accepted.pen());
        if (!chosen) return reject(Verdict::Invalid);
        accepted.apply(*chosen);
    }
    if (load_colors) {
        auto palette = std::make_shared<std::vector<std::uint32_t>>();
        palette->reserve(file.colors.size());
        for (const auto& c : file.colors)
            palette->push_back((std::uint32_t(c[0]) << 16) | (std::uint32_t(c[1]) << 8) | c[2]);
        accepted.palette = std::move(palette);
    }
    // No palette or registry mutation before the document contact guard.
    if (apply_brush) {
        const auto status = workspace_.select_brush_preset(expected,accepted);
        if (status != Verdict::Ready) return reject(status);
    }
    tools_ = std::move(accepted);
    sync_tools();
    auto showing = state_;
    showing.open = true;
    showing.active = load_colors ? Kind::Color : Kind::Brush;
    if (!arrange(showing).changed) rebuild();
    const auto message = already_registered ? u8"登録済みのブラシを選びました。既存の設定はそのままです" :
        apply_brush ? u8"ブラシを登録しました。原稿の画素は変更していません" :
                      u8"色見本を読み込みました。原稿の画素は変更していません";
    return {true,true,Verdict::Ready,message};
}

void Host::apply_radius() {
    // The six commands work even with a folded inspector. The public Size
    // control additionally accepts every even diameter on its visible track.
    const int value=2*tools_.radius_px;
    if (workspace_.diameter()==value) return;
    // A pointer in the dock has not gone through the workbench's normal
    // pointer-down path that leaves F10 menu traversal.
    if (const auto* current=workspace_.find(workspace_.focus());
        current && current->area==workbench::Area::Menu) workspace_.key({K::Escape});
    const ux::Id binding{C::Size};
    const auto* size=workspace_.find(binding);
    const auto preset=std::ranges::find(gui::sizes,value);
    if (preset!=std::end(gui::sizes)) {
        workspace_.command(gui::Command(gui::Size2+(preset-std::begin(gui::sizes))));
    } else if (size && size->action.enabled && size->track.visible() &&
               value>=size->minimum && value<=size->maximum) {
        // Use the checked keyboard preview and commit. Synthetic mouse
        // contacts would conflict with a numbered device's replay filter.
        const bool lower=value-size->minimum<=size->maximum-value;
        int steps=(lower ? value-size->minimum : size->maximum-value)/2;
        if (workspace_.activate(binding).verdict==Verdict::Ready) {
            workspace_.key({lower ? K::Home : K::End});
            while (steps>0 && workspace_.focus()==gui::control(C::Size)) {
                workspace_.key({lower ? K::Right : K::Left,false,steps>=5});
                steps-=steps>=5 ? 5 : 1;
            }
            const auto* preview=workspace_.find(binding);
            if (preview && preview->value==value && preview->action.id==workspace_.focus())
                workspace_.activate(binding);
            else workspace_.capture_lost();
        }
    }
    diameter_=workspace_.diameter();
    if (diameter_!=value)
        message_=u8"原稿の半径は "+gui::number(static_cast<unsigned>(diameter_/2))+u8" px のままです";
}

Result Host::arrange(State next) {
    if (busy()) return reject(Verdict::Busy);
    if (next.width_dip<min_width || next.width_dip>max_width ||
        (next.active==Kind::None ? !tabs_.empty() :
         std::ranges::find(tabs_,next.active)==tabs_.end())) return reject(Verdict::Invalid);
    if (state_==next) return {true,false,Verdict::Ready,{}};
    const bool reflow=state_.open!=next.open || (next.open && state_.width_dip!=next.width_dip);
    const bool select=state_.active!=next.active || !state_.open;
    state_=next;
    message_.clear();
    if (!state_.open) blur();
    else if (select) grab_focus(tabs_.empty() ? Close : tab(state_.active));
    if (reflow) resize(layout_.viewport);
    else rebuild();
    return {true,true,Verdict::Ready,{}};
}

Result Host::route(const Input& in) {
    auto ctx=context();
    const bool abort=in.event.kind==E::Cancel;
    if (!abort) {
        if (ctx.busy) return reject(Verdict::Busy);
        if (ctx.target!=in.expected || rendered_!=in.expected) return reject(Verdict::Stale);
    }
    const auto before=press_ ? press_->before : tools_;
    const auto target=ctx.target;
    auto& panel=*catalog_[state_.active];
    Result result;
    try {
        result=panel.route(ctx,tools_,in);
    } catch (const std::invalid_argument&) {
        // The legacy exposure sheet captures a black-ink Canvas. Reject
        // just the unsupported capture, keeping review and navigation live.
        if (state_.active!=Kind::Timeline ||
            !session_.document().layer_pixels(target.layer).is_color()) throw;
        result={true,false,Verdict::Invalid,u8"カラー層のコマ記録は未対応です"};
    }
    const bool commit=in.event.kind==E::Up || in.event.kind==E::Activate;
    if (!abort && result.verdict==Verdict::Ready && (!livepaint::valid(tools_) || (commit && !result.consumed)))
        result=reject(Verdict::Invalid);
    if (commit && result.verdict==Verdict::Ready &&
        (tools_.foreground!=before.foreground || tools_.wet!=before.wet ||
         tools_.pickup!=before.pickup || tools_.deposit!=before.deposit ||
         tools_.stabilization!=before.stabilization)) {
        const auto status=workspace_.select_paint(target,tools_);
        if (status!=Verdict::Ready) result=reject(status);
    }
    if (!abort && !commit && result.verdict!=Verdict::Ready) {
        // A rejected Down/Move ends the panel transaction once. Keep the
        // physical contact captured so its tail cannot click through.
        auto end=in;
        end.event.kind=E::Cancel;
        auto live=context();
        panel.route(live,tools_,end);
        press_->id=press_->local=0;
    }
    const bool edited=session_.document().target()!=target;
    // Direct session changes have no damage field in Panel::Result. Invalidate
    // the retained composite and thumbnails, without replaying the command.
    if (edited) workspace_.sync();
    message_=result.message;
    if (abort || result.verdict!=Verdict::Ready) {
        tools_=before;
    } else if (commit) {
        if (tools_.radius_px!=before.radius_px) {
            apply_radius();
            result.message=message_;
        } else if (tools_.foreground!=before.foreground) {
            message_=!tools_.foreground.a ? u8"前景色は透明です" :
                     !tools_.deposit ? u8"塗布量が 0% です" : u8"次の一筆から選択色で描画";
            result.message=message_;
        }
        sync_tools();
    }
    result.changed|=edited;
    rebuild();
    return result;
}

Result Host::activate(Id id, Origin origin) {
    if (busy()) return reject(Verdict::Busy);
    const auto* item=find(id);
    if (!item || !item->action.enabled) return reject(Verdict::Invalid);
    if (item->local) {
        const auto b=item->action.bounds;
        return route({{E::Activate,b.x+b.width/2,b.y+b.height/2},item->local,origin,rendered_});
    }
    auto next=state_;
    if (id==Open || id==Close) next.open=id==Open;
    else if (id==Reset) next=defaults();
    else if (id==Grip) next.width_dip=State{}.width_dip;
    else if (id>=Tab && id<Tab+names.size()) next.active=static_cast<Kind>(id-Tab);
    else return reject(Verdict::Invalid);
    return arrange(next);
}

void Host::retire(const input::PointerInput& p) {
    if (p.stamp.connection && (p.action==A::Down || p.action==A::Disconnect))
        (void)capture_.accept(p,false);
}

void Host::cancel(const Press& held,int x,int y) {
    if (held.local) route({{E::Cancel,x,y,held.pointer},held.local,Origin::Human,held.target});
    press_.reset();
    capture_.release();
    preview_width_.reset();
    dirty_=true;
}

void Host::capture_lost(std::optional<std::uint32_t> pointer) {
    if (press_ && (!pointer || *pointer==press_->pointer)) cancel(*press_,press_->x,press_->y);
}

std::optional<int> Host::adjusted_width(std::int64_t delta) const {
    const int limit=width_limit();
    if (limit<=min_width) return {};
    const int current=std::min(state_.width_dip,limit);
    const auto next=std::clamp<std::int64_t>(current+delta,min_width,limit);
    // An outward drag against a constrained window must preserve the wider
    // preference for the next time the artist has room.
    if (current==next) return {};
    return static_cast<int>(next);
}

void Host::pointer(input::PointerInput p,input::TrialDevice device) {
    if (press_ && p.source==input::Source::Pen && device!=press_->device) {
        retire(p);
        return;
    }
    if (!press_ && p.action==A::Update) return; // proximity never dispatches panel input
    const auto ctx=context();
    const auto action=capture_.accept(p,!ctx.busy && contains(p.x,p.y));
    if (!action) return;
    if (*action==A::Down) {
        if (rendered_==ctx.target) refresh();
        const Id id=hit(p.x,p.y);
        const auto* item=find(id);
        const Id local=item ? item->local : 0;
        if (local && rendered_!=ctx.target) {
            capture_.release();
            refresh();
            return;
        }
        press_=Press{p.source,device,p.pointer,id,local,ctx.target,p.x,p.y,tools_};
        // A cancelled opener must leave keyboard focus in the workbench.
        if (id && state_.open) grab_focus(id);
        else if (id) dirty_=true;
        if (local) route({{E::Down,p.x,p.y,p.pointer},local,Origin::Human,ctx.target});
        return;
    }
    if (!press_) return;
    const auto held=*press_;
    if (*action==A::Cancel || ctx.busy || held.target!=ctx.target ||
        (p.action==A::Update && !p.contact)) {
        cancel(held,p.x,p.y);
        return;
    }
    const bool up=*action==A::Up;
    if (held.local) {
        press_->x=p.x;
        press_->y=p.y;
        route({{up ? E::Up : E::Move,p.x,p.y,p.pointer},held.local,Origin::Human,held.target});
    } else if (held.id==Grip) {
        const auto delta=std::int64_t(held.x)-p.x;
        if (std::abs(delta)>=layout_.px(docking::drag_threshold_dip))
            preview_width_=adjusted_width(delta*96/layout_.viewport.dpi);
        else preview_width_.reset();
        dirty_=true;
    }
    if (!up) return;
    press_.reset();
    capture_.release();
    dirty_=true;
    if (held.id==Grip) {
        const auto width=std::exchange(preview_width_,{});
        if (width && layout_.client.contains(p.x,p.y)) {
            auto next=state_;
            next.width_dip=*width;
            arrange(next);
        }
    } else if (!held.local && held.id && held.id==hit(p.x,p.y)) activate(held.id,Origin::Human);
}

void Host::grab_focus(Id id) {
    focus_=id;
    focused_=dirty_=true;
}
void Host::blur() {
    if (focused_) dirty_=true;
    focused_=false;
}
void Host::step(bool back) {
    const auto n=items_.size();
    if (!n) return;
    std::size_t i=0;
    while (i<n && items_[i].action.id!=focus_) ++i;
    if (i==n) i=back ? 0 : n-1;
    for (std::size_t j=0;j<n;++j) {
        i=back ? (i ? i-1 : n-1) : (i+1)%n;
        if (items_[i].action.enabled) { grab_focus(items_[i].action.id); break; }
    }
}
void Host::cycle(bool back) {
    if (tabs_.empty()) return;
    const auto n=tabs_.size();
    const auto i=static_cast<std::size_t>(std::ranges::find(tabs_,state_.active)-tabs_.begin());
    const auto id=tab(tabs_[(i+(back ? n-1 : 1))%n]);
    grab_focus(id);
    activate(id,Origin::Human);
}

void Host::wheel(int steps) {
    if (steps && !busy() && state_.open) cycle(steps>0);
}

bool Host::key(gui::Keys k) {
    if (!k.down) return false;
    if (captured()) {
        if (k.key==K::Escape && !k.repeat) capture_lost();
        return true;
    }
    if (!available()) return false;
    if (k.ctrl && k.key==K::D) {
        if (!k.repeat && !busy()) {
            if (k.shift) arrange(defaults());
            else activate(state_.open ? Close : Open,Origin::Human);
        }
        return true;
    }
    if (!state_.open || busy()) return false;
    if (!layout_.exclusive && k.key==K::F10) {
        blur();
        return false;
    }
    if (k.ctrl && k.key==K::F6) {
        if (!k.repeat) {
            if (focused_ && !layout_.exclusive) blur();
            else grab_focus(tabs_.empty() ? Close : tab(state_.active));
        }
        return true;
    }
    if (!focused_ && !layout_.exclusive) return false;
    if (!k.ctrl) {
        const auto key=k.key;
        const bool back=key==K::Left || key==K::Up;
        if (key==K::Escape) {
            if (!k.repeat) activate(Close,Origin::Human);
        } else if (key==K::Enter || key==K::Space) {
            if (!k.repeat) activate(focus_,Origin::Human);
        } else if (key==K::Tab || key==K::F6) step(k.shift);
        else if (key==K::PageUp || key==K::PageDown) cycle(key==K::PageUp);
        else if (key==K::Left || key==K::Right) {
            if (focus_==Grip) {
                if (const auto width=adjusted_width(back ? 8 : -8)) {
                    auto next=state_;
                    next.width_dip=*width;
                    arrange(next);
                }
            } else if (focus_>=Tab && focus_<Tab+names.size()) cycle(back);
            else step(back);
        } else if (key==K::Up || key==K::Down) step(back);
        else return layout_.exclusive;
        return true;
    }
    return layout_.exclusive;
}
} // namespace slopigment::studio::dockui
