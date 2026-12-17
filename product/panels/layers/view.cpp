// SPDX-License-Identifier: Apache-2.0
#include "product/panels/layers/detail.hpp"
#include "product/workbench/detail.hpp"
#include <limits>

namespace slopigment::studio::dockui::layers {
namespace wb = workbench;
namespace {
using wb::Align;
using wb::Pixel;
using wb::amount;
using wb::bottom;
using wb::centered;
using wb::inset;
using wb::number;
using wb::side;
using wb::slice;
using Glyph = desktop::Glyph;

constexpr Glyph eye{0,0x3c,0x42,0x99,0x99,0x42,0x3c,0};
constexpr Glyph hidden{0,0,0x81,0x42,0x3c,0x24,0x42,0};
constexpr Glyph locked{0x3c,0x42,0x42,0xff,0xe7,0xe7,0xff,0};
constexpr Glyph unlocked{0x0e,0x11,0x10,0x10,0x7e,0x42,0x42,0x7e};
constexpr Glyph add{0,0x18,0x18,0x7e,0x7e,0x18,0x18,0};
constexpr Glyph up{0,0,0x18,0x3c,0x66,0xc3,0,0};
constexpr Glyph down{0,0,0xc3,0x66,0x3c,0x18,0,0};
constexpr Glyph swap{0x04,0x02,0xff,0x02,0x40,0xff,0x40,0x20};
constexpr Glyph check{0,0,0x01,0x83,0x46,0x2c,0x18,0};

// surface::List has no bitmap or font callback. Emit run-length fills
// and size each centred text box in client pixels, as in workbench frames.
int advance(gui::View s, int em) {
    int units = 0;
    for (const auto ch : s) {
        if ((ch & 0xc0) == 0x80) continue;
        units += ch >= 128 || ch == u8'%' ? 100 : ch == u8' ' ? 40 : 65;
    }
    return (units*em+99)/100;
}
Pixel rgb(color::Srgba8 p) {
    return (Pixel{p.r} << 16) | (Pixel{p.g} << 8) | p.b;
}
Pixel gray(std::uint16_t level) { return ((level+128u)/257u)*0x010101u; }
} // namespace

struct LayerPanel::Impl::Renderer {
    Impl& ui;
    const core::Document& doc;
    const LayerModel& stack;
    const Rect panel;
    const bool ready;
    const wb::Palette c{};
    View out;

    int px(int dip) const { return (dip*ui.dpi+48)/96; }
    void fill(Rect box, Pixel color) {
        const auto r = wb::intersect(box,panel);
        if (r.visible()) out.paint.push_back({surface::Op::Fill,r,color});
    }
    void line(Rect box, Pixel color) {
        const auto r = wb::intersect(box,panel);
        if (r.visible()) out.paint.push_back({surface::Op::Outline,r,color});
    }
    bool text(Rect box, gui::View s, Pixel color, int dip = 13, Align align = Align::Start) {
        box = wb::intersect(box,panel);
        const int em = px(dip), width = advance(s,em);
        if (width > box.width || em > box.height || !width) return false;
        auto run = centered(box,width,em);
        if (align == Align::Start) run.x = box.x;
        if (align == Align::End) run.x = wb::right(box)-width;
        out.paint.push_back({surface::Op::Text,run,color,Text(s)});
        return true;
    }
    void icon(Rect box, Glyph glyph, Pixel color, int dip = 16) {
        const int size = std::min({box.width,box.height,px(dip)});
        const auto r = centered(box,size,size);
        for (int y = 0; y < 8; ++y) {
            const auto row = glyph[static_cast<std::size_t>(y)];
            for (int x = 0; x < 8;) {
                const int first = x;
                if (!(row & (128 >> x))) { ++x; continue; }
                while (x < 8 && (row & (128 >> x))) ++x;
                fill({r.x+first*size/8,r.y+y*size/8,x*size/8-first*size/8,
                      (y+1)*size/8-y*size/8},color);
            }
        }
    }
    void control(Part part, Rect box, Text label, std::string_view name,
                 LayerId layer = 0, int value = 0, bool selected = false, bool enabled = true) {
        box = wb::intersect(panel,box);
        if (!box.visible()) return;
        const auto key = std::pair{part,layer};
        if (ui.handles.size() >= std::numeric_limits<Id>::max() && !ui.handles.contains(key)) return;
        const auto id = ui.handles.try_emplace(key,static_cast<Id>(ui.handles.size()+1)).first->second;
        const surface::Action hit{id,box,ready && enabled};
        out.controls.push_back({hit,std::move(label),std::string(name),selected});
        ui.items.push_back({hit,part,{name,ui.shown,layer,value}});
        if (ui.press && ui.press->id == id) line(inset(box,px(1)),c.focus);
    }
    void header(Rect r) {
        fill(r,c.head);
        const auto w = r.width;
        const auto last = (ui.count-1)/ui.capacity;
        const bool compact = last >= 9 && w < px(270);
        const int button = px(32), create = px(compact ? 36 : 66);
        const auto next = side(r,w-create-button,button);
        const auto previous = side(r,w-create-2*button,button);
        const auto title = side(r,px(10),px(61));
        text(title,u8"レイヤー",c.ink,14);
        const auto counter = side(r,px(72),w-create-px(77)-(last ? 2*button : 0));
        if (last) {
            text(counter,number(ui.page+1)+u8"/"+number(last+1),c.soft,12,Align::Middle);
            control(Part::Previous,previous,u8"上のレイヤー一覧へ",op::page,0,
                    ui.page ? static_cast<int>(ui.page-1) : 0,false,ui.page > 0);
            control(Part::Next,next,u8"下のレイヤー一覧へ",op::page,0,
                    static_cast<int>(ui.page+1),false,ui.page < last);
            icon(previous,up,ui.page && ready ? c.ink : c.track,14);
            icon(next,down,ui.page < last && ready ? c.ink : c.track,14);
        } else {
            text(counter,number(ui.count)+u8" 枚",c.soft,12);
        }
        const auto button_box = side(r,w-create,create);
        control(Part::Create,button_box,u8"新規の透明レイヤーを追加",op::create);
        icon(compact ? button_box : side(button_box,px(4),px(22)),add,ready ? c.accent : c.dim,18);
        if (!compact) text(side(button_box,px(29),px(35)),u8"新規",ready ? c.ink : c.dim);
        fill(slice(r,r.height-1,1),c.edge);
    }
    void opacity(Rect r, LayerInfo row) {
        const auto draft = ui.press ? ui.press->value : std::nullopt;
        const int value = draft.value_or(row.opacity);
        const auto caption = slice(r,0,px(23));
        const auto name = u8"レイヤー "+number(row.id);
        const auto label = side(caption,px(11),r.width-px(69));
        const auto status = draft ? u8" の不透明度（仮）" : u8" の不透明度";
        if (!text(label,u8"層 "+number(row.id)+status,c.soft))
            text(label,u8"選択層の不透明度",c.soft,12);
        text(side(caption,r.width-px(59),px(48)),amount(value),
             draft ? c.accent : c.ink,13,Align::End);

        const auto bar = slice(r,caption.height,r.height-caption.height);
        const auto pad = px(32);
        const auto less = side(bar,0,pad), more = side(bar,r.width-pad,pad);
        auto step = [&](Rect b, int delta) {
            const bool plus = delta > 0;
            const int result = wb::alpha(std::clamp(wb::percent(row.opacity)+delta,0,100));
            const bool enabled = result != row.opacity;
            control(plus ? Part::More : Part::Less,b,name+u8" の不透明度を "+amount(result)+
                    (plus ? u8" に上げる" : u8" に下げる"),op::opacity,row.id,result,false,enabled);
            const auto color = enabled && ready ? c.soft : c.track;
            fill(centered(b,px(12),px(2)),color);
            if (plus) fill(centered(b,px(2),px(12)),color);
        };
        step(less,-5);
        const auto track = side(bar,pad,(r.width-2*pad-1)|1);
        control(Part::Track,track,name+u8" の不透明度を調整　"+amount(value),op::opacity,row.id,value);
        const auto rail = centered(track,track.width,px(3));
        const int pos = static_cast<int>((std::int64_t{value}*(rail.width-1)+32767)/65535);
        fill(rail,c.track);
        if (value) fill(side(rail,0,pos+1),ready ? c.accent : c.dim);
        const int grip = px(7);
        const int x = std::clamp(pos-grip/2,0,track.width-grip);
        fill(centered(side(track,x,grip),grip,px(13)),draft ? c.focus : c.ink);
        step(more,5);
    }
    // Coalesce identical scanlines and then horizontal runs. In particular,
    // an empty layer only needs the 8 by 5 checker tiles at any DPI.
    template<class Sample>
    void raster(Rect r, Sample sample) {
        std::array<Pixel,Image::width> runs{}, row{};
        int top = r.y;
        auto emit = [&](int end) {
            if (top == end) return;
            int start = 0;
            for (int x = 1; x <= Image::width; ++x) {
                const auto color = runs[static_cast<std::size_t>(start)];
                if (x < Image::width && color == runs[static_cast<std::size_t>(x)]) continue;
                const int left = start*r.width/Image::width;
                fill({r.x+left,top,x*r.width/Image::width-left,end-top},color);
                start = x;
            }
            top = end;
        };
        for (int y = 0; y < Image::height; ++y) {
            const int offset = y*r.height/Image::height;
            if (offset == (y+1)*r.height/Image::height) continue;
            for (int x = 0; x < Image::width; ++x) {
                const auto tile = ((x/4+y/4)&1) ? c.soft : c.dim;
                row[static_cast<std::size_t>(x)] = sample(static_cast<std::size_t>(y*Image::width+x),tile);
            }
            if (row != runs) {
                emit(r.y+offset);
                runs = row;
            }
        }
        emit(bottom(r));
    }
    Rect tile(Rect r) const {
        const auto area = side(r,px(35),px(40));
        return wb::aspect(centered(area,area.width,std::min(area.height-px(8),px(30))),
                          stack.width(),stack.height());
    }
    void layer(Rect r, LayerInfo row, Thumbnail& cached) {
        const auto id = row.id;
        const bool selected = id == ui.shown.layer, locked_row = doc.locked(id);
        const auto name = u8"レイヤー "+number(id);
        const int end = px(32);
        const auto left = side(r,0,end), body = side(r,end,r.width-2*end);
        const auto lock = side(r,r.width-end,end);
        if (selected) fill(r,c.chosen);
        fill(slice(r,0,1),c.edge);
        control(Part::Eye,left,name+(row.visible ? u8" を非表示にする" : u8" を表示する"),
                op::visible,id,!row.visible,row.visible);
        icon(left,row.visible ? eye : hidden,row.visible ? c.ink : c.dim);
        const auto status = amount(row.opacity)+(row.visible ? u8"" : u8" 非表示")+
                            (locked_row ? u8" ロック" : u8"");
        control(Part::Select,body,name+u8" を選択　"+status,op::select,id,0,selected);
        const auto image = tile(r);
        if (cached.layer != id && !doc.drawing()) cached = {id,thumbnail(stack,id)};
        if (cached.layer == id) {
            raster(image,[&](std::size_t i, Pixel bg) {
                return (65535u-cached.alpha[i])*(bg&255u)/65535u*0x010101u;
            });
        }
        line(inset(image,-1),c.edge);
        const auto captions = side(r,px(80),r.width-px(80)-end);
        const auto top = slice(captions,px(2),captions.height/2-px(2));
        const auto second = slice(captions,captions.height/2,captions.height/2-px(2));
        const auto title_color = row.visible || selected ? c.ink : c.soft;
        if (!text(top,name,title_color) && !text(top,number(id),title_color,12)) {
            const auto digits = number(id);
            const auto mid = digits.size()/2;
            text(top,digits.substr(0,mid),title_color,12);
            text(second,digits.substr(mid),title_color,12);
        } else if (!text(second,status,selected ? c.accent : c.soft,12)) {
            text(second,amount(row.opacity),c.soft,12);
        }
        control(Part::Lock,lock,name+(locked_row ? u8" の描画ロックを解除" : u8" の描画をロック"),
                op::lock,id,!locked_row,locked_row);
        icon(lock,locked_row ? locked : unlocked,locked_row ? c.ink : c.dim);
        if (selected) fill(side(r,0,px(3)),c.accent);
    }
    void paper(Rect r) {
        fill(r,c.rail);
        fill(slice(r,0,1),c.rule);
        const auto sheet = tile(r);
        fill(sheet,c.white);
        line(inset(sheet,-1),c.edge);
        text(side(r,px(80),r.width-px(112)),u8"白紙　固定",c.soft,12);
        icon(side(r,r.width-px(32),px(32)),locked,c.dim,14);
    }
    void preview(Rect r, std::size_t selected);
    View draw();
};

void LayerPanel::Impl::Renderer::preview(Rect r, std::size_t selected) {
    const auto p = ui.preview;
    const bool pair = p.source == Source::InkPair;
    const bool can_clip = !pair || selected > 1;
    const int pad = px(8), left_w = std::max(px(76),5*px(12)+px(14)), gap = px(6);
    fill(r,c.rail);
    fill(slice(r,0,1),c.rule);
    const auto header = slice(r,0,px(26));
    text(side(header,pad,px(100)),u8"合成プレビュー",c.ink);
    text(side(header,px(108),r.width-px(108)-pad),u8"原稿は変わりません",c.soft,12,Align::End);
    const auto body = slice(r,header.height,r.height-header.height-px(3));
    const int unit = body.height/3;
    const auto left = side(body,pad,left_w);
    const auto right_side = side(body,pad+left_w+gap,body.width-2*pad-left_w-gap);
    const auto source = slice(left,0,2*unit);
    const auto pic = slice(source,0,source.height-px(19));
    const auto area = pair ? wb::aspect(pic,stack.width(),stack.height())
                           : wb::aspect(pic,Image::width,Image::height);
    const auto label = pair ? (can_clip ? u8"選択＋直下" : u8"選択層のみ") : u8"色見本";
    control(Part::Source,source,pair ? u8"合成プレビューを色見本に戻す" :
            u8"選択レイヤーと直下の描画層を試し表示",op::source,0,!pair,pair);
    const auto caption = slice(source,pic.height,source.height-pic.height);
    text(side(caption,0,left_w-px(14)),label,c.soft,12,Align::Middle);
    icon(side(caption,left_w-px(14),px(14)),swap,c.soft,12);
    if (!ui.image || ui.sampled != p) {
        ui.image = compose(doc,selected,p);
        ui.sampled = p;
    }
    if (ui.image) {
        raster(area,[&](std::size_t i, Pixel tile) {
            const auto pixel = ui.image->pixels[i];
            if (pair) return gray(pixel.r);
            const auto g = static_cast<std::uint8_t>(tile & 255u);
            return rgb(color::to_srgb8(color::source_over(pixel,color::from_srgb8({g,g,g,255}))));
        });
        line(inset(area,-1),c.edge);
    } else {
        text(pic,doc.drawing() ? u8"描画中" : u8"表示不可",c.dim,12,Align::Middle);
    }

    const auto modes = slice(right_side,0,unit);
    const auto quarter = modes.width/4;
    const auto mode = [&](Part part, Rect box, gui::View title, blend::Mode which) {
        const bool active = p.mode == which;
        control(part,box,u8"プレビューの合成を"+Text(title)+u8"にする",
                op::mode,0,static_cast<int>(which),active);
        text(box,title,active ? c.accent : c.ink,12,Align::Middle);
        if (active) fill(slice(box,box.height-px(2),px(2)),c.accent);
    };
    mode(Part::Normal,side(modes,0,quarter),u8"通常",blend::Mode::Normal);
    mode(Part::Multiply,side(modes,quarter,quarter),u8"乗算",blend::Mode::Multiply);
    mode(Part::Screen,side(modes,2*quarter,modes.width-2*quarter),u8"スクリーン",blend::Mode::Screen);
    const auto clip = slice(right_side,unit,unit);
    control(Part::Clip,clip,!can_clip ? u8"クリップ先の描画層がありません" : p.clip ?
            u8"プレビューのクリップを解除" : u8"プレビューを下の層でクリップ",
            op::clip,0,!p.clip,p.clip,can_clip);
    const auto box = centered(side(clip,0,px(25)),px(14),px(14));
    line(box,p.clip ? c.accent : c.dim);
    if (p.clip) icon(box,check,c.accent,12);
    text(side(clip,px(27),clip.width-px(27)),can_clip ? u8"下の層でクリップ" : u8"下の描画層なし",
         can_clip ? c.ink : c.dim,12);

    const auto masks = slice(right_side,2*unit,unit);
    text(slice(left,2*unit,unit),u8"マスク",c.soft,12,Align::Middle);
    const auto mask = [&](Part part, Mask m, gui::View name) {
        const int i = static_cast<int>(m);
        const int begin = wb::mul(i,masks.width,5), end = wb::mul(i+1,masks.width,5);
        const auto b = side(masks,begin,end-begin);
        const auto chip = centered(b,px(18),px(14));
        const bool active = p.mask == m;
        control(part,b,u8"プレビューのマスク　"+Text(name),op::mask,0,i,active);
        const auto levels = mask_levels(m);
        raster(chip,[&](std::size_t j, Pixel) { return gray(levels[j]); });
        line(inset(chip,-1),c.track);
        if (active) fill(slice(b,b.height-px(2),px(2)),c.accent);
    };
    mask(Part::White,Mask::White,u8"白・全表示");
    mask(Part::Gray,Mask::Gray,u8"灰・半分表示");
    mask(Part::Black,Mask::Black,u8"黒・全非表示");
    mask(Part::Opening,Mask::Opening,u8"中央を抜く");
    mask(Part::Four,Mask::FourOpenings,u8"4 か所を抜く");
}

View LayerPanel::Impl::Renderer::draw() {
    fill(panel,c.panel);
    const auto old = ui.shown;
    const auto old_capacity = ui.capacity;
    ui.shown = doc.target();
    if (old != ui.shown) {
        ui.thumbnails.clear();
        ui.image.reset();
    }
    ui.count = stack.layer_count()-1;
    ui.capacity = 0;
    ui.outdated = false;
    ui.items.clear();
    const int head = px(34), prop = px(49), sheet = px(30);
    const int sample = panel.width >= px(230) && panel.height >= px(278) ? px(116) : 0;
    const int available = panel.height-head-prop-sheet-sample;
    if (panel.width < px(200) || available < px(40)) {
        ui.press.reset();
        text(panel,u8"レイヤー",c.soft,12,Align::Middle);
        return std::move(out);
    }
    const auto selected = selected_index(stack);
    const int minimum = panel.height >= px(480) ? px(46) : px(41);
    const int capacity = std::max(1,available/minimum);
    const int row = std::min(px(52),available/capacity);
    ui.capacity = static_cast<std::size_t>(capacity);
    if (old.layer != ui.shown.layer || old_capacity != ui.capacity)
        ui.page = (ui.count-selected)/ui.capacity;
    ui.page = std::min(ui.page,(ui.count-1)/ui.capacity);
    if (selected == 1 && ui.preview.source == Source::InkPair) ui.preview.clip = false;
    header(slice(panel,0,head));
    opacity(slice(panel,head,prop),stack.layer_at(selected));
    const auto first = ui.page*ui.capacity;
    const auto visible = std::min(ui.capacity,ui.count-first);
    ui.thumbnails.resize(visible);
    int y = head+prop;
    for (std::size_t i = 0; i < visible; ++i, y += row)
        layer(slice(panel,y,row),stack.layer_at(ui.count-first-i),ui.thumbnails[i]);
    paper(slice(panel,y,sheet));
    if (sample) preview(slice(panel,panel.height-sample,sample),selected);
    return std::move(out);
}

View LayerPanel::render(const Context& c, const Tools&, Rect r, int dpi) {
    auto& ui = *impl_;
    const auto& doc = c.session.document();
    ui.attach(doc.target().document);
    const bool ready = readiness(c,doc.target()) == Verdict::Ready;
    if (!ready || ui.shown != doc.target() || ui.bounds != r || ui.dpi != dpi)
        ui.press.reset();
    ui.bounds = r;
    ui.dpi = dpi;
    if (!r.visible() || dpi < 48 || dpi > 768 ||
        std::int64_t{r.x}+r.width > std::numeric_limits<int>::max() ||
        std::int64_t{r.y}+r.height > std::numeric_limits<int>::max()) {
        ui.items.clear();
        ui.capacity = 0;
        ui.bounds = {};
        return {};
    }
    return Impl::Renderer{ui,doc,doc.layers(),r,ready,{}, {}}.draw();
}
} // namespace slopigment::studio::dockui::layers
