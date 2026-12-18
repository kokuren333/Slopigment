// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "product/workbench/module.hpp"
#include "product/workbench/stabilizer.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <tuple>
#include <utility>

namespace slopigment::studio::workbench {
using Pixel = std::uint32_t;
using Pixels = std::vector<Pixel>;
using Action = desktop::Action;
using Part = ux::Part;
using Frame = gui::Frame;
using List = surface::List;
inline Text number(auto n) { return gui::utf8(std::to_string(n)); }

inline int right(Rect r) { return r.x + r.width; }
inline int bottom(Rect r) { return r.y + r.height; }
inline int mid_x(Rect r) { return r.x + r.width / 2; }
inline int mid_y(Rect r) { return r.y + r.height / 2; }
inline Rect intersect(Rect a, Rect b) {
    const int x = std::max(a.x,b.x), y = std::max(a.y,b.y);
    Rect r{x,y,std::min(right(a),right(b))-x,std::min(bottom(a),bottom(b))-y};
    return r.visible() ? r : Rect{};
}
inline Rect inset(Rect r, int by) { return {r.x+by,r.y+by,r.width-2*by,r.height-2*by}; }
inline Rect slice(Rect r, int start, int height) { return {r.x,r.y+start,r.width,height}; }
inline Rect side(Rect r, int start, int width) { return {r.x+start,r.y,width,r.height}; }
inline Rect centered(Rect r, int w, int h) {
    return {r.x+(r.width-w)/2, r.y+(r.height-h)/2, w, h};
}
inline Rect aspect(Rect r,int w,int h) {
    const auto scale=std::min(double(r.width)/w,double(r.height)/h);
    return centered(r,std::max(1,int(w*scale+.5)),std::max(1,int(h*scale+.5)));
}
inline std::size_t pixels(Rect r) {
    return r.visible() ? static_cast<std::size_t>(r.width)*static_cast<std::size_t>(r.height) : 0;
}
inline int mul(int n, int scale, int d) {
    return static_cast<int>(std::int64_t(n)*scale/d);
}
inline int percent(int value) { return (value*100+32767)/65535; }
inline int alpha(int pc) { return (pc*65535+50)/100; }
inline Text amount(int a) {
    if (a && percent(a)==0) return u8"<1%";
    if (a<65535 && percent(a)==100) return u8">99%";
    return number(percent(a))+u8"%";
}
inline Pixel tone(int pc) { return ((100u-static_cast<unsigned>(pc))*255u+50u)/100u * 0x010101u; }
inline std::size_t index(Area a) { return static_cast<std::size_t>(a); }

struct Palette {
    Pixel surround=0x1d1d1d, menu=0x232426, context=0x303134, rail=0x27282a,
          panel=0x2c2d30, head=0x36373a, edge=0x18191b, rule=0x46474a,
          ink=0xf1f1f2, soft=0xbec0c5, dim=0x989ba0, hover=0x404246,
          track=0x62646a, accent=0xf6b575, chosen=0x514033, active=0x68482c,
          focus=0xffca94, white=0xffffff;
};

enum class Mark {
    Brand, Brush, Diameters, FoldLeft, FoldRight, Eraser, Hand, Picker, Undo, Redo, SwapSides, Panels,
    Down, Up, Fit, Plus, Minus, Eye, Hidden, Locked, Open, Layers, AddLayer, Navigator,
    Pressure, Tune, Swatches, Assistant, Document, Check, Swap, Dot, Sample
};
struct Sprites {
    using Key = std::tuple<Mark,int,int,Pixel,Pixel,int>;
    std::map<Key,Pixels> bank;
    std::map<int,std::vector<std::uint16_t>> originals;
    std::map<std::tuple<int,int,int>,std::vector<std::uint8_t>> strips;
    [[nodiscard]] std::span<const Pixel> get(Counters&, Mark, Rect, Pixel, Pixel, int value = 0);
};

// Document-space backing, independent of visible zoom. Sampling tables use
// the absolute destination origin for repeatability across dirty rectangles.
struct Paper {
    struct Tap { int a,b,wa,wb,step,divisor; };
    struct Thumbnail { Rect size{}; Pixels rgb; Bounds dirty{}; bool colored{}; };
    Session& session;
    Counters& stats;
    integration::RequestId preview{};
    Bounds all, pending{}, source{};
    bool solid{true};
    std::vector<std::uint16_t> gray, scanline;
#ifdef SLOPIGMENT_GENERATION_UI
    bool colored{};
    std::vector<color::Rgba16> rgb, rgb_line, rgb_row;
    std::vector<std::array<unsigned,3>> totals;
    void update_color();
    void sample_color(Rect,Rect,Pixels&,int,int);
#endif
    std::vector<Tap> columns;
    // Only the last *visible* raster is cached. These coordinates are
    // relative to the page, so an integral pan can reuse its overlap.
    Pixels patch, scaled, row_values;
    Rect cached{};
    int raster_width{}, raster_height{};
    Thumbnail map;
    std::map<LayerId,Thumbnail> thumbs;
    // Only layers observed empty have a known upper bound on ink. Unknown
    // (including externally edited) layers always invalidate the whole page.
    std::map<LayerId,Bounds> known;
    explicit Paper(Session&, Counters&);
    [[nodiscard]] Bounds footprint(LayerId) const;
    [[nodiscard]] Bounds clip(Bounds) const;
    void invalidate(Bounds, LayerId layer = 0);
    void update();
    [[nodiscard]] Rect project(const Layout&) const;
    void sample(Rect,Rect,Pixels&,int,int);
    void image(Frame&, const Layout&, Rect, bool force);
    void thumbnail(Frame&, Rect, LayerId layer, int checker);
    void prune(const std::vector<Item>&);
};

struct Panel {
    Rect bounds{};
    Frame list;
};
enum class Align { Start, Middle, End };
enum class Gesture { Button, Gap, Stroke, Drag, Navigator, Track, Dismiss };
struct Press {
    Gesture gesture{};
    input::Source source{};
    std::uint32_t pointer{};
    Id id{};
    int x{},y{},origin_x{},origin_y{};
    bool grip{},moved{};
};
struct Model {
    Target target{};
    desktop::Viewport size{};
    C tool{C::Brush};
    bool left{}, tucked{}, open{}, unread{}, comparing{}, undo{}, redo{};
    desktop::Phase phase{};
    std::uint64_t job{};
    bool operator==(const Model&) const = default;
};

struct Workspace::Impl {
    Session& session;
    const desktop::Workspace& ws;
    const core::Document& doc;
    const LayerModel& stack;
    Services services;
    Palette colors;
    Layout l{};
    Model model{};
    Target saved_target{doc.target()};
    bool project_changed() const {
        return services.track_project && doc.target()!=saved_target;
    }
    Counters stats{};
    Paper art;
    Sprites sprites;
    std::map<std::pair<int,Text>,int> widths;
    std::array<Panel,static_cast<std::size_t>(Area::Popup)+1> panels{};
    std::array<bool,static_cast<std::size_t>(Area::Popup)+1> dirty{};
    std::vector<Rect> damage;
    bool clear_view{true}, refresh{}, external{}, invalid_ink{}, deferred{};
    Bounds pen_damage{};
    Rect presented_popup{}, presented_view{}, presented_paper{}, presented_window{};
    std::optional<desktop::Viewport> resize_later;
    std::vector<Item> items, popup;
    std::uint64_t generation{}, serial{};
    std::optional<Request> request;
    Area zone{};
    Frame* list{};
    LayerInfo selected{};
    std::size_t first{}, capacity{}, selection{};
    Id focus{control(C::Canvas)}, hover{}, menu{}, restore_focus{};
    bool keyboard{}, menu_focus{}, unsaved{}, pressure{true}, pressure_width{}, undo_ready{};
    bool fold_brush{}, fold_inspector{}, fold_nav{};
    int size{12}, density{100}, previous{50}, stabilization{};
    int pan_x{}, pan_y{};
    double scale{}; // 0 for automatic fit
    std::optional<Press> press;
    std::optional<int> preview;
    input::InputFilter filter;
    input::detail::Capture capture;
    Stabilizer stabilizer;
    TipShape shape{TipShape::Round};
    std::uint8_t grain{};
    Deposition deposition{Deposition::Uniform};
    int spacing{};
    Brush tip{};
    WidthDynamics width_response{};
    Text status, note;

    explicit Impl(Session&, Services, const Impl* previous = nullptr, bool imported = false);
    int px(int n) const { return l.px(n); }
    Model snapshot() const;
    void resize(desktop::Viewport);
    void sync(std::optional<Bounds>);
    bool idle();
    void change(Bounds, LayerId = 0);
    void rebuild(bool reveal = false);
    void place();
    void position();
    void translate();
    void center_on(int x,int y);
    void zoom(double factor,int x,int y);
    bool handled(gui::Command) const;
    bool file_ready() const { return !model.comparing && (!services.file_busy || !services.file_busy()); }
    bool can_configure() const;
    void update_model();
    const std::vector<Item>& active() const { return menu ? popup : items; }
    const Item* find(Id id) const;
    const Item* find(ux::Id id) const;
    const Item* at(int x,int y) const;
    void step(bool back, bool top = false);
    void close_popup();
    void cancel();
    void finish_stroke();
    core::Result stabilized_ink(InkEvent);
    Result stroke(input::PointerInput);
    Result pointer(input::PointerInput);
    Result key(Keys);
    Result hold(desktop::Key,bool down);
    Result wheel(int,int,int);
    Result activate(Id);
    Result command(gui::Command);
    Result execute(Item);
    Result desktop_action(C);
    Result edit(Item);
    Result history(bool redo);
    Result adjust(int direction, bool endpoint = false);
    void set_tone(int value);
    Verdict set_stabilization(Target expected, int value);
    void slide(const Item&,int x);
    bool stale() const;
    void notify(Text);
    Text help() const;

    void begin(Area,Rect,Pixel);
    void fill(Rect,Pixel);
    void line(Rect,Pixel,int thickness = 1);
    void icon(Rect, Mark, int dip, Pixel, Pixel, int value = 0);
    void stamp(Rect, Mark, Pixel, Pixel, int value = 0);
    int measure(View,int em);
    bool text(Rect,View,Pixel,int dip=13,Align=Align::Start);
    Item& add(Id,Rect,View,View hint={},bool checked=false,bool enabled=true,ux::Id={});
    Pixel face(const Item&,Pixel base);
    Pixel symbol(const Item&) const;
    void button(Id,Rect,Mark,View,View hint={},bool checked=false,bool enabled=true,int dip=20);
    void header(Rect,View,Mark);
    void slider(Id,Rect,View,Text,int value,int low,int high);
    void top();
    void tools();
    void brushes();
    void navigator();
    void layers();
    void assistant();
    void footer();
    void overlay();
    void paint_focus();
    Frame paint(bool force);
};
} // namespace slopigment::studio::workbench
