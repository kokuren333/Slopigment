// SPDX-License-Identifier: Apache-2.0
#include "modules/rgba/test.hpp"
#include <cstdlib>
#include <iostream>
#include <new>

namespace slopigment::studio::rgba::test {
namespace {
struct Probe {
    std::size_t allowed, calls{}, requested{};
};
Probe* active = nullptr;
std::ptrdiff_t outstanding{};

template<class Command>
Result measure(Probe& probe, Command command) {
    active = &probe;
    const auto result = command();
    active = nullptr;
    return result;
}
} // namespace
} // namespace slopigment::studio::rgba::test

// Only linked into this single-threaded test executable. Once an allocation
// fails, all subsequent ordinary C++ allocations fail until the command returns.
void* operator new(std::size_t size) {
    using slopigment::studio::rgba::test::active;
    if (active) {
        active->requested += size;
        if (active->calls++ >= active->allowed) throw std::bad_alloc{};
    }
    if (auto* p = std::malloc(size ? size : 1)) {
        ++slopigment::studio::rgba::test::outstanding;
        return p;
    }
    throw std::bad_alloc{};
}
void* operator new[](std::size_t size) { return ::operator new(size); }
void operator delete(void* p) noexcept {
    if (p) --slopigment::studio::rgba::test::outstanding;
    std::free(p);
}
void operator delete[](void* p) noexcept { ::operator delete(p); }
void operator delete(void* p, std::size_t) noexcept { ::operator delete(p); }
void operator delete[](void* p, std::size_t) noexcept { ::operator delete(p); }

namespace slopigment::studio::rgba::test {
namespace {
void failed_commit(bool streaming) {
    for (std::size_t fail = 0; fail < 256; ++fail) {
        Surface s(135, 70, 6);
        s.set_pixel(2, 2, tint);
        Target live = initial;
        StrokeEditor e(s, live);
        CHECK(tap(e, {red}, point(6, 1)).committed);
        CHECK(tap(e, {blue}, point(5, 1)).committed && e.undo(live).committed);
        const auto start = e.state();
        const auto base = read(s);
        const StrokeKey owner{live, Origin::Human, 2, 3};
        const RoundBrush brush{blue, 3, 42187, 27642};
        const Dab input[]{point(2, 2), point(64, 64), point(130, 64)};
        const auto points = std::span(input);
        if (streaming)
            CHECK(e.paint({owner, brush, points.first(1), Phase::Begin}).changed_pixels);
        const auto before = read(s);
        Probe probe{fail};
        const auto r = measure(probe, [&] {
            return streaming ? e.paint({owner, brush, points.last(2), Phase::Finish, 1})
                             : e.paint({owner, brush, points, Phase::Single});
        });
        check_dirty(s, before, r);
        CHECK(!e.state().paint.active && !e.state().pending_tiles);
        if (r.status == Status::Ok) {
            CHECK(r.committed && !e.state().redo_depth && e.state().undo_depth == 2);
            CHECK(live.revision == owner.target.revision + 1 && fail && probe.calls == fail);
            std::cout << (streaming ? "finish" : "single") << ": fault checks " << fail << '\n';
            return;
        }
        CHECK(r.status == Status::NoMemory && !r.committed && r.target == owner.target);
        CHECK(read(s) == base && s.tile_count() == 1);
        const auto after = e.state();
        CHECK(after.history_bytes == start.history_bytes && after.undo_depth == start.undo_depth);
        CHECK(after.redo_depth == start.redo_depth && e.redo(live).committed);
    }
    CHECK(false);
}

void redo_failures() {
    Surface s(140, 1, 3);
    s.set_pixel(1, 0, tint);
    Target live = initial;
    StrokeEditor e(s, live);
    const auto base = read(s);
    const Dab dabs[]{point(1, 0), point(71, 0), point(134, 0)};
    CHECK(stroke(e, {blue}, dabs).committed);
    const auto painted = read(s);
    Probe none{0};
    CHECK(measure(none, [&] { return e.undo(live); }).committed);
    CHECK(!none.calls && read(s) == base && s.tile_count() == 1);
    const auto history = e.state();
    for (std::size_t fail = 0; fail < 16; ++fail) {
        Probe probe{fail};
        const auto r = measure(probe, [&] { return e.redo(live); });
        if (r.status == Status::Ok) {
            CHECK(r.committed && read(s) == painted && fail >= 2);
            check_dirty(s, base, r);
            std::cout << "redo: fault checks " << fail << '\n';
            return;
        }
        CHECK(r.status == Status::NoMemory && !r.committed && r.dirty.empty());
        CHECK(s.tile_count() == 1 && read(s) == base && live == history.history_target);
        CHECK(e.state().history_bytes == history.history_bytes && e.state().redo_depth == 1);
    }
    CHECK(false);
}

void tile_limit_and_conflict() {
    const Dab dabs[]{point(1, 1), point(72, 1)};
    Target live = initial;
    Surface s(140, 3, 2);
    StrokeEditor e(s, live);
    CHECK(stroke(e, {tint}, dabs).committed);
    const auto after = read(s);
    const auto target = live;
    // Mismatch on the last row of the second tile must reject the whole edit.
    const auto original = s.pixel(73, 2);
    s.set_pixel(73, 2, blue);
    const auto conflict = read(s);
    CHECK(e.undo(live).status == Status::Stale && read(s) == conflict && live == target);
    s.set_pixel(73, 2, original);
    CHECK(e.undo(live).committed && !s.tile_count());
    s.set_pixel(139, 1, red);
    const auto occupied = read(s);
    const auto before = live;
    const auto limit = e.redo(live);
    CHECK(limit.status == Status::Limit && limit.limit == LimitKind::Paint && limit.dirty.empty());
    CHECK(read(s) == occupied && live == before && s.tile_count() == 1 && e.state().redo_depth == 1);
    s.set_pixel(139, 1, {});
    CHECK(e.redo(live).committed && read(s) == after);

    color::DabPainter other(s, live);
    const StrokeKey foreign{live, Origin::Assistant, 0, 1};
    CHECK(other.paint({foreign, {}, {}, Phase::Begin}).status == Status::Ok);
    CHECK(e.undo(live).status == Status::Busy && e.state().undo_depth == 1);
    CHECK(other.paint({foreign, {}, {}, Phase::Cancel}).status == Status::Ok);
    CHECK(e.undo(live).committed && !s.tile_count());
}

void history_limits() {
    const auto one = [] {
        Surface s(130, 1);
        Target live = initial;
        StrokeEditor e(s, live);
        CHECK(tap(e, {red}, point(0, 0)).committed);
        return e.state().history_bytes;
    }();
    for (const auto cap : {Limits{0, one}, Limits{1, 0}, Limits{1, one - 1}}) {
        Surface s(130, 1);
        Target live = initial;
        StrokeEditor e(s, live, cap);
        const auto result = tap(e, {red}, point(0, 0));
        CHECK(result.status == Status::Limit && result.limit == LimitKind::History);
        CHECK(!s.tile_count() && result.dirty.empty() && live == initial && !e.state().history_bytes);
    }
    for (const auto cap : {Limits{2, 7 * one}, Limits{7, 2 * one}}) {
        Surface s(130, 1);
        Target live = initial;
        StrokeEditor e(s, live, cap);
        for (int i = 0; i < 129; ++i) {
            CHECK(tap(e, {i % 2 ? blue : red}, point(0, 0)).committed);
            CHECK(e.state().undo_depth == (i ? 2 : 1) && e.state().history_bytes == (i ? 2 : 1) * one);
        }
        CHECK(e.undo(live).committed && e.undo(live).committed && e.undo(live).status == Status::OutOfOrder);
        CHECK(e.state().history_bytes == 2 * one && e.state().redo_depth == 2);
        CHECK(e.redo(live).committed && !tap(e, {Rgba16{}}, point(0, 0)).committed);
        CHECK(e.state().redo_depth == 1 && tap(e, {tint}, point(0, 0)).committed);
        CHECK(!e.state().redo_depth && e.state().undo_depth == 2 && e.state().history_bytes == 2 * one);
    }

    for (auto kind : {LimitKind::History, LimitKind::StrokeTiles, LimitKind::Paint}) {
        Surface s(130, 1, kind == LimitKind::Paint ? 1 : 2);
        Target live = initial;
        Limits cap{2, kind == LimitKind::History ? one : 2 * one,
                   kind == LimitKind::StrokeTiles ? 1u : 2u};
        StrokeEditor e(s, live, cap);
        CHECK(tap(e, {red}, point(0, 0)).committed && e.undo(live).committed);
        const StrokeKey key{live, Origin::Human, 4, 2};
        const Dab start[]{point(0, 0)}, finish[]{point(129, 0)};
        CHECK(e.paint({key, {blue}, start, Phase::Begin}).changed_pixels == 2);
        const auto preview = read(s);
        const auto failed = e.paint({key, {blue}, finish, Phase::Finish, 1});
        CHECK(failed.status == Status::Limit && failed.limit == kind && !failed.committed);
        check_dirty(s, preview, failed);
        CHECK(live == key.target && !s.tile_count() && !e.state().pending_tiles);
        CHECK(e.state().history_bytes == one && e.state().redo_depth == 1 && e.redo(live).committed);
    }
}

void sparse_storage() {
    constexpr int side = Surface::max_side;
    Surface s(side, side, 2);
    Target live = initial;
    StrokeEditor e(s, live, {.max_stroke_tiles = 2});
    const Dab pair[]{point(0, 0), point(side - 1, side - 1)};
    const StrokeKey key{live, Origin::Human, 1, 1};
    Probe probe{1024};
    const auto a = measure(probe, [&] { return e.paint({key, {red}, pair, Phase::Begin}); });
    CHECK(a.changed_pixels == 8 && probe.requested < 160 * 1024);
    const auto working = e.state().working_bytes;
    Probe none{0};
    for (std::uint64_t i = 1; i <= 4096; ++i) {
        const auto r = measure(none, [&] { return e.paint({key, {red}, pair, Phase::Append, i * 2}); });
        CHECK(r.status == Status::Ok && e.state().working_bytes == working);
    }
    const auto cancel = measure(none, [&] { return e.paint({key, {red}, {}, Phase::Cancel, 8194}); });
    CHECK(cancel.status == Status::Ok && cancel.changed_pixels == 8 && !none.calls && !s.tile_count());
    std::cout << "two corners: requested " << probe.requested << " B, repeat/cancel allocations 0\n";
}
} // namespace

void allocations() {
    const auto baseline = outstanding;
    history_limits();
    tile_limit_and_conflict();
    sparse_storage();
    failed_commit(false);
    failed_commit(true);
    redo_failures();
    CHECK(outstanding == baseline);
    std::cout << "ordinary new/delete balance over allocation tests: 0\n";
}
} // namespace slopigment::studio::rgba::test
