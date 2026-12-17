// SPDX-License-Identifier: Apache-2.0
#include "product/gui/draw.hpp"
#ifdef SLOPIGMENT_COLORPROJECT
#include "product/generation/colorproject/view.hpp"
#endif
#ifdef SLOP_PANEL_host
#include "product/panels/host/host.hpp"
#endif
#include <utility>

namespace slopigment::studio::gui {
App::App(Services services, Presentation presentation)
    : services_(std::move(services)),
      session_(std::make_unique<api::Session>(1,width,height,api::SessionOptions{initial})),
      ai_(make_panel(*session_,presentation == Presentation::Studio)) {
    if (presentation == Presentation::Studio) {
        workbench_ = make_workbench(*session_,*ai_);
        dock_ = make_dock(*session_,*workbench_);
        studio_layout();
    } else {
        gray_.resize(width*height,65535);
        pixels_.resize(width*height,white);
        resize(initial);
    }
}

std::unique_ptr<aw::Panel> App::make_panel(api::Session& session, bool studio) {
    auto panel = std::make_unique<aw::Panel>(session,[this](std::string_view unit, int px) {
        if (services_.measure) {
            const int advance = services_.measure(utf8(unit),px);
            if (advance > 0) return advance;
        }
        return unit.size() == 1 ? px/2 : px;
    },studio,bool(services_.discover));
#ifdef SLOPIGMENT_GENERATION_UI
    if (studio && services_.generate) {
        panel->image_.accept = generation::accept;
        panel->image_.only = services_.images_only;
        if (services_.images_only) panel->mode_ = aw::Command::Generate;
    }
#endif
    return panel;
}

std::unique_ptr<workbench::Workspace> App::make_workbench(api::Session& session, aw::Panel& panel, bool imported) {
    workbench::Services options;
    options.measure = services_.measure;
    options.layer_label = checked_label;
    options.file_busy = [this] { return saving() || reading(); };
    options.host_tracks_pressure_axis = true;
    options.track_project = true;
#ifdef SLOPIGMENT_SHAREDSESSION
    options.sharing_status = [this] { return sharing_status(); };
#endif
    options.handled = {Save,SaveAs,OpenFile,WritePng,Export,Quit,Practice,FreeText,HelpMenu};
#ifdef SLOPIGMENT_SHAREDSESSION
    options.handled.push_back(ShareMenu);
    if (!services_.images_only) options.handled.push_back(McpMenu);
#endif
    if (services_.discover || services_.offers || services_.models) options.handled.push_back(Settings);
    options.assistant = [this,&panel] {
#ifdef SLOPIGMENT_SHAREDSESSION
        if (creation_result()) return Page::Results;
        if (creation_running()) return Page::Running;
#endif
        return panel.page() == aw::Page::Running ? Page::Running :
               panel.page() == aw::Page::Result ? Page::Results : Page::Prompt;
    };
    if (workbench_)
        return std::make_unique<workbench::Workspace>(session,std::move(options),*workbench_,imported);
    return std::make_unique<workbench::Workspace>(session,std::move(options));
}

void App::resize(desktop::Viewport v) {
    if (v.width <= 0 || v.height <= 0) return;
    // Freeze the mapping for a whole contact, including the first dry samples.
    if ((press_ && press_->gesture == Gesture::Ink) || (workbench_ && workbench_->inking())) {
        pending_size_ = v;
        return;
    }
    capture_lost();
    if (workbench_) {
#ifdef SLOP_PANEL_host
        dock_->resize(v);
#else
        workbench_->resize(v);
#endif
        studio_layout();
        if (practice_) build_bar();
        redraw();
    } else {
        resize_standalone(v);
    }
    if (overlay_.active()) {
        // Reflow changes both wrapping and rows per page. A previous page
        // number could otherwise skip unreviewed text on the consent card.
        if (page_ == Page::Consent) page_index_ = 0;
        rebuild();
    }
    if (ai_->active()) {
        ai_->resize({layout_.client.width,layout_.client.height,layout_.dpi});
        refresh_ai();
    }
}

void App::resize_standalone(desktop::Viewport v) {
    const int w = std::min(32768, v.width), h = std::min(32768, v.height);
    layout_.dpi = std::clamp(std::min({v.dpi, w*96/800, h*96/456}), 48, 768);
    const auto px = [&](int x) { return layout_.px(x); };
    layout_.font = px(14);
    layout_.client = {0, 0, w, h};
    layout_.bar = {0, 0, w, px(84)};
    layout_.status = {0, h-px(32), w, px(32)};
    layout_.gauge = {w-px(242), h-px(32), px(242), px(32)};
    session_->resize({w, std::max(1, h-px(32)-px(84)), layout_.dpi});
    arrange();
}

void App::arrange() {
    ui_.sync(*session_);
    position_paper();
    place_sheets();
    build_bar();
    drain_preview();
    redraw();
}

void App::position_paper() {
    const auto px = [&](int x) { return layout_.px(x); };
    auto center = ui_.canvas();
    auto tools = workspace().layout().tools;
    if (!pixel_ui_ && tools.visible()) {
        const int extra = std::max(0,tools.width-px(64));
        tools.width -= extra;
        if (workspace().left_handed()) tools.x += extra;
        else center.x -= extra;
        center.width += extra;
    }
    layout_.tools = offset(tools,layout_.bar.height);
    layout_.view = offset(center,layout_.bar.height);
    const auto view = layout_.view;
    const double fit = std::min(double(center.width-px(28))/layers().width(),
                                double(center.height-px(32))/layers().height());
    const int w = std::max(1,int(layers().width()*fit*zoom_/100));
    const int h = std::max(1,int(layers().height()*fit*zoom_/100));
    pan_x_ = std::clamp(pan_x_, -w/2, w/2);
    pan_y_ = std::clamp(pan_y_, -h/2, h/2);
    layout_.paper = {view.x+(view.width-w)/2+pan_x_, view.y+(view.height-h)/2+pan_y_, w, h};
}

void App::place_sheets() {
    const auto px = [&](int x) { return layout_.px(x); };
    const auto view = layout_.view;
    const int half = layout_.client.width/2;
    const int sw = std::max(2, std::min(half-px(30), (view.height-px(102))*2));
    for (int i=0; i<2; ++i)
        layout_.sheets[i] = {half+(i ? px(8) : -px(8)-sw), view.y+(view.height-sw/2)/2, sw, sw/2};
}

Bounds render_pixels(const api::Session& session, Bounds b, std::span<std::uint16_t> gray,
                     std::span<Color> rgb, api::RequestId preview) {
    const auto& doc = session.document();
    const auto& layers = doc.layers();
    const Bounds bounds{0,0,layers.width(),layers.height()};
    const auto w = std::size_t(layers.width());
#ifdef SLOPIGMENT_COLORPROJECT
    if (layers.has_color()) {
        const auto* overlay = session.preview_ink(preview);
        b = {std::max(0,b.left),std::max(0,b.top),
             std::min(bounds.right,b.right),std::min(bounds.bottom,b.bottom)};
        if (b.empty()) return {};
        for (int y=b.top; y<b.bottom; ++y)
            for (int x=b.left; x<b.right; ++x) {
                const auto p = color::to_srgb8(colorproject::display(doc,x,y,overlay));
                rgb[y*w+x] = (Color(p.r)<<16) | (Color(p.g)<<8) | p.b;
            }
        return b;
    }
#endif
    b = session.render({bounds,gray,w},b,bounds,preview);
    for (int y=b.top; y<b.bottom; ++y)
        for (int x=b.left; x<b.right; ++x)
            rgb[y*w+x] = ((gray[y*w+x]+128u)/257u)*0x10101u;
    return b;
}

void App::raster(Bounds b) {
    if (b.empty()) return;
    if (workbench_) {
        workbench_->sync(b,ai_->preview_id());
        return;
    }
    b = render_pixels(*session_,b,gray_,pixels_,ai_->preview_id());
    if (b.empty()) return;
    const int w = layers().width(), h = layers().height();
    // Include the interpolation footprint on either side at high magnification.
    const auto r = layout_.paper;
    const int dx = 3+r.width/w, dy = 3+r.height/h;
    const auto col = [&](int x) { return int(std::int64_t(x)*r.width/w); };
    const auto row = [&](int y) { return int(std::int64_t(y)*r.height/h); };
    const int x = col(b.left), y = row(b.top);
    Rect a = clip({r.x+x-dx, r.y+y-dy, col(b.right)-x+2*dx+1,
                   row(b.bottom)-y+2*dy+1}, layout_.view);
    if (!a.visible()) return;
    if (ink_damage_.visible()) {
        const int l = std::min(a.x, ink_damage_.x), t = std::min(a.y, ink_damage_.y);
        a = {l, t, std::max(right(a), right(ink_damage_))-l,
                   std::max(bottom(a), bottom(ink_damage_))-t};
    }
    ink_damage_ = a;
}

void App::drain_preview() {
    ai_->refresh();
    auto damage = session_->take_preview_damage();
    damage.include(ai_->take_damage());
    raster(damage);
}

void App::stroke(input::PointerInput p) {
    const auto paper = layout_.paper;
    const bool inside = layout_.view.contains(p.x, p.y) && paper.contains(p.x, p.y);
    // A negative canvas coordinate already interrupts a fixed-pressure
    // stroke. Injecting a pressure value would make its axis look present.
    if (!inside && p.action == input::Action::Update && p.contact && p.pressure) p.pressure = 0;
    if (inside) {
        p.x = int(std::int64_t(p.x-paper.x)*layers().width()/paper.width);
        p.y = int(std::int64_t(p.y-paper.y)*layers().height()/paper.height);
    } else p.x = p.y = -1;
    auto event = filter_.process(p);
    if (event) {
        auto& sample = event->sample;
        const bool erase = workspace().tool() == C::Eraser;
        const int level = p.source == input::Source::Pen && p.pressure
                        ? (sample.pressure*100+32767)/65535 : 0;
        pressure_changed_ |= level != pressure_;
        pressure_ = level;
        if (sample.pressure && !erase)
            sample.pressure = static_cast<std::uint16_t>(std::max(1, sample.pressure*density_/100));
        const auto result = session_->mapped_ink(*event, {radius_, 0, erase});
        raster(result.damage);
        chrome_ |= result.committed && !dirty_;
        dirty_ |= result.committed;
        if (result.verdict != Verdict::Ready) {
            (void)filter_.cancel();
            notify(u8"描画できません。層と履歴の容量を確認してください");
        }
    }
    if (!filter_.busy()) release();
}

void App::history(bool redo) {
    const auto result = redo ? session_->redo() : session_->undo();
    raster(result.damage);
    dirty_ |= result.committed;
    notify(result.committed ? (redo ? u8"やり直しました" : u8"元に戻しました")
                            : u8"履歴と対象層の表示・不透明度・ロックを確認してください");
    sync_panels();
}

void App::practice(Id id) {
    if (id == Practice && !practice_) {
        practice_ = true;
        trial_.reset();
        notify(u8"左の白い枠に弱い筆圧で1本描いてください");
    } else if (id == Back || id == Practice) {
        practice_ = false;
        trial_.cancel();
        notify(u8"筆圧設定を変更せず終了しました");
    } else if (id == ResetTrial) {
        trial_.reset();
        notify(u8"弱い筆圧から再測定してください");
    } else if (id == DefaultTrial && trial_.choose_default()) {
        notify(u8"Enter で現在のペンを初期値に戻します");
    } else if (id == ApplyTrial && trial_.accept()) {
        practice_ = false;
        notify(u8"このペンに適用しました（アプリ終了まで）");
    }
    pressure_ = 0;
    if (workbench_) {
        if (!practice_) workbench_->calibrate(trial_.current());
        studio_layout();
        complete_request();
    }
    if (practice_ || !workbench_) build_bar();
    redraw();
}

void App::measure_trial(input::PointerInput p, input::TrialDevice dev) {
    const auto r = layout_.sheets[0];
    const bool ready = trial_.candidate().has_value();
    if (p.action == input::Action::Down) {
        trial_.change_device(dev);
        device_ = dev;
    }
    if (r.contains(p.x, p.y)) {
        p.x = (p.x-r.x)*input::TrialPreview::width/r.width;
        p.y = (p.y-r.y)*input::TrialPreview::height/r.height;
    } else p.x = p.y = -1;
    trial_.process(dev, p);
    pressure_ = static_cast<int>(std::min(1024u, p.pressure.value_or(0))*100/1024);
    if (!trial_.busy()) release();
    using T = input::TrialStatus;
    switch (trial_.status()) {
    case T::Ready: notify(u8"3本測定完了　左右を比較して Enter で適用"); break;
    case T::LowRange: notify(u8"強さの差が不足しています。筆圧を変えて再試行"); break;
    case T::ShortLine: notify(u8"線が短すぎます。もう少し長く描いてください"); break;
    case T::TooLong: notify(u8"線が長すぎます。短く描いてください"); break;
    case T::Missing: case T::Unreported: notify(u8"筆圧データがありません。ペン設定を確認"); break;
    case T::ZeroOnly: case T::EndpointsOnly: notify(u8"中間の筆圧が検出されません。再試行してください"); break;
    default: notify(trial_.lines() == 0 ? u8"1 / 3　弱く" :
                    trial_.lines() == 1 ? u8"2 / 3　普通の強さで" : u8"3 / 3　強く");
    }
    if (ready != trial_.candidate().has_value()) {
        build_bar();
        chrome_ = true;
    }
    trial_changed_ = true;
}

namespace {
// Use the same source footprint for a full and a partial repaint. Area weights
// for reductions, linear interpolation for enlargement (original preview).
struct Footprint { int first, last, a, b, step, total; };
Footprint footprint(int i, int source, int dest) {
    if (dest >= source) {
        const auto n = std::clamp<std::int64_t>(std::int64_t(2*i+1)*source-dest, 0, 2LL*dest*(source-1));
        int x = int(n/(2*dest)), frac = int(n%(2*dest));
        return {x, std::min(x+1, source-1), 2*dest-frac, frac, 0, 2*dest};
    }
    int l=i*source, r=l+source, first=l/dest, last=(r-1)/dest;
    return {first, last, (first+1)*dest-l, r-last*dest, dest, source};
}
}

void App::paper(Frame& frame, Rect area) {
    const int w = layers().width(), h = layers().height();
    const bool color = layers().has_color();
    const auto p = layout_.paper, r = clip(clip(area, layout_.view), p);
    if (!r.visible()) return;
    scaled_.resize(std::size_t(r.width)*r.height);
    std::vector<Footprint> cols(r.width);
    for (int i=0; i<r.width; ++i) cols[i] = footprint(r.x+i-p.x, w, p.width);
    for (int j=0; j<r.height; ++j) {
        const auto y = footprint(r.y+j-p.y, h, p.height);
        for (int i=0; i<r.width; ++i) {
            const auto x = cols[i];
            const auto sample = [&](unsigned shift) {
                unsigned sum = 0;
                for (int row=y.first; row<=y.last; ++row) {
                    const auto src = pixels_.data()+row*w;
                    const auto channel = [&](int col) { return (src[col]>>shift)&255u; };
                    unsigned v = channel(x.first)*x.a;
                    if (x.last != x.first) v += channel(x.last)*x.b;
                    for (int k=x.first+1; k<x.last; ++k) v += channel(k)*x.step;
                    sum += ((v+x.total/2)/x.total)*(row==y.first ? y.a : row==y.last ? y.b : y.step);
                }
                return (sum+y.total/2)/y.total;
            };
            scaled_[std::size_t(j)*r.width+i] = color ? (sample(16)<<16) | (sample(8)<<8) | sample(0)
                                                       : sample(0)*0x10101u;
        }
    }
    frame.images.push_back({r, scaled_});
}

void App::draw_trial(Frame& frame, bool labels) {
    const auto preview = trial_.preview();
    const auto& v = layout_.view;
    for (int i=0; i<2; ++i) {
        const Rect r = layout_.sheets[i];
        const auto& canvas = i ? preview.adjusted : preview.raw;
        auto& buf = trials_[i];
        buf.resize(std::size_t(r.width)*r.height);
        for (int y=0; y<r.height; ++y)
            for (int x=0; x<r.width; ++x) {
                const auto a = canvas.alpha(x*preview.width/r.width, y*preview.height/r.height);
                buf[std::size_t(y)*r.width+x] = ((65535u-a+128)/257)*0x10101u;
            }
        frame.images.push_back({r, buf});
        if (labels) label(frame.foreground, {r.x, v.y, r.width, r.y-v.y},
                          i ? u8"補正後のプレビュー" : u8"補正前　ここにペンで試し書き");
    }
    if (!labels) return;
    const int y = bottom(layout_.sheets[0]);
    label(frame.foreground, {0, y, layout_.client.width, bottom(v)-y},
          u8"弱 → 中 → 強 の順に各1本　　Enter 適用　 R やり直し　 D 初期値　 Esc キャンセル");
}

std::array<Rect, 6> App::damage() const {
    if (full_) return {layout_.client};
    if (reviewing_image()) return {overlay_changed_ ? layout_.client : Rect{}};
    // The opaque comparison covers the workbench. Its queued invalidations
    // will be consumed at dismissal, not on every local IPC timer turn.
    if (page_ == Page::ShareReview || creation_card()) return {overlay_changed_ ? card_ : Rect{}};
    if (practice_) {
        return {trial_changed_ ? layout_.sheets[0] : Rect{},
                chrome_ || status_changed_ ? layout_.status : Rect{},
                chrome_ ? layout_.bar : Rect{},trial_changed_ ? layout_.sheets[1] : Rect{}};
    }
    if (workbench_) {
        workbench_->idle();
#ifdef SLOP_PANEL_host
        if (page_!=Page::Inspect && dock_->full()) return {layout_.client};
        if (workbench_->inking()) return workbench_->invalidations();
#endif
        auto changes = workbench_->invalidations();
        if (overlay_changed_) changes.back() = ai_->active() ? ai_box_ : card_;
#ifdef SLOP_PANEL_host
        if (page_!=Page::Inspect) {
            dock_->refresh();
            const auto b=dock_->damage();
            if (dock_->layout().exclusive && on_workbench()) return {b};
            if (b.visible()) {
                const auto slot=std::find_if(changes.rbegin(),changes.rend(),[](Rect r){return !r.visible();});
                if (slot!=changes.rend()) *slot=b;
                else {
                    auto& a=changes[workspace().left_handed() ? 3 : 4];
                    const int x=std::min(a.x,b.x), y=std::min(a.y,b.y);
                    a={x,y,std::max(right(a),right(b))-x,std::max(bottom(a),bottom(b))-y};
                }
            }
        }
#endif
        return changes;
    }
    const auto v = layout_.view;
    return {ink_damage_, status_changed_ || chrome_ ? layout_.status : pressure_changed_ ? layout_.gauge : Rect{},
            chrome_ ? layout_.bar : Rect{},
            chrome_ ? Rect{0,v.y,v.x,v.height} : Rect{},
            chrome_ ? Rect{right(v),v.y,layout_.client.width-right(v),v.height} : Rect{},
            overlay_changed_ ? (ai_->active() ? ai_box_ : card_) : Rect{}};
}

Frame App::paint(bool force) {
    Frame frame;
    const bool all = force || full_;
#ifdef SLOPIGMENT_GENERATION_UI
    if (reviewing_image()) return paint_image();
#endif
#ifdef SLOPIGMENT_SHAREDSESSION
    if (creation_card()) {
        draw_creation(frame);
        full_ = overlay_changed_ = false;
        return frame;
    }
    if (page_ == Page::ShareReview) {
        draw_share_review(frame);
        full_ = overlay_changed_ = false;
        return frame;
    }
#endif
    if (page_ == Page::Inspect) {
        draw_inspection(frame);
    } else if (workbench_ && !practice_) {
        workbench_->idle();
#ifdef SLOP_PANEL_host
        if (!all && !dock_->full() && workbench_->inking()) {
            frame=workbench_->paint(false);
            // A pending menu redraw can land with the first dab. Restore
            // the cached opener in that case, leaving ink-only frames alone.
            if (!frame.foreground.empty()) dock_->paint(frame,false);
        } else {
            dock_->refresh();
            const bool entire=all || dock_->full();
            if (!dock_->layout().exclusive) frame=workbench_->paint(entire);
            dock_->paint(frame,entire);
        }
#else
        frame=workbench_->paint(all);
#endif
    } else {
        if (all) fill(frame.background, layout_.client, sky);
        if (all || chrome_) draw_bar(frame.foreground);
        if (all || chrome_ || status_changed_) draw_status(frame.foreground);
        if (all || chrome_ || status_changed_ || pressure_changed_) draw_gauge(frame.foreground);
        if (practice_) {
            if (all || trial_changed_) draw_trial(frame,all);
        } else {
            if (all || chrome_) panels(frame);
            paper(frame, all ? layout_.view : ink_damage_);
        }
    }
    if (overlay_.active() && page_ != Page::Inspect) draw_overlay(frame.foreground);
    if (ai_->active()) {
        if (area_box_.visible()) {
            outline(frame.foreground,area_box_,blue);
            outline(frame.foreground,inset(area_box_,1),white);
        }
        frame.left_from = frame.foreground.size();
        frame.left_px = ai_->text_px();
        frame.foreground.insert(frame.foreground.end(),ai_commands_.begin(),ai_commands_.end());
    }
    full_ = chrome_ = status_changed_ = overlay_changed_ = pressure_changed_ = trial_changed_ = false;
    ink_damage_ = {};
    return frame;
}
} // namespace slopigment::studio::gui
