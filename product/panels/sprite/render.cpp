// SPDX-License-Identifier: Apache-2.0
#include "product/panels/sprite/detail.hpp"
#include "product/workbench/detail.hpp"
#include <algorithm>
#include <array>

namespace slopigment::studio::dockui::sprite_detail {
namespace {
using workbench::Pixel;
using workbench::bottom;
using workbench::centered;
using workbench::inset;
using workbench::intersect;
using workbench::mid_x;
using workbench::mid_y;
using workbench::number;
using workbench::right;
using workbench::side;
using workbench::slice;
constexpr workbench::Palette c;
constexpr std::array<gui::View, 6> roles{u8"透明", u8"輪郭", u8"濃い影", u8"薄い影", u8"地色", u8"光"};
constexpr std::array<gui::View, 5> tabs{u8"描画", u8"色表", u8"寸法", u8"コマ", u8"確認"};

Pixel rgb(Color p) {
    return (Pixel(p.r) << 16) | (Pixel(p.g) << 8) | Pixel(p.b);
}

Color gray(Color p) {
    if (!p.a) return {};
    const auto linear = color::from_srgb8({p.r, p.g, p.b, p.a});
    const auto y = static_cast<std::uint16_t>(
        (13933u * linear.r + 46871u * linear.g + 4732u * linear.b + 32768u) >> 16);
    const auto value = color::to_srgb8({y, y, y, linear.a});
    return {value.r, value.g, value.b, value.a};
}

std::array<Color, 6> display_palette(const Editor& editor, bool proof) {
    std::array<Color, 6> table{};
    std::ranges::copy(editor.doc->palette(), table.begin());
    table[editor.doc->transparent_index()] = {};
    if (proof) {
        const auto& s = editor.state;
        auto role = [&](std::size_t i) -> Color& { return table[static_cast<std::size_t>(s.slots[i])]; };
        if (s.shadows == 0) role(3) = role(4);
        if (s.shadows <= 1) role(2) = role(3);
        if (s.luminance) for (auto& p : table) p = gray(p);
    }
    return table;
}

// Opposing edge comparisons use the displayed colours. Equal RGB values
// in different slots do not introduce a false seam.
Text edge_counts(const sprite::IndexedRegion& region, const std::array<Color, 6>& table) {
    const int w = region.area.right, h = region.area.bottom;
    const auto at = [&](int x, int y) { return table[region.indices[static_cast<std::size_t>(y*w+x)]]; };
    int lr = 0, tb = 0;
    for (int y = 0; y < h; ++y) lr += at(0,y) != at(w-1,y);
    for (int x = 0; x < w; ++x) tb += at(x,0) != at(x,h-1);
    return u8"左右差 " + number(lr) + u8"/" + number(h) + u8"  上下差 " + number(tb) + u8"/" + number(w);
}

Rect part(Rect r, int i, int count) {
    const int start = workbench::mul(i, r.width, count);
    return side(r, start, workbench::mul(i+1, r.width, count)-start);
}

struct Painter {
    const Editor& editor;
    const SpriteState& s;
    const Tools& tools;
    const std::optional<Capture>& capture;
    Presentation& layout;
    bool enabled;
    View out;

    int px(int dip) const { return (dip * layout.dpi + 48) / 96; }

    void fill(Rect r, Pixel color) {
        r = intersect(layout.bounds, r);
        if (r.visible()) out.paint.push_back({surface::Op::Fill, r, color});
    }

    void edge(Rect r, Pixel color) {
        if (r.visible() && intersect(layout.bounds, r) == r)
            out.paint.push_back({surface::Op::Outline, r, color});
    }

    void label(Rect box, gui::View text, Pixel color, int align = 0, int dip = 13) {
        // The surface has no font service. Reserve a full em for each CJK
        // glyph and scale the text bounds (also the font height) with DPI.
        int units = 0;
        for (const auto ch : text) {
            if ((ch & 0xc0) == 0x80) continue;
            units += ch >= 128 ? 100 : ch == u8' ' ? 34 : 65;
        }
        if (!units || !box.visible()) return;
        const int em = std::min({px(dip), box.height, int(std::int64_t(box.width)*100/units)});
        if (em < px(10)) return;
        const int width = (em*units+99)/100;
        Rect r = centered(box, width, em);
        if (align < 0) r.x = box.x;
        if (align > 0) r.x = right(box) - width;
        if (r.visible() && intersect(layout.bounds, r) == r)
            out.paint.push_back({surface::Op::Text, r, color, Text(text)});
    }

    void bind(Id id, Rect r, Text title, Op op, Args args, bool selected = false, bool available = true) {
        if (!r.visible() || intersect(layout.bounds, r) != r) return;
        Binding b{{id, r, enabled && available}, op, {}, args.size()};
        std::ranges::copy(args, b.values.begin());
        layout.bindings.push_back(b);
        out.controls.push_back({b.hit, std::move(title), std::string(name(op)), selected});
    }

    void button(Id id, Rect r, gui::View face, Text title, Op op, std::initializer_list<int> args = {},
                bool selected = false, bool available = true) {
        const bool on = available && enabled;
        bind(id, r, std::move(title), op, args, selected, available);
        if (selected) {
            fill(inset(r, px(1)), c.chosen);
            fill(slice(r, r.height-px(2), px(2)), c.accent);
        }
        label(inset(r, px(2)), face, !on ? c.dim : selected ? c.accent : c.ink);
    }

    void rule(Rect r) { fill(slice(r, 0, std::max(1, px(1))), c.rule); }

    Text role_name(int index) const {
        const auto role = std::ranges::find(s.slots, index) - s.slots.begin();
        return Text(roles[static_cast<std::size_t>(role)]);
    }

    void locked_mark(Rect r) {
        // A small solid shackle and a cut-out keyhole, without a font glyph.
        const int u = std::max(1, px(1)), x = mid_x(r), y = mid_y(r);
        fill({x-4*u,y-6*u,8*u,6*u}, c.ink);
        fill({x-2*u,y-4*u,4*u,3*u}, c.menu);
        fill({x-6*u,y-u,12*u,7*u}, c.ink);
        fill({x-u,y+u,2*u,3*u}, c.menu);
    }

    void swatches(Rect r, bool interactive) {
        for (int index = 0; index < 6; ++index) {
            const auto area = part(r,index,6);
            const auto tile = inset(slice(area,0,area.height-px(15)),px(3));
            const auto value = editor.doc->palette()[static_cast<std::size_t>(index)];
            const bool selected = interactive && index == s.selected;
            if (interactive) {
                auto title = u8"色番号 " + number(index) + u8" " + role_name(index);
                if (!index) title += u8"・固定・消しゴム";
                bind(Swatch+Id(index), area, std::move(title), Op::Select, std::array{index}, selected);
            }
            if (selected) fill(area,c.chosen);
            if (index) fill(tile,rgb(value));
            else {
                for (int row = 0; row < 2; ++row)
                    for (int col = 0; col < 4; ++col)
                        fill(part(slice(tile, row*tile.height/2, (row+1)*tile.height/2-row*tile.height/2),col,4),
                             (row+col)%2 ? c.hover : c.track);
                locked_mark(tile);
            }
            edge(inset(tile,-1),selected ? c.accent : c.edge);
            if (selected) fill(slice(area, area.height-px(2), px(2)), c.accent);
            label(slice(area, area.height-px(18), px(16)), number(index), selected ? c.accent : c.soft, 0,12);
            if (interactive && capture && capture->drop == index && capture->id != Swatch+Id(index))
                edge(inset(area,1), c.focus);
        }
    }

    void board(Rect room, Rect info);
    void drawing(Rect a, Rect b);
    void palette(Rect a, Rect b);
    void dimensions(Rect a, Rect b);
    void frames(Rect a, Rect b);
    void proof(Rect a, Rect b);
    void start();
    void active();
};

void Painter::board(Rect room, Rect info) {
    const bool inspect = s.active && s.tab == SpriteTab::Proof;
    const int repeats = inspect && s.tiled ? 3 : 1;
    const int w = s.width, h = s.height;
    const auto table = display_palette(editor, inspect);
    const auto region = editor.doc->indices(editor.cell(s.frame), {0,0,w,h});
    const auto content = inset(room,px(4));
    int zoom = inspect && s.actual_size ? 1 :
        std::max(1, std::min(content.width/(w*repeats), content.height/(h*repeats)));
    const bool draw = s.active && s.tab == SpriteTab::Draw;
    int columns = w*repeats, rows = h*repeats;
    Point first{};
    if (draw && s.magnify) {
        zoom = std::min({std::max(px(10),2*zoom),content.width,content.height});
        columns = std::min(w,content.width/zoom);
        rows = std::min(h,content.height/zoom);
        first.x = std::clamp(s.x-columns/2,0,w-columns);
        first.y = std::clamp(s.y-rows/2,0,h-rows);
    }
    const auto canvas = centered(content, columns*zoom, rows*zoom);
    const bool fits = intersect(room,canvas) == canvas;
    const bool grid = !inspect && s.active && s.grid && zoom >= std::max(4,px(4));
    const int unit = std::max(1,px(7)/zoom);
    fill(room,c.surround);
    const auto at = [&](int x, int y) {
        x += first.x;
        y += first.y;
        const auto i = region.indices[static_cast<std::size_t>((y%h)*w+(x%w))];
        if (table[i].a) return rgb(table[i]);
        return ((x/unit+y/unit)&1) ? c.head : c.rule;
    };

    // Opaque, horizontally coalesced runs. Even 1:1 proofs use exact
    // device pixels. Only a centred crop is emitted for oversized repeats.
    const auto clip = intersect(content,canvas);
    const int x0 = (clip.x-canvas.x)/zoom, x1 = (right(clip)-canvas.x+zoom-1)/zoom;
    const int y0 = (clip.y-canvas.y)/zoom, y1 = (bottom(clip)-canvas.y+zoom-1)/zoom;
    for (int y = y0; y < y1; ++y) {
        for (int x = x0, end; x < x1; x = end) {
            const auto color = at(x,y);
            for (end = x+1; end < x1 && at(end,y) == color; ++end) {}
            fill(intersect(clip, {canvas.x+x*zoom,canvas.y+y*zoom,(end-x)*zoom,zoom}), color);
        }
    }
    if (fits) edge(inset(canvas,-1),c.track);
    if (grid) {
        for (int x = 1; x < columns; ++x) fill(side(canvas,x*zoom,1),c.menu);
        for (int y = 1; y < rows; ++y) fill(slice(canvas,y*zoom,1),c.menu);
    }
    if (!s.active) return;
    if (!inspect && fits) {
        layout.first_pixel = first;
        layout.scale = zoom;
        const auto coords = number(s.x)+u8", "+number(s.y);
        const auto action = s.picker ? u8"色番号を採る " : s.selected ? u8"画素を打つ " : u8"画素を消す ";
        bind(Board, canvas, action + coords,
             s.picker ? Op::Pick : Op::Stroke, std::array{s.x,s.y}, false, s.picker || editor.can_draw());
        if (draw && zoom >= px(6)) {
            const Rect cursor{canvas.x+(s.x-first.x)*zoom, canvas.y+(s.y-first.y)*zoom, zoom, zoom};
            edge(cursor,c.focus);
        }
    }

    Text line;
    if (inspect && s.tiled) line = edge_counts(region,table);
    else if (capture && capture->drop >= 0 && capture->id >= Swatch && capture->id < Swatch+6) {
        line = capture->drop == 0 || capture->id == Swatch ? u8"透明番号 0 は固定" :
               u8"色順  " + number(capture->id-Swatch) + u8" → " + number(capture->drop);
    } else if (!enabled) line = u8"ほかの操作を処理中";
    else if (inspect) line = s.luminance ? u8"明度を確認中" : u8"配色を確認中";
    else if (s.tab == SpriteTab::Dimensions) line = u8"全コマ・最近傍で拡縮";
    else if (s.picker) line = u8"色を採る画素を指定";
    else if (s.tab == SpriteTab::Palette && s.selected)
        line = u8"#"+number(s.selected)+u8" "+role_name(s.selected)+u8"  ドラッグで移動";
    else if (s.protect && s.selected == 0) line = u8"透明保護中・消去不可";
    else {
        std::array<bool, 6> used{};
        for (auto i : region.indices) used[i] = true;
        const int count = static_cast<int>(std::count(used.begin()+1,used.end(),true));
        line = u8"#"+number(s.selected)+u8" "+role_name(s.selected)+u8"   使用 "+number(count)+u8"/5 色";
    }
    const int tail = px(draw ? 76 : 42);
    label(side(info,0,info.width-tail),line,c.soft,-1,12);
    const auto scale = side(info,info.width-tail,tail);
    if (draw) {
        const Text action = s.magnify ? u8"全体表示に戻す" : u8"打点の周囲を拡大";
        button(Magnify,scale,(s.magnify ? u8"拡大 " : u8"全体 ")+number(zoom)+u8"倍",action,
               Op::Magnify,{!s.magnify},s.magnify);
    } else label(scale,number(zoom)+u8" 倍",c.dim,1,12);
}

void Painter::drawing(Rect a, Rect b) {
    button(Grid,part(a,0,3),u8"格子",u8"画素グリッド",Op::Grid,{!s.grid},s.grid);
    button(Protect,part(a,1,3),u8"透明保護",u8"透明な画素を保護",Op::Protect,{!s.protect},s.protect);
    button(Picker,part(a,2,3),u8"スポイト",u8"スポイトで色番号を採取",Op::Picker,{!s.picker},s.picker);
    const int unit = std::min(px(40), b.width/6);
    button(Left,side(b,0,unit),u8"←",u8"打点を左へ",Op::Cursor,{s.x-1,s.y},false,s.x>0);
    button(Right,side(b,unit,unit),u8"→",u8"打点を右へ",Op::Cursor,{s.x+1,s.y},false,s.x+1<s.width);
    label(side(b,2*unit,b.width-4*unit),number(s.x)+u8", "+number(s.y),c.soft);
    button(Up,side(b,b.width-2*unit,unit),u8"↑",u8"打点を上へ",Op::Cursor,{s.x,s.y-1},false,s.y>0);
    button(Down,side(b,b.width-unit,unit),u8"↓",u8"打点を下へ",Op::Cursor,{s.x,s.y+1},false,s.y+1<s.height);
}

void Painter::palette(Rect a, Rect b) {
    int frames_used = 0;
    for (int i = 0; i < s.frames; ++i) {
        const auto region = editor.doc->indices(editor.cell(i),{0,0,s.width,s.height});
        frames_used += std::ranges::find(region.indices,s.selected) != region.indices.end();
    }
    const auto fg = tools.foreground;
    const bool opaque = fg.a == 65535;
    const auto srgb = opaque ? color::to_srgb8(fg) : color::Srgba8{};
    const Color value{srgb.r,srgb.g,srgb.b,srgb.a};
    const Text scope = !s.selected ? u8"透明番号 0 は固定" : !opaque ? u8"不透明な前景色を選択" :
        u8"全コマ共通   使用 "+number(frames_used)+u8" / "+number(s.frames)+u8" コマ";
    label(a,scope,c.soft,-1,12);
    const int unit = b.width/4;
    const auto shift = [&](Id id, int step, Rect area, gui::View face, Text title) {
        Slots moves{0,1,2,3,4,5};
        const int to = s.selected+step;
        const bool allowed = s.selected && to > 0 && to < 6;
        if (allowed) std::swap(moves[static_cast<std::size_t>(s.selected)],moves[static_cast<std::size_t>(to)]);
        bind(id,area,std::move(title),Op::Remap,moves,false,allowed);
        label(area,face,allowed && enabled ? c.ink : c.dim);
    };
    shift(Earlier,-1,side(b,0,unit),u8"左へ",u8"左隣と色番号を交換");
    shift(Later,1,side(b,unit,unit),u8"右へ",u8"右隣と色番号を交換");
    const auto replace = side(b,2*unit,b.width-2*unit);
    const bool available = opaque && s.selected && value != editor.doc->palette()[static_cast<std::size_t>(s.selected)];
    bind(Replace,replace,u8"全コマの選択色を前景色に変更",Op::Color,
         std::array{s.selected,int(value.r),int(value.g),int(value.b)},false,available);
    const auto chip = centered(side(replace,0,px(22)),px(14),px(14));
    if (opaque) fill(chip,rgb(value));
    edge(chip,c.track);
    label(side(replace,px(22),replace.width-px(22)),u8"前景色に変更",available && enabled ? c.ink : c.dim);
}

void Painter::dimensions(Rect a, Rect b) {
    const int w = s.draft_width, h = s.draft_height;
    const auto stepper = [&](Rect r, bool width) {
        const int value = width ? w : h;
        const int unit = std::min(px(32),r.width/4);
        const Text title = width ? u8"幅" : u8"高さ";
        button(width ? Narrower : Shorter, side(r,0,unit),u8"−",title+u8"を 1 px 減らす",
               Op::Draft,{w-int(width),h-int(!width)},false,value>1);
        label(side(r,unit,r.width-2*unit),(width ? u8"幅 " : u8"高 ")+number(value),c.ink);
        button(width ? Wider : Taller,side(r,r.width-unit,unit),u8"＋",title+u8"を 1 px 増やす",
               Op::Draft,{w+int(width),h+int(!width)},false,value<SpritePanel::max_side);
    };
    stepper(part(a,0,2),true);
    stepper(part(a,1,2),false);
    const bool dirty = w != s.width || h != s.height;
    button(Half,part(b,0,4),u8"半分",u8"縦横を半分に設定",Op::Draft,
           {std::max(1,w/2),std::max(1,h/2)},false,w>1 || h>1);
    button(Double,part(b,1,4),u8"2 倍",u8"縦横を 2 倍に設定",Op::Draft,{w*2,h*2},
           false,std::max(w,h)<=SpritePanel::max_side/2);
    button(Reset,part(b,2,4),u8"破棄",u8"寸法の変更を破棄",Op::Draft,{s.width,s.height},false,dirty);
    button(Apply,part(b,3,4),u8"適用",u8"全コマに寸法を適用",Op::Resize,{w,h},false,dirty);
}

void Painter::frames(Rect a, Rect b) {
    const int width = std::min(px(38), a.width/SpritePanel::max_frames);
    for (int i = 0; i < s.frames; ++i) {
        const bool current = i == s.frame;
        const auto area = side(a,i*width,width);
        bind(Frame+Id(i),area,number(i+1)+u8" コマ目を選択",Op::Frame,std::array{i},current);
        const auto thumb = workbench::aspect(inset(area,px(4)),s.width,s.height);
        const auto small = editor.doc->preview(editor.cell(i).frame,thumb.width,thumb.height);
        fill(area,current ? c.chosen : c.rail);
        fill(thumb,c.hover);
        for (int y = 0; y < thumb.height; ++y) {
            for (int x = 0, end; x < thumb.width; x = end) {
                const auto row = small.begin()+y*thumb.width;
                for (end = x+1; end < thumb.width && row[end] == row[x]; ++end) {}
                if (row[x].a) fill({thumb.x+x,thumb.y+y,end-x,1},rgb(row[x]));
            }
        }
        edge(inset(area,1),current ? c.accent : c.rule);
    }
    const auto duration = editor.doc->frames()[static_cast<std::size_t>(s.frame)].duration_ms;
    label(part(b,0,2),number(s.frame+1)+u8" コマ目  "+number(duration)+u8" ms",c.soft,-1,12);
    button(Duplicate,part(b,1,2),u8"コマを複製",u8"選択コマを直後に複製",Op::Duplicate,{},false,
           s.frames<SpritePanel::max_frames);
}

void Painter::proof(Rect a, Rect b) {
    for (int i = 0; i < 3; ++i) {
        const Text title = i ? u8"影 "+number(i)+u8" 段" : Text{u8"影なし"};
        button(Shade+Id(i),part(a,i,3),title,title+u8"で確認",Op::Shadows,{i},s.shadows==i);
    }
    button(Tile,part(b,0,3),u8"反復",u8"3 × 3 の反復を確認",Op::Tile,{!s.tiled},s.tiled);
    button(Luminance,part(b,1,3),u8"明度",u8"明度だけで確認",Op::Luminance,{!s.luminance},s.luminance);
    button(Actual,part(b,2,3),u8"等倍",u8"画面の 1 画素で確認",Op::Actual,{!s.actual_size},s.actual_size);
}

void Painter::start() {
    const auto r = layout.bounds;
    const bool resume = bool(editor.doc);
    const int pad = px(12);
    const auto body = side(r,pad,r.width-2*pad);
    const auto head = slice(r,0,px(34));
    fill(head,c.head);
    label(side(head,pad,body.width),u8"スプライト文書",c.ink,-1,14);
    label(slice(body,px(42),px(24)),resume ? u8"このパネルに保持中" : u8"インクと別の文書を作成",c.ink,-1);
    label(slice(body,px(66),px(22)),number(s.width)+u8" × "+number(s.height)+u8" px    "+number(s.frames)+u8" コマ",c.soft,-1);
    label(slice(body,px(88),px(22)),u8"描画色 5 色  ＋  透明 1 枠",c.soft,-1,12);
    const int height = std::min(r.height-px(218),px(256));
    const auto slot = slice(body,px(120),height);
    if (resume) board(slot,{});
    else {
        // Empty document preview, never a raster of the ink page.
        fill(slot,c.surround);
        const int unit = (std::min(slot.width,slot.height)-px(10))/16;
        const auto square = centered(slot,unit*16,unit*16);
        for (int y = 0; y < 16; ++y)
            for (int x = 0; x < 16; ++x)
                fill({square.x+x*unit,square.y+y*unit,unit,unit},(x+y)%2 ? c.head : c.rule);
        edge(inset(square,-1),c.track);
    }
    const auto action = slice(body,px(132)+height,px(36));
    const Text title = resume ? u8"スプライトを再開" : u8"スプライトを作成";
    button(Enter,action,title,title,Op::Enter,{},true);
    label(slice(body,px(174)+height,px(22)),u8"このパネル内のみ・保存なし",c.dim,0,12);
}

void Painter::active() {
    const auto r = layout.bounds;
    const bool compact = r.height < px(440);
    const int pad = px(7), head = px(compact ? 30 : 34), row = px(compact ? 30 : 34);
    const auto body = side(r,pad,r.width-2*pad);
    const auto header = slice(r,0,head);
    fill(header,c.head);
    const int end = px(62);
    label(side(header,pad,px(76)),u8"スプライト",c.ink,-1);
    label(side(header,pad+px(76),r.width-end-pad-px(76)),number(s.width)+u8" × "+number(s.height),c.soft,0,12);
    button(Leave,side(header,r.width-end,end),u8"インクへ",u8"文書を保持してインクへ戻る",Op::Leave);

    const int base = r.height-4*row;
    const int strip_h = px(compact ? 42 : 48), info_h = px(25);
    const int art_h = base-strip_h-info_h-head;
    board(slice(r,head,art_h),slice(body,head+art_h,info_h));
    swatches(slice(body,base-strip_h,strip_h),true);

    const auto nav = slice(r,base,row);
    fill(nav,c.rail);
    for (int i = 0; i < static_cast<int>(tabs.size()); ++i) {
        const auto text = tabs[static_cast<std::size_t>(i)];
        button(Tab+Id(i),part(nav,i,5),text,Text(text)+u8"の設定",Op::Tab,{i},static_cast<int>(s.tab)==i);
    }
    const auto a = slice(body,base+row,row), b = slice(body,base+row*2,row);
    switch (s.tab) {
    case SpriteTab::Draw: drawing(a,b); break;
    case SpriteTab::Palette: palette(a,b); break;
    case SpriteTab::Dimensions: dimensions(a,b); break;
    case SpriteTab::Frames: frames(a,b); break;
    case SpriteTab::Proof: proof(a,b); break;
    }

    const auto foot = slice(r,base+row*3,row);
    fill(foot,c.menu);
    rule(foot);
    const auto undo = u8"戻す "+number(s.undo), redo = u8"やり直す "+number(s.redo);
    button(Undo,part(foot,0,3),undo,u8"編集を元に戻す",Op::Undo,{},false,s.undo>0);
    label(part(foot,1,3),number(s.frame+1)+u8"/"+number(s.frames)+u8" コマ",c.soft,0,12);
    button(Redo,part(foot,2,3),redo,u8"編集をやり直す",Op::Redo,{},false,s.redo>0);
}
} // namespace

View paint(const Editor& editor, const Tools& tools, bool enabled,
           const std::optional<Capture>& capture, Presentation& layout) {
    Painter p{editor,editor.state,tools,capture,layout,enabled,{}};
    const auto r = layout.bounds;
    p.fill(r,c.panel);
    if (r.width < p.px(216) || r.height < p.px(320))
        p.label(r,u8"パネルを広げてください",c.soft);
    else if (editor.state.active) p.active();
    else p.start();
    return std::move(p.out);
}
} // namespace slopigment::studio::dockui::sprite_detail
