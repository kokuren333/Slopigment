// SPDX-License-Identifier: Apache-2.0
#include "modules/lasso/module.hpp"
#include "lasso_catalog.hpp"
#include <algorithm>
#include <new>

namespace slopigment::studio::lasso {
namespace {

// Consume consecutive rows with identical horizontal intervals as one band.
// A rectangular selection needs no per-pixel buffer or per-row commands.
std::span<const Run> take_band(std::span<const Run>& runs, int& bottom) {
    bottom = runs.front().y;
    const auto end = std::find_if(runs.begin(), runs.end(), [bottom](Run r) {
        return r.y != bottom;
    });
    const auto first = runs.first(static_cast<std::size_t>(end - runs.begin()));
    do {
        runs = runs.subspan(first.size());
        ++bottom;
    } while (runs.size() >= first.size() &&
             (runs.size() == first.size() || runs[first.size()].y != bottom) &&
             std::equal(first.begin(), first.end(), runs.begin(), [bottom](Run a, Run b) {
                 return b.y == bottom && a.left == b.left && a.right == b.right;
             }));
    return first;
}

Reply stage(transform::Selection& selection, const transform::State& state, Origin origin,
            Stage request, transform::Live live, std::stop_token stop) {
    if (state.owner) return {Status::Busy};
    if (live.locked) return {Status::Locked};
    const auto mode = request.mode;
    if (mode != Mode::Replace && mode != Mode::Add && mode != Mode::Subtract &&
        mode != Mode::Intersect) return {Status::Invalid};
    const Bounds source = state.committed.source;
    const auto raster = rasterize(source, request.contours, stop);
    if (raster.status != Status::Ok) return {raster.status};
    if (raster.runs.empty()) return {Status::Invalid}; // A tap cannot erase a selection.

    const auto begin = selection.execute(state.token, origin, transform::Begin{}, live);
    if (begin.status != Status::Ok) return {begin.status};
    Reply reply{Status::Ok, begin.state, {}, raster.bounds, raster.selected};
    const auto fill = [&](Bounds box, int gray) {
        if (box.empty() || reply.status != Status::Ok) return;
        if (stop.stop_requested()) {
            reply.status = Status::Canceled;
            return;
        }
        // Transform can preflight the tile cost of the entire rectangle.
        const auto w = selection.execute(reply.state->token, origin,
                                         transform::FillMask{box, gray}, live);
        reply.status = w.status;
        if (w.status == Status::Ok) {
            reply.state = w.state;
            reply.dirty.include(w.dirty);
        }
    };

    // Binary operand, possibly fractional old mask. Leave the preserved
    // portion untouched, including every intermediate coverage value.
    const bool clear_outside = mode == Mode::Replace || mode == Mode::Intersect;
    std::span<const Run> runs = raster.runs;
    int previous = source.top;
    while (!runs.empty() && reply.status == Status::Ok) {
        const int top = runs.front().y;
        int bottom;
        const auto row = take_band(runs, bottom);
        if (clear_outside) fill({source.left, previous, source.right, top}, 0);
        int x = source.left;
        for (const Run r : row) {
            if (reply.status != Status::Ok) break;
            if (clear_outside) fill({x, top, r.left, bottom}, 0);
            if (mode != Mode::Intersect)
                fill({r.left, top, r.right, bottom}, mode == Mode::Subtract ? 0 : 65535);
            x = r.right;
        }
        if (clear_outside) fill({x, top, source.right, bottom}, 0);
        previous = bottom;
    }
    if (clear_outside) fill({source.left, previous, source.right, source.bottom}, 0);
    if (reply.status == Status::Ok && stop.stop_requested()) reply.status = Status::Canceled;
    if (reply.status == Status::Ok) return reply;

    // Only our own edit can be open here. Discard provisional tiles, keep
    // both history branches, and report the new sequence.
    const auto rollback = selection.execute(reply.state->token, origin, transform::Cancel{}, live);
    return {rollback.status == Status::Ok ? reply.status : rollback.status, rollback.state};
}

bool contains(Bounds outer, Bounds r) {
    return !r.empty() && outer.left <= r.left && outer.top <= r.top &&
           outer.right >= r.right && outer.bottom >= r.bottom;
}

std::size_t area(Bounds r) {
    return static_cast<std::size_t>(r.right - r.left) * static_cast<std::size_t>(r.bottom - r.top);
}
std::size_t index(Bounds r, int x, int y) {
    return static_cast<std::size_t>((y - r.top) * (r.right - r.left) + x - r.left);
}
Bounds expand(Bounds r, int by, Bounds source) {
    return {std::max(r.left - by, source.left), std::max(r.top - by, source.top),
            std::min(r.right + by, source.right), std::min(r.bottom + by, source.bottom)};
}

Reply review(transform::Selection& selection, const transform::State& state, Origin origin,
             Review request, transform::Live live, std::stop_token stop) {
    const Bounds source = state.committed.source, r = request.region;
    if (!contains(source, r) || request.opacity < 0 || request.opacity > 65535 ||
        request.tolerance < 0 || request.tolerance > 1) return {Status::Invalid};
    if (area(r) > max_review_pixels) return {Status::Limit};
    const auto& ref = request.reference;
    // One extra pixel finds the outside of a contour, even at a window seam.
    const Bounds context = expand(r, 1 + (ref ? request.tolerance : 0), source);
    if (ref && (!contains(source, ref->source) || !contains(ref->source, context) ||
                ref->mask.size() != area(ref->source))) return {Status::Invalid};
    const auto read = selection.execute(state.token, origin, transform::Preview{context, 1, true}, live);
    if (read.status != Status::Ok) return {read.status};
    if (stop.stop_requested()) return {Status::Canceled};

    const auto sample = [&](int x, int y, bool reference) -> std::uint16_t {
        if (x < source.left || x >= source.right || y < source.top || y >= source.bottom) return 0;
        if (reference) return ref->mask[index(ref->source, x, y)];
        return read.pixels[index(context, x, y)].mask;
    };
    const auto edge = [&](int x, int y, bool reference) {
        return sample(x, y, reference) &&
               (!sample(x - 1, y, reference) || !sample(x + 1, y, reference) ||
                !sample(x, y - 1, reference) || !sample(x, y + 1, reference));
    };
    const auto near_edge = [&](int x, int y, bool reference) {
        if (request.tolerance == 0) return false;
        for (int j = y - 1; j <= y + 1; ++j)
            for (int i = x - 1; i <= x + 1; ++i)
                if (edge(i, j, reference)) return true;
        return false;
    };

    Reply reply{Status::Ok, read.state, {}, r};
    reply.pixels.reserve(area(r));
    if (ref) reply.comparison.emplace();
    for (int y = r.top; y < r.bottom; ++y) {
        if (stop.stop_requested()) return {Status::Canceled};
        for (int x = r.left; x < r.right; ++x) {
            const auto value = sample(x, y, false);
            const bool outline = edge(x, y, false);
            const bool other = ref && edge(x, y, true);
            reply.selected += value != 0;
            reply.pixels.push_back({value, static_cast<std::uint16_t>(outline ? request.opacity : 0),
                                    outline, ref && outline != other});
            if (!ref) continue;
            auto& c = *reply.comparison;
            const bool wanted = sample(x, y, true) != 0;
            c.extra += value && !wanted;
            c.missing += !value && wanted;
            c.edges += outline;
            c.reference_edges += other;
            c.matched += outline && (other || near_edge(x, y, true));
            c.reference_matched += other && (outline || near_edge(x, y, false));
        }
    }
    if (stop.stop_requested()) return {Status::Canceled};
    return reply;
}

} // namespace

std::optional<double> Comparison::boundary_f1() const noexcept {
    if (!edges || !reference_edges) return std::nullopt;
    if (!matched || !reference_matched) return 0.0;
    const auto a = static_cast<double>(matched), b = static_cast<double>(reference_matched);
    return 2 * a * b / (a * static_cast<double>(reference_edges) + b * static_cast<double>(edges));
}

Reply execute(transform::Selection& selection, transform::Token expected, Origin origin,
              const Command& command, transform::Live live, std::stop_token stop) try {
    if (command.valueless_by_exception()) return {Status::Invalid};
    if (stop.stop_requested()) return {Status::Canceled};
    // Inspect normally allows recovery from an old sequence. Edits and
    // comparisons must never take that shortcut.
    if (expected != selection.state().token) return {Status::Stale};
    const auto check = selection.execute(expected, origin, transform::Inspect{}, live);
    if (check.status != Status::Ok) return {check.status};
    if (const auto* s = std::get_if<Stage>(&command))
        return stage(selection, *check.state, origin, *s, live, stop);
    return review(selection, *check.state, origin, std::get<Review>(command), live, stop);
} catch (const std::bad_alloc&) {
    return {Status::Limit};
}

Reply execute_named(transform::Selection& selection, transform::Token expected, Origin origin,
                    std::string_view id, std::uint32_t version, const Command& command,
                    transform::Live live, std::stop_token stop) {
    if (version != catalog::version || command.valueless_by_exception() ||
        id != (std::holds_alternative<Stage>(command) ? catalog::stage : catalog::review))
        return {Status::Unsupported};
    return execute(selection, expected, origin, command, live, stop);
}

std::string_view operations_json() noexcept { return catalog::json; }

} // namespace slopigment::studio::lasso
