// SPDX-License-Identifier: Apache-2.0
#include "modules/aiink/module.hpp"
#include "modules/integration/module.hpp"
#include "test_support.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <string_view>
#include <utility>

namespace slopigment::studio::aiink {
namespace {

Scope allow(const core::Document& doc, Access access = Access::DrawAndCorrect) {
    return {17, doc.target(), access};
}

Program sequence(const Scope& scope, std::vector<Command> commands) {
    return {scope.request, scope.target, std::move(commands)};
}

const Preview& finish(Interpreter& player, const core::Document& doc, const Scope& scope,
                      const Program& program) {
    CHECK(player.start(doc, scope, program) == Verdict::Ready);
    CHECK(player.preview(doc) == nullptr);
    CHECK(player.advance(doc, Limits::commands + Limits::points) == Verdict::Ready);
    CHECK(player.phase() == Phase::Complete);
    CHECK(player.completed_commands() == program.commands.size());
    CHECK(player.preview(doc) != nullptr);
    return *player.preview(doc);
}

void refused(const core::Document& doc, const Scope& scope, const Program& program,
             Verdict expected = Verdict::Invalid) {
    Interpreter player;
    CHECK(player.start(doc, scope, program) == expected);
    CHECK(player.phase() == Phase::Idle);
    CHECK(!player.preview(doc) && !player.recording() && !player.completed_commands());
}

void tap(core::Document& doc, int x, int y, std::uint16_t pressure) {
    const auto target = doc.target();
    CHECK(doc.ink(target, {Event::Begin, 4, {x, y, pressure, true}}, {3, 1}).verdict == Verdict::Ready);
    CHECK(doc.ink(target, {Event::End, 4, {}}).committed);
}

bool same(Bounds a, Bounds b) {
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

std::string roundtrip(const core::Document& doc, const Scope& scope, const Program& program) {
    std::string wire, again;
    CHECK(serialize(doc, scope, program, wire) == Status::Ready);
    Program decoded;
    CHECK(deserialize(doc, scope, wire, decoded) == Status::Ready);
    CHECK(serialize(doc, scope, decoded, again) == Status::Ready && again == wire);
    return wire;
}

Status drive(Exchange& exchange, Operation op, std::size_t count = 1, const Poll& poll = {}) {
    return exchange.control(exchange.progress().key, op, count, poll);
}

void eraser_order() {
    core::Document doc(55, 21, 21);
    tap(doc, 10, 10, 17123);
    const auto scope = allow(doc, Access::Draw);
    const Line paint{Tool::Brush, 3, 1, {{10, 10, 32768}}};
    const Line erase{Tool::Eraser, 3, 1, {{10, 10}}};
    const Line partial{Tool::Eraser, 3, 1, {{10, 10, 32768}}};
    const auto check = [&](std::vector<Command> commands, int expected) {
        Interpreter player;
        const auto program = sequence(scope, std::move(commands));
        const auto& preview = finish(player, doc, scope, program);
        const auto original = doc.layers().sample_gray(10, 10);
        const auto pixel = player.compare(doc, 10, 10);
        CHECK(pixel == preview.compare(10, 10, original));
        CHECK(!player.compare(doc, 21, 10));
        CHECK(original == 65535 - 17123);
        CHECK(pixel && pixel->ink_alpha == expected && pixel->red_alpha == 0);
        Exchange batch(doc, scope);
        CHECK(batch.submit(roundtrip(doc, scope, program)) == Status::Ready);
        CHECK(drive(batch, Operation::Advance, Limits::steps) == Status::Ready);
        CHECK(batch.preview()->compare(10, 10, original) == pixel);
        if (!expected) CHECK(pixel->shown == Rgb16{original, original, original});
        CHECK(doc.target() == scope.target && doc.undo_depth() == 1 && doc.redo_depth() == 0);
    };
    check({erase}, 0);
    check({paint, erase}, 0);
    check({erase, paint}, 32768);
    check({paint, partial}, 16384);
    check({partial, paint}, 32768);
    check({paint, erase, paint}, 32768);
    check({paint, NewLayer{}, erase}, 32768);
    check({paint, Visibility{false}}, 0);
    check({paint, Visibility{false}, Visibility{true}}, 32768);
}

void compare_replay() {
    constexpr int w = 137, h = 73;
    core::Document doc(29, w, h);
    tap(doc, 65, 14, 18765);
    tap(doc, 95, 7, 62000);
    CHECK(doc.undo(doc.target()).committed);
    const auto scope = allow(doc);
    const Canvas original = doc.layers().canvas(scope.target.layer);
    const auto history = doc.history_bytes();
    const std::array<Comment, 2> notes{{{2, 2, "傾きを確認"}, {130, 70, "幅は A & B"}}};
    auto program = sequence(scope, {
        Line{Tool::Brush, 3, 2, {{5, 9, 17500}, {66, 14, 43000}, {118, 28, 53000}}},
        Line{Tool::Eraser, 2, 1, {{21, 3, 32000}, {21, 26, 61000}}},
        Line{Tool::Brush, 2, 0, {{20, 40}, {51, 40, 0}, {92, 40}}},
        NewLayer{},
        Line{Tool::Brush, 4, 1, {{9, 16, 54000}, {100, 16, 54000}}},
        Opacity{30000}, SelectLayer{1},
        Line{Tool::Eraser, 1, 1, {{64, 16}}},
        notes[0], Line{Tool::Red, 2, 1, {{11, 59}, {66, 14, 31000}, {123, 59}}}, notes[1]
    });

    // Independent reference: directly use the existing rasterizer on each surface.
    Canvas lower(w, h), upper(w, h), red(w, h);
    draw_stroke(lower, {3, 2}, std::array{Sample{5, 9, 17500, true}, Sample{66, 14, 43000, true},
                                         Sample{118, 28, 53000, true}});
    draw_stroke(lower, {2, 1, true}, std::array{Sample{21, 3, 32000, true}, Sample{21, 26, 61000, true}});
    draw_stroke(lower, {2}, std::array{Sample{20, 40, 65535, true}});
    draw_stroke(lower, {2}, std::array{Sample{92, 40, 65535, true}});
    draw_stroke(lower, {1, 1, true}, std::array{Sample{64, 16, 65535, true}});
    draw_stroke(upper, {4, 1}, std::array{Sample{9, 16, 54000, true}, Sample{100, 16, 54000, true}});
    draw_stroke(red, {2, 1}, std::array{Sample{11, 59, 65535, true}, Sample{66, 14, 31000, true},
                                       Sample{123, 59, 65535, true}});
    const auto verify = [&](const Preview& preview) {
        CHECK(preview.scope().target == scope.target && preview.scope().request == scope.request);
        CHECK(preview.scope().access == scope.access && !preview.scope().region);
        const auto& layers = preview.layers();
        CHECK(layers.layer_count() == 3 && layers.selected_id() == layers.layer_at(1).id);
        CHECK(layers.layer_at(2).opacity == 30000 && layers.layer_at(2).visible);
        CHECK(same(preview.damage(), {2, 1, 131, 71}));
        CHECK(!preview.compare(-1, 0, 0) && !preview.compare(w, h, 0));
        CHECK(!lower.alpha(51, 40) && lower.alpha(20, 40) && lower.alpha(92, 40));
        CHECK(lower.alpha(48, 13) && !lower.alpha(64, 16) && upper.alpha(64, 16) == 54000);
        CHECK(red.alpha(33, 41));
        const auto& first = layers.canvas(layers.layer_at(1).id);
        const auto& second = layers.canvas(layers.layer_at(2).id);
        for (int flags = 0; flags < 8; ++flags) {
            const Display view{bool(flags & 1), bool(flags & 2), bool(flags & 4)};
            if (view.comments) CHECK(std::ranges::equal(preview.comments(view), notes));
            else CHECK(preview.comments(view).empty());
            for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
                CHECK(first.alpha(x, y) == lower.alpha(x, y));
                CHECK(second.alpha(x, y) == upper.alpha(x, y));
                CHECK(preview.corrections().alpha(x, y) == red.alpha(x, y));
                const auto base = doc.layers().sample_gray(x, y);
                CHECK(base == 65535 - original.alpha(x, y));
                const auto pixel = preview.compare(x, y, base, view);
                const auto product = [](std::int64_t a, std::int64_t b) {
                    return (a * b + 32767) / 65535;
                };
                const auto a = product(upper.alpha(x, y), 30000);
                const auto coverage = a + product(lower.alpha(x, y), 65535 - a);
                CHECK(pixel && pixel->ink_alpha == coverage && pixel->original == base);
                CHECK(pixel->red_alpha == red.alpha(x, y));
                const auto gray = view.ink ? base - product(base, coverage) : base;
                const auto mark = view.red ? red.alpha(x, y) : 0;
                CHECK(pixel->shown.r == gray + product(65535 - gray, mark));
                CHECK(pixel->shown.g == gray - product(gray, mark) && pixel->shown.g == pixel->shown.b);
            }
        }
    };

    const auto wire = roundtrip(doc, scope, program);
    Exchange batch(doc, scope);
    CHECK(batch.dispatch("aiink.submit", 1, wire).status == Status::Ready);
    CHECK(!batch.preview() && !batch.recording());
    CHECK(batch.progress().commands == 11 && batch.progress().steps == 19);
    CHECK(batch.dispatch("aiink.advance", 1, R"(["17","1",19])").status == Status::Ready);
    verify(*batch.preview());
    CHECK(batch.dispatch("aiink.replay", 1, R"(["17","2",2])").status == Status::Ready);
    CHECK(drive(batch, Operation::Pause) == Status::Ready && !batch.preview());
    CHECK(drive(batch, Operation::Resume) == Status::Ready);
    while (batch.progress().phase == Phase::Running)
        CHECK(drive(batch, Operation::Advance, 3) == Status::Ready);
    verify(*batch.preview());
    CHECK(roundtrip(doc, scope, *batch.recording()) == wire);
    CHECK(!batch.accept(doc, batch.progress().key).committed);

    Interpreter player;
    CHECK(player.start(doc, scope, program) == Verdict::Ready);
    CHECK(player.start(doc, scope, program) == Verdict::Invalid);
    program.commands.clear();
    CHECK(player.advance(doc) == Verdict::Ready && player.completed_commands() == 0);
    CHECK(player.pause() && !player.pause());
    CHECK(player.advance(doc) == Verdict::Busy && !player.preview(doc));
    CHECK(player.resume(doc) == Verdict::Ready);
    for (auto size : {2u, 3u, 1u, 5u, 12u}) CHECK(player.advance(doc, size) == Verdict::Ready);
    CHECK(player.preview(doc) && player.recording() && player.completed_commands() == 11);
    verify(*player.preview(doc));
    CHECK(player.replay(doc, 0) == Verdict::Invalid && player.phase() == Phase::Complete);
    CHECK(player.replay(doc, 1) == Verdict::Ready && player.phase() == Phase::Running);
    CHECK(!player.compare(doc, 12, 12) && player.pause());
    CHECK(player.resume(doc) == Verdict::Ready);
    CHECK(player.advance(doc, Limits::commands + Limits::points) == Verdict::Ready);
    verify(*player.preview(doc));
    CHECK(player.replay(doc) == Verdict::Ready);
    verify(*player.preview(doc));
    Interpreter other;
    verify(finish(other, doc, scope, *player.recording()));
    player.cancel();
    CHECK(!player.preview(doc) && !player.recording() && player.replay(doc) == Verdict::Invalid);
    CHECK(doc.target() == scope.target && doc.layers().layer_count() == 2);
    CHECK(doc.undo_depth() == 1 && doc.redo_depth() == 1 && doc.history_bytes() == history);
    CHECK(doc.redo(doc.target()).committed);
    CHECK(!other.preview(doc) && other.replay(doc) == Verdict::Stale);
    CHECK(!other.compare(doc, 12, 12));
}

void red_display() {
    core::Document doc(32, 12, 5);
    const auto scope = allow(doc, Access::Correct);
    const auto program = sequence(scope, {
        Comment{0, 0, "角度"}, Line{Tool::Red, 1, 1, {{0, 0, 32768}, {4, 0, 0}, {9, 0}}}});
    Interpreter player;
    const auto& preview = finish(player, doc, scope, program);
    for (const Display view : {Display{true, false, false}, {true, true, false}, {true, true, true},
                               {true, false, true}, {true, false, false}}) {
        CHECK(preview.comments(view).size() == (view.comments ? 1u : 0u));
        for (auto [x, alpha] : {std::pair{4, 0}, {0, 32768}, {9, 65535}}) {
            const auto pixel = preview.compare(x, 0, 0, view);
            CHECK(pixel && pixel->red_alpha == alpha && !pixel->ink_alpha);
            CHECK(pixel->shown.r == (view.red ? alpha : 0) && !pixel->shown.g && !pixel->shown.b);
        }
    }
    CHECK(doc.target() == scope.target && !doc.undo_depth() && !doc.redo_depth());
}

void invalid_commands() {
    core::Document doc(1, 96, 80);
    const auto scope = allow(doc);
    const Line dot{Tool::Brush, 1, 0, {{10, 10}}};
    const Line mark{Tool::Red, 1, 0, {{10, 10}}};
    const Comment note{11, 11, "確認"};
    const auto bad = [&](Command command) {
        refused(doc, scope, sequence(scope, {dot, std::move(command)}));
    };
    constexpr int low = std::numeric_limits<int>::min(), high = std::numeric_limits<int>::max();
    refused(doc, scope, sequence(scope, {}));
    bad(std::monostate{});
    bad(Line{Tool::None, 1, 1, {{1, 1}}});
    bad(Line{static_cast<Tool>(97), 1, 1, {{1, 1}}});
    bad(Line{Tool::Eraser, 1, 1, {}});
    bad(Line{Tool::Red, 1, 1, {{1, 1, 0}}});
    for (int value : {low, -1, high}) {
        bad(Line{Tool::Brush, value, 0, {{1, 1}}});
        bad(Line{Tool::Brush, 1, value, {{1, 1}}});
        bad(Line{Tool::Red, 1, 1, {{value, 1}}});
        bad(Line{Tool::Eraser, 1, 1, {{1, value}}});
        bad(Line{Tool::Brush, 1, 1, {{1, 1, value}}});
        bad(Comment{value, 0, "範囲"});
        bad(SelectLayer{value});
        bad(Opacity{value});
    }
    bad(Line{Tool::Brush, 0, 0, {{1, 1}}});
    bad(Line{Tool::Brush, 1, 2, {{1, 1}}});
    bad(Line{Tool::Brush, 1, 1, {{1, 1, 65536}}});
    bad(Opacity{65536});
    bad(SelectLayer{0});
    bad(SelectLayer{2});
    refused(doc, scope, sequence(scope, {Opacity{0}, dot}));
    refused(doc, scope, sequence(scope, {Visibility{false}, dot}));
    for (const auto& text : std::vector<std::string>{
            "", "   　", "a\nb", std::string("x\0y", 3), "\x7f", "\x80", "\xc2\x80",
            "\xc0\xaf", "\xe0\x80\x80", "\xf0\x80\x80\x80", "\xed\xa0\x80",
            "\xf4\x90\x80\x80", "\xe3\x81", "\xc3Q", "\xff"}) bad(Comment{3, 3, text});
    for (auto access : {Access::None, static_cast<Access>(99), Access::Correct}) {
        const auto s = allow(doc, access);
        refused(doc, s, sequence(s, {dot}));
        refused(doc, s, sequence(s, {NewLayer{}}));
    }
    const auto draw = allow(doc, Access::Draw);
    refused(doc, draw, sequence(draw, {dot, mark}));
    refused(doc, draw, sequence(draw, {dot, note}));
    auto response = sequence(scope, {dot});
    ++response.request;
    refused(doc, scope, response);
    auto empty = scope;
    empty.request = 0;
    refused(doc, empty, sequence(empty, {dot}));
    for (Target target : {Target{2, 0, 1}, Target{1, 1, 1}, Target{1, 0, 2}}) {
        refused(doc, scope, Program{scope.request, target, {dot}}, Verdict::Stale);
        auto other = scope;
        other.target = target;
        refused(doc, other, sequence(other, {dot}), Verdict::Stale);
    }
    refused(doc, scope, Program{scope.request, {}, {dot}});
    auto crop = scope;
    for (Bounds b : {Bounds{}, Bounds{low, 0, high, 20}, Bounds{0, 0, 96, 81}, Bounds{8, 7, 3, 6}}) {
        crop.region = b;
        refused(doc, crop, sequence(crop, {dot}));
    }
    crop.region = Bounds{0, 5, 22, 80};
    refused(doc, crop, sequence(crop, {dot, Line{Tool::Red, 2, 1, {{20, 33}}}}));
    refused(doc, crop, sequence(crop, {dot, Line{Tool::Eraser, 1, 1, {{4, 5}}}}));
    refused(doc, crop, sequence(crop, {dot, Comment{22, 70, "確認"}}));
    Interpreter player;
    const auto program = sequence(crop, {
        Line{Tool::Brush, 2, 1, {{0, 7}, {19, 79}}}, Comment{21, 5, "境界"}});
    const auto& preview = finish(player, doc, crop, program);
    CHECK(same(preview.damage(), *crop.region));
    CHECK(preview.scope().region && same(*preview.scope().region, *crop.region));
    CHECK(!preview.compare(22, 79, 65535)->ink_alpha);
    CHECK(doc.target() == scope.target && !doc.undo_depth() && !doc.redo_depth());
}

void limits() {
    core::Document doc(2, 1920, 1080);
    const auto scope = allow(doc);
    const Line dot{Tool::Brush, 1, 1, {{63, 64}}};
    const auto boundary = [&](std::vector<Command> commands, Command extra) {
        auto program = sequence(scope, std::move(commands));
        Interpreter player;
        finish(player, doc, scope, program);
        program.commands.push_back(std::move(extra));
        refused(doc, scope, program);
    };
    boundary(std::vector<Command>(Limits::commands, dot), dot);
    boundary({Line{Tool::Brush, 1, 1, std::vector<Point>(Limits::points, {1, 1})}}, dot);
    boundary(std::vector<Command>(Limits::layers - 1, NewLayer{}), NewLayer{});
    const auto note = Comment{2, 1, std::string(Limits::comment_bytes, 'a')};
    boundary(std::vector<Command>(Limits::text_bytes / Limits::comment_bytes, note), Comment{0, 0, "b"});
    refused(doc, scope, sequence(scope, {Comment{0, 0, note.text + "b"}}));
    Interpreter broad;
    finish(broad, doc, scope, sequence(scope, {Line{Tool::Red, Limits::radius, 0, {{64, 64}}}}));
    refused(doc, scope, sequence(scope, {Line{Tool::Red, Limits::radius + 1, 0, {{64, 64}}}}));

    // Two segments at unit spacing cost 67 * 125^2 + 189 * 3^2, exactly the budget.
    static_assert(67 * 125 * 125 + 189 * 9 == Limits::work_pixels);
    auto pair = sequence(scope, {
        Line{Tool::Brush, 62, 1, {{80, 80}, {145, 80}}},
        Line{Tool::Red, 1, 1, {{0, 50}, {187, 50}}}});
    Interpreter exact;
    finish(exact, doc, scope, pair);
    ++std::get<Line>(pair.commands.back()).points.back().x;
    refused(doc, scope, pair);
    refused(doc, scope, sequence(scope, {
        Line{Tool::Brush, 8, 1, {{0, 0}, {1919, 0}, {0, 0}}}}));

    core::Document large(8, 32768, 32768);
    auto region = allow(large);
    const auto corner = sequence(region, {Line{Tool::Brush, 1, 0, {{32767, 32767}}}});
    refused(large, region, corner);
    region.region = Bounds{30847, 31688, 32768, 32768};
    refused(large, region, corner);
    ++region.region->left;
    Interpreter sparse;
    const auto& image = finish(sparse, large, region, corner);
    CHECK(image.layers().canvas(image.layers().selected_id()).tile_count() == 1);
    CHECK(image.compare(32767, 32767, 65535)->ink_alpha == 65535);

    // The line straddles two tile rows. Each local layer needs 2 * 512 tiles.
    region.region = Bounds{0, 2, 32768, 65};
    const Line across{Tool::Brush, 1, 1, {{0, 63}, {32767, 63}}};
    auto wide = sequence(region, {across, NewLayer{}, across});
    Interpreter full;
    const auto& stack = finish(full, large, region, wide).layers();
    CHECK(stack.canvas(stack.layer_at(1).id).tile_count() +
          stack.canvas(stack.layer_at(2).id).tile_count() == Limits::tiles);
    wide.commands.emplace_back(Line{Tool::Red, 1, 1, {{30, 30}}});
    refused(large, region, wide);
    CHECK(!large.layers().canvas(region.target.layer).tile_count());
}

void interruptions() {
    core::Document doc(47, 80, 24);
    const auto scope = allow(doc, Access::Correct);
    const auto program = sequence(scope, {
        Line{Tool::Red, 2, 1, {{1, 12}, {33, 12}, {75, 12}}}, Comment{33, 12, "中央"}});
    Interpreter paused, cancelled, stale;
    for (auto* player : {&paused, &cancelled, &stale}) {
        CHECK(player->start(doc, scope, program) == Verdict::Ready);
        CHECK(player->advance(doc, 1) == Verdict::Ready);
    }
    cancelled.cancel();
    CHECK(!cancelled.preview(doc) && !cancelled.recording());
    CHECK(cancelled.resume(doc) == Verdict::Invalid && cancelled.advance(doc) == Verdict::Invalid);
    CHECK(cancelled.start(doc, scope, program) == Verdict::Invalid);

    CHECK(doc.ink(scope.target, {Event::Begin, 5, {33, 12, 0, true}}).verdict == Verdict::Ready);
    refused(doc, scope, program, Verdict::Busy);
    CHECK(paused.advance(doc) == Verdict::Busy && paused.phase() == Phase::Paused);
    CHECK(paused.resume(doc) == Verdict::Busy && !paused.preview(doc));
    CHECK(doc.ink(scope.target, {Event::Cancel, 5, {}}).verdict == Verdict::Ready);
    CHECK(paused.advance(doc) == Verdict::Busy);
    CHECK(paused.resume(doc) == Verdict::Ready && paused.advance(doc, 3) == Verdict::Ready);
    const auto* result = paused.preview(doc);
    CHECK(result && result->comments().size() == 1);
    CHECK(result->compare(47, 12, 65535)->shown == Rgb16{65535, 0, 0});
    CHECK(result->compare(47, 12, 65535, {true, false, true})->shown == Rgb16{65535, 65535, 65535});
    CHECK(doc.ink(scope.target, {Event::Begin, 6, {2, 4, 32000, true}}).verdict == Verdict::Ready);
    CHECK(!paused.preview(doc) && paused.replay(doc) == Verdict::Busy);
    CHECK(!paused.compare(doc, 2, 4));
    CHECK(stale.advance(doc) == Verdict::Busy);
    CHECK(doc.ink(scope.target, {Event::End, 6, {}}).committed);
    CHECK(stale.resume(doc) == Verdict::Stale && stale.phase() == Phase::Cancelled);
    CHECK(!paused.preview(doc) && paused.replay(doc) == Verdict::Stale);
    CHECK(doc.undo_depth() == 1 && doc.layers().layer_count() == 2);
    CHECK(doc.set_locked(doc.target(), true) == Verdict::Ready);
    refused(doc, allow(doc), sequence(allow(doc), program.commands));
    CHECK(doc.set_locked(doc.target(), false) == Verdict::Ready);
    CHECK(doc.set_visible(doc.target(), false) == Verdict::Ready);
    refused(doc, allow(doc), sequence(allow(doc), program.commands));
    CHECK(doc.set_visible(doc.target(), true) == Verdict::Ready);
    CHECK(doc.set_opacity(doc.target(), 0) == Verdict::Ready);
    refused(doc, allow(doc), sequence(allow(doc), program.commands));
}

void sample_gap_parity() {
    constexpr int width = 133, height = 13, y = 6;
    using input::Action;
    using input::InputStatus;
    for (const bool cancel : {false, true}) {
        for (int gap = 0; gap < 4; ++gap) { // zero, missing, other pen, no middle sample
            const bool foreign = gap == 2;
            const auto owner = 3u;
            const std::optional<unsigned> raw = gap == 1 ? std::nullopt : std::optional{0u};
            integration::Session hand(7, width, height);
            const auto area = hand.workspace().layout().canvas();
            input::InputFilter diagnostic;
            const auto send = [&](Action a, unsigned pointer, int x, std::optional<unsigned> pressure,
                                  InputStatus expected) {
                const input::PointerInput input{input::Source::Pen, pointer, a, area.x + x,
                    area.y + y, true, a == Action::Down || a == Action::Update, pressure, true};
                CHECK(diagnostic.process_detailed(input).status == expected);
                return hand.pointer(input);
            };
            CHECK(send(Action::Down, owner, 4, 1024, InputStatus::Accepted));
            Line line{Tool::Brush, 1, 0, {}, {{Event::Begin, owner, 4, y, 65535}}};
            if (gap != 3) {
                const auto pointer = foreign ? 9u : owner;
                const auto expected = foreign ? InputStatus::Ignored :
                    raw ? InputStatus::ZeroPressure : InputStatus::MissingPressure;
                CHECK(send(Action::Update, pointer, 64, raw, expected).has_value() == !foreign);
                line.samples.push_back({Event::Move, pointer, 64, y, raw ? std::optional{0} : std::nullopt});
            }
            const auto& doc = hand.document();
            const auto& surface = doc.layers().canvas(doc.target().layer);
            CHECK(doc.drawing() && surface.alpha(4, y) && !surface.alpha(64, y));
            CHECK(send(Action::Update, owner, 124, 1024, InputStatus::Accepted));
            CHECK(doc.drawing() && surface.alpha(124, y) && (surface.alpha(64, y) != 0) == (gap >= 2));
            CHECK(send(cancel ? Action::Cancel : Action::Up, owner, 124, {}, InputStatus::Accepted)
                  ->committed == !cancel);
            line.samples.push_back({Event::Move, owner, 124, y, 65535});
            line.samples.push_back({cancel ? Event::Cancel : Event::End, owner});

            core::Document isolated(7, width, height);
            const auto scope = allow(isolated, Access::Draw);
            const auto wire = roundtrip(isolated, scope, sequence(scope, {line}));
            Exchange exchange(isolated, scope);
            CHECK(exchange.submit(wire) == Status::Ready);
            CHECK(exchange.progress().steps == line.samples.size());
            for (std::size_t step = 1; step <= line.samples.size(); ++step) {
                if (step > 1) CHECK(drive(exchange, Operation::Replay, step) == Status::Ready);
                while (!exchange.preview()) CHECK(drive(exchange, Operation::Advance) == Status::Ready);
                const auto& saved = std::get<Line>(exchange.recording()->commands.front());
                CHECK(saved.samples == line.samples && saved.points.empty());
                const auto* view = exchange.preview();
                CHECK(view->damage().empty() == cancel);
                const auto& ink = view->layers().canvas(view->layers().selected_id());
                for (int row = 0; row < height; ++row) for (int col = 0; col < width; ++col) {
                    CHECK(ink.alpha(col, row) == surface.alpha(col, row));
                    if (cancel) CHECK(!ink.alpha(col, row));
                }
            }
            CHECK(!isolated.undo_depth() && isolated.target() == scope.target);
            if (!cancel) CHECK(hand.undo().committed);
            CHECK(!doc.undo_depth() && !surface.tile_count());
        }
    }
}

void controlled_batches() {
    core::Document doc(19, 130, 45);
    const auto scope = allow(doc);
    const auto program = sequence(scope, {
        Line{Tool::Brush, 2, 1, {{2, 7}, {63, 7, 17213}, {68, 7}, {120, 7}}},
        Comment{4, 7, "始点"}, Line{Tool::Red, 1, 1, {{1, 1}, {100, 34}}},
        Comment{100, 34, "終点"}});
    const auto wire = roundtrip(doc, scope, program);
    Interpreter reference;
    const auto& expected = finish(reference, doc, scope, program);
    for (const auto stop : {Signal::Pause, Signal::Manual, Signal::Cancel}) {
        for (std::size_t cut = 0; cut < 8; ++cut) {
            Exchange batch(doc, scope);
            CHECK(batch.submit(wire) == Status::Ready && batch.submit(wire) == Status::OutOfOrder);
            const auto first = batch.progress().key;
            CHECK(batch.control({999, first.sequence}, Operation::Cancel) == Status::OutOfOrder);
            CHECK(drive(batch, Operation::Advance, 0) == Status::Invalid);
            CHECK(drive(batch, Operation::Advance, Limits::steps + 1) == Status::Invalid);
            std::size_t calls = 0;
            const auto result = batch.control(first, Operation::Advance, Limits::steps, [&] {
                CHECK(drive(batch, Operation::Cancel) == Status::Busy);
                return calls++ == cut ? stop : Signal::Continue;
            });
            CHECK(calls == cut + 1 && batch.progress().stopped_by == stop);
            CHECK(!batch.preview() && !batch.recording() && !doc.undo_depth());
            CHECK(batch.control(first, Operation::Advance) == Status::OutOfOrder);
            if (stop == Signal::Cancel) {
                CHECK(result == Status::Cancelled && batch.progress().phase == Phase::Cancelled);
                CHECK(drive(batch, Operation::Resume) == Status::Cancelled);
                CHECK(batch.submit(wire) == Status::OutOfOrder);
                continue;
            }
            const auto held = batch.progress();
            CHECK(result == Status::Busy && held.completed_steps == cut && held.steps == 8);
            CHECK(held.phase == Phase::Paused && drive(batch, Operation::Advance) == Status::Busy);
            CHECK(doc.ink(scope.target, {Event::Begin, 11, {65, 12, 0, true}}).verdict == Verdict::Ready);
            CHECK(drive(batch, Operation::Resume) == Status::Busy);
            CHECK(doc.ink(scope.target, {Event::Move, 11, {65, 12, 56007, true}}).verdict == Verdict::Ready);
            CHECK(batch.progress().key == held.key && batch.progress().completed_steps == cut);
            CHECK(doc.layers().sample_gray(65, 12) == 65535 - 56007);
            CHECK(doc.ink(scope.target, {Event::Cancel, 11, {}}).verdict == Verdict::Ready);
            CHECK(batch.control(held.key, Operation::Resume) == Status::Ready);
            CHECK(batch.control(held.key, Operation::Cancel) == Status::OutOfOrder);
            CHECK(drive(batch, Operation::Advance, 8) == Status::Ready);
            CHECK(batch.progress().completed_steps == 8 && batch.progress().completed_commands == 4);
            CHECK(std::ranges::equal(batch.preview()->comments(), expected.comments()));
            CHECK(same(batch.preview()->damage(), expected.damage()));
            for (int y = 0; y < 45; ++y) for (int x = 0; x < 130; ++x)
                CHECK(batch.preview()->compare(x, y, 65535) == expected.compare(x, y, 65535));
            CHECK(drive(batch, Operation::Replay, 8, [] { return Signal::Manual; }) == Status::Busy);
            CHECK(!batch.progress().completed_steps && !batch.preview());
            CHECK(drive(batch, Operation::Cancel) == Status::Cancelled && !batch.recording());
        }
    }

    Exchange batch(doc, scope);
    CHECK(batch.submit(wire) == Status::Ready);
    CHECK(drive(batch, Operation::Advance) == Status::Ready);
    CHECK(doc.ink(scope.target, {Event::Begin, 1, {3, 3, 42222, true}}).verdict == Verdict::Ready);
    CHECK(drive(batch, Operation::Advance, 8) == Status::Busy);
    CHECK(batch.progress().stopped_by == Signal::Manual && batch.progress().completed_steps == 1);
    CHECK(doc.ink(scope.target, {Event::End, 1, {}}).committed);
    CHECK(drive(batch, Operation::Resume) == Status::Stale && !batch.preview());
    CHECK(batch.progress().phase == Phase::Cancelled && doc.undo_depth() == 1);
    CHECK(doc.layers().sample_gray(3, 3) == 65535 - 42222);
    CHECK(doc.undo(doc.target()).committed && doc.layers().sample_gray(3, 3) == 65535);
}


using Frame = std::vector<std::uint16_t>;
// Include per-layer pixels, order, selection, visibility and opacity. Redo
// recreates the added layer with a new ID, so compare its logical position.
Frame frame(const core::Document& doc) {
    const auto& layers = doc.layers();
    Frame data;
    for (std::size_t i = 1; i < layers.layer_count(); ++i) {
        const auto info = layers.layer_at(i);
        data.push_back(info.id == layers.selected_id());
        data.push_back(info.visible);
        data.push_back(info.opacity);
        const auto& ink = layers.canvas(info.id);
        for (int y = 0; y < layers.height(); ++y) for (int x = 0; x < layers.width(); ++x)
            data.push_back(ink.alpha(x, y));
    }
    for (int y = 0; y < layers.height(); ++y) for (int x = 0; x < layers.width(); ++x)
        data.push_back(layers.sample_gray(x, y));
    return data;
}

std::array<Frame, 3> handoff(bool hand_first, bool replay) {
    constexpr int w = 139, h = 43;
    core::Document doc(703, w, h);
    const auto selected = doc.target().layer;
    std::array<Frame, 3> frames{frame(doc), {}, {}};
    const auto manual = [&] {
        const auto t = doc.target();
        CHECK(doc.ink(t, {Event::Begin, 9, {7, 8, 49123, true}}, {4, 2}).verdict == Verdict::Ready);
        CHECK(doc.ink(t, {Event::Move, 9, {65, 18, 27456, true}}).verdict == Verdict::Ready);
        CHECK(doc.ink(t, {Event::End, 9, {121, 12, 48090, true}}).committed);
        CHECK(doc.layers().canvas(selected).alpha(65, 18) >= 27456);
    };
    const auto direct = [&] {
        const auto scope = allow(doc, Access::Draw);
        const auto program = sequence(scope, {
            Line{Tool::Stamp, 3, 0, {{3, 1, 65000}, {62, 18, 30321}, {64, 19, 12777}}},
            Line{Tool::Stamp, 5, 0, {{65, 18, 40281}, {118, 24, 50121}}}});
        const auto wire = roundtrip(doc, scope, program);
        const auto before = frame(doc);
        const auto bytes = doc.history_bytes();
        Exchange batch(doc, scope);
        CHECK(batch.submit(wire) == Status::Ready && drive(batch, Operation::Advance, 5) == Status::Ready);
        CHECK(!batch.accept(doc, batch.progress().key).committed);
        CHECK(batch.preview() && !batch.progress().applied);
        auto competing = scope;
        ++competing.request;
        Exchange other(doc, competing);
        CHECK(other.submit(roundtrip(doc, competing, sequence(competing, {
            Line{Tool::Stamp, 3, 0, {{10, 36}}}}))) == Status::Ready);
        CHECK(drive(other, Operation::Advance) == Status::Ready && other.preview());
        const auto old_key = batch.progress().key;
        if (replay) {
            CHECK(drive(batch, Operation::Replay, 1) == Status::Ready && !batch.preview());
            CHECK(drive(batch, Operation::Advance, 4) == Status::Ready);
            CHECK(!batch.accept(doc, old_key).committed);
            CHECK(batch.preview() && batch.progress().reviewed);
        }
        const auto key = batch.progress().key;
        CHECK(!batch.accept(doc, other.progress().key).committed);
        CHECK(!batch.accept(doc, {key.request, key.sequence + 1}).committed);
        CHECK(doc.ink(scope.target, {Event::Begin, 2, {4, 4, 32768, true}}).verdict == Verdict::Ready);
        CHECK(batch.accept(doc, key).verdict == Verdict::Busy && !batch.preview());
        CHECK(doc.ink(scope.target, {Event::Cancel, 2, {}}).verdict == Verdict::Ready);
        CHECK(frame(doc) == before && doc.history_bytes() == bytes);
        CHECK(!batch.accept(doc, key).committed && !batch.progress().reviewed);
        const auto& view = *batch.preview();
        CHECK(!batch.accept(doc, key).committed);
        const auto& overlay = view.layers().canvas(view.layers().selected_id());
        const auto damage = view.damage();
        CHECK(!overlay.alpha(35, 11) && overlay.alpha(62, 18) > 30321);
        Frame gray, alpha;
        for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
            const auto pixel = view.compare(x, y, doc.layers().sample_gray(x, y)).value();
            CHECK(pixel.shown.r == pixel.shown.g && pixel.shown.g == pixel.shown.b);
            gray.push_back(pixel.shown.r);
            alpha.push_back(overlay.alpha(x, y));
        }
        const auto accepted_key = batch.progress().key;
        const auto applied = batch.accept(doc, accepted_key);
        CHECK(applied.verdict == Verdict::Ready && applied.committed && same(applied.damage, damage));
        CHECK(batch.progress().applied && !batch.preview());
        CHECK(doc.layers().layer_count() == 3 && doc.target().layer == selected);
        CHECK(doc.target().revision == scope.target.revision + 1);
        const auto& actual = doc.layers().canvas(doc.layers().layer_at(2).id);
        std::size_t i = 0;
        for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x, ++i) {
            CHECK(doc.layers().sample_gray(x, y) == gray[i]);
            CHECK(actual.alpha(x, y) == alpha[i]);
        }
        const auto after = frame(doc);
        CHECK(!batch.accept(doc, accepted_key).committed && batch.submit(wire) == Status::OutOfOrder);
        CHECK(other.accept(doc, other.progress().key).verdict == Verdict::Stale && !other.preview());
        CHECK(drive(other, Operation::Replay) == Status::Stale);
        Exchange stale(doc, scope);
        CHECK(stale.submit(wire) == Status::Stale && stale.progress().phase == Phase::Idle);
        CHECK(frame(doc) == after && doc.target().revision == scope.target.revision + 1);
    };
    for (std::size_t n = 1; n <= 2; ++n) {
        if ((n == 1) == hand_first) manual();
        else direct();
        CHECK(doc.target().revision == n && doc.target().layer == selected);
        CHECK(doc.undo_depth() == n && !doc.redo_depth());
        frames[n] = frame(doc);
        CHECK(frames[n - 1] != frames[n]);
    }
    const auto accepted_id = doc.layers().layer_at(2).id;
    for (std::size_t n = 1; n <= 2; ++n) {
        CHECK(doc.undo(doc.target()).committed && doc.target().revision == 2 + n);
        CHECK(frame(doc) == frames[2 - n] && doc.undo_depth() == 2 - n && doc.redo_depth() == n);
    }
    for (std::size_t n = 1; n <= 2; ++n) {
        CHECK(doc.redo(doc.target()).committed && doc.target().revision == 4 + n);
        CHECK(frame(doc) == frames[n] && doc.undo_depth() == n && doc.redo_depth() == 2 - n);
    }
    CHECK(doc.layers().layer_at(2).id != accepted_id);
    return frames;
}

void blank_handoff_and_revision() {
    const auto direct_first = handoff(false, false);
    const auto hand_first = handoff(true, false);
    CHECK(direct_first == handoff(false, true));
    CHECK(hand_first == handoff(true, true));
    CHECK(direct_first[0] == hand_first[0] && direct_first[1] != hand_first[1]);
    CHECK(direct_first[2] == hand_first[2]);

    core::Document doc(7, 32, 16, {0, 0});
    const auto scope = allow(doc);
    const Line stamp{Tool::Stamp, 1, 0, {{4, 5, 12345}}};
    const auto blank = frame(doc);
    for (const auto& commands : std::vector<std::vector<Command>>{
             {stamp}, {stamp, Comment{3, 4, "注釈"}}, {stamp, NewLayer{}},
             {stamp, Line{Tool::Brush, 1, 1, {{4, 5}}}}}) {
        Exchange batch(doc, scope);
        CHECK(batch.submit(roundtrip(doc, scope, sequence(scope, commands))) == Status::Ready);
        CHECK(drive(batch, Operation::Advance, Limits::steps) == Status::Ready);
        CHECK(batch.preview());
        const auto r = batch.accept(doc, batch.progress().key);
        CHECK(!r.committed && r.history_limit_exceeded == (commands.size() == 1));
        const auto key = batch.progress().key;
        const auto args = "[\"17\",\"" + std::to_string(key.sequence) + "\"]";
        const auto attempt = batch.dispatch("aiink.accept", format_version, args, &doc);
        CHECK(attempt.status == (commands.size() == 1 ? Status::HistoryLimit : Status::Unsupported));
        CHECK(batch.preview() && frame(doc) == blank && doc.target() == scope.target);
        CHECK(!doc.undo_depth() && !doc.redo_depth());
        CHECK(drive(batch, Operation::Cancel) == Status::Cancelled);
        CHECK(!batch.accept(doc, batch.progress().key).committed);
    }
}


std::string packet(std::string_view items) {
    return R"(["aiink",1,"17","7","0","1",[)" + std::string(items) + "]]";
}

void exchange_validation() {
    core::Document doc(7, 35, 17);
    const auto scope = allow(doc);
    const auto blank = frame(doc);
    const auto good = packet(R"(["aiink.comment",1,1,"文字\"\\\/\u7dda\uD83C\uDF08"])");
    Program output;
    CHECK(deserialize(doc, scope, " \t" + good + "\r\n", output) == Status::Ready);
    const Comment expected{1, 1, "文字\"\\/線🌈"};
    CHECK(std::get<Comment>(output.commands.front()) == expected);
    const auto canonical = roundtrip(doc, scope, output);
    const auto expected_wire = packet(R"(["aiink.comment",1,1,"文字\"\\/線🌈"])");
    CHECK(canonical == expected_wire);
    const auto padded = canonical + std::string(Limits::wire_bytes - canonical.size(), ' ');
    CHECK(deserialize(doc, scope, padded, output) == Status::Ready);
    Exchange empty(doc, scope);
    const auto bad = [&](std::string_view wire, std::optional<Status> reason = {}) {
        const auto s = deserialize(doc, scope, wire, output);
        CHECK(s != Status::Ready && (!reason || *reason == s));
        CHECK(output.commands.size() == 1 && std::get<Comment>(output.commands.front()) == expected);
        CHECK(empty.submit(wire) == s && empty.progress().phase == Phase::Idle);
        CHECK(!empty.preview() && !empty.recording() && empty.progress().key.sequence == 0);
    };
    for (std::size_t i = 0; i < good.size(); ++i) bad(std::string_view(good).substr(0, i));
    bad(good + "null");
    bad(good + std::string(1, '\0'));
    bad(std::string(Limits::wire_bytes + 1, '['), Status::Limit);
    bad(R"(["aiink",2,"17","7","0","1",[]])", Status::UnsupportedVersion);
    bad(R"(["aiink",1,"17","7","1","1",[["aiink.newLayer"]]])", Status::Stale);
    bad(R"(["aiink",1,"17","7","0","2",[["aiink.newLayer"]]])", Status::Stale);
    bad(R"(["aiink",1,"17","8","0","1",[["aiink.newLayer"]]])", Status::Stale);
    bad(R"(["aiink",1,"18","7","0","1",[["aiink.newLayer"]]])", Status::Denied);
    bad(R"(["aiink",1,"17","7","1",[["aiink.newLayer"]]])"); // no revision
    bad(R"(["aiink",1,"17","7","0","1",[["aiink.newLayer"]],"allow"])", Status::Unsupported);
    for (const auto id : {"17", R"("017")", R"("+17")", R"("17 ")",
                          R"("18446744073709551616")", "null"})
        bad(std::string(R"(["aiink",1,)") + id + R"(,"7","0","1",[["aiink.newLayer"]]])");
    const auto invalid_tail = [&](std::string_view command, std::optional<Status> reason = {}) {
        bad(packet(std::string(R"(["aiink.stamps",1,[[3,5,48000]]],)") + std::string(command)), reason);
    };
    for (const auto invalid : {
        R"(["aiink.newLayer",true])", R"(["aiink.opacity",01])", R"(["aiink.opacity",1e2])",
        R"(["aiink.opacity",12.5])", R"(["aiink.opacity",-1])", R"(["aiink.selectLayer",2])",
        R"(["aiink.visibility",1])", R"(["aiink.visibility",false],["aiink.stamps",1,[[3,2,1]]])",
        R"(["aiink.line","brush",1,0,[]])", R"(["aiink.line","brush",1,0,[[0,0]]])",
        R"(["aiink.line","brush",1,0,[[0,0,65536]]])", R"(["aiink.stamps",1,[[1,1,0]]])",
        R"(["aiink.samples","brush",1,1,[["move",1,1,1,2],["end",1]]])",
        R"(["aiink.samples","red",1,0,[["begin",0,4,1,9],["end",0]]])",
        R"(["aiink.samples","red",1,0,[["begin",3,4,1,9],["end",2]]])",
        R"(["aiink.samples","red",1,0,[["begin",1,4,1,9],["cancel",1,1]]])",
        R"(["aiink.samples","red",1,0,[["begin",1,4,1,9],["begin",1,6,6,1],["end",1]]])",
        R"(["aiink.samples","eraser",1,0,[["begin",4294967296,1,1,1],["end",1]]])",
        R"(["aiink.comment",0,0,"\uD800"])", R"(["aiink.comment",0,0,"\uD800\u0041"])",
        R"(["aiink.comment",0,0,"\uDC00"])", R"(["aiink.comment",0,0,"\u0000"])",
        R"(["aiink.comment",0,0,"\u2028"])", R"(["aiink.comment",0,0,"\uX010"])",
        R"(["aiink.comment",0,0,"a\nb"])", R"(["aiink.comment",37,1,"a"])"
    }) invalid_tail(invalid);
    invalid_tail(std::string("[\"aiink.comment\",0,0,\"") + "\xc0\x80" + "\"]");
    invalid_tail(R"(["unknown",1])", Status::Unsupported);
    invalid_tail(R"(["aiink.accept","17","1"])", Status::Unsupported);
    invalid_tail(R"(["aiink.samples","brush",2,1,[["begin",1,4,3,"bridge"],["end",1]]])",
                 Status::Unsupported);
    for (auto name : {"tilt", "rotation", "timestamp", "buttons", "gapPolicy", "rawPressure"}) {
        invalid_tail(std::string(R"(["aiink.samples","brush",2,1,[["begin",1,4,3,1000,{")") +
                     name + R"(":1}],["end",1]]])", Status::Unsupported);
    }
    std::string unchanged = "unchanged";
    CHECK(serialize(doc, scope, sequence(scope, {Line{Tool::Stamp, 1, 1, {{2, 3, 1}}}}),
                    unchanged) == Status::Invalid);
    CHECK(serialize(doc, scope, sequence(scope, {
        Line{Tool::Brush, 1, 0, {{2, 3, 12}}, {{Event::Begin, 3, 2, 3, 12}, {Event::End, 3}}}}),
        unchanged) == Status::Invalid);
    CHECK(unchanged == "unchanged");
    CHECK(deserialize(doc, allow(doc, Access::Draw), good, output) == Status::Denied);
    CHECK(deserialize(doc, allow(doc, Access::Correct), packet(R"(["aiink.newLayer"])"), output)
          == Status::Denied);
    auto small = scope;
    small.region = Bounds{2, 2, 12, 12};
    CHECK(deserialize(doc, small, packet(R"(["aiink.stamps",2,[[3,4,30000]]])"), output)
          == Status::Invalid);
    CHECK(frame(doc) == blank && !doc.undo_depth() && !doc.redo_depth() && doc.target() == scope.target);
    CHECK(empty.submit(canonical) == Status::Ready && drive(empty, Operation::Advance) == Status::Ready);
    CHECK(empty.preview()->comments().front() == expected);
}

void exchange_limits() {
    constexpr auto id = std::numeric_limits<std::uint64_t>::max();
    constexpr auto pointer = std::numeric_limits<std::uint32_t>::max();
    core::Document doc(id, 32768, 32768);
    Scope scope{id, doc.target(), Access::DrawAndCorrect, Bounds{32700, 32700, 32768, 32768}};
    const PenSample p{Event::Move, pointer, 32767, 32767, 65535};
    Line max{Tool::Brush, 1, 0, {}, std::vector<PenSample>(Limits::points, p)};
    max.samples.front().event = Event::Begin;
    max.samples.back() = {Event::End, pointer};
    const Comment note{32767, 32767, std::string(Limits::comment_bytes, '"')};
    auto input = sequence(scope, {max});
    input.commands.insert(input.commands.end(), Limits::text_bytes / Limits::comment_bytes, note);
    input.commands.resize(Limits::commands, Visibility{true});
    const auto wire = roundtrip(doc, scope, input);
    CHECK(wire.size() < Limits::wire_bytes && wire.find(std::to_string(id)) != std::string::npos);
    Exchange batch(doc, scope);
    CHECK(batch.submit(wire) == Status::Ready);
    CHECK(drive(batch, Operation::Advance, Limits::steps) == Status::Ready);
    CHECK(batch.progress().completed_steps == Limits::points + Limits::commands - 1);
    CHECK(batch.preview()->comments().size() == Limits::text_bytes / Limits::comment_bytes);
    CHECK(batch.preview()->compare(32767, 32767, 65535)->ink_alpha == 65535);
    auto excessive = wire;
    excessive.insert(excessive.find(R"(["end")"), R"(["move",1,32767,32767,0],)");
    Program output;
    CHECK(deserialize(doc, scope, excessive, output) == Status::Limit);
    excessive = wire;
    excessive.insert(excessive.size() - 2, R"(,["aiink.newLayer"])");
    CHECK(deserialize(doc, scope, excessive, output) == Status::Limit);
    excessive = wire;
    const auto last_quote = excessive.find(R"("])", excessive.find("aiink.comment"));
    CHECK(last_quote != std::string::npos);
    excessive.insert(last_quote, "X");
    CHECK(deserialize(doc, scope, excessive, output) == Status::Limit);
    auto stamps = sequence(scope, {
        Line{Tool::Stamp, 1, 0, std::vector<Point>(Limits::stamps, {32767, 32767, 100})}});
    CHECK(!roundtrip(doc, scope, stamps).empty());
    std::get<Line>(stamps.commands.front()).points.push_back({32767, 32767});
    refused(doc, scope, stamps);
}


void registered_examples() {
    using Op = Operation;
    const auto defs = operations();
    CHECK(defs.size() == 17 && outcomes().size() == 11);
    const auto formats = sample_formats();
    CHECK(formats.size() == 6 && formats[0].tag == "begin" && formats[0].fields.size() == 4);
    CHECK(formats[0].fields.back().type == "integer|null" && formats[2].fields.size() == 1);
    CHECK(formats[4].fields.back().minimum == 0 && formats[5].fields.back().minimum == 1);
    core::Document doc(7, 32, 16);
    const auto scope = allow(doc);
    for (const auto& def : defs) {
        CHECK(def.version == 1 && !def.id.empty() && !def.purpose_ja.empty() &&
              !def.result.empty() && !def.example.empty());
        CHECK(std::ranges::count(defs, def.id, &Definition::id) == 1);
        for (const auto& field : def.arguments)
            CHECK(!field.name.empty() && !field.type.empty() && !field.unit.empty() &&
                  field.minimum <= field.maximum);
        if (!def.batch_item()) continue;
        Exchange host(doc, scope);
        CHECK(host.dispatch(def.id, format_version, def.example).status == Status::Unsupported);
        const auto wire = packet(def.example);
        CHECK(host.dispatch("aiink.submit", format_version, wire).status == Status::Ready);
        CHECK(host.dispatch("aiink.advance", format_version, R"(["17","1",32])").status == Status::Ready);
        CHECK(host.preview() && roundtrip(doc, scope, *host.recording()) == wire);
    }
    for (const auto& outcome : outcomes()) {
        CHECK(std::ranges::count(outcomes(), outcome.status, &Outcome::status) == 1);
        CHECK(!outcome.id.empty() && !outcome.recovery_ja.empty());
    }
    for (auto name : {"tilt", "rotation", "timestamp", "buttons", "bridgePressureGap"}) {
        const auto support = input_support();
        const auto field = std::ranges::find(support, name, &InputSupport::field);
        CHECK(field != support.end() && !field->accepted && !field->recorded &&
              !field->replayed && !field->affects_pixels);
    }
    const auto call = [&](Exchange& host, Op op, core::Document* grant = nullptr) {
        const auto& def = defs[static_cast<std::size_t>(op)];
        return host.dispatch(def.id, format_version, def.example, grant);
    };
    Exchange paused(doc, scope);
    CHECK(call(paused, Op::Submit).progress.key == Key{17, 1});
    CHECK(call(paused, Op::Advance).progress.completed_steps == 1);
    CHECK(call(paused, Op::Pause).progress.phase == Phase::Paused);
    CHECK(call(paused, Op::Resume).progress.phase == Phase::Running);
    CHECK(call(paused, Op::Cancel).status == Status::Cancelled && !paused.preview());
    CHECK(!doc.undo_depth() && call(paused, Op::Progress).progress.phase == Phase::Cancelled);

    Exchange live(doc, scope);
    CHECK(live.dispatch("aiink.submit", 2, "[]").status == Status::UnsupportedVersion);
    CHECK(live.dispatch("invalid", 1, "[]").status == Status::Unsupported);
    CHECK(call(live, Op::Submit).status == Status::Ready);
    CHECK(call(live, Op::Submit).status == Status::OutOfOrder);
    for (auto invalid : {R"([])", R"(["17"])", R"(["17","1",0])", R"(["17","1",1,2])",
                         R"(["17","1",999999])", R"(["17","1"]null)", R"([17,"1"])"})
        CHECK(live.dispatch("aiink.advance", 1, invalid).status == Status::Invalid);
    CHECK(live.progress().key == Key{17, 1});
    CHECK(live.dispatch("aiink.advance", 1, R"(["17","1",2])").progress.phase == Phase::Complete);
    CHECK(call(live, Op::Replay).progress.key == Key{17, 3});
    CHECK(call(live, Op::Preview).thumbnail->pixels.size() == 32 * 16);
    CHECK(call(live, Op::Accept).status == Status::Denied && !doc.undo_depth());
    core::Document unrelated(7, 32, 16);
    CHECK(call(live, Op::Accept, &unrelated).status == Status::Denied && !unrelated.undo_depth());
    const auto accepted = call(live, Op::Accept, &doc);
    CHECK(accepted.status == Status::Ready && accepted.edit->committed && accepted.progress.applied);
    CHECK(call(live, Op::Accept, &doc).status == Status::OutOfOrder && doc.undo_depth() == 1);
    CHECK(doc.undo(doc.target()).committed && !doc.undo_depth());
}

void scoped_preview() {
    core::Document doc(7, 80, 38);
    tap(doc, 12, 11, 65535);
    CHECK(doc.create_layer(doc.target()) == Verdict::Ready);
    tap(doc, 16, 15, 17222);
    auto scope = allow(doc);
    scope.region = Bounds{10, 10, 30, 20};
    const auto wire = roundtrip(doc, scope, sequence(scope, {
        Line{Tool::Brush, 1, 1, {{20, 15, 32768}}}, Line{Tool::Red, 1, 1, {{24, 15}}},
        Comment{11, 10, "左上"}, Comment{28, 18, "右下"}}));
    Exchange batch(doc, scope);
    CHECK(batch.dispatch("aiink.submit", 1, wire).status == Status::Ready);
    CHECK(batch.dispatch("aiink.advance", 1, R"(["17","1"])").progress.completed_steps == 1);
    CHECK(!batch.dispatch("aiink.preview", 1, "[]").thumbnail);
    CHECK(batch.dispatch("aiink.advance", 1, R"(["17","2",3])").progress.phase == Phase::Complete);
    const auto result = batch.dispatch("aiink.preview", 1, "[5]");
    CHECK(result.status == Status::Ready);
    const auto& image = result.thumbnail.value();
    CHECK(image.width == 5 && image.height == 3 && image.pixels.size() == 15);
    CHECK(same(image.region, *scope.region) && same(image.damage, {11, 10, 29, 19}));
    CHECK(std::ranges::equal(image.comments, batch.preview()->comments()));
    CHECK(!doc.layers().sample_gray(12, 11) && image.pixels[0].original == 65535);
    CHECK(image.pixels[6].original == 65535 - 17222 && image.pixels[7].ink_alpha == 32768);
    CHECK(image.pixels[8].shown == Rgb16{65535, 0, 0});
    const auto original = batch.dispatch("aiink.preview", 1, "[5,false,false,false]");
    CHECK(original.thumbnail->comments.empty());
    for (const auto& p : original.thumbnail->pixels)
        CHECK(p.shown == Rgb16{p.original, p.original, p.original});
    for (auto invalid : {"[0]", "[129]", "[1,1]", "[5,true,true,true,false]", "[]x"})
        CHECK(batch.dispatch("aiink.preview", 1, invalid).status == Status::Invalid);
    CHECK(batch.dispatch("aiink.preview", 1, "[]").thumbnail->pixels.size() == 200);
    CHECK(doc.ink(scope.target, {Event::Begin, 8, {12, 11, 3, true}}).verdict == Verdict::Ready);
    const auto busy = batch.dispatch("aiink.preview", 1, "[]");
    CHECK(busy.status == Status::Busy && !busy.thumbnail && busy.progress.readiness == Verdict::Busy);
    CHECK(doc.ink(scope.target, {Event::End, 8, {}}).committed);
    CHECK(batch.dispatch("aiink.preview", 1, "[]").status == Status::Stale);
    CHECK(!batch.preview());
}


void delayed_controls() {
    core::Document doc(7, 17, 9);
    const auto scope = allow(doc);
    const auto blank = frame(doc);
    Exchange host(doc, scope);
    const auto wire = packet(R"(["aiink.stamps",1,[[1,3,48321],[5,4,50000]]])");
    CHECK(host.submit(wire) == Status::Ready);
    const auto initial = host.progress().key;
    host.preempt();
    CHECK(doc.ink(scope.target, {Event::Begin, 9, {2, 2, 0, true}}).verdict == Verdict::Ready);
    CHECK(host.progress().phase == Phase::Paused && host.progress().stopped_by == Signal::Manual);
    CHECK(host.control(initial, Operation::Advance) == Status::OutOfOrder);
    CHECK(drive(host, Operation::Resume) == Status::Busy);
    CHECK(doc.ink(scope.target, {Event::Cancel, 9, {}}).verdict == Verdict::Ready);
    const auto resume = host.progress().key;
    CHECK(host.control(resume, Operation::Resume) == Status::Ready);
    const auto pause = host.progress().key;
    CHECK(host.control(pause, Operation::Pause) == Status::Ready);
    CHECK(host.control(resume, Operation::Resume) == Status::OutOfOrder);
    CHECK(!host.progress().completed_steps && drive(host, Operation::Resume) == Status::Ready);
    CHECK(host.control(pause, Operation::Pause) == Status::OutOfOrder);
    CHECK(drive(host, Operation::Advance, 2) == Status::Ready && host.preview());
    const auto reviewed = host.progress().key;

    // The whole pen contact fits between two command requests, including
    // its cancellation. The version alone cannot distinguish these states.
    host.preempt();
    CHECK(doc.ink(scope.target, {Event::Begin, 3, {6, 3, 51000, true}}).verdict == Verdict::Ready);
    CHECK(doc.ink(scope.target, {Event::Cancel, 3, {}}).verdict == Verdict::Ready);
    CHECK(doc.target() == scope.target && !host.accept(doc, reviewed).committed);
    CHECK(!host.progress().reviewed && !host.accept(doc, host.progress().key).committed);
    CHECK(host.preview() && host.progress().reviewed);
    CHECK(!host.accept(doc, reviewed).committed && frame(doc) == blank);
    const auto refreshed = host.progress().key;
    CHECK(host.dispatch("aiink.preview", 1, "[8,false]").status == Status::Ready);
    CHECK(!host.progress().reviewed && !host.accept(doc, refreshed).committed);
    CHECK(host.preview() && host.accept(doc, host.progress().key).committed);
    CHECK(doc.undo_depth() == 1 && doc.undo(doc.target()).committed && frame(doc) == blank);
}


void translated_samples() {
    core::Document doc(73, 100, 100);
    const auto scope = allow(doc);
    const auto render = [&](int x, int y, bool gap) {
        const Line stroke{Tool::Brush, 3, 2, {}, {
            {Event::Begin, 7, x - 11, y - 8, 10211}, {Event::Move, 7, x, y, gap ? 0 : 44121},
            {Event::Move, 7, x + 9, y + 11, 32001}, {Event::End, 7}}};
        Line erase = stroke;
        erase.tool = Tool::Eraser;
        erase.samples.back().event = Event::Cancel;
        const Line dry{Tool::Brush, 4, 1, {}, {
            {Event::Begin, 13, x, y, std::nullopt}, {Event::Move, 13, x, y, 0}, {Event::End, 13}}};
        const auto wire = roundtrip(doc, scope, sequence(scope, {stroke, erase, dry, Comment{x,y,"位置"}}));
        Exchange batch(doc, scope);
        CHECK(batch.submit(wire) == Status::Ready);
        while (batch.progress().phase == Phase::Running)
            CHECK(drive(batch, Operation::Advance, x < 64 ? 1 : 5) == Status::Ready);
        const auto* preview = batch.preview();
        CHECK(preview->comments().front() == Comment{x,y,"位置"});
        CHECK(preview->compare(x,y,65535)->ink_alpha == (gap ? 0 : 44121));
        const auto& layer = preview->layers().canvas(preview->layers().selected_id());
        CHECK(layer.tile_count() == (x < 64 ? 1 : y < 64 ? 2 : 4));
        Frame pixels;
        for (int row = -16; row <= 16; ++row) for (int col = -16; col <= 16; ++col)
            pixels.push_back(layer.alpha(x + col, y + row));
        return pixels;
    };
    const auto control = render(24, 24, false);
    CHECK(control == render(64, 24, false));
    CHECK(control == render(64, 64, false));
    CHECK(control != render(64, 24, true));
}


void retouch_accepted_layer() {
    core::Document doc(7, 45, 25);
    const auto scope = allow(doc, Access::Draw);
    const auto blank = frame(doc);
    const auto wire = packet(R"(["aiink.stamps",4,[[6,12,40000],[22,12,35000],[38,12,49000]]])");
    Exchange batch(doc, scope);
    CHECK(batch.submit(wire) == Status::Ready);
    CHECK(drive(batch, Operation::Advance, 3) == Status::Ready && batch.preview());
    CHECK(batch.accept(doc, batch.progress().key).committed);
    const auto first = doc.undo_layer().value();
    CHECK(first != scope.target.layer && doc.select_layer(doc.target(), first) == Verdict::Ready);
    const auto adopted = frame(doc);
    for (auto finish : {Event::Cancel, Event::End}) {
        const auto target = doc.target();
        const auto& layer = doc.layers().canvas(first);
        CHECK(doc.ink(target, {Event::Begin, 5, {6, 12, 65535, true}}, {1, 1, true}).verdict
              == Verdict::Ready);
        CHECK(doc.ink(target, {Event::Move, 5, {22, 12, 0, true}}).verdict == Verdict::Ready);
        CHECK(doc.ink(target, {Event::Move, 5, {38, 12, 65535, true}}).verdict == Verdict::Ready);
        CHECK(!layer.alpha(6, 12) && layer.alpha(22, 12) == 35000 && !layer.alpha(38, 12));
        CHECK(doc.ink(target, {finish, 5, {}}).committed == (finish == Event::End));
        if (finish == Event::Cancel) CHECK(frame(doc) == adopted && doc.target() == target);
    }
    const auto corrected = frame(doc);
    CHECK(corrected != adopted && doc.undo_depth() == 2);
    CHECK(doc.undo(doc.target()).committed && frame(doc) == adopted);
    CHECK(doc.undo(doc.target()).committed && frame(doc) == blank);
    CHECK(doc.redo(doc.target()).committed);
    const auto recreated = doc.undo_layer().value();
    CHECK(recreated != first && doc.target().layer == scope.target.layer);
    CHECK(doc.redo(doc.target()).committed && doc.undo_layer() == recreated);
    CHECK(!doc.layers().canvas(scope.target.layer).tile_count());
    CHECK(doc.select_layer(doc.target(), recreated) == Verdict::Ready);
    CHECK(frame(doc) == corrected && !batch.preview() && !doc.redo_depth());
}

} // namespace
} // namespace slopigment::studio::aiink

int main() {
    using namespace slopigment::studio::aiink;
    eraser_order();
    compare_replay();
    red_display();
    invalid_commands();
    limits();
    interruptions();
    sample_gap_parity();
    controlled_batches();
    blank_handoff_and_revision();
    exchange_validation();
    exchange_limits();
    registered_examples();
    scoped_preview();
    delayed_controls();
    translated_samples();
    retouch_accepted_layer();
}
