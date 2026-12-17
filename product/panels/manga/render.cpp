// SPDX-License-Identifier: Apache-2.0
#include "detail.hpp"
#include "product/workbench/detail.hpp"
#include <iterator>
#include <limits>
#include <set>

namespace slopigment::studio::dockui::manga {
namespace {
namespace w = workbench;
using w::Pixel;
using w::inset;
using w::side;
using w::slice;
using w::number;
using B = Button;

Text millimetres(double value) {
    // The GUI steps in half millimetres. Preserve hundredths for typed cuts.
    const auto n = std::llround(value * 100);
    return number(n / 100) + u8"." + number(n / 10 % 10) +
           (n % 10 ? number(n % 10) : Text{}) + u8" mm";
}

int text_width(gui::View s, int em) {
    int length = 0;
    for (auto c : s) {
        if ((c & 0xc0) == 0x80) continue;
        if (c >= 128) length += 100;
        else if (c == u8' ' || c == u8'.' || c == u8'i') length += 34;
        else if (c == u8'm' || c == u8'%') length += 94;
        else length += 64;
    }
    return (length * em + 99) / 100;
}

Pixel colour_on_paper(color::Rgba16 fill) {
    const auto c = color::to_srgb8(color::source_over(fill, {65535, 65535, 65535, 65535}));
    return (Pixel(c.r) << 16) | (Pixel(c.g) << 8) | Pixel(c.b);
}

// A bounding box centre can lie outside a slanted panel. Use the polygon's
// centroid, then check the entire label against every inward half-plane.
Point centroid(const panels::Polygon& polygon) {
    Point p{};
    double total = 0;
    const auto a = polygon.front();
    for (std::size_t i = 2; i < polygon.size(); ++i) {
        const auto b = polygon[i - 1], c = polygon[i];
        const auto weight = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
        p.x += weight * (a.x + b.x + c.x);
        p.y += weight * (a.y + b.y + c.y);
        total += 3 * weight;
    }
    return total > 0 ? Point{p.x / total, p.y / total} : a;
}

// A zero gutter has no ring. Find a visible edge of this particular cut,
// avoiding unrelated collinear cuts on the other side of a page.
std::optional<Point> handle(const panels::Layout& page, const panels::Division& line) {
    if (!line.gutter.empty()) return centroid(line.gutter);
    std::set<PanelId> children{line.id};
    for (const auto& division : page.divisions) {
        if (!children.contains(division.id)) continue;
        children.insert(division.low);
        children.insert(division.high);
    }
    const auto start = line.cut.a;
    const double dx = line.cut.b.x - start.x, dy = line.cut.b.y - start.y;
    const double epsilon = 1e-7 * std::hypot(dx, dy);
    const auto on_line = [&](Point p) {
        return std::abs((p.y - start.y) * dx - (p.x - start.x) * dy) < epsilon;
    };
    std::optional<Point> centre;
    double longest{};
    for (const auto& leaf : page.panels) {
        if (!children.contains(leaf.id)) continue;
        auto a = leaf.polygon.back();
        for (auto b : leaf.polygon) {
            if (on_line(a) && on_line(b)) {
                const double length = std::hypot(b.x - a.x, b.y - a.y);
                if (length > longest) {
                    centre = Point{(a.x + b.x) / 2, (a.y + b.y) / 2};
                    longest = length;
                }
            }
            a = b;
        }
    }
    return centre;
}

bool fits(const panels::Polygon& polygon, Rect box, int margin) {
    auto a = polygon.back();
    for (auto b : polygon) {
        const auto dx = b.x - a.x, dy = b.y - a.y;
        const int x = dy > 0 ? w::right(box) : box.x;
        const int y = dx < 0 ? w::bottom(box) : box.y;
        if (dx * (y - a.y) - dy * (x - a.x) < margin * std::hypot(dx, dy)) return false;
        a = b;
    }
    return true;
}

Rect cell(Rect row, int index, int count, int gap) {
    const int left = (row.width + gap) * index / count;
    const int end = (row.width + gap) * (index + 1) / count;
    return side(row, left, end - left - gap);
}
} // namespace

struct MangaPanel::Impl::Painter {
    Impl& ui;
    Status status;
    View view{};
    w::Palette c{};
    int px(int dip) const { return ui.px(dip); }
    bool tall() const { return ui.frame.height >= px(480); }
    int pad() const { return px(tall() ? 8 : 6); }
    int gap() const { return px(tall() ? 4 : 2); }
    int row_height() const { return px(tall() ? 32 : 28); }
    int line() const { return std::max(1, px(1)); }
    Rect row(Rect box, int index) const {
        return slice(box, (row_height() + gap()) * index, row_height());
    }

    void fill(Rect rect, Pixel colour) {
        if (!rect.visible()) return;
        rect = w::intersect(rect, ui.frame);
        if (rect.visible()) view.paint.push_back({surface::Op::Fill, rect, colour});
    }
    void outline(Rect rect, Pixel colour) {
        rect = w::intersect(rect, ui.frame);
        if (rect.visible()) view.paint.push_back({surface::Op::Outline, rect, colour});
    }

    void text(Rect slot, gui::View label, Pixel colour, int size = 12) {
        if (label.empty()) return;
        slot = w::intersect(slot, ui.frame);
        for (; size >= 11; --size) {
            const int em = px(size), width = text_width(label, em);
            if (width > slot.width || em > slot.height) continue;
            view.paint.push_back({surface::Op::Text, w::centered(slot, width, em), colour, Text(label)});
            return;
        }
    }

    bool control(B button, Rect rect, bool selected = false) {
        const auto* spec = std::find_if(std::begin(definitions), std::end(definitions),
            [button](const auto& entry) { return entry.button == button; });
        const bool active = status == Status::Ok && (!ui.press || ui.press->button == button) && ui.enabled(button);
        surface::Action action{static_cast<surface::Id>(button), rect, active};
        ui.actions.push_back(action);
        view.controls.push_back({action, spec->label, spec->operation, selected});
        return active;
    }

    void button(B b, Rect rect, gui::View label, bool selected = false) {
        const bool active = control(b, rect, selected);
        const bool primary = b == B::Commit && active;
        const bool pressed = ui.press && ui.press->button == b;
        const bool divided = b == B::Columns || b == B::Rows;
        if (primary || pressed || selected || divided)
            fill(rect, primary ? c.accent : pressed ? c.active : selected ? c.chosen : c.head);
        if (selected) fill(slice(rect, rect.height - px(2), px(2)), c.accent);
        const Pixel ink = !active ? c.dim : primary ? c.edge : selected ? c.accent : c.ink;
        if (divided) {
            const int size = px(14);
            auto icon = w::centered(rect, size, px(16));
            icon.x -= px(15);
            outline(icon, ink);
            if (b == B::Columns) fill(side(icon, size / 2, line()), ink);
            else fill(slice(icon, icon.height / 2, line()), ink);
            rect = side(rect, size + px(4), rect.width - size - px(4));
        }
        text(rect, label, ink, tall() ? 13 : 12);
    }

    void stepper(Rect rect, B less, B more, gui::View value) {
        const int step = px(tall() ? 28 : 25);
        fill(rect, c.menu);
        button(less, side(rect, 0, step), u8"−");
        text(side(rect, step, rect.width - 2 * step), value, c.ink);
        button(more, side(rect, rect.width - step, step), u8"＋");
    }

    panels::Polygon project(const panels::Polygon& source) const {
        const auto paper = ui.paper;
        const auto& page = ui.displayed();
        panels::Polygon result;
        result.reserve(source.size());
        for (auto p : source) result.push_back({
            paper.x + p.x * paper.width / page.width_px,
            paper.y + p.y * paper.height / page.height_px});
        return result;
    }

    // Rasterise each convex ring at pixel centres. Offsetting the half-planes
    // gives a constant internal stroke even on diagonal cuts. Adjacent equal
    // spans collapse into a single fill, including all rectangular panels.
    void polygon(const panels::Polygon& ring, Pixel colour, int margin = 0) {
        if (ring.empty()) return;
        const auto paper = ui.paper;
        // Regular grids are common. Quantise their edges once, independent
        // of the dock height, using the same centre samples as a slanted cut.
        if (ring.size() == 4 && ((ring[0].x == ring[1].x && ring[1].y == ring[2].y &&
                                  ring[2].x == ring[3].x && ring[3].y == ring[0].y) ||
                                 (ring[0].y == ring[1].y && ring[1].x == ring[2].x &&
                                  ring[2].y == ring[3].y && ring[3].x == ring[0].x))) {
            const auto quantise = [](double v) { return int(std::ceil(v - 0.5)); };
            const int x = quantise(std::min(ring[0].x, ring[2].x));
            const int y = quantise(std::min(ring[0].y, ring[2].y));
            const int width = quantise(std::max(ring[0].x, ring[2].x)) - x;
            const int height = quantise(std::max(ring[0].y, ring[2].y)) - y;
            fill(inset({x, y, width, height}, margin), colour);
            return;
        }
        double top = w::bottom(paper), bottom = paper.y;
        for (auto p : ring) {
            top = std::min(top, p.y);
            bottom = std::max(bottom, p.y);
        }
        const int end = std::min(w::bottom(paper), int(std::ceil(bottom - 0.5)));
        Rect run{};
        for (int y = std::max(paper.y, int(std::ceil(top - 0.5))); y < end; ++y) {
            double left = paper.x, right = w::right(paper);
            auto a = ring.back();
            for (auto b : ring) {
                const auto dx = b.x - a.x, dy = b.y - a.y;
                const auto f = dx * (y + 0.5 - a.y) - margin * std::hypot(dx, dy);
                if (dy > 0) right = std::min(right, a.x + f / dy);
                else if (dy < 0) left = std::max(left, a.x + f / dy);
                else if (f < 0 || (f == 0 && dx < 0)) { right = left; break; }
                a = b;
            }
            if (left >= right) continue;
            const int x = int(std::ceil(left - 0.5));
            const int width = int(std::ceil(right - 0.5)) - x;
            if (width <= 0) continue;
            if (run.x == x && run.width == width && w::bottom(run) == y) ++run.height;
            else {
                fill(run, colour);
                run = {x, y, width, 1};
            }
        }
        fill(run, colour);
    }

    void draw_page();
    void draw_guides();
    void header(Rect);
    void tabs(Rect);
    void editor(Rect);
    void checks(Rect);
    void hint(Rect);
};

void MangaPanel::Impl::Painter::draw_page() {
    const auto& page = ui.displayed();
    const auto paper = ui.paper;
    const bool editing = ui.mode == Mode::Edit;
    const bool numbers = editing || (ui.mode == Mode::Reading && !ui.recording);
    const auto selected = ui.displayed_selection();
    if (editing) control(B::Page, paper);
    if (ui.mode == Mode::Reading && ui.recording) control(B::Visit, paper);
    if (ui.mode == Mode::Guides) control(B::Mark, paper);
    fill(paper, c.white);

    for (const auto& d : page.divisions) {
        const bool chosen = editing && selected == Hit{Part::Division, d.id};
        if (d.fill.a || chosen) polygon(project(d.gutter), chosen ? c.accent : colour_on_paper(d.fill));
    }
    std::size_t position{};
    for (const auto& panel : page.panels) {
        ++position;
        const auto ring = project(panel.polygon);
        const bool chosen = (editing && selected == Hit{Part::Panel, panel.id}) ||
                            (ui.recording && ui.reading_cursor == panel.id);
        polygon(ring, chosen ? c.active : c.edge);
        polygon(ring, editing ? c.ink : c.white, chosen ? px(2) : line());
        if (!numbers) continue;
        const auto centre = centroid(ring);
        const auto label = number(position);
        const int size = tall() ? 14 : 12;
        const int width = std::max(px(size + 6), text_width(label, px(size)) + px(6));
        const Rect badge{int(std::round(centre.x)) - width / 2,
                         int(std::round(centre.y)) - px(size + 6) / 2, width, px(size + 6)};
        if (!fits(ring, badge, px(3))) continue;
        if (chosen) fill(badge, c.chosen);
        text(badge, label, chosen ? c.focus : c.rule, size);
    }
    if (editing && selected.part == Part::Division) {
        const auto& d = *find_id(page.divisions, selected.id);
        const auto width = d.cut.gutter_mm * page.page.dpi / 25.4 * paper.width / page.width_px;
        if (width < line()) {
            if (const auto p = handle(page, d)) {
                const int x = paper.x + int(std::round(p->x * paper.width / page.width_px));
                const int y = paper.y + int(std::round(p->y * paper.height / page.height_px));
                const auto grip = w::intersect({x - px(3), y - px(3), px(6), px(6)}, paper);
                fill(grip, c.accent);
                outline(grip, c.chosen);
            }
        }
    }
    if (ui.mode == Mode::Guides) draw_guides();
}

void MangaPanel::Impl::Painter::draw_guides() {
    const auto paper = ui.paper;
    const auto& page = ui.displayed();
    const int dash = px(4);
    if (ui.guide == Guide::Spread) {
        const auto half = spine_half_width(page) * paper.width / page.width_px;
        for (double offset : {-half, half}) {
            const int x = int(std::round(paper.width * 0.5 + offset));
            for (int y = 0; y < paper.height; y += 2 * dash) {
                fill(w::intersect({paper.x + x, paper.y + y, line(), dash}, paper), c.active);
            }
        }
    } else {
        const double span = double(page.width_px) * phone.height_px / phone.width_px;
        const double step = paper.height * span / page.height_px;
        // A very long strip may have many cuts in a single preview pixel.
        const int stride = std::max(1, int(std::ceil(line() * 2 / step)));
        for (int i = stride; i * step < paper.height; i += stride) {
            const int y = int(std::round(i * step));
            for (int x = 0; x < paper.width; x += 2 * dash) {
                fill(w::intersect({paper.x + x, paper.y + y, dash, line()}, paper), c.active);
            }
        }
    }

    std::optional<panels::Rect> box;
    if (ui.press && ui.press->box) box = ui.press->box;
    else if (ui.area) box = ui.area->box_px;
    if (!box) return;
    const auto x = [&](double p) {
        return paper.x + int(std::round(std::clamp(p / page.width_px, 0.0, 1.0) * paper.width));
    };
    const auto y = [&](double p) {
        return paper.y + int(std::round(std::clamp(p / page.height_px, 0.0, 1.0) * paper.height));
    };
    Rect rect{x(box->left), y(box->top), std::max(1, x(box->right) - x(box->left)),
              std::max(1, y(box->bottom) - y(box->top))};
    rect = w::intersect(rect, paper);
    if (!rect.visible()) return;
    outline(rect, c.active);
    const int handle = px(4);
    for (int left : {rect.x, w::right(rect)}) {
        for (int top : {rect.y, w::bottom(rect)})
            fill(w::intersect({left - handle / 2, top - handle / 2, handle, handle}, paper), c.accent);
    }
}

void MangaPanel::Impl::Painter::header(Rect rect) {
    fill(rect, c.head);
    const auto& d = *ui.draft;
    const bool pending = d.pending();
    const int band = pending ? px(143) : px(117);
    auto slot = side(rect, rect.width - pad() - band, band);
    slot = slice(slot, px(2), slot.height - 2 * px(2));
    const auto title = side(rect, pad(), rect.width - 2 * pad() - band);
    text(side(title, 0, px(42)), u8"下書き", c.accent, 13);
    const auto count = number(ui.displayed().panels.size()) + u8"コマ";
    const auto detail = pending ? (ui.comparing ? Text(u8"元") : Text(u8"候補")) : count;
    const auto extra = side(title, px(42), title.width - px(42));
    if (extra.width >= px(120)) {
        text(side(extra, 0, px(50)), detail, c.ink);
        text(side(extra, px(50), extra.width - px(50)), u8"仮 " + number(ui.displayed().page.dpi) + u8" dpi", c.soft);
    } else text(extra, detail, c.soft);
    if (pending) {
        button(B::Compare, side(slot, 0, px(55)), ui.comparing ? u8"候補へ" : u8"変更前", ui.comparing);
        button(B::Cancel, side(slot, px(55), px(42)), u8"破棄");
        button(B::Commit, side(slot, px(98), slot.width - px(98)), u8"反映");
    } else {
        button(B::Undo, side(slot, 0, px(54)), u8"戻す");
        fill({slot.x + px(54), slot.y + px(6), line(), slot.height - px(12)}, c.rule);
        button(B::Redo, side(slot, px(55), slot.width - px(55)), u8"やり直す");
    }
}

void MangaPanel::Impl::Painter::tabs(Rect rect) {
    fill(rect, c.rail);
    const int preview = std::max(px(72), rect.width / 4);
    const auto left = side(rect, 0, rect.width - preview);
    button(B::Edit, cell(left, 0, 3, 0), u8"編集", ui.mode == Mode::Edit);
    button(B::Reading, cell(left, 1, 3, 0), u8"読順", ui.mode == Mode::Reading);
    button(B::Guides, cell(left, 2, 3, 0), u8"ガイド", ui.mode == Mode::Guides);
    button(B::Preview, side(rect, left.width, preview), u8"プレビュー", ui.mode == Mode::Preview);
}

void MangaPanel::Impl::Painter::editor(Rect rect) {
    const auto& d = *ui.draft;
    const auto& page = ui.displayed();
    const auto selected = ui.displayed_selection();
    const auto* div = selected.part == Part::Division ? &*find_id(page.divisions, selected.id) : nullptr;
    const auto gutter = div ? div->cut.gutter_mm : d.gap;
    const auto index = [&](const auto& items) {
        return number(1 + (find_id(items, selected.id) - items.begin()));
    };
    const auto first = row(rect, 0);
    const auto second = row(rect, 1);
    const auto third = row(rect, 2);
    const Text leaf = div ? Text(u8"コマ選択") : u8"コマ " + index(page.panels);
    const Text boundary = div ? u8"区切り " + index(page.divisions) : Text(u8"区切り");
    button(B::NextPanel, cell(first, 0, 3, gap()), leaf, !div);
    button(B::NextDivision, cell(first, 1, 3, gap()), boundary, div);
    const auto direction = !page.order.empty() ? u8"手動順" :
        page.direction == panels::Direction::RightToLeft ? u8"右→左" : u8"左→右";
    button(B::Direction, cell(first, 2, 3, gap()), direction);

    if (div) {
        const bool row_cut = horizontal(div->cut);
        button(B::MoveBack, cell(second, 0, 3, gap()), row_cut ? u8"上へ 1%" : u8"左へ 1%");
        button(B::MoveForward, cell(second, 1, 3, gap()), row_cut ? u8"下へ 1%" : u8"右へ 1%");
        button(B::Merge, cell(second, 2, 3, gap()), u8"結合");
    } else {
        const int width = std::max(px(tall() ? 100 : 94), second.width * 2 / 5);
        const auto cuts = side(second, 0, second.width - width - gap());
        button(B::Rows, cell(cuts, 0, 2, gap()), u8"上下");
        button(B::Columns, cell(cuts, 1, 2, gap()), u8"左右");
        stepper(side(second, second.width - width, width), B::RatioLess, B::RatioMore,
                number(d.percent) + u8"%");
    }
    const int title = px(30);
    const int width = std::max(px(tall() ? 116 : 110), third.width / 2);
    text(side(third, 0, title), u8"間隔", c.soft);
    stepper(side(third, title, width), B::GapLess, B::GapMore, millimetres(gutter));
    const int x = title + width + gap();
    const auto presets = side(third, x, third.width - x);
    button(B::Normal, cell(presets, 0, 2, gap()), u8"標準", gutter == d.normal);
    button(B::Wide, cell(presets, 1, 2, gap()), u8"広め", d.normal > 0 && gutter == 3 * d.normal);
}

void MangaPanel::Impl::Painter::checks(Rect rect) {
    if (ui.mode == Mode::Reading) {
        if (ui.recording) {
            button(B::NextPanel, cell(rect, 0, 2, gap()), u8"次の枠を選ぶ");
            button(B::Reveal, cell(rect, 1, 2, gap()), u8"番号を表示");
        } else {
            button(B::Start, rect, u8"番号を隠して順番を試す");
        }
    } else if (ui.mode == Mode::Guides) {
        const auto upper = row(rect, 0), lower = row(rect, 1);
        const bool spread = ui.guide == Guide::Spread;
        button(B::Spread, cell(upper, 0, 3, gap()), u8"見開き", spread);
        button(B::Vertical, cell(upper, 1, 3, gap()), u8"縦読み", !spread);
        button(B::Clear, cell(upper, 2, 3, gap()), u8"枠を消す");
        const int step = px(52);
        button(B::MarkLeft, side(lower, 0, step), u8"左へ");
        button(B::MarkRight, side(lower, lower.width - step, step), u8"右へ");
        const auto value = spread ? u8"中央 ±" + millimetres(spine_half_width(ui.displayed()) *
            25.4 / ui.displayed().page.dpi) : number(phone.width_px) + u8" × " + number(phone.height_px) + u8" px";
        text(side(lower, step, lower.width - 2 * step), value, c.soft);
    }
}

void MangaPanel::Impl::Painter::hint(Rect rect) {
    fill(rect, c.rail);
    fill(slice(rect, 0, line()), c.rule);
    Text label;
    auto ink = c.soft;
    const auto& page = ui.displayed();
    if (status != Status::Ok || !ui.notice.empty()) {
        label = status != Status::Ok ? failure(status).message : ui.notice;
        ink = c.accent;
    } else if (ui.comparing) {
        label = u8"変更前の下書きを表示中";
    } else if (ui.mode == Mode::Reading) {
        const auto r = ui.reading();
        if (ui.reading_cursor) label = u8"紙面の決定キーで選択枠を記録";
        else if (ui.recording)
            label = u8"読む順にタップ　" + number(r.visited) + u8" / " + number(page.panels.size());
        else if (!ui.visits.empty())
            label = (r.complete ? Text(u8"完了") : Text(u8"途中")) + u8"　順違い " +
                    number(r.out_of_order) + u8"　再訪 " + number(r.revisits);
        else label = u8"番号は現在の読み順です";
    } else if (ui.mode == Mode::Guides) {
        const auto& area = ui.area;
        if (!area) label = u8"注目部分をドラッグで囲む";
        else if (area->clearance == Status::OutsideSafeArea) label = u8"原稿の安全域を確認";
        else if (area->clearance == Status::OutsidePanel) label = u8"コマ枠との重なりを確認";
        else if (area->crosses_spine) label = u8"中央の綴じ目に重なっています";
        else if (area->clearance == Status::OutsideSlice) label = u8"縦読みの画面端にかかっています";
        else label = u8"指定した範囲は枠内です";
        if (area && (area->crosses_spine || area->clearance != Status::Ok)) ink = c.accent;
    } else if (ui.mode == Mode::Preview) {
        label = number(page.width_px) + u8" × " + number(page.height_px) + u8" px　仮 " +
                number(page.page.dpi) + u8" dpi";
    } else if (ui.draft->pending()) {
        label = u8"下書きにのみ反映（保存対象外）";
    } else if (ui.draft->division()) {
        label = u8"区切りをドラッグで移動";
    } else {
        label = u8"なぞって分割　仮 " + number(page.page.dpi) + u8" dpi";
    }
    text(rect, label, ink);
}

View MangaPanel::Impl::render(const Context& context, Rect bounds, int scale) {
    const auto status = bind(context);
    const int next_dpi = scale > 0 ? std::clamp(scale, 48, 768) : 96;
    if (bounds != frame || dpi != next_dpi) abort_press();
    frame = bounds;
    dpi = next_dpi;
    actions.clear();
    presented = {};
    paper = {};
    constexpr auto limit = std::numeric_limits<int>::max();
    if (!frame.visible() || frame.width > 32768 || frame.height > 32768 ||
        std::int64_t(frame.x) + frame.width > limit - 256 ||
        std::int64_t(frame.y) + frame.height > limit - 256 ||
        frame.x < -limit + 256 || frame.y < -limit + 256) return {};

    Painter paint{*this, status};
    paint.fill(frame, paint.c.panel);
    if (!draft || (status != Status::Ok && status != Status::Busy) ||
        frame.width < px(224) || frame.height < px(300)) {
        paint.text(frame, status != Status::Ok ? failure(status).message : Text(u8"表示領域を広げてください"), paint.c.soft);
        return std::move(paint.view);
    }

    const int pad = paint.pad(), gap = paint.gap();
    const int rows = mode == Mode::Edit ? 3 : mode == Mode::Guides ? 2 : mode == Mode::Reading ? 1 : 0;
    const int inspector = rows ? rows * (paint.row_height() + gap) - gap : 0;
    const auto header = slice(frame, 0, px(paint.tall() ? 36 : 32));
    const auto tabs = slice(frame, header.height, paint.row_height());
    const auto footer = slice(inset(frame, pad), frame.height - inspector - 2 * pad, inspector);
    const int info_h = px(paint.tall() ? 26 : 23);
    const Rect info{frame.x, rows ? footer.y - pad - info_h : w::bottom(frame) - info_h, frame.width, info_h};
    const Rect preview{frame.x, w::bottom(tabs), frame.width, info.y - w::bottom(tabs)};
    paper = w::aspect(inset(preview, pad + px(2)), displayed().width_px, displayed().height_px);

    paint.header(header);
    paint.tabs(tabs);
    paint.fill(preview, paint.c.surround);
    paint.draw_page();
    paint.hint(info);
    if (mode == Mode::Edit) paint.editor(footer);
    else paint.checks(footer);
    presented = bound;
    return std::move(paint.view);
}

} // namespace slopigment::studio::dockui::manga
