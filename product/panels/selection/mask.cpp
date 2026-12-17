// SPDX-License-Identifier: Apache-2.0
#include "product/panels/selection/detail.hpp"
#include <algorithm>
#include <bit>
#include <new>

namespace slopigment::studio::dockui::selection {
namespace {
// Use tile addresses as read hints only. Even far apart islands on a large
// document must not lead to a read of the entire enclosing rectangle.
Status candidates(const Summary& previous, Bounds page, const lasso::Reply& staged,
                  lasso::Stage request, std::vector<Point>& out) {
    const int columns = (page.right + tile_side - 1) / tile_side;
    const int lines = (page.bottom + tile_side - 1) / tile_side;
    std::vector<bool> visit(static_cast<std::size_t>(columns * lines));
    const auto mark = [&](int x, int y) {
        visit[static_cast<std::size_t>(y * columns + x)] = true;
    };
    const auto r = staged.region;
    if (request.mode != Mode::Replace) {
        for (auto p : previous.tiles) {
            if (request.mode == Mode::Intersect &&
                (p.x >= r.right || p.y >= r.bottom ||
                 p.x + tile_side <= r.left || p.y + tile_side <= r.top)) continue;
            mark(p.x / tile_side, p.y / tile_side);
        }
    }
    if (request.mode == Mode::Replace || request.mode == Mode::Add) {
        const auto area = std::size_t(r.right - r.left) * std::size_t(r.bottom - r.top);
        if (area > lasso::max_review_pixels && area / 4 > staged.selected) {
            // Stage returns the operand box. Recover just its occupied tiles
            // for large sparse operands with the engine's own scan converter.
            auto raster = lasso::rasterize(page, request.contours);
            if (raster.status != Status::Ok) return raster.status;
            for (const auto& run : raster.runs)
                for (int x = run.left / tile_side; x <= (run.right - 1) / tile_side; ++x)
                    mark(x, run.y / tile_side);
        } else {
            for (int y = r.top / tile_side; y <= (r.bottom - 1) / tile_side; ++y)
                for (int x = r.left / tile_side; x <= (r.right - 1) / tile_side; ++x) mark(x, y);
        }
    }
    for (int y = 0; y < lines; ++y)
        for (int x = 0; x < columns; ++x)
            if (visit[static_cast<std::size_t>(y * columns + x)]) out.push_back({x * tile_side, y * tile_side});
    return Status::Ok;
}
} // namespace

Mask::Mask(const LayerModel& layers, Target target, Bounds page)
    : engine(layers, target, {page, {}}, 0) {}

const Summary& Mask::current() const {
    return draft ? *draft : history[engine.state().undo_count];
}

transform::Live Mask::live() const {
    // The outer editor has checked the live ink target and lock. This nested
    // transform tracks its own revision, never supplied to integration::Session.
    return {engine.state().token.target};
}

const DisplayTile* Mask::find(Point p) const {
    const auto it = std::ranges::lower_bound(image, p, [](Point a, Point b) {
        return a.y == b.y ? a.x < b.x : a.y < b.y;
    }, &DisplayTile::at);
    return it != image.end() && it->at == p ? &*it : nullptr;
}

Status Mask::read(Origin origin, std::span<const Point> tiles, Summary* output, Bounds changed) try {
    const auto state = engine.state();
    changed.include(dirty_);
    std::vector<DisplayTile> next;
    next.reserve(std::min(tiles.size(), transform::Selection::max_tiles));
    for (auto p : tiles) {
        const Bounds clip{p.x, p.y, std::min(p.x + tile_side, state.page.right),
                         std::min(p.y + tile_side, state.page.bottom)};
        // The placement is always identity. Only touched tiles need fresh
        // source samples, including after several undisplayed undo steps.
        if (changed.empty() || clip.right <= changed.left || clip.bottom <= changed.top ||
            p.x >= changed.right || p.y >= changed.bottom) {
            const auto* previous = find(p);
            if (!previous) continue;
            next.push_back(*previous);
        } else {
            const auto read = engine.execute(state.token, origin, transform::Preview{clip, 1, true}, live());
            if (read.status != Status::Ok) return read.status;
            DisplayTile tile{p};
            std::size_t index = 0;
            for (int y = p.y; y < clip.bottom; ++y) {
                auto& row = tile.bits[static_cast<std::size_t>(y - p.y)];
                for (int x = p.x; x < clip.right; ++x)
                    if (read.pixels[index++].mask) row |= std::uint64_t{1} << (x - p.x);
                if (!row) continue;
                tile.count += static_cast<std::size_t>(std::popcount(row));
                tile.bounds.include({p.x + std::countr_zero(row), y,
                                     p.x + tile_side - std::countl_zero(row), y + 1});
            }
            if (!tile.count) continue;
            next.push_back(tile);
        }
        if (output) {
            output->count += next.back().count;
            output->bounds.include(next.back().bounds);
            output->tiles.push_back(p);
        }
    }
    image = std::move(next);
    dirty_ = {};
    return Status::Ok;
} catch (const std::bad_alloc&) {
    return Status::Limit;
}

Status Mask::cache() {
    const auto& summary = current();
    if (dirty_.empty()) return Status::Ok;
    return read(engine.state().owner.value_or(Origin::Human), summary.tiles, nullptr);
}

Status Mask::stage(Origin origin, lasso::Stage request) {
    const auto state = engine.state();
    const auto result = lasso::execute(engine, state.token, origin, request, live());
    if (result.status != Status::Ok) return result.status;

    // Publish the summary and its rendering together. A failed read never
    // leaves an invisible pending edit or replaces the previous mask.
    Status status;
    try {
        std::vector<Point> tiles;
        Summary next;
        status = candidates(current(), state.page, result, request, tiles);
        if (status == Status::Ok) status = read(origin, tiles, &next, result.dirty);
        if (status == Status::Ok) draft.emplace(std::move(next));
    } catch (const std::bad_alloc&) {
        status = Status::Limit;
    }
    if (status != Status::Ok) (void)engine.execute(engine.state().token, origin, transform::Cancel{}, live());
    return status;
}

Status Mask::clear(Origin origin) {
    const auto state = engine.state();
    const auto begin = engine.execute(state.token, origin, transform::Begin{}, live());
    if (begin.status != Status::Ok) return begin.status;
    const auto fill = engine.execute(begin.state->token, origin, transform::FillMask{state.page, 0}, live());
    if (fill.status != Status::Ok) {
        (void)engine.execute(engine.state().token, origin, transform::Cancel{}, live());
        return fill.status;
    }
    dirty_.include(fill.dirty);
    draft.emplace();
    return Status::Ok;
}

Status Mask::edit(Origin origin, const transform::Command& command) {
    const auto before = engine.state();
    const auto reply = engine.execute(before.token, origin, command, live());
    if (reply.status != Status::Ok) return reply.status;
    const auto cursor = reply.state->undo_count;
    if (std::holds_alternative<transform::Commit>(command)) {
        if (cursor != before.undo_count) {
            history[cursor] = std::move(*draft);
            for (auto i = cursor + 1; i <= before.undo_count + before.redo_count; ++i)
                history[i] = {};
        }
    } else {
        dirty_.include(reply.dirty);
    }
    draft.reset();
    return Status::Ok;
}
} // namespace slopigment::studio::dockui::selection
