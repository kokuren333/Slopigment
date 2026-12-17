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
    void sizes(Rect row, int radius) {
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
            const int bottom = scale(20);
            dot(slice(box, 0, box.height - bottom), scale(dots[i]), color);
            text(slice(box, box.height - bottom, bottom - scale(3)), name, color, 12);
        }
    }
    void profiles(Rect row, Action profile) {
        const int a = wb::mul(row.width, 5, 12), b = wb::mul(row.width, 9, 12);
        const auto item = [&](Rect box, Action action, const Text& name) {
            const bool on = action == profile;
            hit(action, box, u8"見本の筆圧変化　" + name, on);
            choice(action, box, on);
            text(box, name, !enabled ? c.dim : on ? c.accent : c.soft, 12);
        };
        draw(row, c.rail);
        item(side(row, 0, a), Action::Vary, u8"太さと濃さ");
        item(side(row, a, b - a), Action::Opacity, u8"太さ固定");
        item(side(row, b, row.width - b), Action::Constant, u8"一定圧");
    }
    void slider(Rect row, Action action, const Text& label, int value) {
        const int grip = std::clamp(row.height / 2 + scale(1), scale(19), scale(28));
        const auto bar = slice(row, row.height - grip, grip);
        const auto header = slice(row, 0, row.height - grip);
        const int gap = scale(48);
        const int limit = maximum(action);
        const auto amount = value < 0 || value > limit ? Text(u8"—") :
            action == Action::Stabilization ? number(value) + u8"%" : wb::amount(value);
        text(side(header, 0, row.width - gap), label, enabled ? c.soft : c.dim, 13, wb::Align::Start);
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
    void wet(Rect row, bool on) {
        hit(Action::Wet, row, on ? u8"ウェット混色　オン" : u8"ウェット混色　オフ", on);
        if (held == id(Action::Wet)) draw(row, c.active);
        text(side(row, 0, row.width - scale(76)), u8"ウェット混色",
             enabled ? c.ink : c.dim, 13, wb::Align::Start);
        const auto status = side(row, row.width - scale(76), scale(76));
        text(side(status, 0, scale(39)), on ? u8"オン" : u8"オフ",
             on && enabled ? c.accent : c.soft, 12);
        const auto box = wb::centered(side(status, scale(42), scale(34)), scale(32), scale(16));
        draw(box, on && enabled ? c.accent : c.track);
        const int pad = scale(3), size = box.height - 2 * pad;
        draw({on ? wb::right(box) - pad - size : box.x + pad, box.y + pad, size, size},
             on && enabled ? c.chosen : c.ink);
    }
};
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
    if (press_ && track(press_->action)) level(press_->action, shown, preview) = press_->value;
    const auto* cached = swatch(shown, preview);
    if (cached) out.paint.reserve(cached->runs.size() + 160);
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
    const bool live = ctx.workspace.has_paint_settings();
    p.text(side(row, split, row.width - split), live ? u8"模擬筆圧は見本用" :
           shown.stabilization ? u8"原稿は太さと補正" : u8"原稿には太さのみ",
           c.soft, 12, wb::Align::End);

    const auto paper = layout.take(64, 28);
    if (cached) {
        constexpr int w = StrokeSample::width, h = StrokeSample::height;
        const auto area = wb::aspect(paper, w, h);
        const auto x = [&](int i) { return area.x + wb::mul(area.width, i, w); };
        const auto y = [&](int i) { return area.y + wb::mul(area.height, i, h); };
        for (const auto& run : cached->runs) {
            const auto b = run.bounds;
            const int left = x(b.x), top = y(b.y);
            p.draw({left, top, x(wb::right(b)) - left, y(b.y + 1) - top}, run.rgb);
        }
    } else {
        p.draw(paper, c.rail);
        p.text(paper, u8"見本の設定を確認してください", c.soft, 12);
    }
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
             !shown.wet ? u8"拾う量（混色時）" : live ? u8"選択層から拾う量" : u8"帯から拾う量",
             shown.pickup);
    p.slider(layout.take(38, 16), Action::Deposit, u8"塗布量", shown.deposit);
    if (layout.hint)
        p.text(layout.take(26), layout.compact ? u8"決定キーで25%刻み" : u8"つまみは決定キーで25%刻み",
               c.soft, 12);
    for (const auto& control : out.controls) hits_.push_back(control.hit);
    return out;
}
} // namespace slopigment::studio::dockui::brush_panel
