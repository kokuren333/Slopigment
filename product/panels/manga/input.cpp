// SPDX-License-Identifier: Apache-2.0
#include "detail.hpp"

namespace slopigment::studio::dockui::manga {
namespace {
using B = Button;
using E = surface::Event;

panels::Rect extents(const panels::Polygon& polygon) {
    auto [x, y] = polygon.front();
    panels::Rect result{x, y, x, y};
    for (auto p : polygon) {
        result.left = std::min(result.left, p.x);
        result.right = std::max(result.right, p.x);
        result.top = std::min(result.top, p.y);
        result.bottom = std::max(result.bottom, p.y);
    }
    return result;
}

template<class Items>
PanelId next_id(const Items& items, PanelId id) {
    auto it = find_id(items, id);
    if (it == items.end() || ++it == items.end()) it = items.begin();
    return it->id;
}

panels::Cut shifted(panels::Cut cut, double step) {
    if (horizontal(cut)) {
        cut.a.y += step;
        cut.b.y += step;
    } else {
        cut.a.x += step;
        cut.b.x += step;
    }
    return cut;
}

panels::Rect marker(Point centre, const panels::Layout& page) {
    const auto w = page.width_px * 0.06;
    const auto h = std::min(w, page.height_px * 0.06);
    return {centre.x - w, centre.y - h, centre.x + w, centre.y + h};
}

bool valid_origin(Origin origin) {
    return origin == Origin::Human || origin == Origin::Assistant || origin == Origin::Automation;
}
} // namespace

Result failure(Status status) {
    switch (status) {
    case Status::Busy: return {true, false, Verdict::Busy, u8"操作中です。先の操作を終了してください"};
    case Status::Stale: return {true, false, Verdict::Stale, u8"対象が変わりました。再表示してください"};
    case Status::Locked: return {true, false, Verdict::Invalid, u8"層のロック・表示・不透明度を確認"};
    case Status::TooSmall: return {true, false, Verdict::Invalid, u8"コマが狭すぎます。位置か間隔を調整"};
    case Status::InvalidCut: return {true, false, Verdict::Invalid, u8"離れた二点を紙面内で指定してください"};
    case Status::InvalidGutter: return {true, false, Verdict::Invalid, u8"コマ間の幅を確認してください"};
    case Status::HasDescendants: return {true, false, Verdict::Invalid, u8"内側の区切りから結合してください"};
    case Status::Limit: return {true, false, Verdict::Invalid, u8"操作の上限に達しました"};
    case Status::InvalidArea: return {true, false, Verdict::Invalid, u8"紙面内で範囲を指定してください"};
    default: return {true, false, Verdict::Invalid, u8"この操作は現在使えません"};
    }
}

Point MangaPanel::Impl::point(int x, int y) const {
    const auto& page = displayed();
    return {(x - paper.x + 0.5) * page.width_px / paper.width,
            (y - paper.y + 0.5) * page.height_px / paper.height};
}

bool MangaPanel::Impl::enabled(Button b) const {
    if (!draft) return false;
    const auto& d = *draft;
    const auto state = d.editor.state();
    const bool pending = state.owner.has_value();
    const auto& page = *d.visible;
    switch (b) {
    case B::Edit: case B::Reading: case B::Guides: case B::Preview: return true;
    case B::Compare: case B::Cancel: return pending;
    case B::Commit: return pending && !comparing;
    case B::Undo: return !pending && state.undo_depth;
    case B::Redo: return !pending && state.redo_depth;
    default: break;
    }
    if (comparing) return false;
    // Queued activations can arrive before the next render of a changed tab.
    // Validate the live mode in addition to the last presented hit rectangle.
    if (mode == Mode::Reading) {
        if (b == B::NextPanel || b == B::Reveal || b == B::Visit) return recording;
        return b == B::Start && !recording;
    }
    if (mode == Mode::Guides) {
        switch (b) {
        case B::Mark: case B::Spread: case B::Vertical: return true;
        case B::Clear: return area.has_value();
        case B::MarkLeft: return area && area->box_px.left >= page.width_px * 0.05;
        case B::MarkRight: return area && area->box_px.right <= page.width_px * 0.95;
        default: return false;
        }
    }
    if (mode != Mode::Edit) return false;
    switch (b) {
    case B::Page: return true;
    case B::NextPanel: return d.division() || page.panels.size() > 1;
    case B::NextDivision: return !page.divisions.empty() && (!d.division() || page.divisions.size() > 1);
    case B::Direction: return page.panels.size() > 1;
    case B::Rows: case B::Columns: return !d.division() && page.panels.size() < panels::Editor::max_panels;
    case B::RatioLess: return !d.division() && d.percent > 5;
    case B::RatioMore: return !d.division() && d.percent < 95;
    case B::GapLess: return d.gutter() > 0;
    case B::GapMore:
        return d.gutter() < std::hypot(page.width_px, page.height_px) * 25.4 / page.page.dpi;
    case B::Normal: return d.gutter() != d.normal;
    case B::Wide: return d.normal > 0 && d.gutter() != d.normal * 3;
    case B::MoveBack: case B::MoveForward: return d.division();
    case B::Merge: return d.mergeable();
    default: return false;
    }
}

Result MangaPanel::Impl::edit(Origin origin, const panels::Command& command) {
    const auto old = token();
    const auto reply = apply(origin, command);
    if (reply.status != Status::Ok) return failure(reply.status);
    if (token() == old) return handled();
    if (std::holds_alternative<panels::Cancel>(command)) return change(u8"候補を破棄しました");
    return change(draft->pending() ? u8"候補を確認してください" : u8"下書きを更新しました");
}

Result MangaPanel::Impl::select(Hit hit) {
    if (draft->selection == hit) return handled();
    draft->selection = hit;
    return change();
}

Result MangaPanel::Impl::visit(PanelId panel) {
    if (visits.size() >= panels::Editor::max_panels * 4) return failure(Status::Limit);
    visits.push_back(panel);
    reading_cursor.reset();
    if (reading().complete) recording = false;
    return change();
}

Result MangaPanel::Impl::check_box(Origin origin, PanelId panel, panels::Rect box) {
    panels::CheckArea check{panel, box, 0.5};
    if (guide == Guide::Vertical) check.display = phone;
    const auto status = draft->apply(origin, check).status;
    if (status != Status::Ok && status != Status::OutsideSafeArea &&
        status != Status::OutsidePanel && status != Status::OutsideSlice) return failure(status);
    const auto& page = displayed();
    const auto centre = page.width_px / 2.0;
    const auto half = spine_half_width(page);
    area = Area{panel, box, status, guide == Guide::Spread &&
        box.left < centre + half && box.right > centre - half};
    return change();
}

Result MangaPanel::Impl::invoke(Button button, Origin origin) {
    if (!enabled(button)) return failure(Status::Invalid);
    auto& d = *draft;
    const auto& page = *d.visible;
    const auto id = d.selection.id;
    const auto* division = d.division();
    const auto leaf = find_id(page.panels, id);
    switch (button) {
    case B::Undo: return edit(origin, panels::Undo{});
    case B::Redo: return edit(origin, panels::Redo{});
    case B::Commit: return edit(origin, panels::Commit{});
    case B::Cancel: return edit(origin, panels::Cancel{});
    case B::Compare:
        comparing = !comparing;
        recording = false;
        reading_cursor.reset();
        visits.clear();
        area.reset();
        return change();
    case B::Edit: case B::Reading: case B::Guides: case B::Preview:
        mode = button == B::Edit ? Mode::Edit : button == B::Reading ? Mode::Reading :
               button == B::Guides ? Mode::Guides : Mode::Preview;
        if (mode != Mode::Reading) {
            recording = false;
            reading_cursor.reset();
        }
        return change();
    case B::Page: case B::NextPanel:
        if (mode == Mode::Reading) {
            // Follow stable identifiers without revealing the intended order
            // or perturbing the selection used by the editor.
            std::optional<PanelId> next;
            PanelId first = page.panels.front().id;
            for (const auto& item : page.panels) {
                first = std::min(first, item.id);
                if (item.id > reading_cursor.value_or(0) && (!next || item.id < *next)) next = item.id;
            }
            reading_cursor = next.value_or(first);
            return change();
        }
        return select({Part::Panel, next_id(page.panels, id)});
    case B::NextDivision:
        return select({Part::Division, next_id(page.divisions, id)});
    case B::Direction:
        return edit(origin, panels::SetReadingOrder{page.direction == panels::Direction::RightToLeft ?
            panels::Direction::LeftToRight : panels::Direction::RightToLeft, {}});
    case B::RatioLess: case B::RatioMore:
        d.percent += button == B::RatioMore ? 5 : -5;
        return change();
    case B::Rows: case B::Columns: {
        const auto box = extents(leaf->polygon);
        const double fraction = d.percent / 100.0;
        const double x = std::lerp(box.left, box.right, fraction);
        const double y = std::lerp(box.top, box.bottom, fraction);
        const auto cut = button == B::Rows ? panels::Cut{{box.left, y}, {box.right, y}, d.gap}
                                           : panels::Cut{{x, box.top}, {x, box.bottom}, d.gap};
        return edit(origin, panels::Split{id, cut});
    }
    case B::GapLess: case B::GapMore: case B::Normal: case B::Wide: {
        const double mm = button == B::Normal ? d.normal : button == B::Wide ? d.normal * 3 :
            std::max(0.0, d.gutter() + (button == B::GapMore ? 0.5 : -0.5));
        if (!division) {
            d.gap = mm;
            return change(u8"次の分割の間隔を変更しました");
        }
        auto cut = division->cut;
        cut.gutter_mm = mm;
        return edit(origin, panels::Adjust{id, cut});
    }
    case B::MoveBack: case B::MoveForward: {
        const int extent = horizontal(division->cut) ? page.height_px : page.width_px;
        const auto step = extent * (button == B::MoveBack ? -0.01 : 0.01);
        return edit(origin, panels::Adjust{id, shifted(division->cut, step)});
    }
    case B::Merge: return edit(origin, panels::Merge{id});
    case B::Start:
        recording = true;
        visits.clear();
        reading_cursor.reset();
        return change();
    case B::Visit: return reading_cursor ? visit(*reading_cursor) : invoke(B::NextPanel, origin);
    case B::Reveal:
        recording = false;
        reading_cursor.reset();
        return change();
    case B::Vertical: case B::Spread:
        guide = button == B::Vertical ? Guide::Vertical : Guide::Spread;
        if (area) return check_box(origin, area->panel, area->box_px);
        return change();
    case B::Mark: {
        const auto& item = division ? page.panels.front() : *leaf;
        Point centre{};
        for (const auto p : item.polygon) {
            centre.x += p.x;
            centre.y += p.y;
        }
        const auto count = static_cast<double>(item.polygon.size());
        return check_box(origin, item.id, marker({centre.x / count, centre.y / count}, page));
    }
    case B::MarkLeft: case B::MarkRight: {
        auto box = area->box_px;
        const double offset = page.width_px * (button == B::MarkLeft ? -0.05 : 0.05);
        box.left += offset;
        box.right += offset;
        return check_box(origin, area->panel, box);
    }
    case B::Clear:
        area.reset();
        return change();
    }
    return failure(Status::Unsupported);
}

// A live split becomes an Adjust on the very same division. A failed sample
// must never make the previous successful position eligible for acceptance.
Result MangaPanel::Impl::drag(surface::Input e) {
    auto& p = *press;
    if (p.button != B::Page && p.button != B::Mark) return handled();
    const auto distance = std::hypot(double(e.x) - p.start.x, double(e.y) - p.start.y);
    const bool away = distance >= px(3);
    if (!p.moved && !away) return handled();
    p.moved = true;
    const auto reject = [&](Status status) {
        p.invalid = true;
        p.box.reset();
        return failure(status);
    };
    if (!away || !paper.contains(e.x, e.y))
        return reject(p.button == B::Mark ? Status::InvalidArea : Status::InvalidCut);
    const Point a = point(p.start.x, p.start.y), b = point(e.x, e.y);
    if (p.button == B::Mark) {
        if (a.x == b.x || a.y == b.y) return reject(Status::InvalidArea);
        p.invalid = false;
        p.box = {std::min(a.x, b.x), std::min(a.y, b.y), std::max(a.x, b.x), std::max(a.y, b.y)};
        return change();
    }
    const auto hit = *p.hit;
    panels::Cut cut{a, b, draft->gap};
    const bool split = hit.part == Part::Panel && !p.staged;
    if (hit.part == Part::Division) {
        const auto& lines = p.initial->divisions;
        const auto& original = find_id(lines, hit.id)->cut;
        const auto dx = original.b.x - original.a.x, dy = original.b.y - original.a.y;
        const double step = horizontal(original) ? b.y - a.y - (b.x - a.x) * dy / dx
                                                 : b.x - a.x - (b.y - a.y) * dx / dy;
        if (std::abs(step) < 1e-6) return reject(Status::InvalidCut);
        cut = shifted(original, step);
    }
    auto result = split ? edit(p.origin, panels::Split{hit.id, cut})
                        : edit(p.origin, panels::Adjust{hit.id, cut});
    p.invalid = result.verdict != Verdict::Ready;
    p.staged = p.staged || result.changed;
    return result;
}

Result MangaPanel::Impl::release(surface::Input e) {
    auto& p = *press;
    auto result = drag(e);
    if (p.invalid) {
        abort_press();
        return result;
    }
    const auto current = p;
    press.reset();
    if (!current.bounds.contains(e.x, e.y)) return handled();
    const auto hit = current.hit;
    switch (current.button) {
    case B::Page: return current.staged ? change(u8"分割候補を確認してください") : select(*hit);
    case B::Visit: {
        const auto pick = draft->apply(current.origin, panels::Pick{point(e.x, e.y)});
        return pick.hit == hit ? visit(hit->id) : handled();
    }
    case B::Mark:
        return check_box(current.origin, hit->id, current.box.value_or(marker(point(e.x, e.y), displayed())));
    default: return invoke(current.button, current.origin);
    }
}

Result MangaPanel::Impl::route(const Context& context, const Input& input) {
    const auto e = input.event;
    if (!press && (e.kind == E::Move || e.kind == E::Up || e.kind == E::Cancel)) return {};
    if (!valid_origin(input.origin)) return failure(Status::Invalid);
    if (document != &context.session.document()) return failure(Status::Stale);
    if (press) {
        const bool lost = e.kind == E::Cancel && !e.pointer;
        const bool escape = (e.kind == E::Escape || lost) && input.origin == Origin::Human;
        if (!escape && (press->origin != input.origin || (!lost && e.pointer != press->start.pointer)))
            return failure(Status::Busy);
        if (e.kind == E::Escape || e.kind == E::Cancel) {
            abort_press();
            return change(u8"操作を中止しました");
        }
    }
    if (const auto status = bind(context); status != Status::Ok) return failure(status);
    if (presented != bound || input.expected != bound) {
        abort_press();
        return failure(Status::Stale);
    }

    const auto respond = [&](Result r) {
        notice = r.verdict == Verdict::Ready ? Text{} : r.message;
        return r;
    };
    if (press) {
        if (e.kind == E::Move) return respond(drag(e));
        if (e.kind == E::Up) return respond(release(e));
        return failure(Status::Busy);
    }
    if (e.kind == E::Escape && draft->pending()) return respond(edit(input.origin, panels::Cancel{}));
    if (!input.id || (e.kind != E::Down && e.kind != E::Activate)) return {};
    const auto it = find_id(actions, input.id);
    const auto button = static_cast<B>(input.id);
    if (it == actions.end() || !it->enabled || !enabled(button)) return failure(Status::Invalid);
    if (e.kind == E::Activate) return respond(invoke(button, input.origin));
    if (!it->bounds.contains(e.x, e.y)) return failure(Status::Invalid);
    Press pending{button, input.origin, e, it->bounds, {}, draft->visible, draft->selection, false, false, false, {}};
    if (button == B::Page || button == B::Visit || button == B::Mark) {
        const double reach = button == B::Page ?
            double(px(3)) * displayed().width_px / paper.width : 0.0;
        const auto pick = draft->apply(input.origin, panels::Pick{point(e.x, e.y), reach});
        if (!pick.hit || (button != B::Page && pick.hit->part != Part::Panel))
            return respond(failure(Status::InvalidArea));
        pending.hit = pick.hit;
    }
    notice.clear();
    press = pending;
    return handled();
}

} // namespace slopigment::studio::dockui::manga
