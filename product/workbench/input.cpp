// SPDX-License-Identifier: Apache-2.0
#include "product/workbench/detail.hpp"
#ifdef SLOPIGMENT_LIVEPAINT_DISPLAY
#include "product/generation/api.hpp"
#endif

namespace slopigment::studio::workbench {
namespace {
using Packet=input::PointerInput;
using Source=input::Source;
using A=input::Action;
using E=surface::Event;
constexpr Result busy{{true},{},Verdict::Busy};
constexpr Result consumed{{true}};

int translated(int initial,int last,int start) {
    return int(std::clamp<std::int64_t>(initial+std::int64_t(last)-start,-1000000,1000000));
}
} // namespace

void Workspace::Impl::finish_stroke() {
    stabilizer.reset();
    capture.release();
    press.reset();
    refresh=true; // No layout/thumbnail/font work on the last packet either.
    ++generation;
}

core::Result Workspace::Impl::stabilized_ink(InkEvent e) {
    const auto tail=stabilizer.process(e,stabilization);
    if (!tail) return session.mapped_ink(e,tip,width_response);

    // Complete the old edge with its own pressure before the turn, break
    // or release. A rejected append must not be followed by another event.
    const auto edge=session.mapped_ink({Event::Move,e.pointer,*tail},tip,width_response);
    if (edge.verdict!=Verdict::Ready) return edge;
    auto result=session.mapped_ink(e,tip,width_response);
    result.damage.include(edge.damage);
    return result;
}

Result Workspace::Impl::stroke(Packet p) {
    ++stats.ink_packets;
    const auto pos=l.pixel_at(p.x,p.y);
    p.x=pos ? pos->x : -1;
    p.y=pos ? pos->y : -1;
    p.stamp={}; // Already checked by the shared outer capture, including disconnects.
    if (p.source==Source::Pen && !services.host_tracks_pressure_axis && !services.curve.fixed)
        p.pressure_expected=true;
    auto e=filter.process(p);
    Result r=consumed;
    if (e) {
        auto& s=e->sample;
        if (!pos) s.pressure=0;
        // Width needs the calibrated pressure, even at fixed opacity. Keep the
        // original pre-interpolation rounding untouched for fixed-width lines.
        if (!width_response.enabled) s.pressure=width_response.opacity(s.pressure,tip.shape);
#ifdef SLOPIGMENT_LIVEPAINT
        if (e->event==Event::Begin) {
            r.verdict=services.brush.begin(session);
            if (r.verdict!=Verdict::Ready) {
                (void)filter.cancel();
                finish_stroke();
                external=true;
                return r;
            }
        }
#endif
        const auto result=stabilization ? stabilized_ink(*e) : session.mapped_ink(*e,tip,width_response);
#ifdef SLOPIGMENT_LIVEPAINT
        if (result.committed) services.brush.track(doc.target());
#endif
        r.damage=result.damage;
        r.committed=result.committed;
        r.verdict=result.verdict;
        unsaved|=result.committed;
        art.pending.include(r.damage);
        art.source.include(r.damage);
        pen_damage.include(r.damage);
        if (r.verdict!=Verdict::Ready) {
            invalid_ink=true;
            (void)filter.cancel();
        }
    }
    if (!filter.busy()) finish_stroke();
    return r;
}

void Workspace::Impl::cancel() {
    if (press && press->gesture==Gesture::Stroke) {
        // Before positive pressure the filter owns only the local pointer.
        // The Session may also have released this contact independently.
        if (filter.cancel()) {
            if (ws.owner()!=press->pointer) external=true;
            else if (const auto result=session.capture_lost()) {
                art.pending.include(result->damage);
                art.source.include(result->damage);
                pen_damage.include(result->damage);
            }
        }
        finish_stroke();
    } else if (press && (press->gesture==Gesture::Drag || press->gesture==Gesture::Navigator)) {
        pan_x=press->origin_x;
        pan_y=press->origin_y;
    }
    capture.release();
    preview.reset();
    press.reset();
    hover=0;
}

void Workspace::Impl::slide(const Item& i,int x) {
    const int w=i.track.width-1;
    const int distance=std::clamp(x,i.track.x,right(i.track)-1)-i.track.x;
    const int step=i.action.id==control(C::Size)?2:1;
    const auto units=(i.maximum-i.minimum)/step;
    preview=i.minimum+step*int((std::int64_t(distance)*units+w/2)/w);
}

Result Workspace::Impl::pointer(Packet p) {
    if (p.source!=Source::Mouse && p.source!=Source::Pen) return consumed;
    const bool drawing=press && press->gesture==Gesture::Stroke;
    if (request || (!drawing && doc.drawing())) {
        // Retire even a blocked, numbered Down. A replay after dismissing
        // an external dialog must not start ink.
        (void)capture.accept(p,false);
        return busy;
    }
    if (!press) {
        if (p.action==A::Update) {
            // Hover over paper never typesets, generates a preview or refreshes
            // the document. A tooltip changes only when the hot item changes.
            const auto* i=(p.source==Source::Mouse || p.in_range) ? at(p.x,p.y) : nullptr;
            const Id hot=i && i->area!=Area::Artwork ? i->action.id : 0;
            if (hot!=hover) {
                hover=hot;
                if (p.source==Source::Pen) deferred=true;
                else rebuild();
            }
            return consumed;
        }
        if (p.action==A::Down) {
            // Successive contacts may arrive before the idle presentation.
            // Only a change of UI target needs the pending chrome in that case.
            const bool ink=(!menu && l.visible.contains(p.x,p.y) &&
                            (ws.tool()==C::Brush || ws.tool()==C::Eraser));
            if (!ink || resize_later || external) idle();
            bool outdated=!refresh && stale();
#ifdef SLOPIGMENT_LIVEPAINT
            if (refresh) outdated=!services.brush.matches(doc.target());
#endif
            if (outdated) {
                (void)capture.accept(p,false);
                sync(std::nullopt);
                return {{true},{},Verdict::Stale};
            }
        }
    }
    const auto action=capture.accept(p);
    if (!action) return press?busy:consumed;
    // A disconnect addresses a connection, not an individual pointer.
    if (p.action==A::Disconnect && press) p.pointer=press->pointer;
    p.action=*action;
    if (drawing) return stroke(p);
    if (p.action==A::Cancel) {
        cancel();
        rebuild();
        return consumed;
    }
    const auto* under=at(p.x,p.y);
    const Id id=under && under->action.enabled ? under->action.id : 0;
    if (p.action==A::Down) {
        keyboard=menu_focus=false;
        preview.reset();
        const auto remember=[&](Gesture g) {
            press=Press{g,p.source,p.pointer,id,p.x,p.y,pan_x,pan_y};
        };
        if (id==control(C::Canvas)) {
            focus=id;
            hover=0;
            if (ws.tool()==C::Hand) {
                remember(Gesture::Drag);
            } else if (const auto point=l.pixel_at(p.x,p.y)) {
                if (ws.tool()==C::Picker) {
                    // This tool controls density only. Preserve the dock color.
                    int v;
#if defined(SLOPIGMENT_LIVEPAINT) || defined(SLOPIGMENT_GENERATION_UI) || defined(SLOPIGMENT_LIVEPAINT_DISPLAY)
                    if (stack.has_color()) {
                        const auto c=generation::composite(doc,point->x,point->y);
                        v=(2126*c.r+7152*c.g+722*c.b+5000)/10000;
                        notify(u8"濃度を取得しました。前景色は変わりません");
                    } else
#endif
                    v=stack.sample_gray(point->x,point->y);
                    set_tone(std::max(1,100-percent(v)));
                    remember(Gesture::Gap);
                    rebuild();
                } else if (doc.check(doc.target())==Verdict::Ready) {
                    // A service may post a new notice between release and idle.
                    note.clear();
                    filter=input::InputFilter(services.curve);
                    const bool eraser=ws.tool()==C::Eraser;
                    tip={size/2,eraser ? 0 : std::min(spacing,size/2),eraser,eraser ? TipShape::Round : shape,
                         eraser ? std::uint8_t{} : grain, eraser ? Deposition::Uniform : deposition};
                    width_response={pressure_width,pressure,static_cast<std::uint8_t>(eraser ? 100 : density)};
#ifdef SLOPIGMENT_LIVEPAINT
                    services.brush.track(doc.target());
#endif
                    remember(Gesture::Stroke);
                    return stroke(p);
                } else {
                    remember(Gesture::Gap);
                    notify(u8"レイヤーの表示・ロック・不透明度を確認してください");
                    rebuild();
                }
            } else remember(Gesture::Gap);
            return consumed;
        }
        if (!id) {
            remember(menu && !l.popup.contains(p.x,p.y) ? Gesture::Dismiss:Gesture::Gap);
            return consumed;
        }
        focus=hover=id;
        if (under->track.visible()) {
            remember(Gesture::Track);
            slide(*under,p.x);
        } else if (id==control(C::Navigator)) {
            remember(Gesture::Navigator);
            press->grip=l.window.contains(p.x,p.y);
            if (!press->grip) center_on(p.x,p.y);
        } else remember(Gesture::Button);
        rebuild();
        return consumed;
    }
    if (!press) { capture.release(); return consumed; }
    if (stale()) {
        sync(std::nullopt);
        return {{true},{},Verdict::Stale};
    }
    const bool up=p.action==A::Up;
    const auto held=*press;
    if (held.gesture==Gesture::Drag) {
        pan_x=translated(held.origin_x,p.x,held.x);
        pan_y=translated(held.origin_y,p.y,held.y);
    } else if (held.gesture==Gesture::Navigator) {
        press->moved|=p.x!=held.x || p.y!=held.y;
        if (held.grip && press->moved) {
            // Keep the same point of the viewport under the pointer.
            const auto drag=[](int anchor,int from,int to,int page,int length) {
                const auto value=anchor+(std::int64_t(from)-to)*page/std::max(1,length);
                return int(std::clamp<std::int64_t>(value,-1000000,1000000));
            };
            pan_x=drag(held.origin_x,held.x,p.x,l.paper.width,l.map.width);
            pan_y=drag(held.origin_y,held.y,p.y,l.paper.height,l.map.height);
        } else if (up || !held.grip) center_on(p.x,p.y);
    } else if (held.gesture==Gesture::Track) {
        if (const auto* i=find(held.id)) slide(*i,p.x);
    } else if (!up && hover==id) return consumed;
    if (!up && (held.gesture==Gesture::Drag || held.gesture==Gesture::Navigator)) {
        translate();
        return consumed;
    }
    hover=id==control(C::Canvas) ? 0 : id;
    if (up) {
        capture.release();
        press.reset();
        if (held.gesture==Gesture::Dismiss && !l.popup.contains(p.x,p.y)) {
            close_popup();
            rebuild();
            return {{true,0,true}};
        }
        if (held.gesture==Gesture::Navigator) {
            const auto navigation=session.activate(C::Navigator);
            rebuild();
            return {{true,held.id},C::Navigator,Verdict::Ready,navigation};
        }
        if (held.id==id && (held.gesture==Gesture::Button || held.gesture==Gesture::Track))
            return activate(id);
        preview.reset();
    }
    if (!up && p.source==Source::Pen) deferred=true;
    else rebuild();
    return consumed;
}

void Workspace::Impl::step(bool back,bool top) {
    const auto& rows=active();
    if (rows.empty()) return;
    std::size_t i=0;
    while (i<rows.size() && rows[i].action.id!=focus) ++i;
    if (i==rows.size()) i=back?0:rows.size()-1;
    for (std::size_t n=0;n<rows.size();++n) {
        i=back ? (i?i-1:rows.size()-1) : (i+1)%rows.size();
        const auto& item=rows[i];
        if (item.action.enabled && (!top || item.area==Area::Menu)) {
            focus=item.action.id;
            break;
        }
    }
    hover=0;
}

Result Workspace::Impl::hold(desktop::Key k,bool down) {
    using K=desktop::Key;
    if (k!=K::Hand && k!=K::Picker && k!=K::TemporaryEraser) return {{true},{},Verdict::Invalid};
    if (down && (request || menu || press || doc.drawing())) return busy;
    if (session.key(k,down)==Action::Ignored) return consumed;
    if (press && press->gesture==Gesture::Stroke) { refresh=true; return consumed; }
    if (press && press->gesture==Gesture::Drag) {
        // Releasing Space during pan must not start painting on the remaining samples.
        model.tool=ws.tool();
    }
    change(session.take_preview_damage());
    preview.reset();
    focus=control(C::Canvas);
    hover=0;
    rebuild();
    return consumed;
}

Result Workspace::Impl::adjust(int delta,bool end) {
    const auto* i=find(focus);
    if (!i || !i->track.visible()) return {{true},{},Verdict::Invalid};
    const int value=preview.value_or(i->value);
    if (end) preview=delta>0 ? i->maximum:i->minimum;
    else if (focus==Opacity) preview=alpha(std::clamp(percent(value)+delta,0,100));
    else preview=std::clamp(value+delta*(focus==control(C::Size)?2:1),i->minimum,i->maximum);
    rebuild();
    return consumed;
}

Result Workspace::Impl::key(Keys k) {
    if (!k.down) return k.key==Key::Space ? hold(desktop::Key::Hand,false):consumed;
    if (request) return busy;
    if (k.key==Key::Escape && !k.repeat) {
        if (press || preview) {
            const bool ink=press && press->gesture==Gesture::Stroke;
            cancel();
            if (!ink) rebuild();
        } else {
            idle();
            if (menu) close_popup();
            else {
                menu_focus=keyboard=false;
                focus=control(C::Canvas);
                session.key(desktop::Key::Escape);
                change(session.take_preview_damage());
            }
            hover=0;
            note.clear();
            rebuild();
        }
        return {{true,0,true}};
    }
    if (press || doc.drawing()) return busy;
    idle();
    if (stale()) { sync(std::nullopt); return {{true},{},Verdict::Stale}; }
    const bool prev=k.key==Key::Left || k.key==Key::Up;
    const bool arrow=prev || k.key==Key::Right || k.key==Key::Down;
    const bool activate_key=k.key==Key::Enter || k.key==Key::Space;
    const bool cycle=k.key==Key::F6 || k.key==Key::Tab;
    if (menu || menu_focus) {
        if (k.ctrl) return consumed;
        keyboard=true;
        if (k.key==Key::F10 && !k.repeat) {
            close_popup();
            menu_focus=false;
            focus=control(C::Canvas);
        } else if (activate_key || (menu_focus && k.key==Key::Down)) {
            return k.repeat ? consumed:activate(focus);
        } else if (arrow || cycle) step(prev || (cycle && k.shift),menu_focus);
        rebuild();
        return consumed;
    }
    if (k.ctrl) {
        if (k.key==Key::Z || k.key==Key::Y) return command(k.key==Key::Y || k.shift ? gui::Redo:gui::Undo);
        if (k.repeat) return consumed;
        if (k.key==Key::S && handled(k.shift ? gui::SaveAs : gui::Save))
            return command(k.shift ? gui::SaveAs : gui::Save);
        if (k.key==Key::O && handled(gui::OpenFile)) return command(gui::OpenFile);
        if (k.key==Key::N && k.shift) return command(gui::NewLayer);
        return consumed;
    }
    if (k.key==Key::F6) {
        preview.reset();
        keyboard=true;
        step(k.shift);
        rebuild();
        return consumed;
    }
    if (k.key==Key::PageUp || k.key==Key::PageDown)
        return activate(k.key==Key::PageUp ? PageUp:PageDown);
    if (arrow || k.key==Key::Home || k.key==Key::End) {
        keyboard=true;
        const auto* current=find(focus);
        if (current && current->track.visible()) {
            const int d=k.shift?5:1;
            return adjust(prev || k.key==Key::Home ? -d:d,!arrow);
        }
        if (focus==control(C::Navigator) || focus==control(C::Canvas)) {
            const int d=px(k.shift?96:24);
            if (k.key==Key::Left) pan_x+=d;
            if (k.key==Key::Right) pan_x-=d;
            if (k.key==Key::Up) pan_y+=d;
            if (k.key==Key::Down) pan_y-=d;
            if (!arrow) pan_x=pan_y=0;
        } else step(prev);
        rebuild();
        return consumed;
    }
    if (k.repeat) return consumed;
    if (k.key==Key::Enter) return activate(focus);
    preview.reset();
    hover=0;
    switch (k.key) {
    case Key::F10:
        keyboard=menu_focus=true;
        focus=gui::FileMenu;
        rebuild();
        break;
    case Key::Space: return hold(desktop::Key::Hand,true);
    case Key::B: return activate(control(C::Brush));
    case Key::E: return activate(control(C::Eraser));
    case Key::X: return activate(SwapTone);
    case Key::P: if (handled(gui::Practice)) return command(gui::Practice); break;
    case Key::Tab: return activate(control(C::Panels));
    case Key::F8:
        if (services.assistant && handled(gui::FreeText)) return command(gui::FreeText);
        if (model.tucked) (void)activate(control(C::Panels));
        if (fold_inspector) { fold_inspector=false; rebuild(); }
        return activate(control(C::Assistant));
    default: break;
    }
    return consumed;
}

Result Workspace::Impl::wheel(int steps,int x,int y) {
    if (request || menu || press || doc.drawing()) return busy;
    if (!steps) return consumed;
    idle();
    if (stale()) { sync(std::nullopt); return {{true},{},Verdict::Stale}; }
    if (l.layers.contains(x,y)) return activate(steps>0?PageUp:PageDown);
    if (!l.view.contains(x,y) && !l.navigation.contains(x,y)) return consumed;
    preview.reset();
    zoom(std::pow(1.25,std::clamp(steps,-12,12)),x,y);
    rebuild();
    return consumed;
}

Result Workspace::pointer(input::PointerInput p) { return impl_->pointer(p); }
void Workspace::retire(const input::PointerInput& p) {
    if (p.stamp.connection && (p.action==A::Down || p.action==A::Disconnect))
        (void)impl_->capture.accept(p,false);
}
Result Workspace::key(Keys k) { return impl_->key(k); }
Result Workspace::key(desktop::Key k,bool down) {
    using K=desktop::Key;
    if (k==K::Hand || k==K::Picker || k==K::TemporaryEraser) return hold(k,down);
    if (!down) return consumed;
    // Keep keyboard focus in this presentation. Do not run the desktop's
    // independent traversal or interpret confirmation actions as UI keys.
    switch (k) {
    case K::Next: return key({Key::F6});
    case K::Previous: return key({Key::F6,false,true});
    case K::Activate: return key({Key::Enter});
    case K::Escape: return key({Key::Escape});
    case K::Panels: return activate(C::Panels);
    case K::Brush: return activate(C::Brush);
    case K::Eraser: return activate(C::Eraser);
    case K::Undo: return command(gui::Undo);
    case K::Redo: return command(gui::Redo);
    default: return {{true},{},Verdict::Invalid};
    }
}
Result Workspace::hold(desktop::Key k,bool down) { return impl_->hold(k,down); }
Result Workspace::wheel(int steps,int x,int y) { return impl_->wheel(steps,x,y); }
Result Workspace::wheel(int steps) { return wheel(steps,mid_x(impl_->l.view),mid_y(impl_->l.view)); }

Result Workspace::route(surface::Input in) {
    switch (in.kind) {
    case E::Activate: return key({Key::Enter});
    case E::Next: return key({Key::F6});
    case E::Previous: return key({Key::F6,false,true});
    case E::Escape: return key({Key::Escape});
    default: break;
    }
    const A a=in.kind==E::Down ? A::Down : in.kind==E::Up ? A::Up :
              in.kind==E::Cancel ? A::Cancel : A::Update;
    return pointer({Source::Mouse,in.pointer,a,in.x,in.y,true,a==A::Down || a==A::Update});
}

void Workspace::end_ink() {
    if (!inking()) return;
    const auto& owner=*impl_->press;
    impl_->stroke({owner.source,owner.pointer,A::Up});
}
void Workspace::capture_lost(std::optional<std::uint32_t> pointer) {
    auto& ui=*impl_;
    if (pointer && (!ui.press || *pointer!=ui.press->pointer)) return;
    const bool ink=ui.press && ui.press->gesture==Gesture::Stroke;
    ui.cancel();
    if (!ink) ui.rebuild();
}
void Workspace::focus_lost() {
    auto& ui=*impl_;
    ui.cancel();
    ui.close_popup();
    ui.menu_focus=false;
    for (auto key:{desktop::Key::Hand,desktop::Key::Picker,desktop::Key::TemporaryEraser})
        ui.session.key(key,false);
    ui.change(ui.session.take_preview_damage());
    ui.rebuild();
}
} // namespace slopigment::studio::workbench
