// SPDX-License-Identifier: Apache-2.0
#include "modules/exposure/module.hpp"
#include <algorithm>
#include <array>
#include <iterator>
#include <limits>
#include <new>
#include <set>
#include <type_traits>
#include <utility>

namespace slopigment::studio::exposure {
namespace {

Error validate(ShotRange range) {
    if (!range.first || range.last < range.first) return Error::InvalidRange;
    if (range.last - range.first >= Sheet::max_rows) return Error::Limit;
    const auto [n, d] = range.rate;
    // 1..1000 fps keeps every sprite duration positive. The component limit
    // also bounds the remainder product in the microsecond clock.
    if (!d || n > 1'000'000 || n < d || n > 1000u * d) return Error::InvalidRate;
    return Error::Ok;
}

bool inside(const State& s, Frame f) {
    return f && f <= s.rows.size();
}

bool anchor(Kind kind) {
    return kind == Kind::Key || kind == Kind::Manual || kind == Kind::Inbetween;
}

Error edit(State& s, const Create& c) {
    if (!s.rows.empty()) return Error::AlreadyExists;
    if (const auto error = validate(c.range); error != Error::Ok) return error;
    if (c.playback != sprite::Playback::Once && c.playback != sprite::Playback::Loop)
        return Error::InvalidTiming;
    const auto count = c.range.last - c.range.first + 1;
    if (!c.first || !c.last || ((count == 1 || c.still) && c.first != c.last))
        return Error::InvalidDrawing;
    s.range = c.range;
    s.still = c.still;
    s.playback = c.playback;
    s.rows.assign(count, c.still ? Slot{Kind::Hold, c.first, 1} : Slot{});
    s.rows.front() = {Kind::Key, c.first, 1};
    s.rows.back() = {Kind::Key, c.last, count};
    return Error::Ok;
}

Error edit(State& s, const SetCell& c) {
    if (!inside(s, c.frame)) return Error::InvalidRange;
    if (!anchor(c.kind) && c.kind != Kind::Missing && c.kind != Kind::Blank)
        return Error::InvalidCell;
    if (anchor(c.kind) != (c.drawing != 0)) return Error::InvalidDrawing;
    auto& row = s.rows[c.frame - 1];
    if (row.kind == Kind::Key || row.kind == Kind::Manual || row.kind == Kind::Hold)
        return Error::Protected;
    if (c.kind == row.kind && c.drawing == row.drawing) return Error::Ok;
    if (row.kind == Kind::Blank && c.kind != Kind::Missing) return Error::Protected;
    if (row.cue && (c.kind == Kind::Blank || c.kind == Kind::Key)) return Error::Protected;
    // A replacement is local. It may never implicitly change other exposures.
    if (row.kind == Kind::Inbetween && std::any_of(s.rows.begin(), s.rows.end(),
            [&](const Slot& r) { return r.kind == Kind::Hold && r.source == c.frame; }))
        return Error::Protected;
    row = {c.kind, c.drawing, c.drawing ? c.frame : 0, row.cue};
    return Error::Ok;
}

Error edit(State& s, const Hold& c) {
    if (!inside(s, c.anchor) || !inside(s, c.first) || !c.count ||
        c.count > s.rows.size() - c.first + 1 || c.anchor < c.first ||
        c.anchor - c.first >= c.count)
        return Error::InvalidRange;
    const Slot source = s.rows[c.anchor - 1];
    if (!anchor(source.kind)) return Error::InvalidCell;
    if (s.still) return Error::Protected;
    for (auto& row : s.rows)
        if (row.kind == Kind::Hold && row.source == c.anchor) row = {};
    for (Frame i = c.first; i < c.first + c.count; ++i) {
        if (i == c.anchor) continue;
        auto& row = s.rows[i - 1];
        if (row != Slot{}) return Error::Protected;
        row = {Kind::Hold, source.drawing, c.anchor};
    }
    return Error::Ok;
}

Error edit(State& s, const Retime& c) {
    if (!inside(s, c.first) || !inside(s, c.last) || c.first > c.last)
        return Error::InvalidRange;
    if (c.notation != Notation::Counts && c.notation != Notation::Starts)
        return Error::InvalidTiming;
    if (s.still) return Error::Protected;
    const auto selected = [&](Frame f) { return c.first <= f && f <= c.last; };
    std::vector<Slot> drawings;
    for (Frame f = 1; f <= s.rows.size(); ++f) {
        const auto& row = s.rows[f - 1];
        if (row.kind == Kind::Hold && selected(f) != selected(row.source))
            return Error::InvalidInterval;
        if (!selected(f)) continue;
        if (row.kind == Kind::Blank || (row.kind == Kind::Missing && row.cue))
            return Error::Protected;
        if (anchor(row.kind)) drawings.push_back(row);
    }
    if (drawings.empty() || drawings.size() != c.values.size()) return Error::InvalidTiming;
    if (c.notation == Notation::Counts) {
        std::uint64_t total = 0;
        for (Frame count : c.values) {
            if (!count) return Error::InvalidTiming;
            total += count;
        }
        if (total != c.last - c.first + 1) return Error::InvalidTiming;
    } else {
        if (c.values.front() != c.first || c.values.back() > c.last)
            return Error::InvalidTiming;
        for (std::size_t i = 1; i < c.values.size(); ++i)
            if (c.values[i] <= c.values[i - 1]) return Error::InvalidTiming;
    }

    // A start is the first visible frame, even for a closing key held backwards.
    // Work on the detached copy so a late collision rejects the whole request.
    Frame start = c.first;
    for (std::size_t i = 0; i < drawings.size(); ++i) {
        const Frame end = c.notation == Notation::Counts ? start + c.values[i] :
            (i + 1 < c.values.size() ? c.values[i + 1] : c.last + 1);
        auto row = drawings[i];
        if (row.source < start || row.source >= end) {
            if (row.kind != Kind::Inbetween) return Error::Protected;
            row.source = start;
        }
        std::fill(s.rows.begin() + (start - 1), s.rows.begin() + (end - 1),
                  Slot{Kind::Hold, row.drawing, row.source});
        s.rows[row.source - 1] = row;
        start = end;
    }
    return Error::Ok;
}

Error edit(State& s, const Conform& c) {
    if (const auto error = validate(c.range); error != Error::Ok) return error;
    const auto count = c.range.last - c.range.first + 1;
    if (s.rows.size() != count) {
        const auto opening = s.rows.front().drawing, closing = s.rows.back().drawing;
        if (s.still) {
            const Create still{c.range, opening, closing, true, s.playback};
            s.rows.clear();
            return edit(s, still);
        }
        if (count == 1 && opening != closing) return Error::Protected;
        // Do not trim work or separate the closing key from an existing hold.
        for (Frame f = 2; f < s.rows.size(); ++f) {
            const auto& row = s.rows[f - 1];
            if ((f >= count && row != Slot{}) || row.source == s.rows.size())
                return Error::Protected;
        }
        if (s.rows.size() > 1) s.rows.back() = {};
        s.rows.resize(count);
        s.rows.back() = {Kind::Key, closing, count};
    }
    s.range = c.range;
    return Error::Ok;
}

Error edit(State& s, const SetWidthCue& c) {
    if (!inside(s, c.frame)) return Error::InvalidRange;
    if (c.cue && !c.cue->width_q8) return Error::InvalidGuide;
    auto& row = s.rows[c.frame - 1];
    if (row.kind != Kind::Missing && row.kind != Kind::Inbetween && row.kind != Kind::Manual)
        return Error::Protected;
    row.cue = c.cue;
    return Error::Ok;
}

Error read(const State& s, const Inspect&, LayerId, Value& value) {
    value = s;
    return Error::Ok;
}

Error read(const State& s, const Timing&, LayerId, Value& value) {
    std::vector<Run> runs;
    for (Frame i = 0; i < s.rows.size(); ++i) {
        const auto& row = s.rows[i];
        // Reusing an artwork ID is not itself a hold. Keep empty rows explicit.
        if (row.source && !runs.empty() && runs.back().source == row.source) {
            ++runs.back().count;
        } else {
            const auto kind = row.source ? s.rows[row.source - 1].kind : row.kind;
            runs.push_back({i + 1, 1, kind, row.drawing, row.source});
        }
    }
    value = std::move(runs);
    return Error::Ok;
}

Error read(const State& s, const Gaps& c, LayerId, Value& value) {
    if (!inside(s, c.left) || !inside(s, c.right)) return Error::InvalidRange;
    if (c.left >= c.right || s.rows[c.left - 1].kind != Kind::Key ||
        s.rows[c.right - 1].kind != Kind::Key) return Error::InvalidInterval;
    std::vector<Frame> gaps;
    for (Frame f = c.left + 1; f < c.right; ++f) {
        const auto kind = s.rows[f - 1].kind;
        if (kind == Kind::Key) return Error::InvalidInterval;
        if (kind == Kind::Missing) gaps.push_back(f);
    }
    value = std::move(gaps);
    return Error::Ok;
}

Error read(const State& s, const References& c, LayerId, Value& value) {
    if (!inside(s, c.frame)) return Error::InvalidRange;
    const auto& row = s.rows[c.frame - 1];
    if (row.kind != Kind::Missing && row.kind != Kind::Inbetween && row.kind != Kind::Manual)
        return Error::InvalidCell;
    // Endpoint keys are invariant. Never use the nearest held or blank row.
    Frame left = c.frame, right = c.frame;
    while (s.rows[left - 1].kind != Kind::Key) --left;
    while (s.rows[right - 1].kind != Kind::Key) ++right;
    const auto pins = c.align.value_or(Registration{});
    const auto reference = [&](Frame frame, Point pin) {
        return Reference{frame, s.rows[frame - 1].drawing,
                         std::int64_t{pins.destination.x} - pin.x,
                         std::int64_t{pins.destination.y} - pin.y};
    };
    value = Guides{reference(left, pins.left), reference(right, pins.right), row.cue};
    return Error::Ok;
}

// floor(us * n / (1e6 * d)), without multiplying an unbounded timestamp.
// The quotient term cannot exceed us. The remaining product is below 1e18.
std::uint64_t elapsed_frames(std::uint64_t us, Rate rate) {
    const auto period = 1'000'000ULL * rate.denominator;
    return us / period * rate.numerator + us % period * rate.numerator / period;
}

Error read(const State& s, const Sample& c, LayerId, Value& value) {
    auto index = elapsed_frames(c.elapsed_us, s.range.rate);
    if (c.clock == Clock::Sequence) {
        const auto offset = s.range.first - 1;
        if (index < offset || index >= s.range.last) return Error::InvalidRange;
        index -= offset;
    } else if (c.clock == Clock::Shot) {
        if (s.playback == sprite::Playback::Loop) index %= s.rows.size();
        else if (index >= s.rows.size()) index = s.rows.size() - 1;
    } else return Error::InvalidTiming;
    const auto i = static_cast<Frame>(index);
    auto row = s.rows[i];
    row.cue.reset(); // working annotations stay out of playback
    value = View{i + 1, s.range.first + i, row};
    return Error::Ok;
}

// First integer millisecond belonging to the next frame. A uint32 frame
// number times 1000 times the maximum denominator fits uint64.
std::uint64_t boundary_ms(Frame frames, Rate rate) {
    return (std::uint64_t{frames} * 1000 * rate.denominator + rate.numerator - 1) /
           rate.numerator;
}

Error read(const State& s, const PlanSprite& c, LayerId layer, Value& value) {
    if (c.frames.size() != s.rows.size()) return Error::InvalidBinding;
    if (c.clock != Clock::Shot && c.clock != Clock::Sequence) return Error::InvalidTiming;
    const auto offset = c.clock == Clock::Sequence ? s.range.first - 1 : 0;
    SpritePlan plan;
    plan.start_ms = boundary_ms(offset, s.range.rate);
    auto previous = plan.start_ms;
    std::set<sprite::FrameId> ids;
    plan.times.reserve(c.frames.size());
    for (Frame i = 0; i < c.frames.size(); ++i) {
        const auto id = c.frames[i];
        if (!id || !ids.insert(id).second) return Error::InvalidBinding;
        const auto next = boundary_ms(offset + (i + 1), s.range.rate);
        plan.times.push_back({id, static_cast<std::int64_t>(next - previous)});
        previous = next;
        const auto& row = s.rows[i];
        if (row.kind == Kind::Hold)
            plan.holds.push_back({{id, layer}, c.frames[row.source - 1]});
        if (row.kind == Kind::Missing) plan.missing.push_back(id);
        if (row.kind == Kind::Blank) plan.blank.push_back(id);
    }
    value = std::move(plan);
    return Error::Ok;
}

} // namespace

std::string_view operation_id(const Command& command) noexcept {
    static constexpr std::array ids{
        "exposure.create", "exposure.cell.set", "exposure.hold", "exposure.retime",
        "exposure.conform", "exposure.cue.set", "exposure.undo", "exposure.redo",
        "exposure.inspect", "exposure.timing", "exposure.gaps", "exposure.references",
        "exposure.sample", "exposure.sprite_plan"
    };
    static_assert(ids.size() == std::variant_size_v<Command>);
    return command.valueless_by_exception() ? "" : ids[command.index()];
}

std::string_view error_id(Error error) noexcept {
    static constexpr std::array names{
        "ok", "unsupported", "invalid_target", "stale", "denied", "busy", "locked",
        "no_sheet", "already_exists", "invalid_range", "invalid_rate", "invalid_drawing",
        "invalid_cell", "protected", "invalid_interval", "invalid_timing", "invalid_guide",
        "invalid_binding", "no_history", "limit"
    };
    static_assert(names.size() == static_cast<std::size_t>(Error::Limit) + 1);
    const auto index = static_cast<std::size_t>(error);
    return index < names.size() ? names[index] : "unknown";
}

Sheet::Sheet(std::uint64_t document, LayerId layer, ShotId shot)
    : document_(document), layer_(layer), shot_(shot) {}

Reply Sheet::invoke(const Context& context, const Request& request) {
    const auto result = [&](Error error, bool changed = false, Value value = {}) {
        return Reply{error, revision_, undo_.size(), redo_.size(), changed, std::move(value)};
    };
    if (request.version != 1 || request.command.valueless_by_exception())
        return result(Error::Unsupported);
    if (!shot_ || !request.shot || !document_ || !layer_) return result(Error::InvalidTarget);
    if ((context.origin != Origin::Human && context.origin != Origin::Assistant &&
         context.origin != Origin::Automation) ||
        (context.access != Access::Read && context.access != Access::Edit))
        return result(Error::Denied);
    const auto verdict = check_proposal(context.live, request.expected, context.drawing);
    if (verdict == Verdict::Invalid) return result(Error::InvalidTarget);
    if (verdict == Verdict::Stale || request.shot != shot_ || request.revision != revision_ ||
        context.live.document != document_ || context.live.layer != layer_)
        return result(Error::Stale);

    try {
        return std::visit([&](const auto& command) -> Reply {
            using T = std::decay_t<decltype(command)>;
            if constexpr (requires(Value& v) { read(current_, command, layer_, v); }) {
                if (current_.rows.empty()) return result(Error::NoSheet);
                Value value;
                const auto error = read(current_, command, layer_, value);
                return result(error, false, std::move(value));
            } else {
                if (context.access != Access::Edit) return result(Error::Denied);
                if (verdict == Verdict::Busy) return result(Error::Busy);
                if (context.locked) return result(Error::Locked);
                if (revision_ == std::numeric_limits<std::uint64_t>::max())
                    return result(Error::Limit);
                if constexpr (std::is_same_v<T, Undo> || std::is_same_v<T, Redo>) {
                    constexpr bool undo = std::is_same_v<T, Undo>;
                    auto& from = undo ? undo_ : redo_;
                    auto& to = undo ? redo_ : undo_;
                    if (from.empty()) return result(Error::NoHistory);
                    std::swap(current_, from.back());
                    to.splice(to.end(), from, std::prev(from.end()));
                } else {
                    if (current_.rows.empty() && !std::is_same_v<T, Create>)
                        return result(Error::NoSheet);
                    State next = current_;
                    const auto error = edit(next, command);
                    if (error != Error::Ok || next == current_) return result(error);
                    undo_.push_back(std::move(current_));
                    current_ = std::move(next);
                    if (undo_.size() > max_history) undo_.pop_front();
                    redo_.clear();
                }
                ++revision_;
                return result(Error::Ok, true);
            }
        }, request.command);
    } catch (const std::bad_alloc&) {
        return result(Error::Limit);
    }
}

} // namespace slopigment::studio::exposure
