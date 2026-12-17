// SPDX-License-Identifier: Apache-2.0
#include "product/gui/draw.hpp"
#include "product/gui/studio_actions.hpp"
#ifdef SLOP_PANEL_host
#include "product/panels/host/host.hpp"
#endif
#include <cmath>
#include <utility>

namespace slopigment::studio::gui {
std::shared_ptr<dockui::Host> App::make_dock(api::Session& session, workbench::Workspace& bench) {
#ifdef SLOP_PANEL_host
    using namespace dockui;
    Catalog catalog;
    if (services_.panels) services_.panels(catalog);
    else {
#ifdef SLOP_PANEL_brush
        catalog[Kind::Brush]=make_brush();
#endif
#ifdef SLOP_PANEL_color
        catalog[Kind::Color]=make_color();
#endif
#ifdef SLOP_PANEL_layers
        catalog[Kind::Layers]=make_layers();
#endif
#ifdef SLOP_PANEL_selection
        catalog[Kind::Selection]=make_selection();
#endif
#ifdef SLOP_PANEL_sprite
        catalog[Kind::Sprite]=make_sprite();
#endif
#ifdef SLOP_PANEL_manga
        catalog[Kind::Manga]=make_manga();
#endif
#ifdef SLOP_PANEL_timeline
        catalog[Kind::Timeline]=make_timeline();
#endif
    }
    return std::make_shared<Host>(session,bench,std::move(catalog),services_.measure,dock_.get());
#else
    (void)session;
    (void)bench;
    return {};
#endif
}

std::string App::dock_json(std::string_view json, Origin origin) {
#ifdef SLOP_PANEL_host
    if (dock_) {
        const bool suspended=blocked() || !on_workbench() || press_ || composing();
        auto result=dock_->request(json,origin,suspended);
        if (!suspended && !workbench_->captured()) studio_layout();
        return result;
    }
#else
    (void)json;
    (void)origin;
#endif
    return R"({"verdict":"unavailable","changed":false})";
}

std::vector<ActionInfo> App::actions() const {
    std::vector<ActionInfo> out;
    if (blocked()) return out;
    if (ai_->active()) {
        for (auto a : ai_->actions()) {
            const auto* r = a.id && a.id<=panel_routes.size() ? &panel_routes[a.id-1] : nullptr;
            a.id = r ? r->button : 0;
            if (composing()) a.enabled = false; // Only IME completion or cancellation is routed.
            out.push_back({a,r});
        }
    } else if (on_workbench()) {
        bool show_workbench=true;
#ifdef SLOP_PANEL_host
        if (dock_ && dock_->available()) {
            show_workbench=!dock_->layout().exclusive;
            // Static GUI metadata only. Panel-local bindings and versioned
            // invocations are enumerated separately by dock.inspect.
            static constexpr auto open=local("dock.open",dockui::Open);
            static constexpr auto close=local("dock.close",dockui::Close);
            static constexpr auto reset=local("dock.reset",dockui::Reset);
            static constexpr auto grip=local("dock.width",dockui::Grip);
            static constexpr auto select=local("dock.select");
            static constexpr auto invoke=local("dock.activate");
            for (const auto& item:dock_->items()) {
                const auto id=item.action.id;
                const auto* route=item.local ? &invoke : id==dockui::Open ? &open :
                    id==dockui::Close ? &close : id==dockui::Reset ? &reset : id==dockui::Grip ? &grip : &select;
                out.push_back({item.action,route});
            }
        }
#endif
        if (show_workbench) for (const auto& item : workbench_->items()) {
            auto a = item.action;
            // The rail redraw is deferred after pen-up. The next input sees
            // the new history immediately, even before the next paint.
            if (a.id==Undo || a.id==Redo) {
                const auto control = workspace().item(a.id==Undo ? C::Undo : C::Redo);
                a.enabled = control && control->focusable() && (a.id==Redo || can_undo());
            }
            out.push_back({a,item.panel_route ? item.panel_route : studio_route(a.id,item.binding),item.binding});
        }
    } else {
        for (const auto& b : overlay_.active() ? items_ : bar_) {
            auto a = b.action;
            if (!overlay_.active()) a.enabled = bar_enabled(b);
            else if (!sharing_action_ready(a.id)) a.enabled = false;
            if (const auto row = layer_row(a.id))
                out.push_back({a,button_route(Row),{ux::Part::Select,*row}});
            else if (a.id && a.id<=desktop::control_count)
                out.push_back({a,&desktop_controls[a.id-1].route,C(a.id-1)});
            else if (practice_ && a.id==Practice)
                out.push_back({a,source_route("preview.trialCancel")});
            else out.push_back({a,workbench_ && page_==Page::File ? studio_route(a.id) : button_route(a.id)});
        }
        if (!overlay_.active() && !practice_) {
            for (const auto& item : ui_.items()) {
                const auto id = item.id;
                const auto* r = id.part!=ux::Part::Desktop ? &part_routes[std::size_t(id.part)]
                              : guide(id.control) ? button_route(HelpMenu)
                              : &desktop_controls[std::size_t(id.control)].route;
                out.push_back({{panel_id(id),bounds(id),panel_enabled(item)},r,id});
            }
        }
    }
    // A captured gesture can finish or be cancelled, but another action
    // cannot start. Apply this only when a snapshot is explicitly requested.
    bool held=press_ || (workbench_ && workbench_->captured());
#ifdef SLOP_PANEL_host
    if (on_workbench() && dock_ && dock_->available()) held|=dock_->busy();
#endif
    if (held)
        for (auto& item:out) item.action.enabled=false;
    return out;
}

// Project the active device-pixel geometry into the existing App interface.
// Only the practice sheet uses the standalone toolbar and pressure gauge.
void App::studio_layout() {
    const auto& l = workbench_->layout();
    layout_.client = l.client;
#ifdef SLOP_PANEL_host
    if (dock_) layout_.client=dock_->layout().client;
#endif
    // A compact canvas can hide both rails. The host's confirmation cards
    // and trial toolbar still need all their actions inside the client.
    layout_.dpi = std::max(48,std::min({l.dpi,layout_.client.width*96/800,layout_.client.height*96/456}));
    layout_.font = layout_.px(14);
    layout_.paper = l.paper;
    layout_.tools = l.rail;
    layout_.view = l.view;
    layout_.bar = {0,0,l.client.width,bottom(l.context)};
    layout_.status = l.status;
    layout_.gauge = {};
#ifdef SLOP_PANEL_host
    if (dock_ && dock_->layout().exclusive) {
        layout_.bar=layout_.tools=layout_.status=layout_.view=layout_.paper={};
    }
#endif
    if (practice_) {
        const int w = layout_.client.width, h = layout_.client.height;
        const auto px = [&](int v) { return layout_.px(v); };
        layout_.bar = {0,0,w,px(84)};
        layout_.status = {0,h-px(32),w,px(32)};
        layout_.gauge = {w-px(242),h-px(32),px(242),px(32)};
        layout_.view = {0,px(84),w,h-px(116)};
        place_sheets();
    }
}

void App::studio_pointer(input::PointerInput p, input::TrialDevice device) {
    using input::Action;
    auto& ui = *workbench_;
    const bool held = ui.captured();
#ifdef SLOP_PANEL_host
    if (dock_) {
        if (!held && (dock_->captured() || (dock_->available() &&
            (dock_->layout().exclusive || dock_->contains(p.x,p.y))))) {
            ui.retire(p);
            const bool captured=dock_->captured();
            dock_->pointer(p,device);
            if (captured || p.action==Action::Down) studio_layout();
            return;
        }
        if (p.stamp.connection && (p.action==Action::Down || p.action==Action::Disconnect))
            dock_->retire(p);
    }
#endif
    if (held) {
        if (p.source == input::Source::Pen && device != press_device_) {
            ui.retire(p);
            return;
        }
    } else if (p.action == Action::Down && p.contact) {
        press_device_ = device;
        if (p.source == input::Source::Pen && p.in_range && !ui.menu() && ui.layout().visible.contains(p.x,p.y)) {
            trial_.change_device(device);
            device_ = device;
            ui.calibrate(trial_.current());
        }
    }
    // The workbench owns capture, hit testing, the pressure filter and the
    // mapped stroke. Never replay its Result through the standalone controls.
    ui.pointer(p);
#ifdef SLOP_PANEL_host
    if (!held && p.action==Action::Down && ui.captured() && dock_) dock_->blur();
#endif
    // The capture filter can normalize a contact-ending Update into Up.
    if (held || p.action == Action::Down) dispatch_request();
}

void App::dispatch_request() {
    if (workbench_->inking()) return;
#ifdef SLOP_PANEL_host
    // Publish a pinned slider commit before the next contact, even when
    // no idle frame separates them. Pen-up alone must not draw the dock.
    if (dock_ && dock_->tools().stabilization!=workbench_->stabilization()) dock_->refresh();
#endif
    if (pending_size_) resize(*std::exchange(pending_size_,{}));
    else studio_layout();
    if (const auto request = workbench_->pending())
        activate(request->command == Settings ? ReloadModels : request->command);
}

void App::complete_request() {
    if (!on_workbench() || picker_) return;
    if (const auto request = workbench_->pending()) {
        workbench_->complete(request->token);
        studio_layout();
    }
}

Id App::focus() const {
    if (ai_->active()) return assistant_id(aw::Command(ai_->focus()));
    if (overlay_.active()) return overlay_.focus();
#ifdef SLOP_PANEL_host
    if (on_workbench() && dock_ && dock_->available() && dock_->focus()) return dock_->focus();
#endif
    return on_workbench() ? workbench_->focus() : focus_;
}
Id App::hover() const { return on_workbench() ? workbench_->hover() : hover_; }
View App::status() const { return on_workbench() ? workbench_->status() : View(status_); }
bool App::unsaved() const { return workbench_ ? workbench_->unsaved() : dirty_; }
int App::zoom() const { return workbench_ ? int(std::lround(100*workbench_->zoom())) : zoom_; }
int App::diameter() const { return workbench_ ? workbench_->diameter() : 2*radius_; }

// Full-resolution display readback for diagnostics and legacy PNG hooks.
// Normal painting renders viewport damage. Native saves use sparse layers.
void App::readback(std::vector<std::uint32_t>& out) const {
    if (!workbench_) { out = pixels_; return; }
    if (layers().has_color()) {
        out.resize(std::size_t(layers().width())*layers().height());
        render_pixels(*session_,canvas_bounds(),{},out,ai_->preview_id());
        return;
    }
    const auto gray = workbench_->composite();
    out.resize(gray.size());
    std::transform(gray.begin(),gray.end(),out.begin(),[](std::uint16_t sample) {
        return ((sample+128u)/257u)*0x10101u;
    });
}

std::span<const std::uint32_t> App::pixels() const {
    if (workbench_) readback(pixels_);
    return pixels_;
}
} // namespace slopigment::studio::gui
