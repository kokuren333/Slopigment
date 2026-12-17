// SPDX-License-Identifier: Apache-2.0
#include "product/gui/draw.hpp"

namespace slopigment::studio::gui {
bool App::text(View s) {
    if (!editing() || press_ || composing() || s.empty()) return false;
    const bool ok = ai_->insert(bytes(s));
    refresh_ai();
    return ok;
}

bool App::preedit(View s) {
    if (!editing() || press_ || !ai_->preedit(bytes(s))) return false;
    refresh_ai();
    return true;
}

bool App::commit(View s) {
    if (!composing()) return false;
    const bool ok = ai_->commit(bytes(s));
    if (!ok) (void)ai_->cancel_composition();
    refresh_ai();
    return ok;
}

void App::end_composition() {
    if (composing() && ai_->cancel_composition()) refresh_ai();
}

void App::ai_key(Keys k) {
    using E = surface::Event;
    using A = aw::Command;
    if (k.key == Key::Escape) {
        if (!k.repeat) update_ai(ai_->route({E::Escape}));
        return;
    }
    if (composing() || (k.ctrl && !editing())) return;
    if (k.key == Key::F8 && !k.repeat && (mcp_ || services_.discover || services_.offers || services_.models) &&
        ai_->page() == aw::Page::Draft && !ai_->selecting()) {
        load_catalog();
        refresh_ai();
        return;
    }
    if (k.key == Key::PageUp || k.key == Key::PageDown) {
        if (editing()) {
            const std::size_t pos = k.key == Key::PageUp ? 0 : input_text().size();
            (void)ai_->select(k.shift ? selection().anchor : pos,pos);
            refresh_ai();
        } else update_ai(ai_->invoke(k.key == Key::PageUp ? A::Earlier : A::Later,ai_->id()));
        return;
    }
    if (editing() && k.key != Key::Tab) { edit_key(k); return; }
    if (k.key == Key::Enter || k.key == Key::Space) {
        if (!k.repeat) update_ai(ai_->route({E::Activate}));
        return;
    }
    const bool prev = k.key == Key::Left || k.key == Key::Up || (k.key == Key::Tab && k.shift);
    if (prev || k.key == Key::Tab || k.key == Key::Right || k.key == Key::Down)
        update_ai(ai_->route({prev ? E::Previous : E::Next}));
}

void App::edit_key(Keys k) {
    using M = aiprompt::Move;
    const auto [a,b] = selection();
    if (k.ctrl) {
        if (k.key == Key::Enter && !k.repeat) {
            update_ai(ai_->invoke(aw::Command::Check,ai_->id()));
            return;
        }
        if (k.key == Key::A) (void)ai_->select(0,input_text().size());
        else if (k.key == Key::C || k.key == Key::X) {
            const auto range = input_text().substr(std::min(a,b),std::max(a,b)-std::min(a,b));
            if (range.empty()) return;
            if (!services_.copy || !services_.copy(utf8(range))) {
                notify(u8"コピーできませんでした");
                return;
            }
            if (k.key == Key::X) (void)ai_->erase(false);
        } else if (k.key == Key::V && services_.paste) {
            if (const auto s = services_.paste(); !s.empty()) text(s);
            else notify(u8"貼り付けられる文字がありません");
            return;
        } else return;
    } else {
        switch (k.key) {
        case Key::Enter: text(u8"\n"); return;
        case Key::Back: (void)ai_->erase(true); break;
        case Key::Delete: (void)ai_->erase(false); break;
        case Key::Left: (void)ai_->move(M::Left,k.shift); break;
        case Key::Right: (void)ai_->move(M::Right,k.shift); break;
        case Key::Home: (void)ai_->move(M::Home,k.shift); break;
        case Key::End: (void)ai_->move(M::End,k.shift); break;
        case Key::Up: case Key::Down: {
            // Reuse the panel's measured hit test on adjacent visible rows,
            // including soft wraps. No second editor or UTF-8 boundary table.
            const bool up = k.key == Key::Up;
            const auto field = bounds(Field);
            Rect row{};
            for (const auto& d : ai_commands_) {
                auto r = d.bounds;
                if (d.op != surface::Op::Text || !field.contains(r.x,r.y)) continue;
                if (up && r.y < caret_.y) row = r;
                if (!up && r.y > caret_.y) { row = r; break; }
            }
            if (row.visible()) {
                for (auto edge : {surface::Event::Down,surface::Event::Up})
                    (void)ai_->route({edge,caret_.x,row.y,0});
                if (k.shift) (void)ai_->select(a,selection().caret);
            } else (void)ai_->move(up ? M::Up : M::Down,k.shift);
            break;
        }
        default: return;
        }
    }
    refresh_ai();
}

int App::measure(View s) const {
    if (services_.measure) {
        const auto width = services_.measure(s,layout_.font);
        if (width > 0) return std::min(width,32768);
    }
    int advance = 0;
    for (const auto c : s)
        if (c < 128 || c >= 192) advance += c < 128 ? (layout_.font+1)/2 : layout_.font;
    return advance;
}

std::vector<App::LineInfo> App::wrap(View text, int width) {
    // Use the existing editor's movement boundaries for kana marks, joined
    // emoji and supplementary characters. Offsets remain normalized UTF-8.
    aiprompt::PromptEditor cursor;
    if (!cursor.set_text(bytes(text))) return {};
    (void)cursor.select(0,0);
    const auto value = cursor.text();
    std::vector<LineInfo> out(1);
    for (std::size_t i=0; i<value.size();) {
        (void)cursor.move(aiprompt::Move::Right);
        const auto next = cursor.selection().caret;
        const auto glyph = utf8(value.substr(i,next-i));
        if (glyph == u8"\n") out.emplace_back();
        else {
            auto& line = out.back();
            auto end = measure(line.text+glyph);
            if (end > width && !line.text.empty()) {
                out.emplace_back();
                end = measure(glyph);
            }
            out.back().text += glyph;
            out.back().width = std::min(end,width);
        }
        i = next;
    }
    return out;
}

} // namespace slopigment::studio::gui
