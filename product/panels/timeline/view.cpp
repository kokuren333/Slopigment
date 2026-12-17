// SPDX-License-Identifier: Apache-2.0
#include "product/panels/timeline/detail.hpp"
#include "product/workbench/detail.hpp"

#include <algorithm>
#include <limits>
#include <map>

namespace slopigment::studio::dockui::timeline {
namespace {
using workbench::centered;
using workbench::mul;
using workbench::number;
using workbench::Pixel;
using workbench::side;
using workbench::slice;
using surface::Op;

Rect column(Rect r, int i, int count) {
    const int x = mul(r.width, i, count);
    return side(r, x, mul(r.width, i + 1, count) - x);
}

gui::View role(Kind kind) {
    switch (kind) {
    case Kind::Key: return u8"原画";
    case Kind::Inbetween: return u8"中割";
    case Kind::Manual: return u8"手修正";
    case Kind::Hold: return u8"保持";
    case Kind::Missing: return u8"未定";
    case Kind::Blank: return u8"空白";
    }
    return {};
}

Text rate_text(ex::Rate r) {
    Text fps = number(r.numerator);
    if (r.denominator != 1) fps += u8"/" + number(r.denominator);
    return fps + u8" fps";
}

std::uint64_t start_ms(Frame f, ex::Rate rate) {
    // First integer millisecond actually in this row. Round the absolute
    // boundary only, never a per-frame duration.
    const auto ticks = std::uint64_t{f - 1} * 1000 * rate.denominator;
    return (ticks + rate.numerator - 1) / rate.numerator;
}

struct Painter {
    View out;
    std::vector<Binding>& bindings;
    const Snapshot& s;
    const Draft* draft;
    Rect box;
    int dpi;
    Id outline;
    bool busy, writable;
    workbench::Palette c;

    int px(int dip) const { return (dip * dpi + 48) / 96; }
    void band(Rect r, Pixel rgb, Op op = Op::Fill) {
        const auto clip = workbench::intersect(box, r);
        if (clip.visible()) out.paint.push_back({op, clip, rgb});
    }
    void rule(Rect r) { band(slice(r, 0, px(1)), c.rule); }
    void text(Rect r, gui::View value, Pixel rgb, int dip = 12) {
        if (value.empty() || !r.visible()) return;
        // surface exposes no font measurement callback. Budget a full em
        // for Japanese, with a narrower allowance for decimal columns.
        int units = 0;
        for (auto ch : value) {
            if ((ch & 0xc0) == 0x80) continue;
            units += ch >= 128 ? 100 : ch == ' ' ? 36 : 65;
        }
        while (dip > 10 && units * px(dip) > r.width * 100LL) --dip;
        const auto em = px(dip);
        if (em > r.height || workbench::intersect(box, r) != r) return;
        out.paint.push_back({Op::Text, centered(r, r.width, em), rgb, Text(value)});
    }
    bool bind(Id id, Rect r, Text name, Command command, bool allowed, bool selected = false) {
        const bool enabled = allowed && !busy && (writable || is_view_command(command));
        const surface::Action action{id, r, enabled};
        out.controls.push_back({action, std::move(name), std::string(operation_id(command)), selected});
        bindings.push_back({action, std::move(command)});
        if (outline == id && enabled) band(workbench::inset(r, 1), c.focus, Op::Outline);
        return enabled;
    }
    void button(Id id, Rect r, gui::View face, Text name, Command cmd, bool allowed = true,
                bool selected = false) {
        if (selected) band(r, c.chosen);
        const bool enabled = bind(id, r, std::move(name), std::move(cmd), allowed, selected);
        text(r, face, !enabled ? c.dim : selected ? c.accent : c.ink);
    }

    void header() {
        auto top = slice(box, 0, px(26));
        band(top, c.head);
        auto fps = rate_text(s.setup.rate);
        const int left = px(48), label = px(92);
        if (top.width < px(300) && fps.size() > 15) fps.resize(fps.size() - 4);
        text(side(top, 0, left), u8"露出表", c.ink, 13);
        text(side(top, left, label), u8"下書き・未保存", c.accent);
        text(side(top, left + label, top.width - left - label), fps, c.soft);
    }
    void setup();
    void sheet();
    void rows(Rect, Frame first, Frame count, int row_height);
    void review(Rect);
    void tools(Rect, Rect, Rect);
};

void Painter::setup() {
    const auto line = [&](int y, int h) { return slice(box, px(y), px(h)); };
    const auto title = busy ? Text(u8"操作中・表示のみ")
                     : !writable ? Text(u8"作画層の表示・ロックを確認")
                     : u8"新規カット　作画層 " + number(s.target.layer);
    text(line(29, 24), title, c.ink, 13);

    auto length = line(56, 30);
    band(length, c.rail);
    const auto adjust = [&](Id id, int index, int delta, gui::View caption) {
        const int frames = static_cast<int>(s.setup.frames) + delta;
        const bool allowed = frames >= (s.opening ? 2 : 1) && frames <= static_cast<int>(ex::Sheet::max_rows);
        button(id, column(length, index, 6), caption,
               u8"カットを" + number(std::abs(delta)) + (delta > 0 ? u8"コマ長く" : u8"コマ短く"),
               Setup{allowed ? static_cast<Frame>(frames) : s.setup.frames, s.setup.rate}, allowed);
    };
    text(column(length, 0, 6), u8"コマ数", c.soft);
    adjust(ShorterBlock, 1, -12, u8"−12");
    adjust(Shorter, 2, -1, u8"−");
    text(column(length, 3, 6), number(s.setup.frames), c.ink, 14);
    adjust(Longer, 4, 1, u8"＋");
    adjust(LongerBlock, 5, 12, u8"＋12");

    constexpr std::array<ex::Rate, 7> presets{{{12, 1}, {24, 1}, {25, 1}, {30, 1},
                                               {48, 1}, {60, 1}, {24'000, 1001}}};
    const auto it = std::find(presets.begin(), presets.end(), s.setup.rate);
    const auto next = it == presets.end() || it + 1 == presets.end() ? presets.front() : *(it + 1);
    auto speed = line(87, 29);
    text(column(speed, 0, 4), u8"速度", c.soft);
    button(Fps, side(speed, speed.width / 4, speed.width - speed.width / 4),
           rate_text(s.setup.rate) + u8"  ▸", u8"速度を " + rate_text(next) + u8" に変更",
           Setup{s.setup.frames, next});
    rule(line(118, 1));

    text(line(122, 21), s.opening ? u8"先頭を記録済み・現在層を終点に" :
                          s.setup.frames == 1 ? u8"現在の作画層を原画に" : u8"現在の作画層を両端の原画に", c.ink);
    text(line(143, 20), s.opening ? u8"同じ層に終点の絵を描いて作成" :
                          s.setup.frames == 1 ? u8"保持なし・原画1枚のみ" : u8"別の始点を使う場合は先に記録", c.soft);
    button(Remember, line(165, 28), s.opening ? u8"先頭の記録を解除" : u8"先頭の絵を記録",
           s.opening ? u8"記録した先頭の絵を解除" : u8"作画層を先頭の原画として記録",
           Opening{!s.opening, s.opening}, s.setup.frames > 1, s.opening != 0);

    auto start = workbench::inset(line(195, 36), px(3));
    band(start, writable && !busy ? c.chosen : c.head);
    button(CreateSheet, start, u8"露出表を作成", u8"下書きの露出表を作成　" +
           number(s.setup.frames) + u8" コマ　" + rate_text(s.setup.rate), Create{s.setup, s.opening});
    if (s.redo) {
        button(Redo, line(232, 28), u8"作成をやり直す", u8"露出表の作成をやり直す", ex::Redo{}, !s.opening);
    } else {
        const auto duration = start_ms(s.setup.frames + 1, s.setup.rate);
        text(line(232, 28), u8"全 " + number(s.setup.frames) + u8" コマ　" + number(duration) + u8" ms", c.soft);
    }

    rule(line(263, 1));
    const auto legend = [&](int y, gui::View kind, gui::View detail) {
        if (px(y + 21) > box.height) return;
        const auto r = line(y, 21);
        text(column(r, 0, 4), kind, c.ink);
        text(side(r, r.width / 4, r.width - r.width / 4), detail, c.soft);
    };
    legend(269, role(Kind::Key), u8"位置と絵を保護");
    legend(291, role(Kind::Missing), u8"作画の割り当て待ち");
    legend(313, role(Kind::Blank), u8"この層を非表示");
    legend(335, role(Kind::Inbetween), u8"原画の間に絵を割り当て");
    legend(357, role(Kind::Manual), u8"修正した中割りを固定");
    legend(379, role(Kind::Hold), u8"同じ絵を連続して表示");
    legend(401, u8"共", u8"同じ絵番号を別の位置で再使用");
    if (box.height >= px(503)) {
        rule(line(433, 1));
        text(line(444, 24), u8"行をドラッグしてコマを選択", c.soft);
        text(line(469, 24), u8"取消はこの層の露出表だけに適用", c.soft);
    }
}

void Painter::rows(Rect grid, Frame first, Frame count, int row_height) {
    const bool clock = grid.width >= px(300);
    constexpr std::array<gui::View, 6> titles{u8"コマ", u8"種別", u8"絵番", u8"元", u8"尺", u8"開始 ms"};
    const auto col = [clock](Rect row, int index) {
        constexpr int normal[]{0, 14, 33, 51, 64, 77, 100};
        constexpr int narrow[]{0, 18, 42, 66, 83, 100};
        const int* edges = clock ? normal : narrow;
        const int x = mul(row.width, edges[index], 100);
        return side(row, x, mul(row.width, edges[index + 1], 100) - x);
    };
    const auto caption = slice(grid, 0, px(20));
    band(grid, c.rail);
    band(caption, c.head);
    for (int i = 0; i < (clock ? 6 : 5); ++i)
        text(col(caption, i), titles[static_cast<std::size_t>(i)], c.soft);
    std::map<DrawingId, unsigned> uses;
    for (const auto& run : s.timing) if (run.drawing) ++uses[run.drawing];
    auto run = s.timing.begin();
    for (Frame n = 0; n < count; ++n) {
        const auto f = first + n;
        const auto& slot = s.sheet.rows[f - 1];
        while (run->first + run->count <= f) ++run;
        const bool current = f == s.selected;
        const bool shared = slot.drawing && uses[slot.drawing] > 1;
        const auto r = slice(grid, caption.height + static_cast<int>(n) * row_height, row_height);
        if (current) {
            band(r, c.chosen);
            band(side(r, 0, px(3)), c.accent);
        } else if (f % 2) band(r, c.panel);
        if ((f - 1) % 6 == 0) rule(r);
        const Pixel fg = current ? c.ink : slot.kind == Kind::Missing ? c.dim : c.soft;
        text(col(r, 0), number(f), current ? c.accent : c.soft, 13);
        text(col(r, 1), role(slot.kind), slot.kind == Kind::Key ? c.ink : fg);
        Text name = number(f) + u8"コマ目　" + Text(role(slot.kind));
        if (slot.drawing) {
            text(col(r, 2), number(slot.drawing) + (shared ? u8" 共" : u8""), fg);
            text(col(r, 3), number(slot.source), fg);
            text(col(r, 4), number(run->count), fg);
            name += u8"　絵番号 " + number(slot.drawing) + (shared ? u8" 再使用" : u8"") +
                    u8"　参照元 " + number(slot.source) + u8"　尺 " + number(run->count) + u8"コマ";
            const auto marker = col(r, 1);
            const int m = px(5);
            if (slot.kind == Kind::Key || slot.kind == Kind::Inbetween)
                band(centered(side(marker, 0, px(9)), m, m), fg,
                     slot.kind == Kind::Key ? Op::Fill : Op::Outline);
            if (slot.kind == Kind::Hold)
                band(side(marker, px(4), px(1)), current ? c.accent : c.track);
        } else {
            text(col(r, 2), slot.kind == Kind::Missing ? u8"?" : u8"−", fg);
            name += slot.kind == Kind::Blank ? u8"　作画層を非表示" : u8"　絵の割り当て待ち";
        }
        const auto start = number(start_ms(f, s.sheet.range.rate));
        if (clock) text(col(r, 5), start, fg);
        name += u8"　開始 " + start + u8" ms";
        bind(Row + f, r, std::move(name), Select{f}, true, current);
    }
}

void Painter::review(Rect r) {
    band(r, c.menu);
    const Frame next = s.radius == 1 ? 3 : s.radius == 3 ? 5 : 1;
    const int width = px(53);
    button(Window, side(r, r.width - width, width), u8"前後" + number(s.radius),
           u8"前後確認を各 " + number(next) + u8" コマに変更", Review{next});
    const auto strip = side(r, 0, r.width - width);
    const int radius = static_cast<int>(s.radius), slots = 2 * radius + 1;
    const int step = std::min(px(34), strip.width / slots);
    const int size = std::min({px(24), r.height - px(6), step - px(2)});
    const auto film = centered(strip, slots * step, strip.height);
    for (int offset = -radius; offset <= radius; ++offset) {
        const int f = static_cast<int>(s.selected) + offset;
        if (f < 1 || f > static_cast<int>(s.sheet.rows.size())) continue;
        const auto& slot = s.sheet.rows[static_cast<std::size_t>(f - 1)];
        const auto image = centered(column(film, radius + offset, slots), size, size);
        if (!slot.drawing) {
            band(image, c.context);
            text(image, slot.kind == Kind::Blank ? u8"空" : u8"未", c.soft, 11);
        } else {
            const auto& thumb = draft->drawings.at(slot.drawing).thumb;
            band(image, c.soft);
            // Adjacent equal samples produce a single fill. The list owns
            // its geometry and never refers to a temporary bitmap.
            constexpr int n = Drawing::side;
            for (int y = 0; y < n; ++y) {
                const int top = size * y / n, bottom = size * (y + 1) / n;
                if (top == bottom) continue;
                for (int x = 0; x < n;) {
                    const auto alpha = thumb[static_cast<std::size_t>(y * n + x)];
                    const int left = x;
                    while (++x < n && thumb[static_cast<std::size_t>(y * n + x)] == alpha) {}
                    if (!alpha) continue;
                    const auto channel = [&](unsigned shift) {
                        return (((c.soft >> shift) & 255u) * (255u - alpha) / 255u) << shift;
                    };
                    band({image.x + size * left / n, image.y + top,
                          size * x / n - size * left / n, bottom - top},
                         channel(16) | channel(8) | channel(0));
                }
            }
        }
        if (!offset) band(workbench::inset(image, -px(1)), c.accent, Op::Outline);
    }
}

void Painter::tools(Rect cells, Rect hold, Rect timing) {
    const auto& rows = s.sheet.rows;
    const auto f = s.selected;
    const auto& current = rows[f - 1];
    const bool can_assign = editable(s, f);
    const bool has_art = current.kind == Kind::Inbetween;
    Frame source = f - 1;
    while (source && !rows[source - 1].drawing) --source;
    band(cells, c.head);
    button(MakeKey, column(cells, 0, 6), u8"原画",
           has_art ? u8"中割りを原画に固定" : u8"現在の作画層を原画に登録", Key{f}, can_assign);
    button(Assign, column(cells, 1, 6), has_art ? u8"差替" : u8"中割",
           has_art ? u8"中割りを現在の作画層で差し替え" : u8"現在の作画層を中割りに登録",
           Inbetween{f}, can_assign);
    button(Fix, column(cells, 2, 6), u8"固定", u8"中割りを手修正済みとして固定",
           Protect{f}, can_assign && has_art);
    button(Repeat, column(cells, 3, 6), u8"再使用", source ?
           number(source) + u8"コマ目の絵を中割りに再使用" : Text(u8"前の絵を中割りに再使用"),
           Reuse{f, source}, can_assign && source && rows[source - 1].drawing != current.drawing);
    button(MakeBlank, column(cells, 4, 6), u8"空白", u8"空白にして作画層を非表示", Blank{f}, can_assign);
    button(Clear, column(cells, 5, 6), u8"未定", u8"割り当てを外して未定に戻す",
           Pending{f}, (can_assign && has_art) || current.kind == Kind::Blank);

    const auto at = std::find_if(s.timing.begin(), s.timing.end(), [f](const auto& r) {
        return f >= r.first && f < r.first + r.count;
    });
    const auto start = at->first, end = start + at->count - 1, anchor = at->source;
    const auto missing = [&](Frame pos) {
        return pos && pos <= rows.size() && rows[pos - 1] == ex::Slot{};
    };
    text(column(hold, 0, 5), u8"保持", c.soft);
    button(HeadLess, column(hold, 1, 5), u8"前−", u8"保持の先頭を1コマ短縮",
           ex::Hold{anchor, start + 1, at->count - 1}, anchor && start < anchor);
    button(HeadMore, column(hold, 2, 5), u8"前＋", u8"保持を前に1コマ延長",
           ex::Hold{anchor, start - 1, at->count + 1}, anchor && missing(start - 1));
    button(TailLess, column(hold, 3, 5), u8"後−", u8"保持の末尾を1コマ短縮",
           ex::Hold{anchor, start, at->count - 1}, anchor && anchor < end);
    button(TailMore, column(hold, 4, 5), u8"後＋", u8"保持を後ろに1コマ延長",
           ex::Hold{anchor, start, at->count + 1}, anchor && missing(end + 1));

    // Redistribute two whole adjacent exposures. Bridging a pending gap
    // requires the explicit balance action. Blank rows always break a pair.
    auto second = at + 1;
    while (second != s.timing.end() && second->kind == Kind::Missing) ++second;
    const bool pair = anchor && second != s.timing.end() && second->source;
    const Frame last = pair ? second->first + second->count - 1 : end;
    const Frame total = last - start + 1;
    const bool contiguous = pair && second->first == end + 1;
    const int name_width = px(85);
    const auto area = side(timing, name_width, timing.width - name_width);
    rule(timing);
    text(side(timing, 0, name_width), pair ? u8"配分 " + number(start) + u8"–" + number(last)
                                        : Text(u8"尺の配分"), c.soft);
    const auto split = [&](Id id, int index, gui::View caption, Text label, Frame left) {
        const auto boundary = start + left;
        const bool allowed = pair && left && left < total &&
            (id == Balance || contiguous) && (!contiguous || at->count != left) &&
            (at->kind == Kind::Inbetween || anchor < boundary) &&
            (second->kind == Kind::Inbetween || second->source >= boundary);
        if (allowed) label += u8"　" + number(left) + u8"コマと" + number(total - left) + u8"コマ";
        button(id, column(area, index, 3), caption, std::move(label),
               ex::Retime{start, last, ex::Notation::Counts, {left, total - left}}, allowed);
    };
    split(Earlier, 0, u8"早める", u8"次の絵への切替を1コマ早める", at->count - 1);
    split(Balance, 1, u8"均等", u8"次の絵まで未定を含め均等に配分", (total + 1) / 2);
    split(Later, 2, u8"遅らす", u8"次の絵への切替を1コマ遅らせる",
          std::min(at->count + 1, total));
}

void Painter::sheet() {
    const auto n = static_cast<Frame>(s.sheet.rows.size());
    const Frame f = s.selected;
    const auto status = slice(box, px(26), px(27));
    const int field = px(80);
    text(side(status, 0, field), number(f) + u8" / " + number(n), c.ink, 13);
    const auto tools_top = side(status, field, status.width - field);
    button(Undo, column(tools_top, 0, 3), u8"取消", u8"露出表の変更を取り消す", ex::Undo{}, s.undo);
    button(Redo, column(tools_top, 1, 3), u8"やり直し", u8"露出表の変更をやり直す", ex::Redo{}, s.redo);
    auto pending = std::upper_bound(s.pending.begin(), s.pending.end(), f);
    if (pending == s.pending.end()) pending = s.pending.begin();
    const Frame gap = pending == s.pending.end() ? 0 : *pending;
    button(NextGap, column(tools_top, 2, 3), u8"未定へ", u8"原画間の次の未定コマを選択",
           Select{gap}, gap && gap != f);

    // Reserve each tool strip first. Only complete rows are interactive.
    int y = box.height;
    const auto bottom_band = [&](int height) {
        const int h = px(height);
        y -= h;
        return slice(box, y, h);
    };
    const auto timing = bottom_band(26);
    const auto hold = bottom_band(26);
    const auto cells = bottom_band(28);
    const auto interval = bottom_band(20);
    const auto film = bottom_band(36);
    const auto nav = bottom_band(26);
    const auto top = px(26) + px(27);
    const auto grid = slice(box, top, y - top);
    const int available = grid.height - px(20);
    const auto capacity = static_cast<Frame>(std::max(1, available / px(24)));
    const auto last_page = n > capacity ? n - capacity + 1 : 1;
    const auto first = std::min(1 + (f - 1) / capacity * capacity, last_page);
    const auto count = std::min(capacity, n - first + 1);
    rows(grid, first, count, std::min(px(29), available / static_cast<int>(capacity)));

    const auto move = [&](Id id, int index, gui::View face, Text label, Frame dest) {
        button(id, column(nav, index, 6), face, std::move(label), Select{dest}, dest && dest != f && dest <= n);
    };
    rule(nav);
    move(First, 0, u8"先頭", u8"先頭のコマ", 1);
    move(PageBack, 1, u8"前頁", u8"前のページ", f > capacity ? f - capacity : 0);
    move(Back, 2, u8"前", u8"前のコマ", f - 1);
    move(Forward, 3, u8"次", u8"次のコマ", f + 1);
    move(PageNext, 4, u8"次頁", u8"次のページ", first + capacity <= n ? std::min(f + capacity, n) : 0);
    move(Last, 5, u8"末尾", u8"最後のコマ", n);
    review(film);
    auto detail = busy ? Text(u8"操作中・表示のみ") :
                        !writable ? Text(u8"作画層の表示・ロックを確認") :
                        !s.left ? Text(u8"単コマの原画") :
                        u8"原画 " + number(s.left) + u8" → " + number(s.right) +
                        u8"　未定 " + number(s.pending.size()) + u8" コマ";
    if (writable && !busy && s.target.layer < 10000)
        detail = u8"層 " + number(s.target.layer) + u8"　" + detail;
    text(interval, detail, c.soft);
    tools(cells, hold, timing);
}
} // namespace

View Timeline::Impl::paint(const Context& c, const Snapshot& s) {
    const auto v = guard(c, s.target);
    Painter p{{}, bindings, s, find(s.target), rect, dpi, capture ? capture->preview : focus,
              v == Verdict::Busy, c.session.document().check(c.target) == Verdict::Ready, {}};
    p.band(rect, p.c.panel);
    if (rect.width < p.px(224) || rect.height < p.px(338)) {
        if (rect.width >= p.px(90)) p.text(rect, u8"下書き・未保存", p.c.accent);
    } else if (v != Verdict::Ready && v != Verdict::Busy) {
        p.text(rect, u8"露出表の対象を再確認", p.c.soft);
    } else {
        p.header();
        if (!s.selected) p.setup();
        else p.sheet();
    }
    return std::move(p.out);
}

View Timeline::render(const Context& c, const Tools&, Rect r, int dpi) {
    auto& ui = *impl_;
    ui.bindings.clear();
    constexpr auto maximum = std::numeric_limits<int>::max();
    if (!r.visible() || dpi < 48 || dpi > 768 ||
        r.x > maximum - r.width || r.y > maximum - r.height) {
        ui.capture.reset();
        return {};
    }
    const auto* state = ui.current(c);
    if (!state || c.target != ui.rendered || state->revision != ui.revision ||
        guard(c, c.target) != Verdict::Ready || r != ui.rect || dpi != ui.dpi) {
        ui.capture.reset();
        ui.focus = 0;
    }
    ui.rendered = state ? c.target : Target{};
    ui.revision = state ? state->revision : 0;
    ui.dpi = dpi;
    ui.rect = r;
    if (!state) return ui.paint(c, {});
    return ui.paint(c, *state);
}

} // namespace slopigment::studio::dockui::timeline
