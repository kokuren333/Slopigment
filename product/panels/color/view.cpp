// SPDX-License-Identifier: Apache-2.0
#include "product/panels/color/detail.hpp"
#include "product/workbench/detail.hpp"
#include <limits>

namespace slopigment::studio::dockui::picker {
namespace {
namespace wb = workbench;
using wb::Pixel;
using wb::number;
using wb::right;
using wb::bottom;
using wb::mid_x;
using wb::mid_y;
using wb::side;
using wb::slice;
using gui::Text;
using surface::Rect;
using surface::Op;
using color::Rgba16;
using color::Srgba8;

Pixel pack(Srgba8 p) { return (Pixel(p.r) << 16) | (Pixel(p.g) << 8) | p.b; }
Pixel display(Rgba16 p) { return pack(color::to_srgb8(p)); }

Text hex(Srgba8 p) {
    constexpr auto digits = u8"0123456789ABCDEF";
    Text text = u8"#";
    for (auto channel : {p.r, p.g, p.b}) {
        text += digits[channel >> 4];
        text += digits[channel & 15];
    }
    return text;
}

Text percent(int t) { return wb::amount((t * 65535 + 500) / 1000); }

int marker(int n, int maximum, int extent) {
    return (n * (extent - 1) + maximum / 2) / maximum;
}

struct Painter {
    View out;
    wb::Palette colors;
    wb::Layout metrics{};
    Rect clip;
    const bool enabled;
    surface::Id active;

    Painter(Rect client, int dpi, bool enabled, surface::Id active)
        : clip(client), enabled(enabled), active(active) {
        metrics.dpi = dpi;
    }
    int px(int n) const { return std::max(1, metrics.px(n)); }
    void fill(Rect r, Pixel color) {
        const auto b = wb::intersect(r, clip);
        if (!b.visible()) return;
        if (!out.paint.empty()) {
            auto& last = out.paint.back();
            if (last.op == Op::Fill && last.rgb == color && last.bounds.y == b.y &&
                last.bounds.height == b.height && right(last.bounds) == b.x) {
                last.bounds.width += b.width;
                return;
            }
        }
        out.paint.push_back({Op::Fill, b, color});
    }
    void frame(Rect r, Pixel color) {
        if (auto b = wb::intersect(r, clip); b.visible()) out.paint.push_back({Op::Outline, b, color});
    }
    void text(Rect row, const Text& label, Pixel color, int dip = 13) {
        if (!row.visible() || label.empty()) return;
        // The dock contract has no font callback. Budget tenths of an em
        // for the fixed Japanese labels and the variable numeric readouts.
        int units = 0;
        for (auto ch : label) {
            if ((ch & 0xc0) == 0x80) continue;
            units += ch >= 128 || ch == u8'%' ? 10 : ch == u8' ' ? 4 :
                     ch >= u8'0' && ch <= u8'9' ? 6 : 7;
        }
        int em = std::min(row.height, px(dip));
        if (em * units > std::int64_t(row.width) * 10) em = row.width * 10 / units;
        if (em == 0) return;
        const auto box = wb::centered(row, row.width, em);
        if (wb::intersect(box, clip) == box) out.paint.push_back({Op::Text, box, color, label});
    }
    void control(Id id, Rect r, Text label) {
        out.controls.push_back({{id, r, enabled}, std::move(label),
                                std::string(detail::operation(id)), id == active});
    }
    void handle(Rect r) {
        for (int i = 0; i < px(1); ++i, r = wb::inset(r, 1)) frame(r, colors.edge);
        for (int i = 0; i < px(1); ++i, r = wb::inset(r, 1)) frame(r, colors.white);
    }

    // Bound the number of drawing commands independently of DPI. Selection
    // still uses every client pixel and the four corners are exact.
    void plane(Rect rect, Hsv t) {
        const int nx = std::min(96, rect.width), ny = std::min(96, rect.height);
        for (int j = 0; j < ny; ++j) {
            const int top = j * rect.height / ny;
            const int height = (j + 1) * rect.height / ny - top;
            const int v = 1000 - detail::position(j, 0, ny, 1000);
            for (int i = 0; i < nx; ++i) {
                const int x = i * rect.width / nx;
                const int w = (i + 1) * rect.width / nx - x;
                const int s = detail::position(i, 0, nx, 1000);
                fill({rect.x + x, rect.y + top, w, height}, pack(detail::rgb({t.h, s, v})));
            }
        }
        const int x = rect.x + marker(t.s, 1000, rect.width);
        const int y = rect.y + marker(1000 - t.v, 1000, rect.height);
        const int r = px(5);
        fill(wb::intersect({x - px(2), y - px(2), 2*px(2) + 1, 2*px(2) + 1}, rect),
             pack(detail::rgb(t)));
        handle({x - r, y - r, 2*r + 1, 2*r + 1});
        control(Plane, rect, u8"彩度と明度を選択　右ほど鮮やか・上ほど明るい　決定で純色");
    }

    void hue(Rect rect, int h) {
        const int steps = std::min(361, rect.height);
        for (int i = 0; i < steps; ++i) {
            const int y = i * rect.height / steps;
            const int angle = detail::position(i, 0, steps, 3600);
            fill(slice(rect, y, (i + 1) * rect.height / steps - y),
                 pack(detail::rgb({angle, 1000, 1000})));
        }
        const int y = rect.y + marker(h, 3600, rect.height);
        fill(slice(rect, y - rect.y, 1), pack(detail::rgb({h, 1000, 1000})));
        handle({rect.x - px(2), y - px(3), rect.width + 2*px(2), 2*px(3) + 1});
        control(HueStrip, rect, u8"色相 " + number((h + 5) / 10) + u8"°　決定で15度進む");
    }

    // Use the same linear-light composition for checks and the opacity ramp.
    void checks(Rect r, const Swatch& swatch, bool ramp) {
        const auto light = color::from_srgb8({200, 200, 200, 255});
        const auto dark = color::from_srgb8({138, 138, 138, 255});
        const int tile = px(6), cols = ramp ? std::min(r.width, 256) : (r.width + tile - 1) / tile;
        for (int i = 0; i < cols; ++i) {
            const int start = i * r.width / cols;
            const int width = (i + 1) * r.width / cols - start;
            auto ink = swatch.ink;
            if (ramp) {
                const auto a = static_cast<std::uint8_t>(detail::position(i, 0, cols, 255));
                ink = detail::with_opacity(swatch, a);
            }
            const Pixel a = display(color::source_over(ink, light));
            const Pixel b = display(color::source_over(ink, dark));
            for (int y = 0; y < r.height; y += tile) {
                const bool even = ((ramp ? start / tile : i) + y / tile) % 2 == 0;
                fill({r.x + start, r.y + y, width, std::min(tile, r.height - y)}, even ? a : b);
            }
        }
    }

    void swatch(Rect row, Rect chip, const Swatch& value, bool current, bool compare) {
        const auto& c = colors;
        const int w = px(current ? 36 : 40);
        text(side(row, 0, w), current ? u8"現在" : u8"前の色", current ? c.accent : c.soft, 12);
        text(side(row, w, row.width - w), hex(value.srgb), c.ink, 12);
        fill(chip, pack(value.srgb));
        if (value.ink.a < 65535) {
            const int sample = chip.width / 4;
            checks(side(chip, sample, chip.width - sample), value, false);
            fill(side(chip, sample, 1), c.rule);
            if (!value.ink.a)
                text(side(chip, chip.width - px(34), px(32)), u8"透明", c.edge, 12);
        }
        frame(wb::inset(chip, -1), !current && active == Previous ? c.focus : c.edge);
        if (compare)
            text({row.x, bottom(chip), row.width, px(20)},
                 u8"S " + percent(value.hsv.s) + u8"  V " + percent(value.hsv.v), c.soft, 12);
    }

    void exchange(Rect row, int chip, const Swatch& previous) {
        const int u = px(1), x = mid_x(row), y = mid_y(row);
        const auto ink = active == Previous ? colors.accent : colors.soft;
        for (int direction : {-1, 1}) {
            const int cy = y - direction * px(2);
            fill({x - px(4), cy, 2 * px(4) + u, u}, ink);
            for (int i = 1; i <= 2; ++i)
                fill({x + direction * px(4 - i), cy - direction * px(i), u, u}, ink);
        }
        control(Previous, side(row, chip, row.width - chip), u8"前の色と交換 " + hex(previous.srgb) +
                                                          u8"　不透明度 " + wb::amount(previous.ink.a));
    }

    void presets(Rect heading, Rect grid, const std::vector<Pixel>& list, Pixel current) {
        text(heading, u8"パレット " + number(list.size()) + u8"色　不透明度を保持", colors.soft, 12);
        const int height = grid.height / ((static_cast<int>(list.size()) + 7) / 8);
        for (std::size_t i = 0; i < list.size(); ++i) {
            const auto id = FirstPreset + static_cast<surface::Id>(i);
            const int col = static_cast<int>(i % 8), row = static_cast<int>(i / 8);
            const int start = col * grid.width / 8;
            const auto cell = side(slice(grid, row * height, height), start,
                                   (col + 1) * grid.width / 8 - start);
            const auto chip = wb::inset(cell, px(1));
            const auto rgb = list[i];
            const bool selected = rgb == current;
            fill(chip, rgb);
            if (active == id || selected) handle(chip);
            else frame(chip, colors.edge);
            const Srgba8 p{static_cast<std::uint8_t>(rgb >> 16), static_cast<std::uint8_t>(rgb >> 8),
                           static_cast<std::uint8_t>(rgb), 255};
            out.controls.push_back({{id, cell, enabled}, u8"パレット " + number(i + 1) + u8" " + hex(p),
                                    "dock.color.palette.select", selected});
        }
    }

    void numbers(Rect row, const Swatch& value) {
        const auto p = value.srgb;
        const auto& c = colors;
        const int label = px(40);
        text(side(row, 0, label), u8"sRGB", c.dim, 12);
        const Text alpha = !p.a && value.ink.a ? u8"<1" : number(p.a);
        const Text cells[]{u8"R " + number(p.r), u8"G " + number(p.g),
                           u8"B " + number(p.b), u8"A " + alpha};
        for (int i = 0; i < 4; ++i) {
            const int w = (row.width - label) / 4;
            text(side(row, label + i*w, w), cells[i], i == 3 && !value.ink.a ? c.accent : c.ink, 12);
        }
    }

    void hsv_row(Rect row, Hsv t) {
        const auto& c = colors;
        const int width = row.width / 3;
        text(side(row, 0, width), u8"色相 " + number((t.h + 5) / 10) + u8"°", c.soft, 12);
        const auto track = [&](Id id, int index, Text label, int n) {
            const auto field = side(row, index * width + px(2), width - 2 * px(2));
            const auto meter = slice(field, row.height - px(2), px(2));
            fill(meter, c.rule);
            fill(side(meter, 0, n * meter.width / 1000), id == active ? c.accent : c.dim);
            text(field, label + u8" " + percent(n), c.ink, 12);
            control(id, field, label + u8" " + percent(n) + u8"　単独で調整・決定で10ポイント増加");
        };
        track(SaturationTrack, 1, u8"彩度", t.s);
        track(ValueTrack, 2, u8"明度", t.v);
    }

    void opacity(Rect row, const Swatch& value) {
        const auto& c = colors;
        const int label = px(60), amount = px(44);
        const auto ramp = side(row, label, row.width - label - amount);
        text(side(row, 0, label), u8"不透明度", c.soft, 12);
        text(side(row, row.width - amount, amount), wb::amount(value.ink.a),
             value.ink.a ? c.ink : c.accent, 12);
        checks(ramp, value, true);
        const int x = ramp.x + marker(value.ink.a, 65535, ramp.width);
        handle({x - px(3), ramp.y - px(2), 2*px(3) + 1, ramp.height + 2*px(2)});
        control(AlphaStrip, ramp, u8"前景色の不透明度 " + wb::amount(value.ink.a) +
                                  u8"　左端で透明・右端で不透明　決定で10%刻み");
    }

    // One tile, no document, session, history or device input. Fixed-pressure
    // strokes with peak coverage let all five samples share the same thickness.
    void proof(Rect heading, Rect strip, Rect labels, const State& state, bool compare) {
        const auto& c = colors;
        const auto patches = detail::papers(state);
        constexpr int w = 17, h = 12;
        color::Surface sheet(w, 5*h, 1);
        Target paper{1, 0, 1};
        color::DabPainter painter(sheet, paper);
        for (int i = 0; const auto& patch : patches) {
            std::array<color::Dab, 7> stroke{};
            for (int y = i*h; y < (i+1)*h; ++y)
                for (int x = 0; x < w; ++x) sheet.set_pixel(x, y, patch.base);
            int x = 5;
            for (auto& dab : stroke)
                dab = {{x++, i*h + h/2, 65535, true}, color::Pressure::Fixed};
            const color::RoundBrush brush{patch.top, 4, 65535, 65535, color::Overlap::Peak};
            const auto result = painter.paint({{paper, Origin::Automation, 0, std::uint64_t(i+1)},
                                               brush, stroke});
            if (result.status != color::PaintStatus::Ok) {
                text(strip, u8"試し塗りを表示できません", c.soft);
                return;
            }
            ++i;
        }
        const int gap = px(1), section = px(4);
        const int available = strip.width - 4*gap - section;
        const int split = available * 3 / 5 + 3*gap + section / 2;
        text(side(heading, 0, split), enabled ? u8"試し塗り" : u8"色の操作を停止中", c.soft, 12);
        text(side(heading, split, heading.width - split), u8"重ね順", c.soft, 12);
        constexpr auto captions = std::array{u8"白地", u8"暖色", u8"寒色", u8"前→今", u8"今→前"};
        for (int i = 0; i < 5; ++i) {
            const int start = i * available / 5;
            const int left = start + i*gap + (i >= 3 ? section : 0);
            const auto cell = side(strip, left, (i+1)*available/5 - start);
            // Collapse equal adjacent pixels to a fill, including a fully transparent stroke.
            for (int y = 0; y < h; ++y) {
                const int y0 = y * cell.height / h, y1 = (y + 1) * cell.height / h;
                for (int x = 0; x < w;) {
                    const int x0 = x * cell.width / w;
                    const auto pixel = sheet.pixel(x++, i*h + y);
                    while (x < w && sheet.pixel(x, i*h + y) == pixel) ++x;
                    fill({cell.x + x0, cell.y + y0, x * cell.width / w - x0, y1 - y0}, display(pixel));
                }
            }
            text(side(labels, left, cell.width), captions[std::size_t(i)], c.soft, 11);
            if (compare) {
                const auto t = detail::hsv(color::to_srgb8(sheet.pixel(w/2, i*h + h/2)));
                const int line = px(17);
                text({cell.x, bottom(labels), cell.width, line}, u8"S" + percent(t.s), c.ink, 11);
                text({cell.x, bottom(labels) + line, cell.width, line}, u8"V" + percent(t.v), c.ink, 11);
            }
        }
    }
};
} // namespace

View ColorPanel::render(const Context& c, const Tools& tools, Rect rect, int dpi) {
    hits_.fill({});
    const auto gate = detail::check(c, tools, c.target);
    dpi = std::clamp(dpi, 48, 768);
    if (drag_ && (gate != Verdict::Ready || drag_->target != c.target || client_ != rect ||
                  dpi_ != dpi || state_.current.ink != tools.foreground || displayed_palette_ != tools.palette))
        drag_.reset();
    displayed_palette_ = tools.palette;
    client_ = rect;
    dpi_ = dpi;
    displayed_ = gate == Verdict::Ready ? c.target : Target{};
    if (!rect.visible() || std::int64_t(rect.x) + rect.width > std::numeric_limits<int>::max() ||
        std::int64_t(rect.y) + rect.height > std::numeric_limits<int>::max()) return {};

    Painter draw(rect, dpi, gate == Verdict::Ready, drag_ ? surface::Id(drag_->id) : 0);
    const auto px = [&](int n) { return draw.px(n); };
    const auto& palette = draw.colors;
    draw.fill(rect, palette.panel);
    if (rect.width < px(232) || rect.height < px(304) || gate == Verdict::Invalid) {
        if (rect.width >= px(120) && rect.height >= px(24))
            draw.text(rect, gate == Verdict::Invalid ? u8"色の指定を確認" : u8"表示領域が不足", palette.dim);
        return std::move(draw.out);
    }

    sync(tools.foreground);
    State visible = state_;
    if (drag_) {
        visible.current = drag_->preview;
        if (visible.current.ink != state_.current.ink) visible.previous = state_.current;
    }
    const auto& current = visible.current;
    const bool roomy = rect.height >= px(540);
    const bool compare = rect.height >= px(462);
    const int pad = px(roomy ? 10 : 6);
    const int width = std::min(rect.width, px(520)) - 2 * px(8);
    const int height = std::min(rect.height, px(760)) - 2 * pad;
    Rect rest{rect.x + (rect.width - width) / 2, rect.y + pad, width, height};
    auto top = [&](int h) {
        const auto row = slice(rest, 0, h);
        rest.y += h;
        rest.height -= h;
        return row;
    };
    auto last = [&](int h) {
        rest.height -= h;
        return slice(rest, rest.height, h);
    };
    draw.out.paint.reserve(12000);
    const auto& presets = tools.palette;
    const bool show_presets = presets && !presets->empty() && presets->size() <= palette_limit &&
        std::ranges::all_of(*presets, [](Pixel p) { return p <= 0xffffff; });
    draw.out.controls.reserve(6 + (show_presets ? presets->size() : 0));

    const auto caption = top(px(roomy ? 22 : 20));
    const auto swatches = top(px(roomy ? 36 : 25));
    const int chip = (width - px(14)) / 2;
    draw.swatch(side(caption, 0, chip), side(swatches, 0, chip), current, true, roomy);
    draw.swatch(side(caption, width - chip, chip), side(swatches, width - chip, chip),
                visible.previous, false, roomy);
    draw.exchange(swatches, chip, visible.previous);
    if (roomy) top(px(20));
    top(px(roomy ? 12 : 8));

    Rect preset_title{}, grid{};
    if (show_presets) {
        const int rows = (static_cast<int>(presets->size()) + 7) / 8;
        preset_title = top(px(22));
        grid = top(rows * px(roomy ? 30 : 24));
        top(px(6));
    }
    // Reserve the full palette and HSV controls before the optional proof strip.
    const bool show_proof = !show_presets || rect.height >= px(400);
    Rect labels{}, patches{}, heading{};
    if (show_proof) {
        if (compare) last(2 * px(17));
        labels = last(px(roomy ? 20 : 18));
        patches = last(px(roomy ? 40 : 30));
        heading = last(px(roomy ? 26 : 20));
        draw.fill(last(1), palette.rule);
        last(px(roomy ? 6 : 2));
    }
    const auto values = last(px(roomy ? 26 : 23));
    last(px(roomy ? 4 : 1));
    const auto alpha = last(px(roomy ? 26 : 22));
    last(px(roomy ? 10 : 6));
    const auto hsv = last(px(roomy ? 30 : 24));
    last(px(roomy ? 8 : 4));

    const int bar = px(24);
    draw.plane(side(rest, 0, width - bar - px(10)), current.hsv);
    draw.hue(side(rest, width - bar, bar), current.hsv.h);
    draw.hsv_row(hsv, current.hsv);
    draw.opacity(alpha, current);
    draw.numbers(values, current);
    if (show_proof) draw.proof(heading, patches, labels, visible, compare);
    if (show_presets) draw.presets(preset_title, grid, *presets, pack(current.srgb));
    for (const auto& item : draw.out.controls) hits_[item.hit.id] = item.hit.bounds;
    return std::move(draw.out);
}
} // namespace slopigment::studio::dockui::picker
