// SPDX-License-Identifier: Apache-2.0
#include "modules/lasso/module.hpp"
#include "test_support.hpp"
#include <algorithm>
#include <array>
#include <initializer_list>
#include <iostream>
#include <limits>
#include <random>

#ifdef NDEBUG
#error wave_lasso_test must keep assertions enabled
#endif

namespace slopigment::studio::lasso {
void raster_tests();
#ifdef LASSO_REPLAY_EXAMPLES
void replay_examples();
#endif

namespace {
using Mask = std::vector<std::uint16_t>;
constexpr auto human = Origin::Human;
constexpr auto assistant = Origin::Assistant;

std::array<Point, 4> box(int l, int t, int r, int b) {
    return {{{l,t},{r,t},{r,b},{l,b}}};
}
bool same(Bounds a, Bounds b) {
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

struct Sheet {
    LayerModel layers;
    Bounds page, source;
    transform::Selection selection;

    Sheet(int w, int h, int gray = 0, Bounds clip = {}, transform::Affine placement = {})
        : layers(w, h), page{0,0,w,h}, source(clip.empty() ? page : clip),
          selection(layers, {9876543210987654321ULL, 0, layers.selected_id()},
                    {source, placement}, gray) {}

    transform::State state() const { return selection.state(); }
    transform::Token token() const { return state().token; }
    transform::Live live() const { return {token().target}; }
    transform::Reply send(const transform::Command& cmd, Origin caller = human) {
        auto r = selection.execute(token(), caller, cmd, live());
        CHECK(r.status == Status::Ok && r.state && r.state->token == token());
        return r;
    }
    Reply stage(std::initializer_list<Contour> loops, Mode mode = Mode::Replace, Origin caller = human) {
        return execute(selection, token(), caller, Stage{{loops.begin(),loops.size()}, mode}, live());
    }
    Reply review(Review request, Origin caller = human) {
        return execute(selection, token(), caller, request, live());
    }
    Mask mask() {
        const auto r = send(transform::Preview{source,1,true}, state().owner.value_or(human));
        Mask values;
        for (auto sample : r.pixels) values.push_back(sample.mask);
        return values;
    }
};

void transform_polarity() {
    Sheet s(12,9,0,{2,2,10,8},{1,0,0,1,1,-1});
    auto& ink = s.layers.selected_canvas();
    ink.dab({4,4,23177,true}, 1);
    ink.dab({8,5,65535,true}, 1);
    const auto polygon = box(-3,1,7,12);
    const std::array<Contour, 1> contours{polygon};
    auto live = s.live();
    live.viewport = Bounds{4,3,11,5};
    const auto staged = execute(s.selection, s.token(), human, Stage{contours}, live);
    CHECK(staged.status == Status::Ok && staged.selected == 30);
    CHECK(same(staged.region, {2,2,7,8}) && same(staged.dirty, {4,3,8,5}));
    CHECK(staged.state->owner == human && staged.state->undo_count == 0);
    const auto original = s.send(transform::Preview{s.page,1,true});
    const auto placed = s.send(transform::Preview{s.page});
    for (int y = 0; y < 9; ++y) for (int x = 0; x < 12; ++x) {
        const auto i = static_cast<std::size_t>(y * 12 + x);
        const bool selected = 2 <= x && x < 7 && 2 <= y && y < 8;
        CHECK(original.pixels[i].mask == (selected ? 65535 : 0));
        CHECK(original.pixels[i].alpha == (selected ? ink.alpha(x, y) : 0));
        const bool shifted = 3 <= x && x < 8 && 1 <= y && y < 7;
        CHECK(placed.pixels[i].mask == (shifted ? 65535 : 0));
        CHECK(placed.pixels[i].alpha == (shifted ? ink.alpha(x - 1, y + 1) : 0));
    }
    CHECK(original.pixels[2 * 12 + 2] == transform::PreviewPixel{65535,0});
    CHECK(original.pixels[4 * 12 + 4] == transform::PreviewPixel{65535,23177});
    CHECK(original.pixels[5 * 12 + 8] == transform::PreviewPixel{0,0});
    s.send(transform::Commit{});
    CHECK(s.state().undo_count == 1 && s.token().target.revision == 1);
    s.send(transform::Undo{}, assistant);
    CHECK(s.mask() == Mask(48,0));
    s.send(transform::Redo{}, assistant);
    CHECK(s.send(transform::Preview{s.page}).pixels == placed.pixels);
    CHECK(ink.alpha(4,4) == 23177 && ink.alpha(8,5) == 65535);

    // The native constructor defaults to full coverage. On that surface
    // subtracting a loop should punch out just its interior.
    transform::Selection full(s.layers, s.token().target, {s.source,{}});
    const auto cut = execute(full, full.state().token, human,
                             Stage{contours, Mode::Subtract}, s.live());
    CHECK(cut.status == Status::Ok);
    const auto check = execute(full, cut.state->token, human, Review{s.source}, s.live());
    CHECK(check.status == Status::Ok && check.selected == 18);
    CHECK(check.pixels.front().mask == 0 && check.pixels.back().mask == 65535);
    CHECK(full.execute(full.state().token, human, transform::Cancel{}, s.live()).status == Status::Ok);
}

void gray_modes_and_history() {
    Sheet s(76,74,0,{60,60,70,68});
    constexpr std::array<std::uint16_t, 6> gray{0,1,11111,32768,65534,65535};
    Mask old(80);
    for (std::size_t i = 0; i < old.size(); ++i) old[i] = gray[i % gray.size()];
    s.send(transform::Begin{});
    s.send(transform::WriteMask{s.source,old});
    s.send(transform::Commit{});
    for (Mode mode : {Mode::Add, Mode::Subtract, Mode::Intersect, Mode::Replace}) {
        Mask want = old;
        for (int y = 60; y < 68; ++y) for (int x = 60; x < 70; ++x) {
            const bool in = (x < 69 && 61 <= y && y < 67) &&
                            !(63 <= x && x < 65 && 63 <= y && y < 65);
            auto& value = want[static_cast<std::size_t>((y - 60) * 10 + x - 60)];
            if (mode == Mode::Replace) value = in ? 65535 : 0;
            if (mode == Mode::Add && in) value = 65535;
            if (mode == Mode::Subtract && in) value = 0;
            if (mode == Mode::Intersect && !in) value = 0;
        }
        const auto run = [&] {
            const auto result = s.stage({box(57,61,69,67),box(63,63,65,65)}, mode, assistant);
            CHECK(result.status == Status::Ok && result.selected == 50);
            CHECK(s.mask() == want && s.state().undo_count == 1);
        };
        const auto before = s.state();
        run();
        s.send(transform::Cancel{}, assistant);
        CHECK(s.mask() == old && s.token().target == before.token.target);
        CHECK(s.state().redo_count == before.redo_count && s.state().tile_count == before.tile_count);
        run();
        s.send(transform::Commit{}, assistant);
        CHECK(s.state().undo_count == 2 && s.state().redo_count == 0 && s.mask() == want);
        s.send(transform::Undo{});
        CHECK(s.mask() == old);
        s.send(transform::Redo{});
        CHECK(s.mask() == want);
        s.send(transform::Undo{});
    }
    CHECK(s.state().tile_count > 0 && s.layers.selected_canvas().tile_count() == 0);
}

void target_and_leakage() {
    Sheet s(9,6);
    const auto target = s.token().target;
    const auto second = s.layers.create_layer();
    s.layers.selected_canvas().dab({6,3,413,true}, 1);
    s.layers.move_layer(second, 1);
    s.layers.select_layer(target.layer);
    const auto shape = box(1,1,5,4);
    const std::array<Contour, 1> contours{shape};
    const auto expected = s.token();
    const Stage cmd{contours};
    auto wrong = expected;
    wrong.target.layer = second;
    CHECK(execute(s.selection, wrong, assistant, cmd, s.live()).status == Status::Stale);
    CHECK(execute(s.selection, expected, assistant, cmd, {wrong.target}).status == Status::Stale);
    CHECK(execute(s.selection, expected, human, cmd, s.live()).status == Status::Ok);
    s.send(transform::Commit{});
    CHECK(s.token().target.layer == target.layer);

    // Check edits with one deliberate spill and ten missed cells. Transparent
    // ink in the selected layer cannot turn those cells into outside pixels.
    Mask before(54), after(54);
    after[10] = 1;
    after[20] = 42;
    after[41] = 43;
    const auto stats = s.send(transform::Compare{s.page,before,after}, assistant).difference;
    CHECK(stats.changed_outside == 1 && stats.changed_inside == 2);
    CHECK(stats.selected - stats.changed_inside == 10);
    CHECK(s.layers.canvas(second).alpha(6,3) == 413);
    CHECK(s.layers.canvas(target.layer).tile_count() == 0);
    s.layers.delete_layer(target.layer);
    CHECK(s.stage({shape}).status == Status::Invalid);
    CHECK(s.review({s.page}).status == Status::Invalid);
}

void cancellation_and_conflicts() {
    Sheet s(18,12,1234);
    const auto loop = box(1,2,13,9);
    const std::array<Contour, 1> loops{loop};
    const Stage request{loops};
    const auto first = s.token();
    const auto original = s.mask();
    auto live = s.live();
    live.drawing = true;
    CHECK(execute(s.selection, first, human, request, live).status == Status::Busy);
    live.drawing = false;
    live.locked = true;
    CHECK(execute(s.selection, first, assistant, request, live).status == Status::Locked);
    CHECK(execute(s.selection, first, assistant, Review{s.page}, live).status == Status::Ok);
    live = s.live();
    ++live.target.document;
    CHECK(execute(s.selection, first, human, request, live).status == Status::Stale);
    live = s.live();
    ++live.target.revision;
    CHECK(execute(s.selection, first, human, request, live).status == Status::Stale);
    live.target.layer = LayerModel::paper_id;
    CHECK(execute(s.selection, first, human, request, live).status == Status::Invalid);
    CHECK(s.stage({loop}, static_cast<Mode>(50)).status == Status::Invalid);
    CHECK(s.stage({loop}, Mode::Add, static_cast<Origin>(50)).status == Status::Invalid);
    CHECK(execute_named(s.selection, first, human, "lasso.review", 1, request, s.live()).status ==
          Status::Unsupported);
    CHECK(execute_named(s.selection, first, human, "lasso.stage", 2, request, s.live()).status ==
          Status::Unsupported);
    CHECK(s.stage({box(-30,-30,-5,-2)}).status == Status::Invalid);
    CHECK(s.stage({box(2,2,2,9)}, Mode::Intersect).status == Status::Invalid);
    CHECK(s.stage({loop,loop}).status == Status::Invalid);
    std::stop_source stop;
    stop.request_stop();
    CHECK(execute(s.selection, first, human, request, s.live(), stop.get_token()).status ==
          Status::Canceled);
    CHECK(execute(s.selection, first, human, Review{s.page}, s.live(), stop.get_token()).status ==
          Status::Canceled);
    CHECK(s.token() == first && !s.state().owner && s.mask() == original);

    const auto edit = s.stage({loop});
    CHECK(edit.status == Status::Ok && s.mask() != original);
    CHECK(execute(s.selection, first, human, request, s.live()).status == Status::Stale);
    CHECK(s.stage({loop}).status == Status::Busy); // Even the same origin cannot nest edits.
    CHECK(s.review({s.page}, assistant).status == Status::Busy);
    CHECK(s.selection.execute(s.token(), assistant, transform::Cancel{}, s.live()).status ==
          Status::Busy);
    CHECK(s.selection.execute(s.token(), human, transform::Commit{}, {first.target,true}).status ==
          Status::Busy);
    const auto canceled = s.selection.execute(s.token(), human, transform::Cancel{}, live);
    CHECK(canceled.status == Status::Ok && same(canceled.dirty, s.page));
    CHECK(!s.state().owner && s.state().undo_count == 0 && s.state().tile_count == 0);
    CHECK(s.mask() == original && s.token().target == first.target && s.token() != first);
    CHECK(s.selection.execute(s.token(), human, transform::Undo{}, s.live()).status ==
          Status::NoHistory);
}

void fine_cutout_review() {
    Sheet s(12,10);
    CHECK(s.stage({box(1,1,11,9)}).status == Status::Ok);
    s.send(transform::Commit{});
    const auto before = s.mask();
    const auto staged = s.stage({box(5,3,6,7)}, Mode::Subtract);
    CHECK(staged.status == Status::Ok && same(staged.dirty, {5,3,6,7}));
    const auto token = s.token();
    const auto edited = s.mask();
    const Reference reference{s.page,before};
    const auto off = s.review({s.page,0,0,reference});
    CHECK(off.status == Status::Ok && off.selected == 76 && off.dirty.empty());
    CHECK(off.comparison == Comparison{0,4,42,32,32,32});
    CHECK(off.pixels[4 * 12 + 4] == ReviewPixel{65535,0,true,true});
    CHECK(off.pixels[4 * 12 + 5] == ReviewPixel{0,0,false,false});
    CHECK(off.pixels[4 * 12 + 3] == ReviewPixel{65535,0,false,false});
    CHECK(off.pixels[1 * 12 + 1] == ReviewPixel{65535,0,true,false});
    for (int opacity : {1,32768,65535,0}) {
        const auto on = s.review({s.page,opacity,0,reference});
        CHECK(on.status == Status::Ok && on.comparison == off.comparison);
        for (std::size_t i = 0; i < edited.size(); ++i) {
            CHECK(on.pixels[i].mask == edited[i]);
            CHECK(on.pixels[i].edge == off.pixels[i].edge);
            CHECK(on.pixels[i].edge_changed == off.pixels[i].edge_changed);
            CHECK(on.pixels[i].outline == (off.pixels[i].edge ? opacity : 0));
        }
        CHECK(s.token() == token && s.mask() == edited && s.state().undo_count == 1);
    }
    // Cropped reads have no artificial edge at their own perimeter.
    const auto crop = s.review({{3,4,5,5}});
    CHECK(crop.status == Status::Ok && !crop.comparison);
    CHECK(crop.pixels[0] == ReviewPixel{65535,0,false,false});
    CHECK(crop.pixels[1] == ReviewPixel{65535,0,true,false});
    s.send(transform::Commit{});
    CHECK(s.state().undo_count == 2 && s.mask() == edited);
    s.send(transform::Undo{}, assistant);
    CHECK(s.mask() == before);
    s.send(transform::Redo{}, assistant);
    CHECK(s.mask() == edited);
}

void boundary_matches() {
    Sheet s(10,7);
    CHECK(s.stage({box(3,1,4,6),box(8,3,9,4)}).status == Status::Ok);
    Mask goal(70);
    for (int y = 1; y <= 5; ++y) goal[static_cast<std::size_t>(10 * y + 4)] = 1;
    const Reference ref{s.page,goal};
    const auto exact = s.review({s.page,0,0,ref});
    const auto near = s.review({s.page,0,1,ref});
    CHECK(exact.comparison == Comparison{6,5,6,5,0,0});
    CHECK(near.comparison == Comparison{6,5,6,5,5,5});
    CHECK(exact.comparison->boundary_f1() == 0.0);
    CHECK(near.comparison->boundary_f1() == 10.0 / 11.0);
    CHECK(exact.pixels == near.pixels);
    CHECK(std::count_if(exact.pixels.begin(), exact.pixels.end(),
                        [](ReviewPixel p) { return p.edge_changed; }) == 11);
    // A match outside the requested window is still visible through the halo.
    CHECK(s.review({{3,1,4,6},0,1,ref}).comparison == Comparison{5,0,5,0,5,0});
    const auto token = s.token();
    CHECK(s.review({s.page,-1}).status == Status::Invalid);
    CHECK(s.review({s.page,65536}).status == Status::Invalid);
    CHECK(s.review({s.page,0,2,ref}).status == Status::Invalid);
    CHECK(s.review({{0,0,11,1}}).status == Status::Invalid);
    CHECK(s.review({{0,0,0,1}}).status == Status::Invalid);
    CHECK(s.review({s.page,0,1,Reference{s.page,{}}}).status == Status::Invalid);
    const Mask small(9,0);
    const Reference local{{2,2,5,5},small};
    CHECK(s.review({{3,3,4,4},0,0,local}).status == Status::Ok);
    CHECK(s.review({{3,3,4,4},0,1,local}).status == Status::Invalid);
    const Reference bad{{std::numeric_limits<int>::min(),0,10,7},small};
    CHECK(s.review({s.page,0,0,bad}).status == Status::Invalid);
    CHECK(s.token() == token);
    s.send(transform::Cancel{});
    const Mask empty(70);
    const auto blank = s.review({s.page,0,1,Reference{s.page,empty}});
    CHECK(blank.comparison == Comparison{} && !blank.comparison->boundary_f1());
}

void windowed_review() {
    // Shifted source, rotation, partial selection and a thin inner contour.
    Sheet s(27,22,617,{5,4,17,13},{0,-1,1,0,19,1});
    CHECK(s.stage({box(6,4,12,13), box(8,6,9,11)}, Mode::Subtract).status == Status::Ok);
    const auto current = s.mask();
    Mask goal(current.size());
    for (std::size_t i = 0; i < goal.size(); ++i) goal[i] = (i % 4 == 0 ? 65534 : 0);
    const Reference ref{s.source,goal};
    const auto whole = s.review({s.source,32000,1,ref});
    CHECK(whole.status == Status::Ok && whole.pixels.size() == current.size());
    Comparison sum;
    for (int y = 4; y < 13; ++y) for (int x = 5; x < 17; ++x) {
        const auto i = static_cast<std::size_t>((y - 4) * 12 + x - 5);
        const auto pixel = s.review({{x,y,x+1,y+1},32000,1,ref});
        CHECK(pixel.status == Status::Ok && pixel.comparison && pixel.pixels.size() == 1);
        CHECK(pixel.pixels.front().mask == current[i] && pixel.pixels.front() == whole.pixels[i]);
        const auto& c = *pixel.comparison;
        sum.extra += c.extra;
        sum.missing += c.missing;
        sum.edges += c.edges;
        sum.reference_edges += c.reference_edges;
        sum.matched += c.matched;
        sum.reference_matched += c.reference_matched;
    }
    CHECK(sum == whole.comparison);
    CHECK(s.review({s.page}).status == Status::Invalid);
    s.send(transform::Cancel{});
    CHECK(s.mask() == Mask(current.size(),617));
}

void sparse_and_noop() {
    Sheet s(32768,32768);
    const auto corner = box(32767,32767,40000,40000);
    CHECK(s.review({s.page}).status == Status::Limit);
    const auto r = s.stage({corner});
    CHECK(r.status == Status::Ok && r.selected == 1 && r.state->tile_count == 1);
    CHECK(same(r.dirty,{32767,32767,32768,32768}));
    s.send(transform::Commit{});
    CHECK(s.stage({box(0,0,2,2)}, Mode::Intersect).status == Status::Ok);
    s.send(transform::Commit{});
    CHECK(s.review({{32766,32766,32768,32768}}).selected == 0);
    s.send(transform::Undo{});
    const auto prev = s.state();
    const auto unchanged = s.stage({corner}, Mode::Add);
    CHECK(unchanged.status == Status::Ok && unchanged.dirty.empty());
    s.send(transform::Commit{});
    CHECK(s.token().target == prev.token.target && s.state().tile_count == prev.tile_count);
    CHECK(s.state().undo_count == 1 && s.state().redo_count == 1);
    CHECK(s.review({{32766,32766,32768,32768}}).selected == 1);
    s.send(transform::Redo{});
    CHECK(s.review({{32766,32766,32768,32768}}).selected == 0);
}

void rollback_after_limit() {
    Sheet s(16384,16384);
    for (int x : {0,1}) {
        CHECK(s.stage({box(x,0,x + 1,1)}, Mode::Add).status == Status::Ok);
        s.send(transform::Commit{});
    }
    s.send(transform::Undo{});
    const auto before = s.state();
    CHECK(before.undo_count == 1 && before.redo_count == 1);
    // First rectangle writes one cell. The second exceeds transform's
    // tile budget. The first must be rolled back without losing Redo.
    const auto r = s.stage({box(2,0,3,1),box(0,64,16384,16384)}, Mode::Add);
    CHECK(r.status == Status::Limit && r.state && !r.state->owner && r.dirty.empty());
    CHECK(r.state->token == s.token() && s.token().target == before.token.target);
    CHECK(s.token().sequence == before.token.sequence + 3); // Begin, fill, cancel.
    CHECK(s.state().undo_count == 1 && s.state().redo_count == 1);
    CHECK(s.state().tile_count == before.tile_count);
    const auto row = s.review({{0,0,3,1}});
    CHECK(row.selected == 1 && row.pixels[0].mask == 65535 && !row.pixels[2].mask);
    CHECK(s.review({{0,64,2,65}}).selected == 0);
    s.send(transform::Redo{});
    CHECK(s.review({{0,0,3,1}}).selected == 2);

    Sheet small(2,1);
    for (std::size_t i = 0; i < transform::Selection::max_history; ++i) {
        const int x = static_cast<int>(i % 2);
        CHECK(small.stage({box(x,0,x+1,1)}).status == Status::Ok);
        small.send(transform::Commit{});
    }
    const auto token = small.token();
    CHECK(small.stage({box(0,0,2,1)}).status == Status::Limit);
    CHECK(small.token() == token && !small.state().owner);
    CHECK(small.state().undo_count == transform::Selection::max_history);
    small.send(transform::Undo{});
    CHECK(small.state().redo_count == 1);
}

void band_replay() {
    // Compare the band writer against a flat operand on varied concave loops.
    std::mt19937 rng(48327);
    Sheet s(23,21,9592);
    constexpr std::array modes{Mode::Replace,Mode::Add,Mode::Subtract,Mode::Intersect};
    for (int trial = 0; trial < 300; ++trial) {
        std::vector<Point> path(3 + rng() % 29);
        for (auto& p : path)
            p = {static_cast<int>(rng() % 32) - 6,static_cast<int>(rng() % 33) - 5};
        const auto operand = rasterize(s.page, std::array<Contour, 1>{path});
        CHECK(operand.status == Status::Ok);
        const auto mode = modes[rng() % modes.size()];
        const auto before = s.mask();
        const auto reply = s.stage({path},mode);
        if (!operand.selected) {
            CHECK(reply.status == Status::Invalid && !s.state().owner && before == s.mask());
            continue;
        }
        CHECK(reply.status == Status::Ok && reply.selected == operand.selected);
        Mask want = mode == Mode::Add || mode == Mode::Subtract ? before : Mask(before.size());
        for (const auto& run : operand.runs) for (int x = run.left; x < run.right; ++x) {
            const auto i = static_cast<std::size_t>(run.y * 23 + x);
            want[i] = mode == Mode::Intersect ? before[i] : mode == Mode::Subtract ? 0 : 65535;
        }
        Bounds dirty;
        for (int y = 0; y < 21; ++y) for (int x = 0; x < 23; ++x) {
            const auto i = static_cast<std::size_t>(y * 23 + x);
            if (before[i] != want[i]) dirty.include({x,y,x + 1,y + 1});
        }
        CHECK(s.mask() == want && same(reply.dirty,dirty));
        s.send(transform::Cancel{});
        CHECK(s.mask() == before && s.state().tile_count == 0);
    }
}
} // namespace
} // namespace slopigment::studio::lasso

int main() {
    using namespace slopigment::studio::lasso;
    raster_tests();
    transform_polarity();
    gray_modes_and_history();
    target_and_leakage();
    cancellation_and_conflicts();
    fine_cutout_review();
    boundary_matches();
    windowed_review();
    sparse_and_noop();
    rollback_after_limit();
    band_replay();
#ifdef LASSO_REPLAY_EXAMPLES
    replay_examples();
#endif
    std::cout << "lasso checks passed\n";
}
