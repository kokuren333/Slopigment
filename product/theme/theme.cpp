// SPDX-License-Identifier: Apache-2.0
#include "product/theme/theme.hpp"
#include <algorithm>
#include <climits>
#include <string>
#include <utility>

namespace slopigment::studio::theme {
namespace {
using surface::List;
using surface::Op;
using surface::Rect;
using desktop::Control;
using desktop::Role;

bool valid(Rect r) {
    return r.visible() && r.x <= INT_MAX - r.width && r.y <= INT_MAX - r.height;
}

bool fits(const CyberSprite& style, std::u8string_view text, int em, int room) {
    if (text.empty() || em <= 0 || room <= 0) return false;
    if (text.find_first_of(u8"\r\n\0", 0, 3) != text.npos) return false;
    if (style.measure) {
        const int width = style.measure(text, em);
        return width > 0 && width <= room;
    }
    // One em per UTF-8 scalar, with a narrower cell for decimal layer IDs.
    for (const auto c : text) {
        if ((c & 0xc0) == 0x80) continue;
        room -= c >= u8'0' && c <= u8'9' ? em - em / 3 : em;
        if (room < 0) return false;
    }
    return true;
}

// Take ownership before growing out: the caller's label may refer to a previous Draw.
struct Caption { std::u8string first, second; };

Caption caption(const CyberSprite& style, const desktop::Item& item, LayerId layer,
                int em, int width, int height) {
    if (height < em || width <= 0) return {};
    const auto fits_line = [&](std::u8string_view text) { return fits(style, text, em, width); };
    if (!layer) {
        const auto text = item.role == Role::Status ? item.state() : item.name;
        return fits_line(text) ? Caption{std::u8string(text), {}} : Caption{};
    }
    const auto digits = std::to_string(layer);
    std::u8string id(digits.begin(), digits.end());
    auto name = u8"層 " + id;
    if (!fits_line(name)) {
        if (!fits_line(id)) {
            // Never show only a prefix of a layer ID.
            if (2 * em > height) return {};
            const auto mid = (id.size() + 1) / 2;
            auto lower = id.substr(mid);
            id.resize(mid);
            if (!fits_line(id) || !fits_line(lower)) return {};
            return {std::move(id), std::move(lower)};
        }
        name = std::move(id);
    }
    const bool detail = 2 * em <= height && fits_line(item.detail);
    return {std::move(name), detail ? std::u8string(item.detail) : std::u8string{}};
}

void stamp(List& out, int x, int y, int dot, const desktop::Glyph& mask, std::uint32_t rgb) {
    for (auto row : mask) {
        // One rectangle per horizontal run, independent of monitor scale.
        for (int i = 0; i < 8;) {
            if (!(row & (128 >> i))) { ++i; continue; }
            const int start = i++;
            while (i < 8 && (row & (128 >> i))) ++i;
            out.push_back({Op::Fill, {x + start * dot, y, (i - start) * dot, dot}, rgb});
        }
        y += dot;
    }
}

bool tile(List& out, const CyberSprite& style, const desktop::Layout& l,
          Rect r, const desktop::Item& item, LayerId layer = 0) {
    const int em = l.text_px, f = l.focus_px, frame = std::max(2, f);
    // Workspace::arrange supports up to 768 DPI (8x).
    if (!valid(r) || f < 1 || f > 16 || em < 1 || em > 128 || l.dot_px < 1 || l.dot_px > 24) return false;
    const int side = std::min(r.width, r.height);
    const int dot = std::min(l.dot_px, (side - 2 * (frame + 2)) / 8);
    if (dot < 1) return false;
    const int pad = std::min(frame + 5 * f, (side - 8 * dot) / 2);
    const int gap = pad - frame, line = std::min(f, gap / 2);
    const int mark = std::min(4 * line, gap);
    const bool icon = item.glyph != desktop::Glyph{};
    const int offset = icon ? 8 * dot + 3 * f : 0;
    const int room = r.width - 2 * pad - offset;
    const int inset = frame + (item.checked || item.percent ? gap / 2 + line : 1);
    auto text = caption(style, item, layer, em, room, r.height - 2 * inset);
    const bool named = !text.first.empty();
    if (!named && !icon) return false;

    const auto c = style.colors();
    const auto ink = item.enabled() ? c.ink : c.muted;
    const auto face = !item.enabled() ? c.disabled : item.checked || item.expanded ? c.selected : c.face;
    out.push_back({Op::Fill, r, face});
    const int border = item.focused ? frame : (f + 1) / 2;
    for (int i = 0; i < border; ++i)
        out.push_back({Op::Outline, {r.x + i, r.y + i, r.width - 2*i, r.height - 2*i},
                       item.focused ? c.ink : c.edge});

    const int gx = r.x + (named ? pad : (r.width - 8 * dot) / 2);
    if (icon) stamp(out, gx, r.y + (r.height - 8 * dot) / 2, dot, item.glyph, ink);
    if (named) {
        const bool detail = !text.second.empty();
        Rect box{r.x + pad + offset, r.y + (r.height - (detail ? 2 : 1) * em) / 2, room, em};
        out.push_back({Op::Text, box, ink, std::move(text.first)});
        if (detail) {
            box.y += em;
            out.push_back({Op::Text, box, ink, std::move(text.second)});
        }
    }

    // Keep the state marks out of the glyph, label and keyboard focus ring.
    const int x = r.x + r.width - pad + (gap - mark) / 2;
    const int top = r.y + frame + (gap - mark) / 2;
    const int bottom = r.y + r.height - frame;
    const int bar = bottom - gap / 2 - line;
    const auto fill = [&](Rect b) { out.push_back({Op::Fill, b, ink}); };
    if (item.focused) {
        fill({r.x + frame, r.y + frame, mark, line});
        fill({r.x + frame, bottom - line, mark, line});
    }
    if (item.checked) fill({r.x + pad, bar, r.width - 2 * pad, line});
    if (layer && !named)
        for (int i : {-2, 0, 2}) fill({gx + 4 * dot + i * line, bar, line, line});
    if (item.unread) fill({x, top, mark, mark});
    if (item.role == Role::Disclosure) {
        const int y = r.y + (r.height - mark) / 2;
        fill({x, y + (mark - line) / 2, mark, line});
        if (!item.expanded) fill({x + (mark - line) / 2, y, line, mark});
    }
    if (!item.enabled()) {
        for (int i = 0; i <= mark - line; i += line)
            fill({x + i, bottom - line - i, line, line});
    }
    if (item.percent) {
        const int length = r.width - 2 * pad - 2 * line;
        const int start = r.x + pad;
        fill({start, bar, line, 2 * line});
        fill({start + line + length, bar, line, 2 * line});
        if (*item.percent > 0)
            fill({start + line, bar, std::max(1, length * *item.percent / 100), line});
    }
    return true;
}
} // namespace

Colors CyberSprite::colors() const {
    using P = desktop::Palette;
    if (contrast == Contrast::High)
        return {P::panel, P::paper, 0x9af3ff, 0xe4edf2, 0, 0, 0x213843};
    return {P::panel, P::paper, P::cyan, 0xe4edf2, 0x376e80, P::ink, 0x405b66};
}

void CyberSprite::panel(List& out, Rect r) const {
    if (valid(r)) out.push_back({Op::Fill, r, colors().panel});
}

bool CyberSprite::label(List& out, const desktop::Layout& l, Rect r,
                        std::u8string_view text, bool enabled) const {
    if (!valid(r) || l.text_px > r.height || !fits(*this, text, l.text_px, r.width)) return false;
    r.y += (r.height - l.text_px) / 2;
    r.height = l.text_px;
    out.push_back({Op::Text, r, enabled ? colors().ink : colors().muted, std::u8string(text)});
    return true;
}

bool CyberSprite::button(List& out, const desktop::Layout& l, surface::Action a, surface::Id focus,
                         std::u8string_view text, desktop::Glyph glyph, bool selected) const {
    return a.id && tile(out, *this, l, a.bounds, {Role::Button, text, glyph, a.id == focus,
                        selected, false, false, a.enabled ? u8"" : u8"無効"});
}

void CyberSprite::workspace(List& out, const desktop::Workspace& ws, bool show_focus) const {
    const auto& l = ws.layout();
    for (auto r : {l.tools, l.inspector, l.assistant}) panel(out, r);
    if (show_focus && ws.focus() == Control::Canvas) {
        const auto r = l.canvas();
        if (r.x) out.push_back({Op::Fill, {r.x - l.focus_px, 0, l.focus_px, r.height}, colors().ink});
        if (r.x + r.width < l.viewport.width)
            out.push_back({Op::Fill, {r.x + r.width, 0, l.focus_px, r.height}, colors().ink});
    }
    for (std::size_t i = 1; i < desktop::control_count; ++i) {
        const auto key = static_cast<Control>(i);
        if (auto item = ws.item(key)) {
            if (!show_focus) item->focused = false;
            tile(out, *this, l, l.bounds(key), *item, key == Control::Layers ? ws.target().layer : 0);
        }
    }
}

} // namespace slopigment::studio::theme
