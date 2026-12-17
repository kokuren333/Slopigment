// SPDX-License-Identifier: Apache-2.0
#include "modules/rgba/module.hpp"
#include <algorithm>
#include <array>
#include <iterator>
#include <limits>
#include <list>
#include <map>
#include <stdexcept>
#include <tuple>
#include <utility>
#include <vector>

namespace slopigment::studio::rgba {
namespace {
using Status = color::PaintStatus;
using color::Phase;
using color::Rgba16;
constexpr int side = color::Surface::tile_side;
static_assert(side == 64 && color::Surface::max_side <= 65536);
constexpr auto max_counter = std::numeric_limits<std::uint64_t>::max();

template<class Visitor>
void each_bit(std::uint64_t bits, Visitor visit) {
    for (; bits; bits &= bits - 1) visit(std::countr_zero(bits));
}

std::size_t population(std::uint64_t bits) noexcept {
    return static_cast<std::size_t>(std::popcount(bits));
}

// The empty admission packet delegates key, brush, sequence and ownership
// checks to DabPainter. Check the omitted payload before consuming a start ID.
Status payload_status(const color::PaintRequest& r) noexcept {
    const int radius = r.brush.radius;
    if (radius < 1 || radius > Canvas::max_radius) return Status::Invalid;
    const auto diameter = static_cast<std::uint64_t>(2 * radius + 1);
    if (r.dabs.size() > color::DabPainter::max_dabs ||
        r.dabs.size() * diameter * diameter > color::DabPainter::max_area ||
        r.dabs.size() > max_counter - r.first) return Status::Limit;
    for (const auto& d : r.dabs) {
        switch (d.pressure) {
        case color::Pressure::Calibrated:
        case color::Pressure::Fixed: break;
        case color::Pressure::Missing:
            if (d.sample.pressure) return Status::Invalid;
            break;
        default: return Status::Unsupported;
        }
    }
    return Status::Ok;
}

// Allocate rows only where clipped dab boxes intersect a tile. Bits in
// visible describe the last preview returned to the caller. A failed packet
// can roll back before any of its own changes have been displayed.
struct Row {
    int x, y;
    std::uint64_t captured{}, touched{}, changed{}, visible{};
    std::array<Rgba16, side> before{}, latest{};
    Row(int left, int top) : x(left), y(top) {}
};

using Tile = std::array<std::unique_ptr<Row>, side>;

struct Delta {
    std::uint16_t x, y;
    Rgba16 before, after;
};

struct Edit {
    std::size_t count;
    std::unique_ptr<Delta[]> pixels;
    explicit Edit(std::size_t n) : count(n), pixels(std::make_unique<Delta[]>(n)) {}
    [[nodiscard]] std::size_t bytes() const noexcept;
};

constexpr std::size_t edit_header = sizeof(Edit) + 2 * sizeof(void*);
std::size_t Edit::bytes() const noexcept { return edit_header + count * sizeof(Delta); }
} // namespace

struct StrokeEditor::Impl {
    color::Surface& surface;
    Target& live;
    Target head;
    const Limits limits;
    color::DabPainter painter;
    color::RoundBrush brush{};
    std::list<Edit> undo, redo;
    std::size_t history_bytes{};
    std::map<std::pair<int, int>, Tile> work;
    std::size_t rows{}, pixels{};
    std::vector<Row*> packet;
    std::vector<DirtyRow> dirty;

    Impl(color::Surface& surface_, Target& live_, Limits limits_)
        : surface(surface_), live(live_), head(live), limits(limits_), painter(surface, live) {
        if (limits.max_stroke_tiles > color::Surface::max_tiles)
            throw std::invalid_argument("stroke tile limit exceeds the color surface cap");
    }

    [[nodiscard]] State state() const noexcept {
        const auto bytes = work.size() * sizeof(decltype(work)::value_type) + rows * sizeof(Row)
                         + packet.capacity() * sizeof(Row*) + dirty.capacity() * sizeof(DirtyRow);
        return {painter.state(), head, limits, undo.size(), redo.size(), history_bytes,
                work.size(), rows, pixels, bytes};
    }

    Result result(Status status, bool committed = false, LimitKind limit = LimitKind::None) const noexcept {
        if (status == Status::Limit && limit == LimitKind::None) limit = LimitKind::Paint;
        Result out{status, live, committed, limit};
        out.dirty = dirty;
        for (auto [x, y, mask] : dirty) {
            out.changed_pixels += population(mask);
            out.damage.include({x + std::countr_zero(mask), y, x + side - std::countl_zero(mask), y + 1});
        }
        return out;
    }

    void clear_work() noexcept {
        packet.clear();
        work.clear();
        rows = pixels = 0;
    }

    // Capacity for all previously visible rows was secured before displaying
    // them. Cancellation, including after an allocation failure, cannot grow it.
    Result abandon(Status status, LimitKind limit = LimitKind::None) noexcept {
        const auto s = painter.state();
        if (s.active) (void)painter.paint({s.last, brush, {}, Phase::Cancel, s.received});
        dirty.clear();
        for (const auto& entry : work)
            for (const auto& row : entry.second)
                if (row && row->visible) dirty.push_back({row->x, row->y, row->visible});
        clear_work();
        return result(status, false, limit);
    }

    bool mark(Sample s) {
        if (!s.contact || !s.pressure || s.x < 0 || s.y < 0 ||
            s.x >= surface.width() || s.y >= surface.height()) return true;
        const int left = std::max(0, s.x - brush.radius);
        const int top = std::max(0, s.y - brush.radius);
        const int right = std::min(surface.width(), s.x + brush.radius + 1);
        const int bottom = std::min(surface.height(), s.y + brush.radius + 1);
        for (int ty = top - top % side; ty < bottom; ty += side) {
            for (int tx = left - left % side; tx < right; tx += side) {
                const auto key = std::pair{ty, tx};
                auto it = work.find(key);
                if (it == work.end()) {
                    if (work.size() == limits.max_stroke_tiles) return false;
                    it = work.try_emplace(key).first;
                }
                const auto mask = (~std::uint64_t{} << (std::max(left, tx) - tx))
                                & (~std::uint64_t{} >> (tx + side - std::min(right, tx + side)));
                for (int y = std::max(ty, top); y < std::min(ty + side, bottom); ++y) {
                    auto& row = it->second[static_cast<std::size_t>(y - ty)];
                    if (!row) {
                        row = std::make_unique<Row>(tx, y);
                        ++rows;
                    }
                    if (!row->touched) packet.push_back(row.get());
                    row->touched |= mask;
                }
            }
        }
        return true;
    }

    bool prepare(std::span<const color::Dab> dabs) {
        packet.clear();
        // Even a fully covered stroke must round to nonzero alpha. Never
        // discard a faint pressure/flow product here: Build can accumulate it.
        if (!brush.flow || static_cast<std::uint32_t>(brush.opacity) * brush.ink.a < 32768u)
            return true;
        for (const auto& d : dabs)
            if (!mark(d.sample)) return false;
        if (rows > dirty.capacity())
            dirty.reserve(std::min(limits.max_stroke_tiles * side, std::max(rows, dirty.capacity() * 2)));
        // Match the tile/row order used by Cancel, Undo and Redo. Only
        // journal lookups are reordered. The painter gets the original dabs.
        const auto order = [](const Row* a, const Row* b) {
            return std::tuple{a->y / side, a->x, a->y} < std::tuple{b->y / side, b->x, b->y};
        };
        if (!std::is_sorted(packet.begin(), packet.end(), order))
            std::sort(packet.begin(), packet.end(), order);
        for (auto* row : packet) {
            each_bit(row->touched & ~row->captured, [&](int dx) {
                const auto i = static_cast<std::size_t>(dx);
                row->before[i] = row->latest[i] = surface.pixel(row->x + dx, row->y);
            });
            row->captured |= row->touched;
        }
        return true;
    }

    void observe(Bounds damage) noexcept {
        for (auto* row : packet) {
            const auto touched = std::exchange(row->touched, std::uint64_t{});
            if (row->y < damage.top || row->y >= damage.bottom ||
                row->x >= damage.right || row->x + side <= damage.left) continue;
            std::uint64_t changed = 0;
            pixels -= population(row->changed);
            each_bit(touched, [&](int dx) {
                const auto i = static_cast<std::size_t>(dx);
                const auto bit = std::uint64_t{1} << dx;
                const auto value = surface.pixel(row->x + dx, row->y);
                if (value != row->latest[i]) changed |= bit;
                row->latest[i] = value;
                if (value != row->before[i]) row->changed |= bit;
                else row->changed &= ~bit;
            });
            pixels += population(row->changed);
            if (changed) dirty.push_back({row->x, row->y, changed});
        }
    }

    // Allocate and populate the final edit while the painter can still
    // restore every tile. No borrowed dabs or working rows enter history.
    void save_edit() {
        auto* dst = undo.emplace_back(pixels).pixels.get();
        for (const auto& entry : work) {
            for (const auto& row : entry.second) {
                if (!row) continue;
                each_bit(row->changed, [&](int dx) {
                    const auto i = static_cast<std::size_t>(dx);
                    *dst++ = {static_cast<std::uint16_t>(row->x + dx),
                              static_cast<std::uint16_t>(row->y), row->before[i], row->latest[i]};
                });
            }
        }
    }

    void publish(Target base) noexcept {
        for (const auto& edit : redo) history_bytes -= edit.bytes();
        redo.clear();
        const auto bytes = undo.back().bytes();
        while (undo.size() > 1 && (head != base || undo.size() > limits.max_edits ||
                                   history_bytes > limits.max_history_bytes - bytes)) {
            history_bytes -= undo.front().bytes();
            undo.pop_front();
        }
        history_bytes += bytes;
        head = live;
    }

    Result paint(const color::PaintRequest& r) noexcept {
        dirty.clear();
        const auto s = painter.state();
        if (s.active && s.last.target != live) return abandon(Status::Stale);
        if (live.revision < head.revision) return result(Status::Stale);
        if (r.phase == Phase::Cancel) {
            const auto status = painter.paint(r).status;
            return status == Status::Ok ? abandon(status) : result(status);
        }
        const bool start = r.phase == Phase::Single || r.phase == Phase::Begin;
        const bool finish = r.phase == Phase::Single || r.phase == Phase::Finish;
        if (!start && !finish && r.phase != Phase::Append) return result(Status::Unsupported);
        const auto payload = payload_status(r);
        if (payload != Status::Ok) return result(payload);
        const auto admission = painter.paint({r.key, r.brush, {}, start ? Phase::Begin : Phase::Append,
                                              r.first});
        if (admission.status != Status::Ok) return result(admission.status);
        if (start) brush = r.brush;
        try {
            if (!prepare(r.dabs)) return abandon(Status::Limit, LimitKind::StrokeTiles);
            const auto preview = painter.paint({r.key, brush, r.dabs, Phase::Append, r.first});
            if (preview.status != Status::Ok) return abandon(preview.status);
            observe(preview.damage);
            if (pixels && (!limits.max_edits || limits.max_history_bytes < edit_header ||
                           pixels > (limits.max_history_bytes - edit_header) / sizeof(Delta)))
                return abandon(Status::Limit, LimitKind::History);
            if (!finish) {
                for (auto* row : packet) row->visible = row->changed;
                return result(Status::Ok);
            }
            if (pixels) save_edit();
        } catch (const std::bad_alloc&) {
            return abandon(Status::NoMemory);
        }
        const auto end = painter.paint({r.key, brush, {}, Phase::Finish, painter.state().received});
        if (end.status != Status::Ok) {
            if (pixels) undo.pop_back();
            return abandon(end.status);
        }
        if (end.committed) publish(s.target);
        clear_work();
        return result(end.status, end.committed);
    }

    Result restore(Target expected, bool forward) noexcept {
        dirty.clear();
        const auto s = painter.state();
        if (s.active && s.last.target != live) return abandon(Status::Stale);
        switch (check_proposal(live, expected, s.active)) {
        case Verdict::Invalid: return result(Status::Invalid);
        case Verdict::Stale: return result(Status::Stale);
        case Verdict::Busy: return result(Status::Busy);
        case Verdict::Ready: break;
        }
        if (live != head) return result(Status::Stale);
        if (live.revision == max_counter) return result(Status::Limit);
        auto& from = forward ? redo : undo;
        auto& to = forward ? undo : redo;
        if (from.empty()) return result(Status::OutOfOrder);
        const auto& edit = from.back();
        const std::span<const Delta> deltas(edit.pixels.get(), edit.count);
        // A direct write to an affected pixel must not be silently overwritten,
        // even if the host forgot to advance the revision.
        for (const auto& d : deltas)
            if (surface.pixel(d.x, d.y) != (forward ? d.before : d.after)) return result(Status::Stale);

        std::size_t written = 0;
        Status status = Status::Ok;
        try {
            for (const auto& d : deltas) {
                surface.set_pixel(d.x, d.y, forward ? d.after : d.before);
                ++written;
            }
        } catch (const std::bad_alloc&) {
            status = Status::NoMemory;
        } catch (const std::length_error&) {
            status = Status::Limit;
        } catch (const std::logic_error&) {
            status = Status::Busy;
        }
        if (status != Status::Ok) {
            // Source-over never removes alpha. Undo cannot allocate. Redo
            // may add tiles, but its inverse only touches still-present tiles.
            while (written) {
                const auto& d = deltas[--written];
                surface.set_pixel(d.x, d.y, d.before);
            }
            return result(status);
        }
        for (const auto& d : deltas) {
            const int x = d.x - d.x % side;
            if (dirty.empty() || dirty.back().x != x || dirty.back().y != d.y)
                dirty.push_back({x, d.y, 0});
            dirty.back().mask |= std::uint64_t{1} << (d.x - x);
        }
        to.splice(to.end(), from, std::prev(from.end()));
        ++live.revision;
        head = live;
        return result(Status::Ok, true);
    }
};

StrokeEditor::StrokeEditor(color::Surface& surface, Target& live, Limits limits)
    : impl_(std::make_unique<Impl>(surface, live, limits)) {}
StrokeEditor::~StrokeEditor() = default;
Result StrokeEditor::paint(const color::PaintRequest& request) noexcept { return impl_->paint(request); }
Result StrokeEditor::undo(Target expected) noexcept { return impl_->restore(expected, false); }
Result StrokeEditor::redo(Target expected) noexcept { return impl_->restore(expected, true); }
State StrokeEditor::state() const noexcept { return impl_->state(); }

} // namespace slopigment::studio::rgba
