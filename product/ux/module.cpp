// SPDX-License-Identifier: Apache-2.0
#include "product/ux/module.hpp"

#include <algorithm>
#include <limits>
#include <utility>

namespace slopigment::studio::ux {
namespace {
using Session = integration::Session;
using C = desktop::Control;
using Rect = surface::Rect;
using Text = std::u8string;

Text number(auto n) {
    const auto digits = std::to_string(n);
    return {digits.begin(), digits.end()};
}

int percent(int opacity) { return (opacity * 100 + 32767) / 65535; }
int opacity(int pc) { return (std::clamp(pc, 0, 100) * 65535 + 50) / 100; }
Text amount(int value) {
    const int pc = percent(value);
    if (pc == 0 && value) return u8"<1%";
    if (pc == 100 && value < 65535) return u8">99%";
    return number(pc) + u8"%";
}

constexpr desktop::Glyph eye{0,0x3c,0x42,0x99,0x99,0x42,0x3c,0};
constexpr desktop::Glyph shut{0,0,0x81,0x42,0x3c,0x24,0x42,0};
constexpr desktop::Glyph locked{0x3c,0x42,0x42,0xff,0xe7,0xe7,0xff,0};
constexpr desktop::Glyph unlocked{0x1c,0x22,0x20,0x20,0x7e,0x42,0x7e,0};

struct Theme {
    static constexpr std::uint32_t panel = 0xf5f5f5, rule = 0xd2d2d2, hover = 0xe7e7e7;
    static constexpr std::uint32_t ink = 0x242424, muted = 0x626262;
    static constexpr std::uint32_t accent = 0x1759a6, selection = 0xdeedff;
};

} // namespace

Verdict apply(Session& s, Command c) {
    const auto& doc = s.document();
    const auto status = check_proposal(doc.target(), c.expected, doc.drawing());
    if (status != Verdict::Ready) return status;
    if (c.edit == Edit::Create)
        return !c.layer && !c.value ? s.create_layer(c.expected) : Verdict::Invalid;
    if (!c.layer) return Verdict::Invalid;
    if (c.edit == Edit::Select)
        return !c.value ? s.select_layer(c.expected, c.layer) : Verdict::Invalid;
    if (c.edit != Edit::Visible && c.edit != Edit::Locked && c.edit != Edit::Opacity)
        return Verdict::Invalid;
    if (c.value < 0 || c.value > (c.edit == Edit::Opacity ? 65535 : 1)) return Verdict::Invalid;

    // Session settings act on the selected layer only. Keep the three checked
    // calls on the same writer turn and reserve the revision for restoration.
    const bool other = c.layer != c.expected.layer;
    if (other) {
        // Repeating an absolute setting must not change selection or revision.
        for (std::size_t n = 1; n < doc.layers().layer_count(); ++n) {
            const auto row = doc.layers().layer_at(n);
            if (row.id != c.layer) continue;
            const int old = c.edit == Edit::Locked ? doc.locked(row.id) :
                            c.edit == Edit::Visible ? row.visible : row.opacity;
            if (c.value == old) return Verdict::Ready;
            break;
        }
        if (c.expected.revision > std::numeric_limits<std::uint64_t>::max() - 3)
            return Verdict::Invalid;
        const auto selected = s.select_layer(c.expected, c.layer);
        if (selected != Verdict::Ready) return selected;
    }
    auto restore = [&] { return !other || s.select_layer(doc.target(), c.expected.layer) == Verdict::Ready; };
    Verdict result;
    try {
        if (c.edit == Edit::Visible) result = s.set_visible(doc.target(), c.value != 0);
        else if (c.edit == Edit::Locked) result = s.set_locked(doc.target(), c.value != 0);
        else result = s.set_opacity(doc.target(), c.value);
    } catch (...) {
        restore();
        throw;
    }
    return restore() ? result : Verdict::Invalid;
}

const Item* Workspace::find(Id id) const {
    for (const auto& i : items_) if (i.id == id) return &i;
    return nullptr;
}

Id Workspace::hit_test(int x, int y) const {
    for (const auto& i : items_) if (i.action.bounds.contains(x, y))
        return i.action.enabled ? i.id : Id{};
    return {};
}

void Workspace::add(Id id, Rect r, Text label, Text hint, bool checked, bool enabled,
                    desktop::Glyph glyph) {
    const auto key = static_cast<surface::Id>(items_.size() + 1);
    items_.push_back({id, {key, r, enabled}, std::move(label), std::move(hint), checked, glyph});
}

void Workspace::sync(const Session& s) {
    cancel();
    const auto& ws = s.workspace();
    const auto& stack = s.document().layers();
    const auto t = s.document().target();
    const bool reveal = t.layer != target_.layer || t.document != target_.document
                     || layout_.viewport != ws.layout().viewport;
    if (t.document != target_.document) {
        first_ = 0;
        compact_ = Compact::Inspector;
        focus_ = C::Canvas;
    }
    target_ = t;
    layout_ = ws.layout();
    left_ = ws.left_handed();
    const int unit = (48 * layout_.viewport.dpi + 95) / 96;
    narrow_ = layout_.inspector.width < 3 * unit;
    // selected_ and first_ count from the top, excluding fixed paper.
    const auto count = stack.layer_count() - 1;
    if (selected_ >= count || stack.layer_at(count - selected_).id != t.layer) {
        selected_ = 0;
        while (stack.layer_at(count - selected_).id != t.layer) ++selected_;
    }
    current_ = stack.layer_at(count - selected_);
    items_.clear();
    paper_label_ = hint_box_ = {};
    progress_.clear();
    auto control = [&](C c, Text label = {}, Rect box = {}, Text hint = {}) {
        const auto info = ws.item(c);
        if (!info) return;
        if (!box.visible()) box = layout_.bounds(c);
        if (label.empty() || (box.width >= 7 * layout_.text_px &&
            (info->role == desktop::Role::Tool || c == C::Size || c == C::Undo || c == C::Redo)))
            label = info->name;
        if (hint.empty()) hint = info->name;
        if (!info->enabled()) hint = info->unavailable;
        if (info->unread) label += u8" *";
        add(c, box, std::move(label), std::move(hint), info->checked || info->expanded,
            info->focusable(), info->glyph);
    };

    control(C::Canvas);
    control(C::Brush, u8"筆 B", {}, u8"ブラシ  B");
    control(C::Eraser, u8"消す", {}, u8"消しゴム  E");
    control(C::Hand, u8"移動", {}, u8"手のひら  Space");
    control(C::Picker, u8"採色", {}, u8"スポイト  Alt");
    control(C::Size, u8"太さ");
    control(C::Undo, u8"戻す");
    control(C::Redo, u8"進む");
    control(C::Panels, layout_.inspector.visible() ? u8"畳む" : u8"展開");
    if (const auto* tool = find(ws.tool())) tool_hint_ = tool->hint;
    else tool_hint_ = ws.item(C::Canvas)->detail;
    if (s.document().locked(t.layer)) tool_hint_ = u8"層 " + number(t.layer) + u8" はロック中";
    else if (!current_.visible) tool_hint_ = u8"層 " + number(t.layer) + u8" は非表示";
    else if (!current_.opacity) tool_hint_ = u8"不透明度が 0%";
    const auto last = layout_.bounds(C::Panels);
    const int y = last.y + last.height;
    if (last.visible() && layout_.tools.height - y >= unit)
        hint_box_ = {last.x, y, last.width, unit};

    const Rect panel = layout_.inspector;
    if (panel.visible()) {
        // A tall single column still fits a permanent list below four controls.
        const bool stacked = narrow_ && panel.height >= 10 * unit && compact_ != Compact::Properties;
        if (!narrow_ || stacked || compact_ == Compact::Inspector) {
            auto cell = [&](int col, int row) -> Rect {
                if (stacked) return {panel.x, (2 * row + col) * unit, panel.width, unit};
                if (narrow_) return {}; // use desktop's one-column bounds
                const int w = panel.width / 2;
                return {panel.x + (left_ ? panel.width - col * w - w : col * w), row * unit, w, unit};
            };
            control(C::Color, u8"色", cell(0, 0));
            control(C::Navigator, u8"ナビ", cell(1, 0));
            if (narrow_ && !stacked) control(C::Layers, u8"層" + number(t.layer));
            control(C::LeftHand, left_ ? u8"左手" : u8"右手", cell(0, 1));
            control(C::Assistant, layout_.assistant.visible() ? u8"AI −" : u8"AI +", cell(1, 1));
        }
        if (!narrow_ || stacked || compact_ != Compact::Inspector) layers(s, unit, reveal, stacked);
    }
    if (const auto info = ws.item(C::Progress)) {
        const auto ai = layout_.assistant;
        control(C::Prompt, u8"依頼を入力", {ai.x, unit, ai.width, unit});
        control(C::Results, u8"結果を確認", {ai.x, 2 * unit, ai.width, unit});
        if (!find(C::Assistant)) control(C::Assistant, u8"AI を閉じる", {ai.x, 3 * unit, ai.width, unit});
        progress_ = info->detail;
        if (info->percent) progress_ += u8" " + number(*info->percent) + u8"%";
    }
    if (ws.drawing()) {
        for (auto& i : items_) i.action.enabled = i.id == C::Canvas;
        focus_ = C::Canvas;
    }
    if (const auto* i = find(focus_); i && !i->action.enabled) {
        if (focus_.part == Part::Less || focus_.part == Part::More) focus_ = {Part::Opacity, t.layer};
        if (focus_.part == Part::PageDown) focus_ = {Part::Select, stack.layer_at(1).id};
        if (focus_.part == Part::PageUp) focus_ = {Part::Select, stack.layer_at(count).id};
    }
    if (const auto* i = find(focus_); !i || !i->action.enabled) focus_ = C::Canvas;
}

void Workspace::layers(const Session& s, int unit, bool reveal, bool stacked) {
    const auto& doc = s.document();
    const auto& stack = doc.layers();
    const auto count = stack.layer_count() - 1;
    const auto p = layout_.inspector;
    const auto layer = current_.id;
    const int offset = stacked ? 3 : 0; // row 1 follows the four stacked controls
    const int rows = (p.height - unit / 2) / unit - offset;
    paper_label_ = {p.x, p.height - unit / 2, p.width, unit / 2};
    auto box = [&](int row, int col = 0) {
        // col 0 spans the panel, 1..3 are the two ends and a flexible centre.
        const int w = col == 0 ? p.width : col == 2 ? p.width - 2 * unit : unit;
        const int x = col == 2 ? unit : col == 3 ? p.width - unit : 0;
        return Rect{p.x + (left_ ? p.width - x - w : x), (row + offset) * unit, w, unit};
    };
    auto switches = [&](int row, LayerInfo l) {
        const bool lock = doc.locked(l.id);
        const auto name = u8"層" + number(l.id);
        add({Part::Eye, l.id}, box(row, narrow_ ? 0 : 1), l.visible ? u8"表示" : u8"非表示",
            name + (l.visible ? u8" を隠す" : u8" を表示"), l.visible, true, l.visible ? eye : shut);
        add({Part::Lock, l.id}, narrow_ ? box(row + 1) : box(row, 3), lock ? u8"固定" : u8"未固定",
            name + (lock ? u8" の固定を解除" : u8" をロック"), lock, true, lock ? locked : unlocked);
    };
    if (narrow_ && !stacked) add(Part::Back, box(0), u8"戻る", u8"前の欄に戻る");
    if (!narrow_ || compact_ == Compact::Properties) {
        if (narrow_) switches(1, current_);
        const auto name = u8"層 " + number(layer);
        add({Part::Less, layer}, box(3, narrow_ ? 0 : 1), u8"−", name + u8" を薄く", false,
            current_.opacity != 0);
        add({Part::Opacity, layer}, narrow_ ? box(4) : box(3, 2), amount(current_.opacity),
            name + u8" の不透明度");
        add({Part::More, layer}, narrow_ ? box(5) : box(3, 3), u8"＋", name + u8" を濃く", false,
            current_.opacity != 65535);
        if (narrow_) return;
    }
    capacity_ = static_cast<std::size_t>(rows - (narrow_ ? 5 : 4));
    // A short last page must round-trip to the same rows on PageUp.
    first_ = reveal ? selected_ : std::min(first_, count - 1);
    first_ -= first_ % capacity_;
    add(Part::PageUp, box(2, narrow_ ? 0 : 1), u8"▲", u8"上の層へ", false, first_ != 0);
    const auto create = narrow_ ? box(1) : box(2, 2);
    add(Part::Create, create, create.width >= 5 * layout_.text_px ? u8"層を追加" : u8"＋層",
        u8"透明な層を追加");
    add(Part::PageDown, narrow_ ? box(rows - 2) : box(2, 3), u8"▼", u8"下の層へ",
        false, first_ + capacity_ < count);
    for (std::size_t i = 0; i < capacity_ && first_ + i < count; ++i) {
        const auto l = stack.layer_at(count - first_ - i);
        const int row = (narrow_ ? 3 : 4) + static_cast<int>(i);
        const auto name = u8"層" + number(l.id);
        Text hint = name + u8" " + amount(l.opacity);
        if (!l.visible) hint += u8" 非表示";
        if (doc.locked(l.id)) hint += u8" 固定";
        add({Part::Select, l.id}, box(row, narrow_ ? 0 : 2), name, std::move(hint), l.id == layer);
        items_.back().detail = amount(l.opacity);
        if (!narrow_) switches(row, l);
    }
    if (narrow_) add({Part::Details, layer}, box(rows - 1), u8"設定", u8"層 " + number(layer) + u8" の設定");
}

int Workspace::slider(int x) const {
    const auto r = find(pressed_)->action.bounds;
    const int last = r.width - 1;
    auto offset = std::clamp<std::int64_t>(std::int64_t{x} - r.x, 0, last);
    if (left_ && !narrow_) offset = last - offset; // maximum faces the + button
    return opacity(static_cast<int>((offset * 100 + last / 2) / last));
}

void Workspace::cancel() {
    pointer_.reset();
    preview_.reset();
    pressed_ = hover_ = {};
}

std::u8string_view Workspace::hint() const {
    if (preview_) return pointer_ ? u8"離して確定" : u8"±1%  Enter で確定";
    const auto id = hover_ == Id{} ? focus_ : hover_;
    if (const auto* i = find(id); i && id != C::Canvas) return i->hint;
    return tool_hint_;
}

void Workspace::step(bool back) {
    const auto n = items_.size();
    auto i = static_cast<std::size_t>(find(focus_) - items_.data());
    do {
        i = back ? (i ? i - 1 : n - 1) : (i + 1) % n;
    } while (!items_[i].action.enabled);
    focus_ = items_[i].id;
    hover_ = {};
}

Result Workspace::invoke(Session& s, Id id) {
    const auto* item = find(id);
    if (!item || !item->action.enabled) return {{true}, {}, Verdict::Invalid};
    Result result{{true, item->action.id}, id};
    focus_ = id;
    const auto edit = [&](Edit op, int value = 0) {
        result.verdict = apply(s, {op, target_, id.layer, value});
    };
    switch (id.part) {
    case Part::Desktop:
        result.request = s.activate(id.control);
        if (result.request == desktop::Action::ChooseLayer) {
            compact_ = Compact::List;
            first_ = selected_;
            focus_ = {Part::Select, target_.layer};
            result.request = desktop::Action::Handled;
        } else if (result.request == desktop::Action::Ignored) result.verdict = Verdict::Invalid;
        else focus_ = s.workspace().focus();
        break;
    case Part::Create: edit(Edit::Create); break;
    case Part::Select: edit(Edit::Select); break;
    case Part::Eye: edit(Edit::Visible, !item->checked); break;
    case Part::Lock: edit(Edit::Locked, !item->checked); break;
    case Part::Less: case Part::More:
        edit(Edit::Opacity, opacity(percent(current_.opacity) + (id.part == Part::Less ? -5 : 5)));
        break;
    case Part::Opacity:
        if (!preview_) {
            preview_ = current_.opacity;
            return {{true}}; // keyboard adjustment, no document change yet
        }
        edit(Edit::Opacity, *preview_);
        break;
    case Part::PageUp: first_ -= std::min(first_, capacity_); break;
    case Part::PageDown: first_ += capacity_; break;
    case Part::Details:
        compact_ = Compact::Properties;
        focus_ = {Part::Opacity, id.layer};
        break;
    case Part::Back:
        if (compact_ == Compact::Properties) {
            compact_ = Compact::List;
            focus_ = {Part::Details, target_.layer};
        } else {
            compact_ = Compact::Inspector;
            focus_ = C::Layers;
        }
        break;
    }
    sync(s);
    return result;
}

Result Workspace::activate(Session& s, Id id) {
    if (captured() || s.workspace().drawing()) return {{true}, {}, Verdict::Busy};
    if (target_ != s.document().target() || layout_ != s.workspace().layout()) {
        sync(s);
        return {{true}, {}, Verdict::Stale};
    }
    if (preview_ && id != focus_) cancel();
    return invoke(s, id);
}

Result Workspace::route(Session& s, surface::Input e) {
    using E = surface::Event;
    const auto& ws = s.workspace();
    const bool packet = e.kind == E::Down || e.kind == E::Move || e.kind == E::Up || e.kind == E::Cancel;
    if (ws.drawing()) {
        cancel();
        focus_ = C::Canvas;
        // Let the ink owner finish even over a panel. Competing pointers and
        // keyboard actions cannot take the stroke or operate panel controls.
        if (packet && e.kind != E::Down && ws.owner() == e.pointer) return {};
        return {{true}, {}, Verdict::Busy};
    }
    if (target_ != s.document().target() || layout_ != ws.layout()) {
        sync(s);
        return {{true}, {}, Verdict::Stale};
    }
    if (e.kind == E::Escape) {
        if (pointer_ || preview_) cancel();
        else if (layout_.assistant.visible() &&
                 (focus_ == C::Prompt || focus_ == C::Results || focus_ == C::Assistant))
            return invoke(s, C::Assistant);
        else if (find(Part::Back)) return invoke(s, Part::Back);
        else {
            s.key(desktop::Key::Escape);
            focus_ = C::Canvas;
            sync(s);
        }
        return {{true}};
    }
    if (pointer_) {
        if (!packet || *pointer_ != e.pointer) return {{true}, {}, Verdict::Busy};
        if (e.kind == E::Cancel) cancel();
        else if (e.kind == E::Move && preview_) preview_ = slider(e.x);
        else if (e.kind == E::Up) {
            const auto id = pressed_;
            pointer_.reset();
            if (id != Id{} && hit_test(e.x, e.y) == id) {
                if (preview_) preview_ = slider(e.x);
                return invoke(s, id);
            }
            cancel();
        }
        return {{true}};
    }
    if (!packet) {
        if (e.kind == E::Activate) return invoke(s, focus_);
        if (e.kind == E::Next || e.kind == E::Previous) {
            const bool back = e.kind == E::Previous;
            if (preview_) preview_ = opacity(percent(*preview_) + (back ? -1 : 1));
            else step(back);
        }
        return {{true}};
    }
    const bool paper = canvas().contains(e.x, e.y);
    if (e.kind == E::Cancel) cancel();
    if (e.kind == E::Move) {
        hover_ = {};
        for (const auto& i : items_) if (i.action.bounds.contains(e.x, e.y)) {
            hover_ = i.id; // also explain why a disabled item is unavailable
            break;
        }
    }
    if (e.kind == E::Down) {
        cancel();
        if (paper) focus_ = C::Canvas;
        else if (e.x >= 0 && e.y >= 0 && e.x < layout_.viewport.width && e.y < layout_.viewport.height) {
            pointer_ = e.pointer; // includes disabled items and panel gaps
            pressed_ = hit_test(e.x, e.y);
            if (pressed_ != Id{}) focus_ = pressed_;
            if (pressed_.part == Part::Opacity) preview_ = slider(e.x);
        }
    }
    return {{!paper}};
}

surface::List Workspace::draw() const {
    using P = Theme;
    using Op = surface::Op;
    surface::List out;
    if (items_.size() == 1) return out;
    out.reserve(items_.size() * 16);
    auto fill = [&](Rect r, std::uint32_t color) {
        if (r.visible()) out.push_back({Op::Fill, r, color});
    };
    auto text = [&](Rect r, std::u8string_view str, std::uint32_t color = P::ink) {
        if (r.visible() && !str.empty()) out.push_back({Op::Text, r, color, Text(str)});
    };
    const int pad = layout_.focus_px;
    const int unit = (48 * layout_.viewport.dpi + 95) / 96;
    for (auto r : {layout_.tools, layout_.inspector, layout_.assistant}) fill(r, P::panel);
    text(paper_label_, narrow_ ? u8"白紙" : u8"白紙  固定", P::muted);
    text(hint_box_, hint(), P::muted);
    if (const auto a = layout_.assistant; a.visible()) text({a.x, 0, a.width, unit}, progress_);
    if (focus_ == C::Canvas && layout_.tools.visible()) {
        const auto r = layout_.tools;
        fill({left_ ? r.x : r.width - pad, 0, pad, r.height}, P::ink);
    }
    for (const auto& i : items_) {
        if (i.id == C::Canvas) continue;
        const auto r = i.action.bounds;
        const auto part = i.id.part;
        const bool row = part == Part::Select || part == Part::Eye || part == Part::Lock;
        const bool tool = i.id.control >= C::Brush && i.id.control <= C::Picker;
        const bool active = i.checked && (part == Part::Select || tool);
        const auto color = !i.action.enabled ? P::muted : active ? P::accent : P::ink;
        Rect face{r.x + pad, r.y + pad, r.width - 2 * pad, r.height - 2 * pad};
        // Keep resting controls on one continuous surface. Only the active
        // layer and tool have a persistent background and an underline.
        if (i.id == C::Undo || i.id == C::Panels)
            fill({r.x, r.y - pad, r.width, 1}, P::rule);
        if (!narrow_ && part == Part::PageUp)
            fill({layout_.inspector.x + pad, r.y, layout_.inspector.width - 2 * pad, 1}, P::rule);
        if ((row && !narrow_ && i.id.layer == target_.layer) || active) fill(r, P::selection);
        if (i.id == pressed_ || (i.id == hover_ && i.action.enabled)) fill(face, P::hover);
        if (i.id == focus_) out.push_back({Op::Outline, r, P::ink});
        if (active) fill({face.x, face.y + face.height - pad, face.width, pad}, color);
        if (!i.action.enabled) fill({face.x, face.y, 3 * pad, pad}, color);

        if (i.id.part == Part::Opacity || i.id.part == Part::Select) {
            const bool track = i.id.part == Part::Opacity;
            const int value = preview_.value_or(current_.opacity);
            if (track) {
                const int bar = static_cast<int>(std::int64_t{face.width} * value / 65535);
                if (preview_) out.push_back({Op::Outline, face, color});
                const int x = left_ && !narrow_ ? face.x + face.width - bar : face.x;
                fill({x, face.y + face.height - 2 * pad, bar, 2 * pad}, color);
            }
            face.height -= track ? 2 * pad : pad;
            text({face.x, face.y, face.width, face.height / 2}, u8"層" + number(i.id.layer));
            text({face.x, face.y + face.height / 2, face.width, face.height / 2},
                 track ? amount(value) : i.detail);
            continue;
        }
        if (i.glyph != desktop::Glyph{}) {
            // Reuse the desktop pixel symbols. Mirror positions, never glyphs.
            const int dot = std::min(pad, (face.height - layout_.text_px - pad) / 8);
            const bool inline_icon = r.width >= 7 * layout_.text_px;
            const int ox = face.x + (inline_icon ? 3 * pad : (face.width - dot * 8) / 2);
            const int oy = face.y + (inline_icon ? (face.height - dot * 8) / 2 : pad);
            for (int y = 0; y < 8; ++y) {
                const auto bits = i.glyph[static_cast<std::size_t>(y)];
                for (int x = 0; x < 8;) {
                    if (!(bits & (128 >> x))) { ++x; continue; }
                    const int start = x++;
                    while (x < 8 && (bits & (128 >> x))) ++x;
                    fill({ox + start * dot, oy + y * dot, (x - start) * dot, dot}, color);
                }
            }
            if (inline_icon) {
                face.x += 6 * pad + dot * 8;
                face.width -= 6 * pad + dot * 8;
            } else {
                face.y += pad + dot * 8;
                face.height -= pad + dot * 8;
            }
        }
        text(face, i.label, color);
    }
    return out;
}
} // namespace slopigment::studio::ux
