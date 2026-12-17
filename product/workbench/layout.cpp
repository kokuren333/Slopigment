// SPDX-License-Identifier: Apache-2.0
#include "product/workbench/detail.hpp"
#ifdef SLOPIGMENT_LIVEPAINT_DISPLAY
#include "product/generation/livepaint/display.hpp"
#endif

namespace slopigment::studio::workbench {
namespace {
bool same(const List& a,const List& b) {
    return std::equal(a.begin(),a.end(),b.begin(),b.end(),[](const auto& x,const auto& y) {
        return x.op==y.op && x.bounds==y.bounds && x.rgb==y.rgb && x.text==y.text;
    });
}
bool same(const Panel& a,const Panel& b) {
    const auto& x=a.list;
    const auto& y=b.list;
    return a.bounds==b.bounds && same(x.background,y.background) && same(x.foreground,y.foreground)
        && std::equal(x.images.begin(),x.images.end(),y.images.begin(),y.images.end(),
            [](const gui::Bitmap& l,const gui::Bitmap& r) {
                return l.bounds==r.bounds && l.pixels.data()==r.pixels.data();
            });
}
} // namespace

double Layout::magnification() const {
    // A one-pixel short edge can be the result of rounding. The long edge
    // carries the scale, including on very narrow and panoramic pages.
    const int source=std::max(document_width,document_height);
    return source ? double(std::max(paper.width,paper.height))/source : 0.;
}

bool Layout::can_zoom(bool in) const {
    const int source=std::max(document_width,document_height);
    const int size=std::max(paper.width,paper.height);
    return in ? size<16*source : size>std::max(1,(source+50)/100);
}

Model Workspace::Impl::snapshot() const {
    auto usable=[&](C c) {
        const auto item=ws.item(c);
        return item && item->focusable();
    };
    return {doc.target(),ws.layout().viewport,ws.tool(),ws.left_handed(),
            !ws.layout().inspector.visible(),ws.layout().assistant.visible(),
            ws.unread(),ws.comparing(),usable(C::Undo),usable(C::Redo),ws.phase(),
            ws.scope() ? ws.scope()->request : 0};
}

void Workspace::Impl::update_model() {
    const auto previous=model;
    model=snapshot();
    const auto count=stack.layer_count()-1;
    if (previous.target!=model.target || previous.undo!=model.undo) {
        // The desktop also checks locks. The core additionally requires the
        // layer being undone to be visible and nonzero, even off selection.
        undo_ready=false;
        if (const auto id=doc.undo_layer();model.undo && id) {
            for (auto n=count;n>0;--n) {
                const auto row=stack.layer_at(n);
                if (row.id==*id) { undo_ready=row.visible && row.opacity; break; }
            }
        }
    }
    if (selection>=count || stack.layer_at(count-selection).id!=model.target.layer) {
        selection=0;
        while (selection<count && stack.layer_at(count-selection).id!=model.target.layer) ++selection;
    }
    selected=stack.layer_at(count-selection);
}

void Workspace::Impl::resize(desktop::Viewport v) {
    if (v.width<=0 || v.height<=0) return;
    if (press && press->gesture==Gesture::Stroke) {
        resize_later=v;
        return;
    }
    cancel();
    close_popup();
    // Same device-pixel ceiling as the portable GUI. Retain space for one
    // useful paper column before reducing the effective type scale.
    v.width=std::min(v.width,32768);
    v.height=std::min(v.height,32768);
    v.dpi=std::clamp(v.dpi,48,768);
    const int dpi=std::max(72,std::min({v.dpi,v.width*96/856,v.height*96/576}));
    l.viewport=v;
    l.dpi=dpi;
    l.font=px(13);
    l.client={0,0,v.width,v.height};
    l.document_width=stack.width();
    l.document_height=stack.height();
    session.resize({v.width,v.height,dpi});
    sprites.bank.clear();
    sprites.strips.clear();
    widths.clear();
    panels={};
    dirty.fill(true);
    clear_view=true;
    change(session.take_preview_damage());
    rebuild(true);
}

void Workspace::Impl::place() {
    const int w=l.client.width, h=l.client.height;
    l.menu=l.context=l.status=l.rail=l.brushes=l.inspector=l.navigation=l.assistant=l.layers={};
    l.map=l.window=l.fixed_paper=l.popup={};
    l.view=l.client;
    if (w<px(560) || h<px(380)) { position(); return; }
    l.menu={0,0,w,px(32)};
    l.context={0,l.menu.height,w,px(40)};
    l.status={0,h-px(26),w,px(26)};
    const int top=bottom(l.context), height=l.status.y-top;
    const int rail=px(44);
    const bool space=height>=px(464) && w>=px(848);
    const int left=space && !model.tucked && !fold_brush
        ? std::clamp(w/7,px(170),px(212)) : 0;
    const int right_pane=!model.tucked && !fold_inspector && w>=px(678) && height>=px(362)
        ? std::clamp(w*16/100,px(200),px(246)) : 0;
    const auto column=[&](int x,int width) {
        return width ? Rect{model.left ? w-x-width : x,top,width,height} : Rect{};
    };
    l.rail=column(0,rail);
    l.brushes=column(rail,left);
    l.inspector=column(w-right_pane,right_pane);
    l.view=column(rail+left,w-rail-left-right_pane);
    if (right_pane) {
        const auto panel=l.inspector;
        const int header=px(34);
        const int ai_height=header+(model.open ? px(70) : 0);
        const int box=std::min(mul(right_pane-px(24),9,16),height-ai_height-px(290));
        const bool show=!fold_nav && box>=px(50);
        l.navigation=slice(panel,0,header+(show ? box+px(59) : 0));
        if (show) {
            const Rect area{panel.x+px(12),panel.y+header+px(10),right_pane-2*px(12),box};
            l.map=aspect(area,stack.width(),stack.height());
        }
        l.assistant=slice(panel,height-ai_height,ai_height);
        l.layers=slice(panel,l.navigation.height,height-l.navigation.height-ai_height);
    }
    position();
}

void Workspace::Impl::position() {
    const auto r=l.view;
    const int gap=std::min({px(18),r.width/6,r.height/6});
    auto paper=aspect(inset(r,gap),stack.width(),stack.height());
    if (scale>0) {
        paper=centered(r,std::max(1,int(stack.width()*scale+.5)),
                         std::max(1,int(stack.height()*scale+.5)));
    }
    const auto travel=[&](int viewport,int page) {
        return std::max(0,(viewport+page)/2-std::max(1,std::min({viewport/2,page/2,px(72)})));
    };
    const int tx=travel(r.width,paper.width), ty=travel(r.height,paper.height);
    pan_x=std::clamp(pan_x,-tx,tx);
    pan_y=std::clamp(pan_y,-ty,ty);
    paper.x+=pan_x; paper.y+=pan_y;
    l.paper=paper;
    l.visible=intersect(r,paper);
    l.window={};
    if (l.map.visible() && l.visible.visible()) {
        const auto project=[](int v,int n,int extent) {
            return int((std::int64_t(v)*n+extent-1)/extent);
        };
        const auto a=l.map, b=l.visible;
        const int x=mul(b.x-paper.x,a.width,paper.width), y=mul(b.y-paper.y,a.height,paper.height);
        const int end_x=project(right(b)-paper.x,a.width,paper.width);
        const int end_y=project(bottom(b)-paper.y,a.height,paper.height);
        l.window={a.x+x,a.y+y,end_x-x,end_y-y};
    }
}

// Translation does not change the hit plane, text or tool state.
void Workspace::Impl::translate() {
    const auto old=l.paper;
    position();
    if (l.paper!=old) clear_view=true;
}

void Workspace::Impl::center_on(int x,int y) {
    const auto a=l.map;
    if (!a.visible()) return;
    const auto shift=[](int p,int start,int n,int extent) {
        const int at=std::clamp(p,start,start+n-1)-start;
        return extent/2-mul(at,extent,std::max(1,n-1));
    };
    pan_x=shift(x,a.x,a.width,l.paper.width);
    pan_y=shift(y,a.y,a.height,l.paper.height);
}

void Workspace::Impl::zoom(double factor,int x,int y) {
    if (!l.visible.contains(x,y)) { x=mid_x(l.view); y=mid_y(l.view); }
    const auto old=l.paper;
    if (!l.can_zoom(factor>1.)) return;
    const double actual=l.magnification();
    scale=std::clamp(actual*factor,std::min(.01,actual),std::max(16.,actual));
    const int n=std::max(stack.width(),stack.height()),d=std::max(old.width,old.height);
    if (int(n*scale+.5)==d) scale=double(d+(factor>1.?1:-1))/n;
    const int w=std::max(1,int(stack.width()*scale+.5)),h=std::max(1,int(stack.height()*scale+.5));
    const auto at=centered(l.view,w,h);
    pan_x=x-at.x-int(std::lround((x-old.x+.5)*w/old.width-.5));
    pan_y=y-at.y-int(std::lround((y-old.y+.5)*h/old.height-.5));
}

void Workspace::Impl::rebuild(bool reveal) {
    deferred=false;
    ++stats.builds;
    ++generation;
    const auto old=l;
    const auto prev=model.target;
    update_model();
    place();
    if (reveal || prev.layer!=selected.id || old.layers!=l.layers) first=selection;
    if (old.view!=l.view || old.paper!=l.paper) clear_view=true;
    if (prev!=model.target && (!stack.has_color() || !doc.layer_pixels(selected.id).is_color()) &&
        !stack.canvas(selected.id).tile_count()) art.known[selected.id]={};
    const bool map_changed=l.map.visible() && !art.map.dirty.empty();
    bool layer_changed=false;

    auto before=std::move(panels);
    panels={};
    items.clear();
    popup.clear();
    zone=Area::Artwork;
    add(control(C::Canvas),l.view,u8"原稿",{},false,true,C::Canvas);
    if (l.menu.visible()) {
        top();
        tools();
        if (l.brushes.visible()) brushes();
        if (l.inspector.visible()) {
            navigator();
            const auto count=stats.thumbnails;
            layers();
            layer_changed=stats.thumbnails!=count;
            assistant();
        }
        if (menu) overlay();
        if (const auto* i=find(focus);!i || !i->action.enabled) {
            focus=menu ? 0 : control(C::Canvas);
            if (menu) step(false);
        }
        if (!find(hover)) hover=0;
        footer();
        paint_focus();
    } else {
        focus=control(C::Canvas);
        hover=0;
        status.clear();
    }
    for (std::size_t n=0;n<panels.size();++n)
        if (!same(before[n],panels[n])) dirty[n]=true;
    if (map_changed) dirty[index(Area::Navigation)]=true;
    if (layer_changed) dirty[index(Area::Layers)]=true;
    art.prune(items);
}

std::array<Rect,6> Workspace::invalidations() const {
    const auto& ui=*impl_;
    const auto& l=ui.l;
    if (ui.presented_view!=l.view) return {l.client};
    // Keep disjoint rails separate from the ink. A release can also update
    // history and thumbnails without invalidating the paper between them.
    std::array<Rect,6> areas{};
    const auto add=[&](int slot,Rect b) {
        if (!b.visible()) return;
        auto& a=areas[static_cast<std::size_t>(slot)];
        if (!a.visible()) { a=b; return; }
        const int x=std::min(a.x,b.x),y=std::min(a.y,b.y);
        a={x,y,std::max(right(a),right(b))-x,std::max(bottom(a),bottom(b))-y};
    };
    areas[0]=ui.clear_view ? l.view:ui.art.project(l);
    const auto group=[&](int slot,Area area) {
        if (ui.dirty[index(area)]) add(slot,ui.panels[index(area)].bounds);
    };
    group(1,Area::Status);
    group(2,Area::Menu); group(2,Area::Context);
    group(3,Area::Rail); group(3,Area::Brushes);
    group(4,Area::Navigation); group(4,Area::Layers); group(4,Area::Assistant);
    if (ui.presented_window!=l.window) add(4,l.map);
    if (ui.presented_popup!=l.popup) add(5,ui.presented_popup);
    group(5,Area::Popup);
    return areas;
}

Frame Workspace::Impl::paint(bool force) {
    if (deferred && !refresh && !doc.drawing() && (!press || press->gesture!=Gesture::Stroke))
        rebuild();
    Frame frame;
    damage.clear();
    auto repaint=[&](Rect r) {
        if (!r.visible()) return;
        damage.push_back(r);
        stats.ui_pixels+=pixels(r);
    };
    // Compare to what was actually presented, even if several commands ran
    // before paint. The previous opaque menu may still be on the target.
    const auto restore=presented_popup==l.popup ? Rect{} : presented_popup;
    const bool reset=force || presented_view!=l.view;
    const auto erase=[&](Rect r) {
        if (!r.visible()) return;
        frame.background.push_back({surface::Op::Fill,r,colors.surround});
        repaint(r);
    };
    if (reset) erase(l.view);
    else {
        if (clear_view) {
            const auto b=presented_paper, a=intersect(b,l.visible);
            if (!a.visible()) erase(b);
            else {
                erase({b.x,b.y,b.width,a.y-b.y});
                erase({b.x,bottom(a),b.width,bottom(b)-bottom(a)});
                erase({b.x,a.y,a.x-b.x,a.height});
                erase({right(a),a.y,right(b)-right(a),a.height});
            }
        }
        erase(intersect(restore,l.view));
    }
    Rect region=force || clear_view ? l.visible : art.project(l);
    if (!force && !clear_view && restore.visible()) {
        const auto old=intersect(restore,l.visible);
        if (old.visible()) region=region.visible() ? l.visible : old;
    }
    if (region.visible()) {
#ifdef SLOPIGMENT_LIVEPAINT_DISPLAY
        if (stack.has_color()) livepaint::image(art,frame,l,region);
        else
#endif
        art.image(frame,l,region,force);
        if (!reset) damage.push_back(region);
    }
    art.pending={};
    const bool open=menu!=0;
    auto replay=[&](const Panel& panel) {
        const auto& f=panel.list;
        const auto copy=[](auto& a,const auto& b) { a.insert(a.end(),b.begin(),b.end()); };
        copy(frame.background,f.background);
        copy(frame.images,f.images);
        copy(frame.foreground,f.foreground);
        repaint(panel.bounds);
    };
    for (std::size_t i=0;i<index(Area::Popup);++i) {
        const auto& panel=panels[i];
        if (!panel.bounds.visible()) continue;
        const bool redraw=force || dirty[i] || intersect(restore,panel.bounds).visible();
        if (redraw) replay(panel);
        // The viewport moves independently of its panel. Uncover the old
        // ring with just the cached map. Do not typeset or rebuild its tools.
        if (i==index(Area::Navigation) && l.map.visible() && (redraw || presented_window!=l.window)) {
            if (!redraw) {
                frame.images.push_back({l.map,art.map.rgb});
                repaint(l.map);
            }
            const auto ring=[&](Pixel rgb,int n) {
                auto r=l.window;
                for (int j=0;j<n && r.visible();++j,r=inset(r,1))
                    frame.foreground.push_back({surface::Op::Outline,r,rgb});
            };
            ring(colors.chosen,std::max(2,px(3)));
            ring(colors.accent,std::max(1,px(1)));
        }
    }
    if (open && (force || dirty[index(Area::Popup)] || !damage.empty())) replay(panels[index(Area::Popup)]);
    if (reset) ++stats.full_frames;
    dirty.fill(false);
    clear_view=false;
    presented_popup=l.popup;
    presented_view=l.view;
    presented_paper=l.visible;
    presented_window=l.window;
    frame.measured=frame.foreground.size();
    return frame;
}
} // namespace slopigment::studio::workbench
