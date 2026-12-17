// SPDX-License-Identifier: Apache-2.0
#include "product/panels/sprite/detail.hpp"
#include "modules/pixel/module.hpp"
#include <algorithm>
#include <cstdlib>

namespace slopigment::studio::dockui::sprite_detail {
namespace {
constexpr std::array initial{
    Color{}, Color{40, 37, 58, 255}, Color{77, 68, 104, 255},
    Color{163, 87, 95, 255}, Color{229, 140, 97, 255}, Color{255, 222, 159, 255}
};

bool size_ok(Args a) {
    return a.size() == 2 && std::ranges::all_of(a, [](int v) { return v >= 1 && v <= SpritePanel::max_side; });
}
Result set_flag(bool& flag, Args a) {
    if (a.size() != 1 || (a[0] != 0 && a[0] != 1)) return invalid();
    const bool old = std::exchange(flag, a[0] == 1);
    return ready(old != flag);
}
Result plan_error(pixel::Status status) {
    switch (status) {
    case pixel::Status::Stale: return stale();
    case pixel::Status::Busy: return busy();
    case pixel::Status::TransparentMoved: return invalid(u8"透明番号 0 は固定です");
    case pixel::Status::NoMemory: return invalid(u8"色表を変更するためのメモリが不足しています");
    default: return invalid(u8"0～5 の番号を重複なく指定してください");
    }
}
} // namespace

Editor::Editor() {
    // No history bookkeeping allocations after a successful document edit.
    past_.reserve(Doc::max_history);
    future_.reserve(Doc::max_history);
}

sprite::Cell Editor::cell(int frame) const {
    return {doc->frames()[static_cast<std::size_t>(frame)].id, doc->layers().front().id};
}

bool Editor::inside(Point p) const {
    return p.x >= 0 && p.y >= 0 && p.x < state.width && p.y < state.height;
}

bool Editor::can_draw() const {
    return state.active && state.tab != SpriteTab::Proof && !state.picker &&
           !(state.protect && state.selected == 0);
}

void Editor::dimensions() {
    state.draft_width = state.width = doc->width();
    state.draft_height = state.height = doc->height();
    state.x = std::min(state.x, state.width - 1);
    state.y = std::min(state.y, state.height - 1);
}

void Editor::sync() {
    state.frames = static_cast<int>(doc->frames().size());
    state.undo = past_.size();
    state.redo = future_.size();
    if (state.width != doc->width() || state.height != doc->height()) dimensions();
}

void Editor::record(Step step) {
    if (past_.size() == Doc::max_history) past_.erase(past_.begin());
    past_.push_back(std::move(step));
    future_.clear();
    sync();
}

Result Editor::history(bool redo) {
    auto& from = redo ? future_ : past_;
    auto& to = redo ? past_ : future_;
    if (from.empty()) return invalid(redo ? u8"やり直せる編集がありません" : u8"取り消せる編集がありません");
    auto& step = from.back();
    if (step.other) {
        // Follow the selected colour, even if the artist picked another
        // role between a permutation and Undo.
        const auto role = std::ranges::find(state.slots, state.selected) - state.slots.begin();
        state.slots.swap(step.slots);
        state.selected = state.slots[static_cast<std::size_t>(role)];
        doc.swap(step.other);
    } else if (!(redo ? doc->redo() : doc->undo())) {
        return invalid(u8"履歴を確認できません");
    }
    if (step.before >= 0) state.frame = redo ? step.after : step.before;
    to.push_back(std::move(step));
    from.pop_back();
    sync();
    return ready(true);
}

Result Editor::permute(Op op, Args a, Origin origin) {
    // The local document identity is scoped to this editor. The caller
    // separately checks the host binding and the monotone panel sequence.
    const Target live{1, doc->revision(), cell(state.frame).layer};
    pixel::Request request{live, pixel::Reorder{a}};
    if (op == Op::Remap) request.command = pixel::Remap{a};
    const auto prepared = pixel::prepare(*doc, live, request, sprite::Access::Read, origin);
    if (!prepared.plan) return plan_error(prepared.status);
    const auto& plan = *prepared.plan;
    if (plan.identity()) return ready();

    // Only this editor can add frames, and they are independent duplicates.
    // Fail closed if a future opener supplies linked content.
    if (!plan.holds().empty()) return invalid(u8"参照を共有するコマには対応していません");
    auto next = Doc::load(doc->save());
    const Bounds area{0, 0, state.width, state.height};
    for (const auto source : plan.sources()) {
        auto result = plan.region(*doc, live, source, area);
        if (!result.edit) return plan_error(result.status);
        next->put_indices(source, area, result.edit->after.indices);
    }
    for (std::size_t i = 0; i < plan.after_palette().size(); ++i) {
        if (plan.before_palette()[i] != plan.after_palette()[i])
            next->set_color(static_cast<int>(i), plan.after_palette()[i]);
    }
    if (const auto status = plan.check(*doc, live); status != pixel::Status::Ok)
        return plan_error(status);

    Step step{std::move(next), state.slots};
    doc.swap(step.other);
    for (int& slot : state.slots) slot = plan.old_to_new()[static_cast<std::size_t>(slot)];
    state.selected = plan.old_to_new()[static_cast<std::size_t>(state.selected)];
    record(std::move(step));
    return ready(true);
}

bool Editor::packet(std::optional<Point> p, Event event) {
    Sample sample{};
    if (p) {
        const bool locked = state.protect && doc->pixel(cell(state.frame), p->x, p->y) == doc->transparent_index();
        sample = {p->x, p->y, static_cast<std::uint16_t>(locked ? 0 : 65535), true};
    }
    return !doc->ink(cell(state.frame), state.selected, {event, pointer_, sample}).empty();
}

Result Editor::begin(Point p, std::uint32_t pointer) {
    if (!inside(p) || !can_draw()) return invalid(u8"描画モードと透明保護を確認してください");
    pointer_ = pointer;
    previous_ = p;
    return ready(packet(p, Event::Begin));
}

bool Editor::move(std::optional<Point> p) {
    const auto last = std::exchange(previous_, p);
    if (p == last) return false;
    if (!state.protect || !p || !last) return packet(p, Event::Move);

    // Test every traversed pixel against the existing silhouette. Adjacent
    // samples and explicit pressure gaps keep the native pen inside it.
    const int dx = p->x - last->x, dy = p->y - last->y;
    const int n = std::max(std::abs(dx), std::abs(dy));
    bool changed = false;
    for (int i = 1; i <= n; ++i) {
        auto at = [=](int start, int delta) {
            return (2 * (start * n + i * delta) + n - 1) / (2 * n);
        };
        changed |= packet(Point{at(last->x, dx), at(last->y, dy)}, Event::Move);
    }
    return changed;
}

Result Editor::finish() {
    const bool edited = packet({}, Event::End);
    if (edited) {
        // Keep the magnified viewport stationary across consecutive strokes.
        if (previous_ && !(state.magnify && state.tab == SpriteTab::Draw)) {
            state.x = previous_->x;
            state.y = previous_->y;
        }
        record({{}, {}, state.frame, state.frame});
    }
    previous_.reset();
    return ready(edited);
}

void Editor::cancel() {
    if (doc && doc->drawing()) packet({}, Event::Cancel);
    previous_.reset();
}

Result Editor::execute(Op op, Args a, Origin origin) {
    if (op == Op::Enter) {
        if (!a.empty()) return invalid();
        if (state.active) return ready();
        if (!doc) doc = std::make_unique<Doc>(state.width, state.height, initial, 0);
        state.active = true;
        return ready(true);
    }
    if (!state.active) return invalid(u8"先にスプライト文書を開いてください");

    switch (op) {
    case Op::Leave:
        if (!a.empty()) return invalid();
        state.active = false;
        dimensions();
        return ready(true);
    case Op::Tab:
        if (a.size() != 1 || a[0] < 0 || a[0] > static_cast<int>(SpriteTab::Proof)) return invalid();
        if (state.tab == static_cast<SpriteTab>(a[0])) return ready();
        state.tab = static_cast<SpriteTab>(a[0]);
        dimensions();
        state.picker = false;
        return ready(true);
    case Op::Select: {
        if (a.size() != 1 || a[0] < 0 || a[0] >= static_cast<int>(state.slots.size())) return invalid();
        const bool changed = state.picker || state.selected != a[0];
        state.selected = a[0];
        state.picker = false;
        return ready(changed);
    }
    case Op::Grid: return set_flag(state.grid, a);
    case Op::Magnify: return set_flag(state.magnify, a);
    case Op::Protect: return set_flag(state.protect, a);
    case Op::Picker: return set_flag(state.picker, a);
    case Op::Pick:
    case Op::Cursor: {
        if (a.size() != 2 || !inside({a[0], a[1]})) return invalid();
        const auto old = state;
        state.x = a[0];
        state.y = a[1];
        if (op == Op::Pick) {
            state.selected = doc->pixel(cell(state.frame), state.x, state.y);
            state.picker = false;
        }
        return ready(old != state);
    }
    case Op::Stroke:
        if (a.empty() || a.size() > 8192 || a.size() % 2 || !can_draw()) return invalid();
        for (std::size_t i = 0; i < a.size(); i += 2)
            if (!inside({a[i], a[i + 1]})) return invalid(u8"文書内の座標を指定してください");
        begin({a[0], a[1]}, 0);
        for (std::size_t i = 2; i < a.size(); i += 2) move(Point{a[i], a[i + 1]});
        return finish();
    case Op::Reorder:
    case Op::Remap: return permute(op, a, origin);
    case Op::Color: {
        if (a.size() != 4 || a[0] < 1 || a[0] > 5 ||
            !std::ranges::all_of(a.subspan(1), [](int v) { return v >= 0 && v <= 255; }))
            return invalid(u8"描画色 1～5 と RGB 値を確認してください");
        const Color color{static_cast<std::uint8_t>(a[1]), static_cast<std::uint8_t>(a[2]),
                          static_cast<std::uint8_t>(a[3]), 255};
        if (color == doc->palette()[static_cast<std::size_t>(a[0])]) return ready();
        doc->set_color(a[0], color);
        record({});
        return ready(true);
    }
    case Op::Draft:
        if (!size_ok(a) || state.tab != SpriteTab::Dimensions) return invalid();
        if (a[0] == state.draft_width && a[1] == state.draft_height) return ready();
        state.draft_width = a[0];
        state.draft_height = a[1];
        return ready(true);
    case Op::Resize: {
        if (!size_ok(a)) return invalid(u8"幅と高さは 1～128 px です");
        const bool changed = a[0] != state.width || a[1] != state.height;
        if (changed) {
            doc->resize(a[0], a[1]);
            record({});
        }
        const bool pending = state.draft_width != a[0] || state.draft_height != a[1];
        dimensions();
        return ready(changed || pending);
    }
    case Op::Duplicate: {
        if (!a.empty() || state.frames >= SpritePanel::max_frames) return invalid(u8"最大 8 コマです");
        doc->duplicate_frame(cell(state.frame).frame);
        const int before = state.frame++;
        record({{}, {}, before, state.frame});
        return ready(true);
    }
    case Op::Frame:
        if (a.size() != 1 || a[0] < 0 || a[0] >= state.frames) return invalid();
        return ready(std::exchange(state.frame, a[0]) != a[0]);
    case Op::Shadows:
        if (a.size() != 1 || a[0] < 0 || a[0] > 2) return invalid();
        return ready(std::exchange(state.shadows, a[0]) != a[0]);
    case Op::Tile: return set_flag(state.tiled, a);
    case Op::Luminance: return set_flag(state.luminance, a);
    case Op::Actual: return set_flag(state.actual_size, a);
    case Op::Undo:
    case Op::Redo: return a.empty() ? history(op == Op::Redo) : invalid();
    default: return invalid();
    }
}
} // namespace slopigment::studio::dockui::sprite_detail
