// SPDX-License-Identifier: Apache-2.0
#include "modules/rgba/test.hpp"
#include <algorithm>
#include <array>
#include <iostream>
#include <limits>
#include <set>
#include <tuple>
#include <utility>

namespace slopigment::studio::rgba::test {
namespace {
bool same(Bounds a, Bounds b) {
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

void refused(const Result& r, Status status) {
    CHECK(r.status == status && !r.committed);
    CHECK(r.damage.empty() && r.dirty.empty() && !r.changed_pixels);
}
} // namespace

// Repaint only the advertised runs into the previous small test fixture.
// Reject missed pixels, overdraw, duplicates, untrimmed edges and empty rows.
void check_dirty(const Surface& surface, const std::vector<Rgba16>& before, const Result& r) {
    const auto after = read(surface);
    auto partial = before;
    CHECK(before.size() == after.size());
    std::tuple<int, int, int> last{-1, -1, -1};
    for (const auto& row : r.dirty) {
        CHECK(row.mask && row.x % Surface::tile_side == 0);
        const auto index = std::tuple{row.y / Surface::tile_side, row.x, row.y};
        CHECK(last < index);
        last = index;
    }
    Bounds bounds;
    std::size_t count = 0;
    r.for_each_run([&](Bounds run) {
        CHECK(!run.empty() && run.bottom == run.top + 1);
        CHECK(run.left >= 0 && run.top >= 0 && run.right <= surface.width() && run.bottom <= surface.height());
        bounds.include(run);
        for (int x = run.left; x < run.right; ++x) {
            const auto i = static_cast<std::size_t>(run.top * surface.width() + x);
            CHECK(partial[i] != after[i]);
            partial[i] = after[i];
            ++count;
        }
    });
    CHECK(partial == after && count == r.changed_pixels && same(bounds, r.damage));
}

namespace {
void catalogue_round_trip() {
    const auto entries = operations();
    CHECK(entries.size() == 4 && !operation_types().empty());
    std::set<std::string_view> ids;
    for (const auto& op : entries) {
        CHECK(op.version == 1 && op.id.starts_with("rgba.") && !op.purpose_ja.empty());
        CHECK(ids.insert(op.id).second && op.spec.find("\"example\"") != std::string_view::npos);
    }
    const auto get = [entries](std::string_view id) -> const Operation::Binding& {
        for (const auto& op : entries) if (op.id == id) return op.invoke;
        throw std::runtime_error("operation not found");
    };
    const auto paint = std::get<decltype(&StrokeEditor::paint)>(get("rgba.paint"));
    const auto undo = std::get<decltype(&StrokeEditor::undo)>(get("rgba.undo"));
    const auto redo = std::get<decltype(&StrokeEditor::redo)>(get("rgba.redo"));
    const auto state = std::get<decltype(&StrokeEditor::state)>(get("rgba.state"));
    Surface s(3, 2, 1);
    Target live{9, 20, 11};
    StrokeEditor e(s, live);
    CHECK(!(e.*state)().paint.active && !(e.*state)().undo_depth && !(e.*state)().redo_depth);
    const Dab input[]{point(0, 0)};
    const color::PaintRequest request{{live, Origin::Assistant, 0, 1}, {{24576, 8192, 1, 32768}}, input};
    const auto empty = read(s);
    const auto a = (e.*paint)(request);
    CHECK(a.committed && a.status == Status::Ok && a.target == Target{9, 21, 11});
    CHECK(a.changed_pixels == 4 && s.pixel(0, 0) == request.brush.ink);
    check_dirty(s, empty, a);
    const auto ink = read(s);
    refused((e.*paint)(request), Status::Stale);
    const auto b = (e.*undo)(live);
    CHECK(b.committed && b.target == Target{9, 22, 11} && read(s) == empty);
    check_dirty(s, ink, b);
    const auto c = (e.*redo)(live);
    CHECK(c.committed && c.target == Target{9, 23, 11} && read(s) == ink);
    check_dirty(s, empty, c);
    const StrokeKey key{live, Origin::Human, 5, 2};
    const Dab input2[]{point(2, 1, 32768)};
    CHECK((e.*paint)({key, {}, input2, Phase::Begin}).changed_pixels == 4);
    const auto preview = read(s);
    const auto cancel = (e.*paint)({key, {}, {}, Phase::Cancel, 1});
    CHECK(!cancel.committed && cancel.status == Status::Ok && cancel.target == c.target);
    check_dirty(s, preview, cancel);
    CHECK(read(s) == ink && (e.*state)().undo_depth == 1);
}

void layer_isolation() {
    Surface upper(1, 1), lower(1, 1);
    const Rgba16 one{25893, 17013, 201, 65535}, two{25894, 17013, 201, 65535};
    CHECK(one != two && color::to_srgb8(one) == color::to_srgb8(two));
    upper.set_pixel(0, 0, one);
    lower.set_pixel(0, 0, tint);
    Target live = initial;
    StrokeEditor e(upper, live);
    const Dab tap_at_zero[]{point(0, 0)};
    for (Target wrong : {Target{live.document, live.revision, 17},
                         Target{live.document + 1, live.revision, live.layer}}) {
        refused(e.paint({{wrong, Origin::Assistant, 0, 1}, {two}, tap_at_zero}), Status::Stale);
        CHECK(upper.pixel(0, 0) == one);
    }
    CHECK(tap(e, {two}, point(0, 0)).committed && upper.pixel(0, 0) == two);
    refused(tap(e, {two}, point(0, 0)), Status::Ok);
    refused(tap(e, {Rgba16{}}, point(0, 0)), Status::Ok);
    CHECK(e.state().undo_depth == 1 && e.undo(live).committed && upper.pixel(0, 0) == one);
    CHECK(e.redo(live).committed && upper.pixel(0, 0) == two);
    CHECK(live.layer == initial.layer && lower.pixel(0, 0) == tint);
    for (Target bad : {Target{0, 7, 1}, Target{8, 7, LayerModel::paper_id}})
        CHECK(rejects([&] { StrokeEditor invalid(upper, bad); }));
    CHECK(rejects([&] { StrokeEditor invalid(upper, live, {.max_stroke_tiles = Surface::max_tiles + 1}); }));
}

void packet_parity() {
    using P = Phase;
    const Dab dabs[]{point(0, 0, 1), point(62, 64, 17013), point(64, 63, 57111),
                     point(64, 63, 350), point(65, 65), point(104, 1, 0),
                     {{55, 30, 63890, false}}, {{36, 2, 0, true}, Pressure::Missing},
                     point(-1, 35), point(133, 70), point(132, 70, 4444),
                     {{34, 32, 48001, true}, Pressure::Fixed}};
    const auto input = std::span(dabs);
    for (const auto overlap : {Overlap::Build, Overlap::Peak}) {
        const RoundBrush brush{tint, 6, 51234, 39727, overlap};
        const auto seed = [](Surface& s) {
            for (int y = 0; y < s.height(); ++y)
                for (int x = y % 7; x < s.width(); x += 7)
                    s.set_pixel(x, y, {2345, 834, 3, 2888});
        };
        Surface reference(133, 71);
        seed(reference);
        Target oracle = initial;
        color::DabPainter painter(reference, oracle);
        CHECK(painter.paint({{oracle, Origin::Human, 1, 1}, brush, input}).committed);
        const auto final_pixels = read(reference);
        for (std::size_t split = 0; split <= input.size(); ++split) {
            Surface s(133, 71);
            seed(s);
            const auto base = read(s);
            const auto tiles = s.tile_count();
            Target live = initial;
            StrokeEditor e(s, live);
            if (!split) {
                const auto one = stroke(e, brush, input, Origin::Assistant);
                CHECK(one.committed);
                check_dirty(s, base, one);
            } else {
                const StrokeKey key{live, split == 1 ? Origin::Human : Origin::Automation, 17, 1};
                const auto begin = e.paint({key, brush, input.first(split), P::Begin});
                CHECK(begin.status == Status::Ok && !begin.committed && live == initial);
                check_dirty(s, base, begin);
                std::size_t i = split;
                for (; i + 1 < input.size(); ++i) {
                    const auto before = read(s);
                    const auto append = e.paint({key, brush, input.subspan(i, 1), P::Append, i});
                    CHECK(append.status == Status::Ok && !append.committed && !e.state().undo_depth);
                    check_dirty(s, before, append);
                }
                const auto before = read(s);
                const auto end = e.paint({key, brush, input.subspan(i), P::Finish, i});
                CHECK(end.committed && !e.state().paint.active);
                check_dirty(s, before, end);
            }
            CHECK(live == oracle && read(s) == final_pixels && e.state().undo_depth == 1);
            CHECK(e.state().paint.received == input.size() && !e.state().pending_rows);
            const auto undo = e.undo(live);
            CHECK(undo.committed && read(s) == base && s.tile_count() == tiles);
            check_dirty(s, final_pixels, undo);
            const auto redo = e.redo(live);
            CHECK(redo.committed && read(s) == final_pixels && live.revision == initial.revision + 3);
            check_dirty(s, base, redo);
        }
    }
}

void ownership_and_revision() {
    Surface s(80, 5);
    Target live = initial;
    StrokeEditor e(s, live);
    const StrokeKey key{live, Origin::Human, 8, 100};
    const Dab one[]{point(1, 2)}, next[]{point(75, 2)};
    refused(e.undo(live), Status::OutOfOrder);
    refused(e.redo(live), Status::OutOfOrder);
    CHECK(e.paint({key, {tint}, one, Phase::Begin}).changed_pixels == 9);
    const auto first = read(s);
    refused(e.undo(live), Status::Busy);
    refused(e.redo(live), Status::Busy);
    refused(stroke(e, {blue}, next, Origin::Assistant), Status::Busy);
    for (auto other : {StrokeKey{live, Origin::Human, 7, 100}, StrokeKey{live, Origin::Assistant, 8, 100},
                       StrokeKey{live, Origin::Human, 8, 101}})
        refused(e.paint({other, {tint}, {}, Phase::Cancel, 1}), Status::Busy);
    auto stale = key;
    --stale.target.revision;
    refused(e.paint({stale, {tint}, next, Phase::Finish, 1}), Status::Stale);
    refused(e.paint({key, {tint}, one, Phase::Cancel, 1}), Status::Invalid);
    refused(e.paint({key, {red}, next, Phase::Append, 1}), Status::Invalid);
    refused(e.paint({key, {tint}, next, Phase::Append, 0}), Status::OutOfOrder);
    const Dab raw[]{point(73, 2), {{75, 2, 321, true}, Pressure::Raw}};
    refused(e.paint({key, {tint}, raw, Phase::Append, 1}), Status::Unsupported);
    CHECK(e.state().paint.active && e.state().paint.received == 1 && read(s) == first);
    CHECK(e.paint({key, {tint}, next, Phase::Append, 1}).changed_pixels == 9);
    const auto both = read(s);
    ++live.revision;
    const auto expired = e.paint({key, {tint}, {}, Phase::Finish, 2});
    CHECK(expired.status == Status::Stale && !expired.committed && !s.tile_count());
    check_dirty(s, both, expired);
    CHECK(!e.state().paint.active && !e.state().undo_depth && live.revision == initial.revision + 1);
    CHECK(tap(e, {red}, one[0]).committed);
    const auto painted = read(s);
    const auto old = live;
    ++live.revision;
    refused(e.undo(old), Status::Stale);
    refused(e.undo(live), Status::Stale);
    CHECK(read(s) == painted && e.state().history_target == old);
    CHECK(tap(e, {blue}, next[0]).committed && e.state().undo_depth == 1);
    CHECK(e.undo(live).committed && read(s) == painted);
    refused(e.undo(live), Status::OutOfOrder);
    refused(e.redo(old), Status::Stale);
    const auto saved = live;
    ++live.layer;
    refused(tap(e, {tint}, one[0]), Status::Stale);
    refused(e.redo(live), Status::Stale);
    live = saved;
    const StrokeKey owner{live, Origin::Human, 4, 111};
    CHECK(e.paint({owner, {blue}, next, Phase::Begin}).changed_pixels);
    const auto preview = read(s);
    ++live.layer;
    const auto abandoned = e.undo(live);
    CHECK(abandoned.status == Status::Stale && read(s) == painted);
    check_dirty(s, preview, abandoned);
    CHECK(e.state().redo_depth == 1);

    Surface last(1, 1);
    Target t{8, std::numeric_limits<std::uint64_t>::max() - 1, 10};
    StrokeEditor at_limit(last, t);
    CHECK(tap(at_limit, {red}, point(0, 0)).committed);
    refused(at_limit.undo(t), Status::Limit);
    refused(tap(at_limit, {blue}, point(0, 0)), Status::Limit);
    CHECK(t.revision == std::numeric_limits<std::uint64_t>::max() && last.pixel(0, 0) == red);
}

void request_boundaries() {
    Surface s(131, 2);
    Target live = initial;
    StrokeEditor e(s, live);
    const StrokeKey key{live, Origin::Assistant, 0, 1};
    const Dab one[]{point(63, 1)};
    for (const auto brush : {RoundBrush{{0, 1, 0, 0}}, RoundBrush{red, -1}, RoundBrush{red, 1025},
                             RoundBrush{red, 1, 65536}, RoundBrush{red, 1, 0, -1}})
        refused(e.paint({key, brush, one}), Status::Invalid);
    const Dab wrong[]{point(33, 0), {{33, 0, 3, true}, Pressure::Missing}};
    refused(e.paint({key, {}, wrong}), Status::Invalid);
    refused(e.paint({key, {}, one, static_cast<Phase>(99)}), Status::Unsupported);
    refused(e.paint({key, {}, one, Phase::Append}), Status::OutOfOrder);
    const std::vector<Dab> many(color::DabPainter::max_dabs + 1, point(63, 1, 0));
    refused(e.paint({key, {}, many}), Status::Limit);
    refused(e.paint({key, {red, Canvas::max_radius}, std::span(many).first(16)}), Status::Limit);
    CHECK(!e.state().paint.last.id && !e.state().paint.received);
    const Dab dry[]{point(63, 1, 0), {{64, 0, 65535, false}}, {{64, 1, 0, true}, Pressure::Missing},
                    point(std::numeric_limits<int>::min(), 1), point(1, std::numeric_limits<int>::max())};
    refused(e.paint({key, {blue}, dry, Phase::Begin}), Status::Ok);
    CHECK(!e.state().pending_tiles && !s.tile_count());
    refused(e.paint({key, {blue}, many, Phase::Append, 5}), Status::Limit);
    CHECK(e.state().paint.active && e.state().paint.received == 5);
    const auto full = std::span(many).first(color::DabPainter::max_dabs);
    refused(e.paint({key, {blue}, full, Phase::Finish, 5}), Status::Ok);
    CHECK(!e.state().paint.active && e.state().paint.received == 5 + full.size() && live == initial);
    // One full-width mask and a partial final tile exercise both 64-bit endpoints.
    const auto empty = read(s);
    const auto wide = tap(e, {blue, Canvas::max_radius}, one[0]);
    CHECK(wide.committed && wide.changed_pixels == empty.size() && wide.dirty.size() == 6);
    check_dirty(s, empty, wide);
    const auto painted = read(s);
    CHECK(s.pixel(0, 0) == blue && s.pixel(130, 1) == blue);
    CHECK(e.undo(live).committed && !s.tile_count());
    const auto redo = e.redo(live);
    CHECK(redo.committed && read(s) == painted);
    check_dirty(s, empty, redo);

    Surface untouched(131, 2);
    Target other = initial;
    StrokeEditor dry_editor(untouched, other, {.max_stroke_tiles = 0});
    for (const auto brush : {RoundBrush{red, 10, 0}, RoundBrush{blue, 10, 65535, 0},
                             RoundBrush{{1, 0, 0, 1}, 10, 32767}})
        refused(tap(dry_editor, brush, one[0]), Status::Ok);
    CHECK(other == initial && !untouched.tile_count() && !dry_editor.state().working_bytes);
}

// Small, fixed-seed model. Only the test keeps dense snapshots. Compare
// every intermediate packet with a direct painter and every history step
// with the corresponding snapshot, including evictions and branches.
void history_sequence() {
    constexpr std::size_t depth = 6;
    Surface s(131, 9);
    Target live = initial;
    StrokeEditor e(s, live, {.max_edits = depth});
    std::vector<std::vector<Rgba16>> frames{read(s)};
    std::size_t cursor = 0;
    std::uint32_t seed = 124;
    auto draw = [&](unsigned range) {
        seed = 1664525u * seed + 1013904223u;
        return (seed >> 8) % range;
    };
    int commits = 0, cancels = 0, undos = 0, redos = 0;
    for (std::uint64_t i = 1; i <= 384; ++i) {
        const auto mode = draw(10);
        if (mode < 3 && cursor) {
            const auto before = live;
            const auto result = e.undo(live);
            CHECK(result.committed && live.revision == before.revision + 1);
            check_dirty(s, frames[cursor], result);
            --cursor;
            ++undos;
        } else if (mode < 5 && cursor + 1 < frames.size()) {
            const auto before = live;
            const auto result = e.redo(live);
            CHECK(result.committed && live.revision == before.revision + 1);
            check_dirty(s, frames[cursor], result);
            ++cursor;
            ++redos;
        } else {
            Surface control(s.width(), s.height());
            for (int y = 0; y < s.height(); ++y)
                for (int x = 0; x < s.width(); ++x)
                    control.set_pixel(x, y, s.pixel(x, y));
            Target target = live;
            color::DabPainter direct(control, target);
            const StrokeKey key{target, static_cast<Origin>(i % 3), draw(16), i};
            const auto alpha = static_cast<std::uint16_t>(draw(65536));
            auto channel = [&] { return static_cast<std::uint16_t>(draw(alpha + 1u)); };
            const RoundBrush brush{{channel(), channel(), channel(), alpha},
                                   1 + static_cast<int>(draw(9)), static_cast<int>(draw(65536)),
                                   static_cast<int>(draw(65536)), draw(2) ? Overlap::Build : Overlap::Peak};
            const bool cancel = mode == 9;
            std::uint64_t first = 0;
            for (int part = 0; part < 4; ++part) {
                std::array<Dab, 3> input{};
                for (auto& d : input) {
                    d = point(static_cast<int>(draw(139)) - 4, static_cast<int>(draw(11)) - 1,
                              static_cast<std::uint16_t>(draw(65536)));
                    if (draw(6) == 0) d.sample.contact = false;
                }
                const auto phase = part == 0 ? Phase::Begin : part < 3 ? Phase::Append :
                                   cancel ? Phase::Cancel : Phase::Finish;
                const auto dabs = std::span(input).first(phase == Phase::Cancel ? 0u : draw(4));
                const color::PaintRequest request{key, brush, dabs, phase, first};
                const auto before = read(s);
                const auto expected = direct.paint(request);
                const auto actual = e.paint(request);
                CHECK(actual.status == Status::Ok && expected.status == actual.status);
                CHECK(actual.committed == expected.committed && live == target && read(s) == read(control));
                check_dirty(s, before, actual);
                first += dabs.size();
                if (actual.committed) {
                    frames.resize(cursor + 1);
                    frames.push_back(read(s));
                    if (cursor == depth) frames.erase(frames.begin());
                    else ++cursor;
                    ++commits;
                }
            }
            if (cancel) ++cancels;
        }
        const auto state = e.state();
        CHECK(!state.paint.active && !state.pending_tiles && state.history_target == live);
        CHECK(state.undo_depth == cursor && state.redo_depth == frames.size() - cursor - 1);
        CHECK(state.history_bytes <= state.limits.max_history_bytes && read(s) == frames[cursor]);
    }
    CHECK(commits > 100 && cancels && undos && redos);
    std::cout << "history: " << commits << " commits, " << cancels << " cancels, "
              << undos << " undo, " << redos << " redo\n";
}

void sparse_and_cancel() {
    constexpr int n = Surface::max_side;
    Surface s(n, n, 2);
    s.set_pixel(0, 0, tint);
    Target live = initial;
    const Dab tips[]{point(n - 1, n - 1), point(0, 0)};
    const StrokeKey key{live, Origin::Human, 2, 1};
    {
        StrokeEditor e(s, live);
        const auto a = e.paint({key, {blue}, tips, Phase::Begin});
        CHECK(a.changed_pixels == 8 && a.dirty.size() == 4 && same(a.damage, {0, 0, n, n}));
        const std::vector<DirtyRow> changes(a.dirty.begin(), a.dirty.end());
        CHECK(changes.front() == DirtyRow{0, 0, 3});
        CHECK(changes.back() == DirtyRow{n - 64, n - 1, std::uint64_t{3} << 62});
        CHECK(s.tile_count() == 2 && !s.pixel(n / 2, n / 2).a && s.pixel(0, 0) == blue);
        const auto active = e.state();
        CHECK(active.pending_tiles == 2 && active.pending_rows == 4 && active.pending_pixels == 8);
        CHECK(active.working_bytes < 16384 && !active.history_bytes);
        const auto c = e.paint({key, {blue}, {}, Phase::Cancel, 2});
        CHECK(c.status == Status::Ok && c.changed_pixels == 8 && c.dirty.size() == 4);
        CHECK(std::ranges::equal(changes, c.dirty));
        CHECK(s.tile_count() == 1 && s.pixel(0, 0) == tint && live == initial);
        refused(e.paint({key, {blue}, tips}), Status::OutOfOrder);
        CHECK(stroke(e, {blue}, tips).committed);
        CHECK(e.state().history_bytes < 512 && e.state().working_bytes < 512);
        CHECK(std::ranges::equal(changes, e.undo(live).dirty) && s.tile_count() == 1 && s.pixel(0, 0) == tint);
        CHECK(std::ranges::equal(changes, e.redo(live).dirty) && s.tile_count() == 2 && s.pixel(n - 1, n - 1) == blue);
        std::cout << "sparse: 2 tiles, 4 dirty rows, active payload " << active.working_bytes
                  << " B, history " << e.state().history_bytes << " B\n";
        CHECK(e.paint({{live, Origin::Human, 1, 3}, {red}, tips, Phase::Begin}).changed_pixels);
    }
    CHECK(s.pixel(0, 0) == blue && s.pixel(n - 1, n - 1) == blue && live.revision == initial.revision + 3);
}
} // namespace
} // namespace slopigment::studio::rgba::test

int main() {
    using namespace slopigment::studio::rgba::test;
    try {
        catalogue_round_trip();
        layer_isolation();
        packet_parity();
        ownership_and_revision();
        request_boundaries();
        history_sequence();
        sparse_and_cancel();
        precision();
        allocations();
    } catch (const std::exception& ex) {
        std::cerr << ex.what() << '\n';
        return 1;
    }
}
