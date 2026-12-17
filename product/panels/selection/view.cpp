// SPDX-License-Identifier: Apache-2.0
#include "product/panels/selection/detail.hpp"
#include "product/workbench/detail.hpp"
#include <limits>

namespace slopigment::studio::dockui::selection {
namespace {
using workbench::Align;
using workbench::Palette;
using workbench::Pixel;
using workbench::aspect;
using workbench::bottom;
using workbench::centered;
using workbench::inset;
using workbench::intersect;
using workbench::mid_x;
using workbench::number;
using workbench::right;
using workbench::side;
using workbench::slice;
using Text = gui::Text;
using Label = gui::View;

struct Painter {
    dockui::View out;
    Rect frame;
    int dpi;
    Palette c;

    int px(int dip) const { return (dip * dpi + 48) / 96; }
    void fill(Rect r, Pixel color) {
        r = intersect(r, frame);
        if (r.visible()) out.paint.push_back({surface::Op::Fill, r, color});
    }
    void outline(Rect r, Pixel color) {
        r = intersect(r, frame);
        if (r.visible()) out.paint.push_back({surface::Op::Outline, r, color});
    }
    void text(Rect box, Label label, Pixel color, int dip = 13, Align align = Align::Middle) {
        box = intersect(box, frame);
        if (label.empty() || !box.visible()) return;
        int units = 0;
        for (char8_t ch : label) {
            if ((ch & 0xc0) == 0x80) continue;
            units += ch >= 128 ? 100 : ch == u8' ' ? 40 : 66;
        }
        // Draw::bounds.height is the physical em. Keep a complete UTF-8
        // caption or omit the line on an undersized surface.
        const auto em = std::min({px(dip), box.height, box.width * 100 / units});
        if (em < px(11)) return;
        auto r = centered(box, (units * em + 99) / 100, em);
        if (align == Align::Start) r.x = box.x;
        if (align == Align::End) r.x = right(box) - r.width;
        out.paint.push_back({surface::Op::Text, r, color, Text(label)});
    }

    // Two overlapping sheets show which pieces survive each operation.
    void mode_icon(Rect box, Action a, Pixel color, Pixel background) {
        const auto r = centered(box, px(20), px(15));
        const int w = px(13), h = px(10);
        const Rect front{r.x, r.y, w, h};
        const Rect other{right(r) - w, bottom(r) - h, w, h};
        if (a == Action::Replace) {
            fill(centered(box, w, h), color);
            return;
        }
        if (a != Action::Intersect) fill(front, color);
        else outline(front, color);
        if (a == Action::Add) fill(other, color);
        else {
            if (a == Action::Subtract) fill(other, background);
            outline(other, color);
            if (a == Action::Intersect) fill(intersect(front, other), color);
        }
    }

    void lasso_icon(Rect box, Pixel color) {
        // Original 12 by 12 monoline loop with a loose end.
        constexpr unsigned glyph[]{0x000, 0x1f0, 0x60c, 0x402, 0x802, 0x804,
                                   0x608, 0x3f0, 0x0c0, 0x140, 0x0c0, 0x030};
        const auto r = centered(box, px(15), px(15));
        for (int y = 0; y < 12; ++y) {
            for (int x = 0; x < 12; ++x) {
                if (!(glyph[y] & (0x800u >> x))) continue;
                fill({r.x + x * r.width / 12, r.y + y * r.height / 12,
                      std::max(1, (x + 1) * r.width / 12 - x * r.width / 12),
                      std::max(1, (y + 1) * r.height / 12 - y * r.height / 12)}, color);
            }
        }
    }
};

Rect column(Rect row, int index, int n, int gap) {
    const int w = row.width - (n - 1) * gap;
    const int start = index * w / n, end = (index + 1) * w / n;
    return {row.x + start + index * gap, row.y, end - start, row.height};
}

Text hint(Verdict verdict, const State& state, const Tools& tools, const Text& notice) {
    if (verdict == Verdict::Stale) return u8"原稿と対象層を再確認";
    if (verdict == Verdict::Busy) return u8"ほかの操作が終わるまで待機";
    if (verdict != Verdict::Ready) return u8"対象層の表示とロックを確認";
    if (state.owner) {
        if (state.owner != Origin::Human) return u8"外部操作の仮選択です";
        if (!state.selected) return u8"適用すると選択が空になります";
        return u8"選択のみ確定　原画は変更なし";
    }
    if (state.undo >= transform::Selection::max_history) return u8"履歴が満杯です。選択を戻してください";
    if (!notice.empty()) return notice;
    if (!tools.lasso) return u8"投げ縄か選択モードを指定";
    return u8"縮小原稿をドラッグして囲む";
}
} // namespace

dockui::View LassoPanel::render(const Context& ctx, const Tools& tools, Rect frame, int dpi) {
    const auto verdict = check(ctx, ctx.target);
    if (verdict != Verdict::Stale) bind(ctx);
    dpi = std::clamp(dpi, 48, 768);
    if (press_ && (verdict != Verdict::Ready ||
        (press_->action == Action::Stage && !tools.lasso) ||
        (press_->canvas ? !press_->projection.same_as(canvas_projection(ctx))
                        : panel_ != frame || dpi_ != dpi))) release();
    panel_ = frame;
    dpi_ = dpi;
    displayed_ = {ctx.target, sequence_};
    hits_.clear();
    miniature_ = {};
    constexpr auto limit = std::numeric_limits<int>::max() - 8192;
    if (!frame.visible() || frame.width > 32768 || frame.height > 32768 ||
        std::int64_t(frame.x) + frame.width > limit || std::int64_t(frame.y) + frame.height > limit ||
        frame.x < -limit || frame.y < -limit) return {};

    Painter p{{}, frame, dpi, {}};
    const auto& c = p.c;
    const auto px = [&](int dip) { return p.px(dip); };
    const auto line = std::max(1, px(1));
    p.fill(frame, c.panel);
    if (frame.width < px(210) || frame.height < px(300)) {
        p.text(frame, u8"選択範囲", c.soft);
        return std::move(p.out);
    }

    const auto state_now = state(ctx);
    const bool usable = verdict == Verdict::Ready;
    const bool manual = !state_now.owner || state_now.owner == Origin::Human;
    const auto inner = side(frame, px(9), frame.width - 2 * px(9));
    const auto fit = [&](Action a, Rect rect, Label name, bool selected) {
        // The visible controls describe what a person can operate. Retain
        // the geometry for the originating caller, checked again in route.
        surface::Action hit{static_cast<surface::Id>(a), rect, usable && enabled(a, tools)};
        hits_.push_back(hit);
        hit.enabled = hit.enabled && manual;
        p.out.controls.push_back({hit, Text(name), std::string(operation(a)), selected});
        return hit.enabled;
    };
    const auto button = [&](Action a, Rect box, Label label, Label name, bool selected = false) {
        const auto active = fit(a, box, name, selected);
        const bool pressed = active && press_ && press_->action == a;
        const bool primary = a == Action::Apply && active;
        const auto bg = pressed ? c.active : selected || primary ? c.chosen :
                        a == Action::Cancel || a == Action::Apply ? c.head : c.context;
        const auto fg = !active ? c.dim : selected || primary ? c.accent : c.ink;
        p.fill(box, bg);
        if (selected) p.fill(slice(box, box.height - px(2), px(2)), fg);
        if (primary) p.outline(box, c.accent);
        auto caption = box;
        if (a >= Action::Replace && a <= Action::Intersect) {
            p.mode_icon(slice(box, 0, px(25)), a, fg, bg);
            caption = slice(box, px(23), box.height - px(26));
        } else if (a == Action::Lasso) {
            const int center = mid_x(box);
            p.lasso_icon({center - px(32), box.y, px(17), box.height}, fg);
            caption = {center - px(10), box.y, px(44), box.height};
        }
        p.text(caption, label, fg);
    };

    p.fill(slice(frame, 0, px(42)), c.rail);
    const auto tools_row = slice(inner, px(5), px(32));
    button(Action::Lasso, column(tools_row, 0, 2, line), u8"投げ縄", u8"投げ縄を使う", tools.lasso);
    button(Action::Draw, column(tools_row, 1, 2, line), u8"通常描画", u8"通常の描画に戻る", !tools.lasso);
    p.fill(slice(frame, px(42), line), c.edge);

    const auto choices = slice(inner, px(48), px(46));
    const auto mode = state_now.mode;
    button(Action::Replace, column(choices, 0, 4, line), u8"新規", u8"選択範囲を置換", mode == Mode::Replace);
    button(Action::Add, column(choices, 1, 4, line), u8"追加", u8"選択範囲に追加", mode == Mode::Add);
    button(Action::Subtract, column(choices, 2, 4, line), u8"除外", u8"選択範囲から除外", mode == Mode::Subtract);
    button(Action::Intersect, column(choices, 3, 4, line), u8"交差", u8"重なった部分だけを選択", mode == Mode::Intersect);

    const auto header = slice(inner, px(100), px(26));
    const int tabs = px(112);
    const Text layer = usable && ctx.target.layer < 100000 ? u8"対象層 " + number(ctx.target.layer) : Text(u8"対象層");
    p.text(side(header, 0, header.width - tabs - px(4)), layer, c.soft, 12, Align::Start);
    button(Action::Page, side(header, header.width - tabs, px(44)), u8"全体", u8"原稿全体を表示", !state_now.detail);
    button(Action::Detail, side(header, header.width - tabs + px(44) + line, tabs - px(44) - line),
           u8"選択周辺", u8"選択の周囲を拡大表示", state_now.detail);

    const bool tall = frame.height >= px(438);
    const int foot = frame.height - px(129);
    const int start = foot - (tall ? px(24) : 0);
    const auto well = slice(inner, px(130), start - px(130));
    p.fill(well, c.surround);
    p.outline(well, c.rule);
    const auto& layers = ctx.session.document().layers();
    const Bounds page{0, 0, layers.width(), layers.height()};
    const auto source = review_window(page, state_now);
    const auto paper = aspect(inset(well, px(6)), source.right - source.left, source.bottom - source.top);
    miniature_ = {paper, paper, source};
    const auto cached = !mask_ || !usable || mask_->cache() == Status::Ok;
    if (usable && cached) {
        fit(Action::Stage, paper, u8"縮小原稿で投げ縄を描く", false);
        paint_preview(p.out.paint, layers.canvas(ctx.target.layer), mask_.get(), miniature_, points_, line);
        p.outline(inset(paper, -line), c.edge);
    } else {
        p.text(well, cached ? u8"表示を一時停止" : u8"選択を表示できません", c.dim);
    }

    const auto stats = slice(inner, start, px(28));
    const bool tracing = press_ && press_->action == Action::Stage;
    p.text(side(stats, 0, px(57)), tracing ? u8"入力中" : state_now.owner ? u8"仮選択" : u8"選択",
           state_now.owner || tracing ? c.accent : c.soft, 13, Align::Start);
    Text value = !usable || !cached ? u8"―" : tracing ? number(points_.size()) + u8" 点" :
                 number(state_now.selected) + u8" 画素";
    if (usable && cached && state_now.owner && state_now.committed != state_now.selected &&
        state_now.selected < 1000000 && state_now.committed < 1000000)
        value = number(state_now.committed) + u8" → " + value;
    p.text(side(stats, px(57), stats.width - px(57)), value, c.ink, 13, Align::End);
    if (tall) {
        const auto r = state_now.selected ? state_now.bounds : page;
        const auto size = number(r.right - r.left) + u8" × " + number(r.bottom - r.top) + u8" px";
        const auto more = slice(inner, start + px(25), px(22));
        p.text(side(more, 0, px(64)), state_now.selected ? u8"選択寸法" : u8"原稿寸法", c.dim, 12, Align::Start);
        p.text(side(more, px(64), more.width - px(64)), size, c.soft, 12, Align::End);
    }

    p.fill(slice(inner, foot + px(29), line), c.rule);
    const auto history = slice(inner, foot + px(34), px(29));
    button(Action::Undo, column(history, 0, 3, line), u8"戻す", u8"選択を戻す");
    button(Action::Redo, column(history, 1, 3, line), u8"やり直す", u8"選択をやり直す");
    button(Action::Clear, column(history, 2, 3, line), u8"選択解除", u8"選択解除をプレビュー");
    const auto status = slice(inner, foot + px(64), px(24));
    p.text(status, tracing ? u8"離すと仮選択　Esc で中止" : hint(verdict, state_now, tools, notice_),
           c.soft, 12, Align::Start);
    const auto actions = slice(inner, frame.height - px(41), px(33));
    const int cancel = actions.width * 2 / 5, gap = px(5);
    button(Action::Cancel, side(actions, 0, cancel), u8"取消", u8"仮選択を取り消す");
    button(Action::Apply, side(actions, cancel + gap, actions.width - cancel - gap),
           u8"選択に適用", u8"仮選択を選択範囲に適用");
    return std::move(p.out);
}
} // namespace slopigment::studio::dockui::selection
