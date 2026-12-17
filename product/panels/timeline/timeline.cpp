// SPDX-License-Identifier: Apache-2.0
#include "product/panels/timeline/detail.hpp"

#include <algorithm>
#include <limits>
#include <new>

namespace slopigment::studio::dockui::timeline {
namespace {

bool in_bounds(const Snapshot& s, Frame f) { return f && f <= s.sheet.rows.size(); }

bool valid_setup(Setup setup) {
    const auto [n, d] = setup.rate;
    return setup.frames && setup.frames <= ex::Sheet::max_rows &&
           d && d <= n && n <= 1'000'000 && n <= 1000u * d;
}

Result error(ex::Error reason) {
    using enum ex::Error;
    switch (reason) {
    case Stale: return refused(Verdict::Stale);
    case Busy: return refused(Verdict::Busy);
    case Protected: return {true, false, Verdict::Invalid, u8"原画・固定・保持・空白の範囲を確認してください"};
    case InvalidInterval: return {true, false, Verdict::Invalid, u8"保持を分けずに範囲を選んでください"};
    case InvalidTiming: return {true, false, Verdict::Invalid, u8"配分と区間の合計を確認してください"};
    case NoHistory: return {true, false, Verdict::Invalid, u8"該当する履歴がありません"};
    case Limit: return {true, false, Verdict::Invalid, u8"下書きの容量を超えます"};
    default: return refused(Verdict::Invalid);
    }
}

} // namespace

bool valid_origin(Origin o) {
    return o == Origin::Human || o == Origin::Assistant || o == Origin::Automation;
}

Verdict guard(const Context& c, Target expected) {
    if (&c.workspace.session() != &c.session) return Verdict::Invalid;
    const auto& doc = c.session.document();
    const auto target = check_proposal(doc.target(), c.target, false);
    if (target != Verdict::Ready) return target;
    return check_proposal(c.target, expected, c.busy || doc.drawing() ||
                          c.workspace.captured() || c.workspace.pending().has_value() ||
                          c.workspace.menu() || c.session.workspace().drawing());
}

Result refused(Verdict v) {
    if (v == Verdict::Stale) return {true, false, v, u8"原稿または露出表が変わりました。再確認してください"};
    if (v == Verdict::Busy) return {true, false, v, u8"進行中の操作を終えてください"};
    return {true, false, Verdict::Invalid, u8"露出表の対象と操作を確認してください"};
}

bool is_view_command(const Command& c) {
    return std::holds_alternative<Select>(c) || std::holds_alternative<Review>(c);
}

bool editable(const Snapshot& s, Frame frame) {
    if (!in_bounds(s, frame)) return false;
    const auto& slot = s.sheet.rows[frame - 1];
    if (slot.kind == Kind::Missing) return true;
    if (slot.kind != Kind::Inbetween) return false;
    return std::none_of(s.sheet.rows.begin(), s.sheet.rows.end(), [frame](const auto& other) {
        return other.kind == Kind::Hold && other.source == frame;
    });
}

Drawing::Drawing(const LayerModel& layers, Target t, const Drawing* shared)
    : original(t) {
    if (shared) {
        pixels = shared->pixels;
        thumb = shared->thumb;
        return;
    }
    pixels = std::make_shared<const Canvas>(layers.canvas(t.layer));
    // Bounded sampling only at explicit capture. Keep exact sparse alpha for
    // inspection. A miniature is a locator, never a test for an empty frame.
    const int w = layers.width(), h = layers.height(), extent = std::max(w, h);
    constexpr int sampling = 4;
    constexpr int grid = side * sampling;
    for (int y = 0; y < grid; ++y) {
        const int py = (2 * y + 1) * extent / (2 * grid) - (extent - h) / 2;
        for (int x = 0; x < grid; ++x) {
            const int px = (2 * x + 1) * extent / (2 * grid) - (extent - w) / 2;
            auto& a = thumb[static_cast<std::size_t>((y / sampling) * side + x / sampling)];
            a = std::max(a, static_cast<std::uint8_t>(pixels->alpha(px, py) >> 8));
        }
    }
}

bool Draft::read(Snapshot& s) const {
    s.setup = setup;
    s.opening = opening;
    s.radius = radius;
    s.revision = sheet.revision();
    const auto query = [&](ex::Command cmd) {
        return sheet.invoke({s.target, Origin::Human, ex::Access::Read},
                            {s.target, shot, s.revision, std::move(cmd)});
    };
    auto state = query(ex::Inspect{});
    s.undo = state.undo;
    s.redo = state.redo;
    if (state.error == ex::Error::NoSheet) return true;
    if (state.error != ex::Error::Ok) return false;
    s.sheet = std::get<ex::State>(std::move(state.value));
    auto timing = query(ex::Timing{});
    if (timing.error != ex::Error::Ok) return false;
    s.timing = std::get<std::vector<ex::Run>>(std::move(timing.value));
    const auto n = static_cast<Frame>(s.sheet.rows.size());
    s.setup = {n, s.sheet.range.rate};
    s.selected = std::clamp(selected, Frame{1}, n);
    if (n == 1) return true;

    // A key leads its following interval, except for the closing key.
    s.left = std::min(s.selected, n - 1);
    while (s.sheet.rows[s.left - 1].kind != Kind::Key) --s.left;
    s.right = s.left + 1;
    while (s.sheet.rows[s.right - 1].kind != Kind::Key) ++s.right;
    auto gaps = query(ex::Gaps{s.left, s.right});
    if (gaps.error != ex::Error::Ok) return false;
    s.pending = std::get<std::vector<Frame>>(std::move(gaps.value));
    return true;
}

void Draft::retain(const Snapshot& before, Change change) {
    auto count = before.undo;
    if (count == refs.size()) {
        std::move(refs.begin() + 1, refs.end(), refs.begin());
        --count;
    }
    refs[count++] = change;
    if (!before.redo && before.undo < refs.size()) return;
    // On a branch or history eviction the pre-edit rows plus the changed
    // IDs of every reachable step cover all remaining artwork, including
    // the new drawing. Moving the undo cursor itself discards nothing.
    for (auto& [_, art] : drawings) art.keep = false;
    const auto keep = [&](DrawingId id) {
        if (auto it = drawings.find(id); it != drawings.end()) it->second.keep = true;
    };
    for (const auto& slot : before.sheet.rows) keep(slot.drawing);
    for (std::size_t i = 0; i < count; ++i) {
        keep(refs[i].first);
        keep(refs[i].second);
    }
    std::erase_if(drawings, [](const auto& item) { return !item.second.keep; });
}

Result Draft::apply(const Context& c, Origin origin, const Request& r, const Snapshot& s,
                    std::size_t available) {
    const auto invalid = [] { return refused(Verdict::Invalid); };
    const auto view = [](bool changed) { return Result{true, changed, Verdict::Ready, {}}; };
    const auto& cmd = r.command;
    const auto& rows = s.sheet.rows;
    if (auto a = std::get_if<Select>(&cmd)) {
        if (!in_bounds(s, a->frame)) return invalid();
        selected = a->frame;
        return view(selected != s.selected);
    }
    if (auto a = std::get_if<Review>(&cmd)) {
        if (rows.empty() || (a->radius != 1 && a->radius != 3 && a->radius != 5)) return invalid();
        radius = a->radius;
        return view(radius != s.radius);
    }
    if (auto a = std::get_if<Setup>(&cmd)) {
        if (!rows.empty() || !valid_setup(*a) || (opening && a->frames == 1)) return invalid();
        setup = *a;
        return view(setup != s.setup);
    }

    const auto& layers = c.session.document().layers();
    // Different sheet numbers can be captured from the same committed
    // revision. Share its immutable pixels without merging the exposures.
    const auto* last = drawings.empty() ? nullptr : &drawings.rbegin()->second;
    const auto* shared = last && last->original == c.target ? last : nullptr;
    const auto can_store = [&] {
        return next < std::numeric_limits<DrawingId>::max() &&
               (shared ? 0 : layers.canvas(c.target.layer).tile_count()) + 1 <= available;
    };
    if (auto a = std::get_if<Opening>(&cmd)) {
        if (!rows.empty() || (a->remember && setup.frames == 1)) return invalid();
        if (a->expected != opening) return refused(Verdict::Stale);
        if (a->remember == bool(opening)) return view(false);
        if (a->remember) {
            if (!can_store()) return error(ex::Error::Limit);
            drawings.try_emplace(next, layers, c.target, shared);
            opening = next++;
        } else {
            drawings.erase(opening);
            opening = 0;
        }
        return view(true);
    }

    ex::Command edit;
    Change change{};
    bool capture = false;
    const auto* create = std::get_if<Create>(&cmd);
    const bool history = std::holds_alternative<ex::Undo>(cmd) || std::holds_alternative<ex::Redo>(cmd);
    if (create) {
        if (!rows.empty() || !valid_setup(create->setup) ||
            (opening && create->setup.frames == 1)) return invalid();
        if (create->opening != opening) return refused(Verdict::Stale);
        change = {opening ? opening : next, next};
        capture = true;
        edit = ex::Create{{1, create->setup.frames, create->setup.rate}, change.first, change.second};
    } else if (history) {
        if (opening) return invalid();
        if (std::holds_alternative<ex::Undo>(cmd)) edit = ex::Undo{};
        else edit = ex::Redo{};
    } else if (auto a = std::get_if<ex::Hold>(&cmd)) {
        edit = *a;
    } else if (auto a = std::get_if<ex::Retime>(&cmd)) {
        if (a->values.size() > rows.size()) return invalid();
        edit = *a;
    } else {
        const Frame f = std::visit([](const auto& a) -> Frame {
            if constexpr (requires { a.frame; }) return a.frame;
            else return 0;
        }, cmd);
        if (!in_bounds(s, f)) return invalid();
        const auto& old = rows[f - 1];
        if (!editable(s, f) && !(old.kind == Kind::Blank && std::holds_alternative<Pending>(cmd)))
            return error(ex::Error::Protected);
        ex::SetCell cell{f, Kind::Missing, 0};
        if (std::holds_alternative<Key>(cmd)) {
            capture = old.kind == Kind::Missing;
            cell = {f, Kind::Key, capture ? next : old.drawing};
        } else if (std::holds_alternative<Inbetween>(cmd)) {
            capture = true;
            cell = {f, Kind::Inbetween, next};
        } else if (std::holds_alternative<Protect>(cmd)) {
            if (old.kind != Kind::Inbetween) return invalid();
            cell = {f, Kind::Manual, old.drawing};
        } else if (auto a = std::get_if<Reuse>(&cmd)) {
            if (!in_bounds(s, a->from) || f == a->from || !rows[a->from - 1].drawing)
                return invalid();
            cell = {f, Kind::Inbetween, rows[a->from - 1].drawing};
        } else if (std::holds_alternative<Blank>(cmd)) {
            cell.kind = Kind::Blank;
        } else if (!std::holds_alternative<Pending>(cmd)) {
            return invalid();
        }
        change = {old.drawing, cell.drawing};
        edit = cell;
    }
    if (capture) {
        if (!can_store()) return error(ex::Error::Limit);
        drawings.try_emplace(next, layers, c.target, shared);
    }
    const auto reply = sheet.invoke({c.target, origin, ex::Access::Edit},
                                    {r.expected, shot, r.revision, std::move(edit), r.version});
    if (!reply.changed) {
        if (capture) drawings.erase(next);
        return reply.error == ex::Error::Ok ? view(false) : error(reply.error);
    }
    if (capture) ++next;
    if (create) {
        selected = 1;
        setup = create->setup;
        opening = 0;
    }
    if (!history) retain(s, change);
    return view(true);
}

Timeline::Timeline() : impl_(std::make_unique<Impl>()) {}
Timeline::~Timeline() = default;
gui::Text Timeline::title() const { return u8"タイムライン"; }

const Draft* Timeline::Impl::find(Target t) const {
    const auto it = drafts.find(layer(t));
    return it == drafts.end() ? nullptr : &it->second;
}

std::size_t Timeline::Impl::available_tiles() const {
    // Share a sparse pixel budget across layers. Charge one extra tile per
    // drawing for the miniature and container overhead.
    constexpr auto capacity = 128u * 1024u * 1024u / Canvas::tile_bytes();
    std::size_t used = 0;
    for (const auto& [_, draft] : drafts) {
        const Canvas* last = nullptr;
        for (const auto& entry : draft.drawings) {
            const auto* pixels = entry.second.pixels.get();
            // New IDs only share with the preceding ID. Removal preserves
            // the contiguity of each set of identical captures.
            used += (last == pixels ? 0 : pixels->tile_count()) + 1;
            last = pixels;
        }
    }
    return used >= capacity ? 0 : capacity - used;
}

const Snapshot* Timeline::Impl::current(const Context& c) {
    const auto v = guard(c, c.target);
    if (v != Verdict::Ready && v != Verdict::Busy) return nullptr;
    if (cached && cached->target == c.target) return &*cached;
    Snapshot s;
    s.target = c.target;
    if (const auto* draft = find(c.target); draft && !draft->read(s)) return nullptr;
    cached = std::move(s);
    return &*cached;
}

std::optional<Snapshot> Timeline::inspect(const Context& c) const {
    if (const auto* s = impl_->current(c)) return *s;
    return {};
}

std::optional<ex::View> Timeline::sample(const Context& c, std::uint64_t elapsed_us) const {
    const auto* s = impl_->current(c);
    if (!s || s->sheet.rows.empty()) return {};
    const auto* draft = impl_->find(c.target);
    const auto reply = draft->sheet.invoke({c.target, Origin::Human, ex::Access::Read},
        {s->target, Draft::shot, s->revision, ex::Sample{elapsed_us}});
    if (reply.error != ex::Error::Ok) return {};
    return std::get<ex::View>(reply.value);
}

std::optional<std::uint16_t> Timeline::alpha(const Context& c, Frame f, int x, int y) const {
    const auto& layers = c.session.document().layers();
    if (x < 0 || y < 0 || x >= layers.width() || y >= layers.height()) return {};
    const auto* s = impl_->current(c);
    if (!s || !in_bounds(*s, f)) return {};
    const auto& slot = s->sheet.rows[f - 1];
    if (slot.kind == Kind::Blank) return 0;
    if (slot.kind == Kind::Missing) return {};
    const auto* draft = impl_->find(c.target);
    return draft->drawings.at(slot.drawing).pixels->alpha(x, y);
}

Result Timeline::execute(const Context& c, Origin origin, const Request& r) {
    if (r.version != 1 || r.command.valueless_by_exception() || !valid_origin(origin))
        return refused(Verdict::Invalid);
    const auto v = guard(c, r.expected);
    if (v != Verdict::Ready) return refused(v);
    if (impl_->capture) return refused(Verdict::Busy);
    if (!is_view_command(r.command) && c.session.document().check(r.expected) != Verdict::Ready)
        return {true, false, Verdict::Invalid, u8"表示中でロックのない作画層を選んでください"};
    try {
        const auto* state = impl_->current(c);
        if (!state) return error(ex::Error::Limit);
        if (state->revision != r.revision) return refused(Verdict::Stale);
        auto& draft = impl_->drafts.try_emplace(Impl::layer(c.target), c.target).first->second;
        const bool capture = std::holds_alternative<Opening>(r.command) ||
                             std::holds_alternative<Create>(r.command) ||
                             std::holds_alternative<Key>(r.command) ||
                             std::holds_alternative<Inbetween>(r.command);
        auto result = draft.apply(c, origin, r, *state, capture ? impl_->available_tiles() : 0);
        if (result.changed) {
            impl_->cached.reset();
            impl_->bindings.clear();
        }
        return result;
    } catch (const std::bad_alloc&) {
        return error(ex::Error::Limit);
    }
}

} // namespace slopigment::studio::dockui::timeline

namespace slopigment::studio::dockui {
Ptr make_timeline() { return std::make_unique<timeline::Timeline>(); }
} // namespace slopigment::studio::dockui
