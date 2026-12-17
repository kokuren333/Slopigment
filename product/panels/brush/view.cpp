// SPDX-License-Identifier: Apache-2.0
#include "product/panels/brush/detail.hpp"
#include <limits>

namespace slopigment::studio::dockui::brush_panel {
namespace {
namespace wb = workbench;
using gui::Text;
using surface::Rect;
using surface::Op;
using wb::Pixel;
using wb::side;
using wb::slice;
using wb::number;
constexpr wb::Palette c;

// Lay out shared edges once, including at fractional scale factors.
struct Layout {
    Rect box;
    int dpi;
    int height = int(std::min<std::int64_t>(600, std::int64_t(box.height) * 96 / dpi));
    bool readings = height >= 484, hint = height >= 544;
    int extra = height - 360 - (readings ? 66 : 0) - (hint ? 26 : 0);
    bool compact = box.width < px(220, dpi);
    int pad = px(compact ? 6 : box.width >= px(288, dpi) ? 14 : 10, dpi);
    int base{}, weight{};

    int y() const { return box.y + px(base + extra * weight / 148, dpi); }
    Rect take(int dip, int share = 0) {
        const int start = y();
        base += dip;
        weight += share;
        return {box.x + pad, start, box.width - 2 * pad, y() - start};
    }
};

struct Painter {
    View& out;
    Rect clip;
    int dpi;
    bool enabled;
    surface::Id held;

    int scale(int n) const { return px(n, dpi); }
    void draw(Rect r, Pixel rgb, Op op = Op::Fill) {
        r = wb::intersect(clip, r);
        if (r.visible()) out.paint.push_back({op, r, rgb});
    }
    void text(Rect r, const Text& s, Pixel rgb, int dip = 13, wb::Align align = wb::Align::Middle) {
        // The panel interface carries no native font measurements. Leave room
        // for full-width Japanese glyphs and centre using the host's text op.
        int units = 0;
        for (char8_t ch : s)
            if ((ch & 0xc0) != 0x80) units += ch >= 128 || ch == u8'%' ? 10 : 7;
        const int em = scale(dip);
        const int width = std::min(r.width, (units * em + 9) / 10 + scale(3));
        auto box = wb::centered(r, width, em);
        if (align == wb::Align::Start) box.x = r.x;
        if (align == wb::Align::End) box.x = wb::right(r) - width;
        if (box.visible() && wb::intersect(box, clip) == box)
            out.paint.push_back({Op::Text, box, rgb, s});
    }
    void hit(Action action, Rect r, Text label, bool selected = false) {
        const auto& op = operation(action);
        out.controls.push_back({{id(action), r, enabled}, std::move(label), std::string(op.id), selected});
    }
    void rule(int y) { draw({clip.x, y, clip.width, std::max(1, scale(1))}, c.rule); }
    void dot(Rect r, int diameter, Pixel rgb) {
        const auto b = wb::centered(r, diameter, diameter);
        for (int i = 0; i < diameter; ++i) {
            const int y = 2 * i + 1 - diameter;
            int x = 0;
            while (x * 2 + 1 < diameter) {
                const int dx = 2 * x + 1 - diameter;
                if (dx * dx + y * y <= diameter * diameter) break;
                ++x;
            }
            draw({b.x + x, b.y + i, diameter - 2 * x, 1}, rgb);
        }
    }
    void choice(Action a, Rect box, bool on) {
        if (held == id(a)) draw(box, c.active);
        else if (on) draw(box, c.chosen);
        if (on) draw(slice(box, box.height - scale(2), scale(2)), enabled ? c.accent : c.dim);
    }
    void paper(Rect paper, const surface::List* runs) {
        if (runs) {
            constexpr int w = StrokeSample::width, h = StrokeSample::height;
            const auto area = wb::aspect(paper, w, h);
            const auto x = [&](int i) { return area.x + wb::mul(area.width, i, w); };
            const auto y = [&](int i) { return area.y + wb::mul(area.height, i, h); };
            for (const auto& run : *runs) {
                const auto b = run.bounds;
                const int left = x(b.x), top = y(b.y);
                draw({left, top, x(wb::right(b)) - left, y(b.y + 1) - top}, run.rgb);
            }
        } else {
            draw(paper, c.rail);
            text(paper, u8"見本の設定を確認してください", c.soft, 12);
        }
    }
    void sizes(Rect row, int radius, bool compact = false) {
        constexpr int dots[]{3, 5, 8, 11, 15, 19};
        for (int i = 0; i < 6; ++i) {
            const auto a = static_cast<Action>(id(Action::Size2) + unsigned(i));
            const int x = wb::mul(row.width, i, 6);
            const auto box = side(row, x, wb::mul(row.width, i + 1, 6) - x);
            const bool selected = radius == gui::sizes[i] / 2;
            const auto name = number(gui::sizes[i]);
            hit(a, box, u8"ブラシの太さ " + name + u8" px", selected);
            choice(a, box, selected);
            const auto color = !enabled ? c.dim : selected ? c.accent : c.soft;
            if (compact) {
                text(box, name, color, 12);
                continue;
            }
            const int bottom = scale(20);
            dot(slice(box, 0, box.height - bottom), scale(dots[i]), color);
            text(slice(box, box.height - bottom, bottom - scale(3)), name, color, 12);
        }
    }
    void profiles(Rect row, Action profile, bool live = false) {
        const int a = wb::mul(row.width, 5, 12), b = wb::mul(row.width, 9, 12);
        const auto item = [&](Rect box, Action action, const Text& name) {
            const bool on = action == profile;
            hit(action, box, u8"見本の筆圧変化　" + name, on);
            choice(action, box, on);
            text(box, name, !enabled ? c.dim : on ? c.accent : c.soft, 12);
        };
        draw(row, c.rail);
        if (live) {
            const bool short_labels = row.width < scale(248);
            const auto mode = [&](int n, Action action, const Text& label) {
                const int begin = wb::mul(row.width, n, 4);
                item(side(row, begin, wb::mul(row.width, n+1, 4)-begin), action, label);
            };
            mode(0, Action::Vary, short_labels ? u8"設定" : u8"設定どおり");
            mode(1, Action::Opacity, short_labels ? u8"幅固定" : u8"太さ固定");
            mode(2, Action::Constant, u8"一定圧");
            mode(3, Action::Crossing, u8"交差");
            return;
        }
        item(side(row, 0, a), Action::Vary, u8"太さと濃さ");
        item(side(row, a, b - a), Action::Opacity, u8"太さ固定");
        item(side(row, b, row.width - b), Action::Constant, u8"一定圧");
    }
    void slider(Rect row, Action action, const Text& label, int value, bool compact = false) {
        const int grip = std::clamp(row.height / 2 + scale(1), scale(19), scale(28));
        const int lead = scale(67);
        const int gap = scale(compact ? 41 : 48);
        const auto bar = compact ? side(row, lead, row.width - lead - gap) :
                                   slice(row, row.height - grip, grip);
        const auto header = compact ? row : slice(row, 0, row.height - grip);
        const int limit = maximum(action);
        const auto amount = value < 0 || value > limit ? Text(u8"—") :
            limit == 100 ? number(value) + u8"%" : wb::amount(value);
        text(side(header, 0, compact ? lead : row.width - gap), label, enabled ? c.soft : c.dim,
             compact ? 12 : 13, wb::Align::Start);
        text(side(header, row.width - gap, gap), amount,
             !enabled ? c.dim : held == id(action) ? c.accent : c.ink, 13, wb::Align::End);
        hit(action, bar, label + u8" " + amount);
        const auto line = rail(bar, dpi);
        const int thickness = scale(2);
        const int length = thumb(line.width - 1, value, limit);
        const auto track_box = wb::centered(line, line.width, thickness);
        draw(track_box, c.track);
        draw(side(track_box, 0, length + 1), enabled ? c.accent : c.dim);
        const int radius = scale(5);
        dot({line.x + length - radius, wb::mid_y(line) - radius, radius * 2, radius * 2},
            radius * 2, !enabled ? c.dim : held == id(action) ? c.focus : c.ink);
    }
    Text fit_label(const Text& name, Rect box, int dip) const {
        // File labels are validated UTF-8. Trim only at code-point boundaries
        // and leave room for the ellipsis; the action exposes the full label.
        const auto budget = std::int64_t(std::max(0, box.width - scale(3))) * 10 / scale(dip);
        int width{};
        std::size_t fit{};
        for (std::size_t at=0; at<name.size();) {
            const auto first = name[at++];
            while (at < name.size() && (name[at] & 0xc0) == 0x80) ++at;
            width += first >= 128 ? 10 : 7;
            if (width + 10 <= budget) fit = at;
        }
        return width <= budget ? name : name.substr(0,fit) + u8"…";
    }
    void button(Rect box, Action a, const Text& name, bool on, bool available = true,
                const Text& accessible = {}) {
        hit(a, box, accessible.empty() ? name : accessible, on);
        if (!available) out.controls.back().hit.enabled = false;
        choice(a, box, on);
        text(box, fit_label(name,box,12), !enabled || !available ? c.dim : on ? c.accent : c.ink, 12);
    }
    void wet(Rect row, bool on, bool available = true) {
        hit(Action::Wet, row, !available ? u8"ウェット混色は塗り重ね「均一」で選べます" :
             on ? u8"ウェット混色　オン" : u8"ウェット混色　オフ", on);
        if (!available) out.controls.back().hit.enabled = false;
        if (held == id(Action::Wet)) draw(row, c.active);
        text(side(row, 0, row.width - scale(76)), u8"ウェット混色",
             enabled && available ? c.ink : c.dim, 13, wb::Align::Start);
        const auto status = side(row, row.width - scale(76), scale(76));
        text(side(status, 0, scale(39)), on ? u8"オン" : u8"オフ",
             !available ? c.dim : on && enabled ? c.accent : c.soft, 12);
        const auto box = wb::centered(side(status, scale(42), scale(34)), scale(32), scale(16));
        draw(box, on && enabled ? c.accent : c.track);
        const int pad = scale(3), size = box.height - 2 * pad;
        draw({on ? wb::right(box) - pad - size : box.x + pad, box.y + pad, size, size},
             on && enabled ? c.chosen : c.ink);
    }
};

// Keep every actual Studio control reachable in the smallest supported dock.
// Scale shared edges once to avoid fractional-DPI gaps between hit regions.
void studio(Painter& p, const Tools& t, Preview preview, const surface::List* runs) {
    const auto box = p.clip;
    const bool narrow = box.width < p.scale(220);
    const int inset = p.scale(narrow ? 6 : 10);
    const int height = std::min(box.height, p.scale(600));
    int cursor = 0;
    const auto row = [&](int units) {
        constexpr int total = 384;
        const int top = wb::mul(height, cursor, total);
        cursor += units;
        return Rect{box.x + inset, box.y + top, box.width - 2 * inset,
                    wb::mul(height, cursor, total) - top};
    };
    const auto cell = [](Rect r, int i, int count) {
        const int left = wb::mul(r.width, i, count);
        return side(r, left, wb::mul(r.width, i + 1, count) - left);
    };

    auto r = row(22);
    p.draw(r, c.head);
    const int right = p.scale(narrow ? 44 : 58);
    const auto size = t.radius_px > 0 && t.radius_px <= Canvas::max_radius ?
                      number(t.radius_px * 2) + u8"px" : Text(u8"—");
    const auto heading = side(r, 0, r.width - right);
    const auto& records = t.pens.registry.custom();
    const auto active_name = t.pens.active < file_slot ? Text(pen_names[t.pens.active]) :
                             t.pens.active-file_slot < records.size() ?
                             gui::utf8(records[t.pens.active-file_slot].label) : Text{};
    p.text(heading, p.fit_label(u8"太さ " + size + u8"　" + active_name, heading,12),
           c.ink, 12, wb::Align::Start);
    p.button(side(r, r.width - right, right), Action::ResetPen, u8"初期化", false);
    row(2);
    for (int band = 0; band < 2; ++band) {
        r = row(22);
        p.draw(r, c.rail);
        for (int i = 0; i < 3; ++i) {
            const auto slot = unsigned(3 * band + i);
            const auto action = static_cast<Action>(id(Action::Standard) + slot);
            const auto name = narrow && action == Action::Airbrush ? Text(u8"エア") : Text(pen_names[slot]);
            p.button(cell(r, i, 3), action, name, t.pens.active == slot);
        }
    }
    r = row(22);
    p.draw(r,c.head);
    const auto n = records.size();
    const auto* candidate = t.pens.candidate();
    const int step = p.scale(narrow ? 23 : 30);
    p.button(side(r,0,step), Action::LibraryPrevious, u8"‹", false, n > 1, u8"前の登録ブラシを表示");
    const auto candidate_label = candidate ? number(t.pens.browse+1) + u8"/" + number(n) + u8" " +
                                     gui::utf8(candidate->label) : Text(u8"登録ブラシなし");
    p.button(side(r,step,r.width-2*step), Action::Imported, candidate_label,
             candidate && candidate->id == t.pens.active_id(), candidate != nullptr);
    p.button(side(r,r.width-step,step), Action::LibraryNext, u8"›", false, n > 1, u8"次の登録ブラシを表示");
    r = row(18);
    const int split = p.scale(54);
    p.text(side(r, 0, split), u8"筆跡見本", c.ink, 12, wb::Align::Start);
    p.text(side(r, split, r.width - split), preview.profile == Action::Crossing ? u8"見本の濃度 70%" :
           u8"模擬筆圧は見本用", c.soft, 12, wb::Align::End);
    p.paper(row(44), runs);
    p.profiles(row(20), preview.profile, true);
    p.slider(row(20), Action::Pressure, u8"模擬筆圧", preview.pressure, true);
    row(2);
    r = row(21);
    p.draw(r, c.head);
    p.sizes(r, t.radius_px, true);
    r = row(21);
    p.button(cell(r, 0, 2), Action::WidthPressure,
             t.pressure_width ? u8"線幅：筆圧" : u8"線幅：固定", t.pressure_width);
    p.button(cell(r, 1, 2), Action::OpacityPressure,
             t.pressure_opacity ? u8"濃度：筆圧" : u8"濃度：固定", t.pressure_opacity);
    r = row(22);
    p.draw(r, c.rail);
    p.button(cell(r, 0, 4), Action::RoundTip, u8"円形", t.shape == TipShape::Round);
    p.button(cell(r, 1, 4), Action::InkTip, u8"インク", t.shape == TipShape::Ink);
    p.button(cell(r, 2, 4), Action::SoftTip, u8"ぼかし", t.shape == TipShape::Soft);
    p.button(cell(r, 3, 4), Action::FlatTip, u8"平型", t.shape == TipShape::Flat);
    p.slider(row(20), Action::Grain, u8"紙目", t.grain, true);
    p.slider(row(20), Action::Stabilization, stabilization_label, t.stabilization, true);
    p.rule(row(2).y);
    r = row(22);
    const int label = p.scale(62);
    const auto options = side(r, label, r.width-label);
    const bool buildup = t.deposition == Deposition::Buildup;
    p.text(side(r, 0, label), u8"塗り重ね", p.enabled ? c.ink : c.dim, 12, wb::Align::Start);
    p.draw(options, c.rail);
    p.button(cell(options, 0, 2), Action::Uniform, u8"均一", !buildup);
    p.button(cell(options, 1, 2), Action::Buildup, u8"蓄積", buildup, !t.wet);
    if (t.wet) p.out.controls.back().label = u8"蓄積はウェット混色をオフにすると選べます";
    p.wet(row(22), t.wet, !buildup);
    p.slider(row(20), Action::Pickup, u8"拾う量", t.pickup, true);
    p.slider(row(20), Action::Deposit, u8"塗布量", t.deposit, true);
}
} // namespace

const BrushPanel::Cached* BrushPanel::swatch(const Tools& tools, Preview preview) {
    if (cache_ && same_brush(cache_->tools, tools) && cache_->preview == preview) return &*cache_;
    const auto stroke = sample(tools, preview);
    if (!stroke) return nullptr;
    // Cache one sample in its own pixel space. Repaint and DPI changes only
    // remap horizontal runs, never replay the mixer or touch document pixels.
    Cached result{tools, preview, {}, stroke->readings};
    constexpr int w = StrokeSample::width;
    for (int y = 0; y < StrokeSample::height; ++y) {
        const auto row = stroke->rgb.data() + y * w;
        for (int x = 0; x < w;) {
            const int start = x++;
            while (x < w && row[x] == row[start]) ++x;
            result.runs.push_back({Op::Fill, {start, y, x - start, 1}, row[start]});
        }
    }
    return &cache_.emplace(std::move(result));
}

View BrushPanel::render(const Context& ctx, const Tools& tools, Rect box, int dpi) {
    const auto status = check(ctx, ctx.target, Origin::Human);
    if (press_ && (status != Verdict::Ready || box != bounds_ || dpi != dpi_ || !current(ctx, tools)))
        press_.reset();
    presented_ = ctx.target;
    bounds_ = box;
    dpi_ = dpi;
    hits_.clear();
    View out;
    if (!box.visible() || dpi < 48 || dpi > 768 ||
        box.x > std::numeric_limits<int>::max() - box.width ||
        box.y > std::numeric_limits<int>::max() - box.height) return out;
    const auto held = press_ && (press_->inside || track(press_->action)) ? id(press_->action) : 0;
    Painter p{out, box, dpi, status == Verdict::Ready, held};
    p.draw(box, c.panel);
    if (box.width < px(170, dpi) || box.height < px(340, dpi)) {
        if (box.width >= px(132, dpi) && box.height >= px(24, dpi))
            p.text(box, u8"パネルを広げてください", c.soft, 12);
        return out;
    }
    auto shown = tools;
    auto preview = preview_;
    preview.live = ctx.workspace.has_paint_settings();
    if (preview.live) preview.density = ctx.workspace.density();
    if (press_ && track(press_->action)) level(press_->action, shown, preview) = press_->value;
    const auto* cached = swatch(shown, preview);
    if (cached) out.paint.reserve(cached->runs.size() + 160);
    if (preview.live) {
        out.controls.reserve(operations().size() + studio_operations().size());
        studio(p, shown, preview, cached ? &cached->runs : nullptr);
        for (const auto& control : out.controls) hits_.push_back(control.hit);
        return out;
    }
    out.controls.reserve(operations().size());
    Layout layout{box, dpi};
    auto row = layout.take(26, 8);
    p.draw(slice(box, 0, row.height), c.head);
    const auto unit = layout.compact ? u8"px" : u8" px";
    const auto size = shown.radius_px > 0 && shown.radius_px <= Canvas::max_radius ?
                      number(shown.radius_px * 2) + unit : Text(u8"—");
    p.text(side(row, 0, row.width / 2), u8"太さ " + size, c.ink, layout.compact ? 13 : 14, wb::Align::Start);
    p.text(side(row, row.width / 2, row.width - row.width / 2),
           u8"原稿 " + number(ctx.workspace.diameter()) + unit, c.soft, 12, wb::Align::End);
    p.sizes(layout.take(39, 12), shown.radius_px);
    p.slider(layout.take(37, 16), Action::Stabilization, stabilization_label, shown.stabilization);
    layout.take(2, 4);
    p.rule(layout.y());
    row = layout.take(21, 8);
    const int split = p.scale(layout.compact ? 54 : 70);
    p.text(side(row, 0, split), u8"筆跡見本", c.ink, layout.compact ? 12 : 13, wb::Align::Start);
    p.text(side(row, split, row.width - split), shown.stabilization ? u8"原稿は太さと補正" : u8"原稿には太さのみ",
           c.soft, 12, wb::Align::End);

    const auto paper = layout.take(64, 28);
    p.paper(paper, cached ? &cached->runs : nullptr);
    layout.take(4, 4);
    p.profiles(layout.take(25, 6), preview.profile);
    p.slider(layout.take(38, 16), Action::Pressure,
             preview.profile == Action::Constant ? u8"模擬筆圧（一定）" : u8"模擬筆圧（最大）",
             preview.pressure);
    if (layout.readings) {
        const auto table = layout.take(66);
        if (cached) {
            p.draw(table, c.rail);
            constexpr gui::View names[]{u8"入り", u8"中央", u8"抜き"};
            const auto cell = [&](int column, int line) {
                return slice(side(table, wb::mul(table.width, column, 4), table.width / 4),
                             p.scale(3 + 20 * line), p.scale(20));
            };
            p.text(cell(0, 1), u8"筆圧", c.soft, 12);
            p.text(cell(0, 2), u8"半径", c.soft, 12);
            for (int i = 0; i < 3; ++i) {
                const auto& r = cached->readings[std::size_t(i)];
                p.text(cell(i + 1, 0), Text(names[i]), c.soft, 12);
                p.text(cell(i + 1, 1), wb::amount(r.pressure), c.ink, 12);
                p.text(cell(i + 1, 2), number(r.tip.radius) + unit, c.ink, 12);
            }
        }
    }
    p.rule(layout.y());
    p.wet(layout.take(28, 14), shown.wet);
    p.slider(layout.take(38, 16), Action::Pickup,
             !shown.wet ? u8"拾う量（混色時）" : u8"帯から拾う量",
             shown.pickup);
    p.slider(layout.take(38, 16), Action::Deposit, u8"塗布量", shown.deposit);
    if (layout.hint)
        p.text(layout.take(26), layout.compact ? u8"決定キーで25%刻み" : u8"つまみは決定キーで25%刻み",
               c.soft, 12);
    for (const auto& control : out.controls) hits_.push_back(control.hit);
    return out;
}
} // namespace slopigment::studio::dockui::brush_panel
