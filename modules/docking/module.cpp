// SPDX-License-Identifier: Apache-2.0
#include "modules/docking/module.hpp"

#include <algorithm>
#include <climits>
#include <stdexcept>

namespace slopigment::studio::docking {
namespace {
using Wide = std::int64_t;
constexpr std::array priority{Panel::Tools, Panel::Color, Panel::Layers, Panel::Assistant};
constexpr auto index(Panel p) noexcept { return static_cast<std::size_t>(p); }
constexpr bool valid(Panel p) noexcept { return index(p) < panel_count; }
bool valid(Viewport v) noexcept {
    return v.width > 0 && v.height > 0 && v.dpi >= 48 && v.dpi <= 768;
}

Side mirror(Side side, bool flip) noexcept {
    if (!flip) return side;
    return side == Side::Left ? Side::Right : Side::Left;
}

bool handle(Part part) noexcept { return part == Part::Header || part == Part::Splitter; }

// Only bounded logical dimensions are converted to physical sizes.
int pixels(int dip, int dpi) noexcept { return (dip * dpi + 95) / 96; }

Position position(const Preferences& prefs, Panel panel) noexcept {
    if (!valid(panel)) return {};
    const auto& place = prefs.panels[index(panel)];
    Position result{mirror(place.side, prefs.left_handed), place.rank};
    for (auto& p : prefs.panels) result.count += p.side == place.side;
    return result;
}

// Before mirroring: left outer to inner, then right inner to outer.
auto columns(const Preferences& prefs) noexcept {
    std::array<Panel, panel_count> order{};
    for (Panel p : priority) {
        const auto& place = prefs.panels[index(p)];
        const auto rank = static_cast<std::size_t>(place.rank);
        order[place.side == Side::Left ? rank : panel_count - rank - 1] = p;
    }
    return order;
}

bool relocate(Preferences& prefs, Panel panel, Side physical, int rank) noexcept {
    if (!valid(panel) || (physical != Side::Left && physical != Side::Right)) return false;
    const Side side = mirror(physical, prefs.left_handed);
    auto& source = prefs.panels[index(panel)];
    int others = 0;
    for (const auto& p : prefs.panels)
        if (&p != &source && p.side == side) ++others;
    if (rank < 0 || rank > others) return false;

    for (auto& p : prefs.panels) {
        if (&p == &source) continue;
        if (p.side == source.side && p.rank > source.rank) --p.rank;
        if (p.side == side && p.rank >= rank) ++p.rank;
    }
    source.side = side;
    source.rank = rank;
    if (panel == Panel::Assistant) prefs.assistant_detached = false;
    return true;
}

struct Row {
    std::array<Panel, panel_count> panels{};
    std::size_t count{};
    std::size_t rank(Panel p) const noexcept {
        for (std::size_t i = 0; i < count; ++i)
            if (panels[i] == p) return i;
        return count;
    }
};

// Visible columns on one physical side, from the outside in. A column
// and its compact tab occupy the same slot.
Row row(const Preferences& prefs, const Layout& layout, Side side, Panel skip = Panel::Count) noexcept {
    Row result;
    const auto logical = mirror(side, prefs.left_handed);
    auto order = columns(prefs);
    if (logical == Side::Right) std::reverse(order.begin(), order.end());
    for (Panel p : order) {
        const auto& a = layout.panels[index(p)];
        if (p != skip && prefs.panels[index(p)].side == logical &&
            (a.header.visible() || a.tab.visible())) result.panels[result.count++] = p;
    }
    return result;
}

// Keep the original preference if the grip did not visibly move. In particular,
// do not overwrite a preferred width with the clipped width on a small screen.
int adjusted_width(const Layout& base, Panel panel, int preferred, Wide delta) noexcept {
    const int dpi = base.viewport.dpi;
    const int old = base.panels[index(panel)].header.width;
    const int maximum = old + std::max(0, base.canvas.width - pixels(canvas_min_dip, dpi));
    if (!delta || (delta > 0 && maximum == old)) return preferred;
    const Wide origin = pixels(preferred, dpi) == old
        ? preferred : (Wide(old) * 96 + dpi / 2) / dpi;
    const Wide limit = std::min<Wide>(max_width_dip, Wide(maximum) * 96 / dpi);
    const int dip = static_cast<int>(std::clamp<Wide>(origin + delta, min_width_dip(panel), limit));
    return pixels(dip, dpi) == old ? preferred : dip;
}

Layout compute(const Preferences& prefs, Viewport view, bool tucked, Panel selected) noexcept {
    const auto [width, height, dpi] = view;
    const int target = pixels(target_dip, dpi), grip = pixels(splitter_dip, dpi);
    const int reserve = pixels(canvas_min_dip, dpi);
    Layout result{};
    result.viewport = view;
    result.canvas = {0, 0, width, height};
    // Mirror snapped positions, including odd-pixel tab remainders.
    auto box = [&](int x, int y, int w, int h) {
        return Rect{prefs.left_handed ? width - x - w : x, y, w, h};
    };
    result.detached_assistant = !tucked && prefs.assistant_detached &&
                                prefs.panels[index(Panel::Assistant)].open;
    auto inline_panel = [&](Panel p) {
        return prefs.panels[index(p)].open && !(p == Panel::Assistant && prefs.assistant_detached);
    };
    int count = 0, required = reserve;
    for (Panel p : priority) {
        if (!inline_panel(p)) continue;
        ++count;
        required += pixels(min_width_dip(p), dpi) + grip;
    }

    // Even the widest tab selection must leave one target of paper.
    if (!count || width < pixels(min_width_dip(Panel::Assistant), dpi) + grip + target ||
        height < 2 * target || (width < required && height < 3 * target)) return result;
    if (tucked) {
        if (width < reserve + target) {
            result.restore = {0, 0, width, target};
            result.canvas = {0, target, width, height - target};
        } else {
            result.restore = box(0, 0, target, height);
            result.canvas = box(target, 0, width - target, height);
        }
        return result;
    }

    result.compact = width < required;
    const int top = result.compact ? target : 0;
    std::array<int, panel_count> widths{};
    auto order = priority;
    if (result.compact) {
        // Each requested panel stays reachable, even when its column is absent.
        int n = 0;
        for (Panel p : columns(prefs)) {
            if (!inline_panel(p)) continue;
            const int x = width * n / count;
            const int end = width * ++n / count;
            result.panels[index(p)].tab = box(x, 0, end - x, target);
        }
        const auto chosen = std::find(order.begin(), order.end(), selected);
        std::rotate(order.begin(), chosen, chosen + 1);
    }

    // Fund minima before spending any extra pixels on preferred widths.
    int free = width - reserve;
    bool first = true;
    for (Panel p : order) {
        if (!inline_panel(p)) continue;
        const int minimum = pixels(min_width_dip(p), dpi);
        if (first) free = std::max(free, minimum + grip);
        if (minimum + grip > free) break;
        widths[index(p)] = minimum;
        free -= minimum + grip;
        first = false;
    }
    for (Panel p : order) {
        int& w = widths[index(p)];
        if (!w) continue;
        const int extra = std::min(free, pixels(prefs.panels[index(p)].width_dip, dpi) - w);
        w += extra;
        free -= extra;
    }
    int left = 0, right = width;
    for (int rank = 0; rank < static_cast<int>(panel_count); ++rank) {
        for (Panel p : priority) {
            const auto& place = prefs.panels[index(p)];
            const int w = widths[index(p)];
            if (!w || place.rank != rank) continue;
            const bool at_left = place.side == Side::Left;
            const int x = at_left ? left : right - w;
            auto& area = result.panels[index(p)];
            area.header = box(x, top, w, target);
            area.body = box(x, top + target, w, height - top - target);
            area.splitter = box(at_left ? x + w : x - grip, top, grip, height - top);
            if (at_left) left += w + grip;
            else right -= w + grip;
        }
    }
    result.canvas = box(left, top, right - left, height - top);
    return result;
}

} // namespace

int min_width_dip(Panel panel) noexcept {
    switch (panel) {
    case Panel::Tools: return 56;
    case Panel::Color: return 96;
    case Panel::Layers: return 112;
    case Panel::Assistant: return 160;
    default: return 0;
    }
}

bool Rect::contains(int px, int py) const noexcept {
    return px >= x && py >= y && Wide(px) - x < width && Wide(py) - y < height;
}

Hit Layout::hit_test(int x, int y) const noexcept {
    if (canvas.contains(x, y)) return {Part::Canvas};
    if (restore.contains(x, y)) return {Part::Restore};
    for (Panel p : priority) {
        const auto& area = panels[index(p)];
        if (area.header.contains(x, y)) return {Part::Header, p};
        if (area.body.contains(x, y)) return {Part::Body, p};
        if (area.splitter.contains(x, y)) return {Part::Splitter, p};
        if (area.tab.contains(x, y)) return {Part::Tab, p};
    }
    return {};
}

Rect Layout::bounds(Hit hit) const noexcept {
    if (hit.panel == Panel::Count) {
        if (hit.part == Part::Canvas) return canvas;
        if (hit.part == Part::Restore) return restore;
    }
    if (!valid(hit.panel)) return {};
    const auto& area = panels[index(hit.panel)];
    switch (hit.part) {
    case Part::Header: return area.header;
    case Part::Body: return area.body;
    case Part::Splitter: return area.splitter;
    case Part::Tab: return area.tab;
    default: return {};
    }
}

std::u8string_view modifier_label(Modifier state) noexcept {
    switch (state) {
    case Modifier::Up: return u8"解除";
    case Modifier::Down: return u8"押下中";
    case Modifier::Latched: return u8"次の一回";
    case Modifier::Locked: return u8"固定中";
    case Modifier::Active: return u8"有効（内訳不明）";
    case Modifier::Inactive: return u8"無効（内訳不明）";
    default: return u8"不明";
    }
}

Controls Workspace::controls() const noexcept {
    static constexpr std::array headers{u8"道具パネルを移動", u8"色パネルを移動",
                                        u8"層パネルを移動", u8"助手パネルを移動"};
    static constexpr std::array panels{u8"道具", u8"色", u8"層", u8"助手"};
    static constexpr std::array grips{u8"道具の幅", u8"色の幅", u8"層の幅", u8"助手の幅"};
    static constexpr std::array tabs{u8"道具タブ", u8"色タブ", u8"層タブ", u8"助手タブ"};
    Controls result;
    Panel active = selected_;
    if (!layout_.panels[index(active)].header.visible()) {
        for (Panel p : priority) if (layout_.panels[index(p)].header.visible()) {
            active = p;
            break;
        }
    }
    auto add = [&](Hit hit, std::u8string_view label) {
        const Rect rect = layout_.bounds(hit);
        if (!rect.visible()) return;
        result.items[result.count++] = {
            hit, rect, label, position(preview_, hit.panel), hit == focus_,
            hit.part == Part::Tab && hit.panel == active,
            handle(hit.part) && captured() == hit
        };
    };
    add({Part::Canvas}, u8"キャンバス");
    add({Part::Restore}, u8"パネルを再表示");
    auto order = columns(preview_);
    if (preview_.left_handed) std::reverse(order.begin(), order.end());
    for (Panel p : order) add({Part::Tab, p}, tabs[index(p)]);
    for (Panel p : order) {
        add({Part::Header, p}, headers[index(p)]);
        add({Part::Body, p}, panels[index(p)]);
        add({Part::Splitter, p}, grips[index(p)]);
    }
    return result;
}

Feedback Workspace::feedback() const noexcept {
    static constexpr std::array messages{
        u8"", u8"移動待ち", u8"ここに挿入", u8"幅を調整中", u8"同じ位置です",
        u8"ここには置けません", u8"これ以上動かせません", u8"変更を取消しました",
        u8"配置を確定しました", u8"配置を初期化しました"
    };
    Feedback f{};
    f.cue = cue_;
    f.message = messages[static_cast<std::size_t>(cue_)];
    f.source = last_;
    if (!valid(last_.panel)) return f;
    const auto p = index(last_.panel);
    f.position = position(preview_, last_.panel);
    f.width_dip = preview_.panels[p].width_dip;
    const auto& a = layout_.panels[p];
    if (!a.header.visible()) {
        f.outline = a.tab;
        return f;
    }
    f.outline = {a.header.x, a.header.y, a.header.width, a.header.height + a.body.height};
    f.commit_ready = preview_ != prefs_;
    if (f.commit_ready && last_.part == Part::Splitter) f.marker = a.splitter;
    if (f.commit_ready && last_.part == Part::Header) {
        f.marker = f.outline;
        f.marker.width = pixels(2, layout_.viewport.dpi);
        if (f.position.side == Side::Right) f.marker.x += f.outline.width - f.marker.width;
    }
    return f;
}

Workspace::Workspace(Viewport viewport) : Workspace(viewport, 1) {}

Workspace::Workspace(Viewport viewport, std::uint64_t workspace_id) : id_(workspace_id) {
    if (!id_ || !valid(viewport)) throw std::invalid_argument("Invalid docking workspace");
    layout_ = compute(prefs_, viewport, tucked_, selected_);
}

State Workspace::state() const noexcept {
    return {prefs_, save(), layout_, controls(), feedback(), focus_, captured(), stream(),
            capture_ ? capture_->time_us : 0, capture_ && capture_->eraser,
            modifiers_, pending_, tucked_, results_};
}

void Workspace::arrange() noexcept {
    ++revision_;
    preview_ = prefs_;
    cue_ = Cue::None;
    last_ = {};
    layout_ = compute(prefs_, layout_.viewport, tucked_, selected_);
    if (!layout_.bounds(focus_).visible()) {
        const Panel p = focus_.panel;
        if (layout_.bounds({Part::Tab, p}).visible()) focus_ = {Part::Tab, p};
        else if (layout_.bounds({Part::Header, p}).visible()) focus_ = {Part::Header, p};
        else focus_ = {layout_.restore.visible() ? Part::Restore : Part::Canvas};
    }
}

bool Workspace::resize(Viewport viewport) noexcept {
    if (!valid(viewport)) return false;
    if (capture_) {
        pending_ = viewport;
        ++revision_;
    } else {
        layout_.viewport = viewport;
        arrange();
    }
    return true;
}

bool Workspace::dock(Panel panel, Side side, int rank) noexcept {
    const auto before = prefs_;
    if (capture_ || !relocate(prefs_, panel, side, rank)) return false;
    arrange();
    last_ = {Part::Header, panel};
    cue_ = before == prefs_ ? Cue::Unchanged : Cue::Committed;
    return true;
}

bool Workspace::set_width(Panel panel, int dip) noexcept {
    if (capture_ || !valid(panel) || dip < min_width_dip(panel) || dip > max_width_dip) return false;
    const int before = prefs_.panels[index(panel)].width_dip;
    prefs_.panels[index(panel)].width_dip = dip;
    arrange();
    last_ = {Part::Splitter, panel};
    cue_ = before == dip ? Cue::Unchanged : Cue::Committed;
    return true;
}

bool Workspace::set_open(Panel panel, bool open) noexcept {
    if (capture_ || !valid(panel)) return false;
    prefs_.panels[index(panel)].open = open;
    arrange();
    return true;
}

bool Workspace::set_left_handed(bool left) noexcept {
    if (capture_) return false;
    prefs_.left_handed = left;
    arrange();
    return true;
}

bool Workspace::set_assistant_detached(bool detached) noexcept {
    if (capture_) return false;
    prefs_.assistant_detached = detached;
    arrange();
    return true;
}

bool Workspace::set_tucked(bool tucked) noexcept {
    if (capture_) return false;
    tucked_ = tucked;
    arrange();
    return true;
}

bool Workspace::select_tab(Panel panel) noexcept {
    if (capture_ || !valid(panel) || !layout_.panels[index(panel)].tab.visible()) return false;
    selected_ = panel;
    arrange();
    return true;
}

bool Workspace::reset() noexcept {
    if (capture_) return false;
    prefs_ = {};
    selected_ = Panel::Tools;
    tucked_ = false;
    focus_ = {Part::Canvas};
    arrange();
    cue_ = Cue::Reset;
    return true;
}

bool Workspace::set_modifiers(Modifiers modifiers) noexcept {
    for (auto state : {modifiers.shift, modifiers.control, modifiers.alt, modifiers.meta})
        if (state < Modifier::Up || state > Modifier::Unknown) return false;
    modifiers_ = modifiers;
    ++revision_;
    return true;
}

bool Workspace::set_focus(Hit hit) noexcept {
    if (capture_ || !layout_.bounds(hit).visible()) return false;
    focus_ = hit;
    ++revision_;
    cue_ = Cue::None;
    last_ = {};
    return true;
}

bool Workspace::key(Key key, bool text_input) noexcept {
    auto up = [](Modifier m) { return m == Modifier::Up || m == Modifier::Inactive; };
    if (text_input || !up(modifiers_.control) || !up(modifiers_.alt) ||
        !up(modifiers_.meta) || modifiers_.shift == Modifier::Unknown) return false;
    if (!up(modifiers_.shift)) {
        if (key != Key::Next) return false;
        key = Key::Previous;
    }
    if (capture_) {
        if (key == Key::Escape && handle(captured().part)) {
            release(false);
            return true;
        }
        if (owner()) return false;
        if (key == Key::Activate) release(true);
        else if (key == Key::Left || key == Key::Right)
            step(key == Key::Left ? Side::Left : Side::Right);
        else return false;
        return true;
    }
    switch (key) {
    case Key::Next:
    case Key::Previous: {
        const auto list = controls();
        const auto delta = key == Key::Next ? 1 : list.count - 1;
        for (std::size_t i = 0; i < list.count; ++i)
            if (list.items[i].focused) {
                if (modifiers_.shift == Modifier::Latched) modifiers_.shift = Modifier::Up;
                return set_focus(list.items[(i + delta) % list.count].id);
            }
        return false;
    }
    case Key::Activate:
        if (focus_.part == Part::Tab) return select_tab(focus_.panel);
        if (focus_.part == Part::Restore) return set_tucked(false);
        if (!handle(focus_.part)) return false;
        capture_ = Capture{std::nullopt, focus_, 0};
        ++revision_;
        last_ = focus_;
        cue_ = Cue::Grabbed;
        return true;
    case Key::Tuck: return set_tucked(!tucked_);
    case Key::Reset: return reset();
    case Key::Escape: return set_focus({Part::Canvas});
    default: return false;
    }
}

void Workspace::preview(const Preferences& next, Cue cue) noexcept {
    last_ = captured();
    preview_ = next;
    cue_ = cue;
    layout_ = compute(preview_, layout_.viewport, tucked_, selected_);
}

void Workspace::insert_at(Side side, std::size_t slot) noexcept {
    const Panel panel = captured().panel;
    const auto from = position(prefs_, panel);
    const auto start = row(prefs_, layout_, side).rank(panel);
    const auto others = row(prefs_, layout_, side, panel);
    if (slot > others.count) return preview(prefs_, Cue::InvalidDrop);
    if (side == from.side && start == slot) return preview(prefs_, Cue::Unchanged);

    // Both halves bordering a gap must produce the same saved rank even if
    // a closed panel lies in between. Anchor to the last column crossed.
    int rank = 0;
    if (others.count) {
        const bool inner = slot == others.count || (side == from.side && slot > start);
        const auto anchor = others.panels[slot - (inner ? 1U : 0U)];
        const auto target = position(prefs_, anchor);
        const int removed = from.side == side && from.rank < target.rank;
        rank = target.rank + inner - removed;
    }
    auto next = prefs_;
    relocate(next, panel, side, rank);
    preview(next, Cue::Insert);
}

void Workspace::step(Side direction) noexcept {
    ++revision_;
    const Panel panel = captured().panel;
    auto next = preview_;
    const auto from = position(next, panel);
    const bool outward = from.side == direction;
    if (captured().part == Part::Splitter) {
        const auto base = compute(prefs_, layout_.viewport, tucked_, selected_);
        const int preferred = prefs_.panels[index(panel)].width_dip;
        int& width = next.panels[index(panel)].width_dip;
        // At 48..95 DPI adjacent logical widths may snap to the same pixel.
        for (int amount : {1, 2}) {
            const int delta = capture_->width_delta + (outward ? -amount : amount);
            const int dip = adjusted_width(base, panel, preferred, delta);
            if (dip == width || pixels(dip, base.viewport.dpi) == pixels(width, base.viewport.dpi))
                continue;
            width = dip;
            capture_->width_delta = dip == preferred ? 0 : delta;
            return preview(next, next == prefs_ ? Cue::Unchanged : Cue::Resize);
        }
        cue_ = Cue::Limit;
        return;
    }

    const auto current = row(next, layout_, from.side);
    const auto slot = current.rank(panel);
    if (outward && !slot) cue_ = Cue::Limit;
    else if (outward) insert_at(from.side, slot - 1);
    else if (slot + 1 < current.count) insert_at(from.side, slot + 1);
    else insert_at(direction, row(next, layout_, direction).count);
}

Hit Workspace::begin(std::uint32_t pointer, int x, int y) noexcept {
    return press({Source::Legacy, 0, pointer}, x, y);
}

Hit Workspace::press(Stream stream, int x, int y) noexcept {
    if (capture_) return {};
    const Hit hit = layout_.hit_test(x, y);
    if (hit.part != Part::Outside) {
        set_focus(hit);
        capture_ = Capture{stream, hit, x};
        if (handle(hit.part)) {
            last_ = hit;
            cue_ = Cue::Grabbed;
        }
    }
    return hit;
}

std::optional<std::uint32_t> Workspace::owner() const noexcept {
    if (!stream()) return std::nullopt;
    return capture_->stream->pointer;
}

std::optional<Stream> Workspace::stream() const noexcept {
    return capture_ ? capture_->stream : std::nullopt;
}

Route Workspace::input(std::span<const PointerSample> samples) noexcept {
    if (samples.empty()) return {Status::Invalid};
    // Validate and apply atomically. A bad tail cannot commit an earlier drop.
    auto next = *this;
    Route route{Status::Ok};
    for (const auto& s : samples) {
        if (s.event < Event::Begin || s.event > Event::Cancel) return {Status::Unsupported};
        if (s.stream.source != Source::Pen && s.stream.source != Source::Mouse)
            return {Status::Unsupported};
        if (s.stream.source == Source::Mouse && (s.eraser || s.pressure))
            return {Status::Unsupported};
        if (s.event == Event::Begin) {
            if (route.samples) return {Status::Invalid};
            if (next.busy()) return {Status::Busy};
            if (next.press(s.stream, s.x, s.y) == Hit{}) return {Status::Invalid};
            if (s.eraser && next.captured().part != Part::Canvas) return {Status::Unsupported};
            next.capture_->eraser = s.eraser;
        }
        if (next.stream() != s.stream) return {Status::WrongOwner};
        if (s.time_us < next.capture_->time_us) return {Status::Stale};
        next.capture_->time_us = s.time_us;
        route.hit = next.captured();
        route.eraser = next.capture_->eraser;
        switch (s.event) {
        case Event::Begin: break;
        case Event::Move: next.motion(s.x, s.y); break;
        case Event::End: next.lift(s.x, s.y); break;
        case Event::Cancel: next.release(false); break;
        default: return {Status::Unsupported};
        }
        ++route.samples;
    }
    *this = next;
    return route;
}

void Workspace::drag(int x, int y) noexcept {
    const auto& start = *capture_;
    const auto view = layout_.viewport;
    auto result = prefs_;
    const Wide delta = Wide(x) - start.x;
    const int threshold = pixels(drag_threshold_dip, view.dpi);
    if (delta > -threshold && delta < threshold) return preview(result, Cue::Grabbed);

    // Never accumulate rounding or retarget a drop against its own preview.
    const auto base = compute(prefs_, view, tucked_, selected_);
    const Panel panel = start.hit.panel;
    auto& place = result.panels[index(panel)];
    const Side side = mirror(place.side, prefs_.left_handed);
    if (start.hit.part == Part::Splitter) {
        const Wide motion = side == Side::Left ? delta : -delta;
        const Wide change = (motion * 96 + (motion > 0 ? 1 : -1) * (view.dpi / 2)) / view.dpi;
        place.width_dip = adjusted_width(base, panel, place.width_dip, change);
        return preview(result, result == prefs_ ? Cue::Limit : Cue::Resize);
    }

    const Hit over = base.hit_test(x, y);
    if (over.part == Part::Header || over.part == Part::Body || over.part == Part::Tab) {
        if (over.panel == panel) return preview(result, Cue::Unchanged);
        const Side dest = position(prefs_, over.panel).side;
        const Rect rect = base.bounds(over);
        const int offset = dest == Side::Left ? x - rect.x : rect.width - 1 - (x - rect.x);
        const auto dest_row = row(prefs_, base, dest, panel);
        return insert_at(dest, dest_row.rank(over.panel) + (offset >= rect.width / 2 ? 1U : 0U));
    } else if (over.part == Part::Canvas) {
        // Permit docking on a bare edge, never in the middle of the paper.
        const int edge = pixels(target_dip, view.dpi);
        if (x < edge) return insert_at(Side::Left, 0);
        if (x >= view.width - edge) return insert_at(Side::Right, 0);
    }
    preview(result, Cue::InvalidDrop);
}

bool Workspace::move(std::uint32_t pointer, int x, int y) noexcept {
    if (stream() != Stream{Source::Legacy, 0, pointer}) return false;
    motion(x, y);
    return true;
}

void Workspace::motion(int x, int y) noexcept {
    ++revision_;
    if (handle(captured().part)) drag(x, y);
}

void Workspace::release(bool commit) noexcept {
    const Hit source = captured();
    Cue result = cue_;
    if (!commit) result = Cue::Cancelled;
    else if (preview_ != prefs_) {
        prefs_ = preview_;
        result = Cue::Committed;
    } else if (cue_ == Cue::Grabbed) result = Cue::Unchanged;
    capture_.reset();
    if (pending_) {
        layout_.viewport = *pending_;
        pending_.reset();
    }
    arrange();
    if (handle(source.part)) {
        last_ = source;
        cue_ = result;
    }
}

bool Workspace::end(std::uint32_t pointer, int x, int y) noexcept {
    if (stream() != Stream{Source::Legacy, 0, pointer}) return false;
    lift(x, y);
    return true;
}

void Workspace::lift(int x, int y) noexcept {
    const Hit hit = capture_->hit;
    if (handle(hit.part)) drag(x, y);
    else if (layout_.hit_test(x, y) == hit) {
        if (hit.part == Part::Tab) selected_ = hit.panel;
        if (hit.part == Part::Restore) tucked_ = false;
    }
    release(true);
}

bool Workspace::cancel(std::uint32_t pointer) noexcept {
    if (stream() != Stream{Source::Legacy, 0, pointer}) return false;
    release(false);
    return true;
}

namespace {
static_assert(SavedLayout{}.size() == 5 + panel_count * 5 + 4);

// A small integrity check for accidental damage to the fixed-length record.
std::uint32_t checksum(std::span<const std::uint8_t> record) noexcept {
    std::uint32_t value = 2166136261u;
    for (auto b : record.first(record.size() - 4)) value = (value ^ b) * 16777619u;
    return value;
}

bool valid_ranks(const Preferences& prefs) noexcept {
    for (Side side : {Side::Left, Side::Right}) {
        unsigned mask = 0;
        int count = 0;
        for (const auto& p : prefs.panels) {
            if (p.side != side) continue;
            mask |= 1u << p.rank;
            ++count;
        }
        if (mask != (1u << count) - 1) return false;
    }
    return true;
}
} // namespace

SavedLayout Workspace::save() const noexcept {
    SavedLayout bytes{'S', 'P', 'D', 1};
    bytes[4] = static_cast<std::uint8_t>(prefs_.left_handed | (prefs_.assistant_detached << 1));
    std::size_t pos = 5;
    for (const auto& p : prefs_.panels) {
        bytes[pos++] = static_cast<std::uint8_t>(p.side);
        bytes[pos++] = static_cast<std::uint8_t>(p.rank);
        bytes[pos++] = static_cast<std::uint8_t>(p.open);
        bytes[pos++] = static_cast<std::uint8_t>(p.width_dip);
        bytes[pos++] = static_cast<std::uint8_t>(p.width_dip >> 8);
    }
    const auto sum = checksum(bytes);
    for (int bit = 0; bit < 32; bit += 8) bytes[pos++] = static_cast<std::uint8_t>(sum >> bit);
    return bytes;
}

bool Workspace::restore(std::span<const std::uint8_t> bytes) noexcept {
    if (capture_ || bytes.size() != SavedLayout{}.size() ||
        bytes[0] != 'S' || bytes[1] != 'P' || bytes[2] != 'D' || bytes[3] != 1 || bytes[4] > 3)
        return false;
    const auto sum = checksum(bytes);
    for (std::size_t i = 0; i < 4; ++i)
        if (bytes[bytes.size() - 4 + i] != static_cast<std::uint8_t>(sum >> (8 * i))) return false;

    Preferences next{};
    next.left_handed = (bytes[4] & 1) != 0;
    next.assistant_detached = (bytes[4] & 2) != 0;
    std::size_t pos = 5;
    for (std::size_t i = 0; i < panel_count; ++i) {
        const auto side = bytes[pos++], rank = bytes[pos++], open = bytes[pos++];
        const int width = bytes[pos] + 256 * bytes[pos + 1];
        pos += 2;
        if (side > 1 || rank >= panel_count || open > 1 ||
            width < min_width_dip(static_cast<Panel>(i)) || width > max_width_dip) return false;
        next.panels[i] = {static_cast<Side>(side), rank, width, open != 0};
    }
    if (!valid_ranks(next)) return false;
    prefs_ = next;
    selected_ = Panel::Tools;
    tucked_ = false;
    arrange();
    return true;
}

std::span<const Operation> operations() noexcept {
    using Code = Operation::Code;
    using enum Permission;
    static constexpr Field panel{"panel", "Panel", 0, panel_count - 1};
    static constexpr Field dock[]{panel, {"side","Side",0,1,"physical"},
                                  {"rank","int",0,panel_count - 1,"outer=0"}};
    static constexpr Field width[]{panel, {"dip","int",56,max_width_dip,"DIP"}};
    static constexpr Field open[]{panel, {"open","bool",0,1}};
    static constexpr Field flag[]{{"enabled","bool",0,1}};
    static constexpr Field tab[]{panel};
    static constexpr Field saved[]{{"saved","bytes",29,29,"SPD1"}};
    static constexpr Field view[]{{"width","int",1,INT_MAX,"px"}, {"height","int",1,INT_MAX,"px"},
                                  {"dpi","int",48,768,"dpi"}};
    static constexpr Field focus[]{{"part","Part",1,6}, {"panel","Panel",0,panel_count}};
    static constexpr Field key[]{{"key","Key",0,7}, {"text_input","bool",0,1}};
    static constexpr auto last = static_cast<std::uint64_t>(Modifier::Unknown);
    static constexpr Field modifiers[]{{"shift","Modifier",0,last}, {"control","Modifier",0,last},
                                       {"alt","Modifier",0,last}, {"meta","Modifier",0,last}};
    static constexpr Field samples[]{
        {"event","Event",0,3}, {"source","Source",0,1}, {"device","u32",0,UINT32_MAX},
        {"pointer","u32",0,UINT32_MAX}, {"time_us","u64",0,UINT64_MAX,"us"},
        {"x","int",INT_MIN,INT_MAX,"client_px"}, {"y","int",INT_MIN,INT_MAX,"client_px"},
        {"eraser","bool",0,1}, {"pressure","u16",0,UINT16_MAX,"normalized",true}};
    static constexpr Field pending[]{{"count","u32",0,UINT32_MAX}};
    static constexpr Stream pen{Source::Pen, 1, 1};
    static constexpr PointerSample example[]{
        {Event::Begin,pen,0,10,10,false,{}}, {Event::Move,pen,10,1279,10,false,0},
        {Event::End,pen,20,1279,10,false,{}}};
    static const Operation definitions[]{
        {Code::Inspect, "docking.inspect", u8"確定配置・保存列・表示・入力状態を読む", Read, {}, {}},
        {Code::Dock, "docking.place", u8"画面上の側と移動後の順位を指定する", Arrange, dock,
            Dock{Panel::Tools, Side::Right, 0}},
        {Code::Width, "docking.width", u8"希望幅を指定する", Arrange, width, Width{Panel::Tools,96}},
        {Code::Open, "docking.open", u8"パネルを開閉する", Arrange, open, Visibility{Panel::Color,false}},
        {Code::Mirror, "docking.left_handed", u8"配置を左右反転する", Arrange, flag, true},
        {Code::Detach, "docking.detach", u8"助手の別窓表示を指定する", Arrange, flag, true},
        {Code::Tuck, "docking.tuck", u8"パネルを一時退避する", Arrange, flag, true},
        {Code::Tab, "docking.tab", u8"退避タブを選ぶ", Arrange, tab, Panel::Layers, {320,480,96}},
        {Code::Restore, "docking.restore", u8"保存済みの配置を復元する", Arrange, saved, Workspace{}.save()},
        {Code::Reset, "docking.reset", u8"配置を初期化する", Arrange, {}, {}},
        {Code::Resize, "docking.viewport", u8"表示寸法と解像度を反映する", Input, view, Viewport{800,600,120}},
        {Code::Focus, "docking.focus", u8"表示中の操作部を選ぶ", Input, focus, Hit{Part::Header,Panel::Tools}},
        {Code::Key, "docking.key", u8"キーを一度押す", Input, key, KeyPress{Key::Next,false}},
        {Code::Modifiers, "docking.modifiers", u8"修飾キーの状態表示を更新する", Input, modifiers,
            Modifiers{Modifier::Latched}},
        {Code::Pointer, "docking.pointer", u8"一接触内の標本列を順に渡す", Input, samples, Samples{example}},
        {Code::Pending, "docking.pending", u8"未確認の件数だけを知らせる", Notify, pending, std::uint32_t{3}}
    };
    return definitions;
}

std::u8string_view recovery(Status status) noexcept {
    switch (status) {
    case Status::Ok: return {};
    case Status::Invalid: return u8"引数、フォーカス、表示状態を確認してください。";
    case Status::Unsupported: return u8"対応する操作、版、入力種別を確認してください。";
    case Status::Busy: return u8"進行中の操作が終了してから配置を確認してください。";
    case Status::Stale: return u8"現在の版と入力時刻を読み直し、操作済みか確認してください。";
    case Status::Denied: return u8"許可された操作だけを指定してください。";
    case Status::WrongTarget: return u8"対象の作業画面を確認してください。";
    case Status::WrongOwner: return u8"接触を開始した入力元を確認してください。";
    }
    return u8"状態を確認してください。";
}

Reply Workspace::execute(const Request& request, Permission grant) noexcept {
    using Code = Operation::Code;
    const auto list = operations();
    const auto it = std::find_if(list.begin(), list.end(),
                                 [&](const auto& op) { return op.id == request.id; });
    if (it == list.end() || request.version != it->version) return {Status::Unsupported, revision_};
    if (grant != it->permission) return {Status::Denied, revision_};
    if (request.workspace != id_) return {Status::WrongTarget, revision_};
    const auto& args = request.arguments;
    if (args.index() != it->example.index()) return {Status::Invalid, revision_};
    if (request.expected_revision && *request.expected_revision != revision_)
        return {Status::Stale, revision_};
    if (!request.expected_revision && it->requires_revision()) return {Status::Invalid, revision_};
    if (busy() && it->requires_idle()) return {Status::Busy, revision_};

    bool ok = false;
    switch (it->code) {
    case Code::Inspect: return {Status::Ok, revision_, state()};
    case Code::Dock: {
        const auto& [panel, side, rank] = std::get<Dock>(args);
        ok = dock(panel, side, rank);
        break;
    }
    case Code::Width: {
        const auto& [panel, dip] = std::get<Width>(args);
        ok = set_width(panel, dip);
        break;
    }
    case Code::Open: {
        const auto& [panel, open] = std::get<Visibility>(args);
        ok = set_open(panel, open);
        break;
    }
    case Code::Mirror: ok = set_left_handed(std::get<bool>(args)); break;
    case Code::Detach: ok = set_assistant_detached(std::get<bool>(args)); break;
    case Code::Tuck: ok = set_tucked(std::get<bool>(args)); break;
    case Code::Tab: ok = select_tab(std::get<Panel>(args)); break;
    case Code::Restore: ok = restore(std::get<SavedLayout>(args)); break;
    case Code::Reset: ok = reset(); break;
    case Code::Resize: ok = resize(std::get<Viewport>(args)); break;
    case Code::Focus: ok = set_focus(std::get<Hit>(args)); break;
    case Code::Key: {
        const auto& [code, editing] = std::get<KeyPress>(args);
        ok = key(code, editing);
        break;
    }
    case Code::Modifiers: ok = set_modifiers(std::get<Modifiers>(args)); break;
    case Code::Pointer: {
        const auto result = input(std::get<Samples>(args));
        return {result.status, revision_, {}, result};
    }
    case Code::Pending:
        set_pending_results(std::get<std::uint32_t>(args));
        return {Status::Ok, revision_};
    }
    return {ok ? Status::Ok : busy() ? Status::Busy : Status::Invalid, revision_};
}

} // namespace slopigment::studio::docking
