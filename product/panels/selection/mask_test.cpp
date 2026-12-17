// SPDX-License-Identifier: Apache-2.0
#include "test.hpp"
#include "product/workbench/detail.hpp"
#include <chrono>
#include <random>

namespace slopigment::studio::dockui::selection::tests {
namespace {
using Pixels = std::vector<std::uint16_t>;

void ink(Sheet& s, Point a, Point b, std::uint16_t pressure) {
    const auto begin = s.session.mapped_ink({Event::Begin, 63, {a.x, a.y, pressure, true}}, {1, 1});
    CHECK(begin.verdict == Verdict::Ready);
    const auto end = s.session.mapped_ink({Event::End, 63, {b.x, b.y, pressure, true}}, {1, 1});
    CHECK(end.committed && end.verdict == Verdict::Ready);
    s.sync();
}

Pixels snapshot(const LayerModel& layers) {
    Pixels pixels;
    for (std::size_t i = 1; i < layers.layer_count(); ++i) {
        const auto& canvas = layers.canvas(layers.layer_at(i).id);
        for (int y = 0; y < layers.height(); ++y)
            for (int x = 0; x < layers.width(); ++x) pixels.push_back(canvas.alpha(x, y));
    }
    return pixels;
}

void ink_boundary() {
    Sheet s(17, 13);
    ink(s, {1, 1}, {13, 9}, 31036);
    CHECK(s.session.create_layer(s.ctx.target) == Verdict::Ready);
    s.sync();
    ink(s, {2, 6}, {15, 6}, 65535);
    ink(s, {9, 3}, {10, 11}, 32768);
    CHECK(s.session.undo().committed);
    s.sync();
    const auto& doc = s.session.document();
    const auto target = doc.target();
    const auto before = snapshot(doc.layers());
    const auto undo = doc.undo_depth(), redo = doc.redo_depth();
    const auto bytes = doc.history_bytes();
    CHECK(undo && redo);
    const auto unchanged = [&] {
        CHECK(doc.target() == target && doc.layers().layer_count() == 3 && !doc.drawing());
        CHECK(doc.undo_depth() == undo && doc.redo_depth() == redo && doc.history_bytes() == bytes);
        CHECK(snapshot(doc.layers()) == before);
    };

    s.click(Action::Lasso);
    const auto loop = box(4, 3, 12, 10);
    s.trace_in_dock(loop);
    const auto mask = s.read();
    CHECK(s.state().selected == 56);
    CHECK(mask[6 * 17 + 7].mask == 65535 && mask[6 * 17 + 12].mask == 0);
    CHECK(mask[6 * 17 + 11].edge && !mask[6 * 17 + 10].edge);
    const auto paper = s.bounds(Action::Stage);
    const auto color = [&](Point p) { return pixel(s.view, mapped(paper, s.page(), p)); };
    const workbench::Palette c;
    CHECK(color({7, 6}) == c.chosen && color({7, 4}) == c.accent);
    CHECK(color({13, 6}) == c.surround && color({13, 4}) == c.dim);
    unchanged();
    s.click(Action::Cancel);
    CHECK(!s.state().undo && s.state().selected == 0);
    unchanged();
    s.trace_in_dock(loop);
    s.click(Action::Apply);
    CHECK(s.read() == mask && s.state().undo == 1);
    unchanged();
    s.click(Action::Clear);
    CHECK(s.state().owner && !s.state().selected && s.state().committed == 56);
    s.click(Action::Apply);
    CHECK(!s.state().selected && s.state().undo == 2);
    s.click(Action::Undo);
    CHECK(s.read() == mask && s.state().redo == 1);
    s.click(Action::Redo);
    CHECK(s.state().selected == 0);
    unchanged();
    CHECK(s.session.redo().committed && doc.undo_depth() == undo + 1);
}

void gutter_masks() {
    // Manually labelled islands on paper with three different marks crossing
    // the gap. Coverage must be a function of the paths alone.
    MaskPixels plain;
    std::set<workbench::Pixel> samples;
    for (int level : {0, 4096, 21845, 65535}) {
        Sheet s(19, 12);
        if (level) ink(s, {0, 5}, {18, 5}, static_cast<std::uint16_t>(level));
        const auto left = box(1, 1, 9, 11), right = box(10, 1, 18, 11);
        const std::array<lasso::Contour, 2> contours{left, right};
        s.click(Action::Replace);
        CHECK(s.run(Action::Stage, Stage{contours}).result.changed);
        s.render();
        samples.insert(pixel(s.view, mapped(s.bounds(Action::Stage), s.page(), {9, 5})));
        auto result = s.read();
        if (plain.empty()) plain = result;
        CHECK(result == plain && s.state().selected == 160);
        Pixels expected;
        std::size_t intersection = 0, combined = 0;
        for (int y = 0; y < 12; ++y) for (int x = 0; x < 19; ++x) {
            const bool wanted = y >= 1 && y < 11 && x >= 1 && x < 18 && x != 9;
            const bool selected = result[expected.size()].mask != 0;
            intersection += wanted && selected;
            combined += wanted || selected;
            expected.push_back(wanted ? 65535 : 0);
        }
        CHECK(intersection == 160 && intersection == combined);
        const lasso::Reference ref{s.page(), expected};
        const auto edge = s.run(Action::Review, lasso::Review{{7, 2, 12, 10}, 32100, 0, ref});
        CHECK(edge.selected == 32 && edge.comparison && edge.comparison->boundary_f1() == 1.0);
        CHECK(edge.comparison->extra == 0 && edge.comparison->missing == 0);
        CHECK(!edge.pixels[0].edge && edge.pixels[1].outline == 32100 && !edge.pixels[2].mask);
        CHECK(!edge.pixels[4].edge && edge.pixels[3].outline == 32100);
        s.click(Action::Apply);
        CHECK(s.read() == plain);
    }
    CHECK(samples.size() >= 3);
}

// Independent point-in-polygon oracle. Cast a ray from the pixel centre to
// the right, counting only strict crossings to resolve centres on an edge.
bool inside(lasso::Contour contour, int x, int y) {
    bool bit = false;
    auto from = contour.back();
    for (auto to : contour) {
        if ((from.y > y) != (to.y > y)) {
            const auto dy = std::int64_t(to.y) - from.y;
            const auto lhs = (2LL * (x - from.x) + 1) * dy;
            const auto rhs = (2LL * (y - from.y) + 1) * (to.x - from.x);
            if (dy > 0 ? lhs < rhs : lhs > rhs) bit = !bit;
        }
        from = to;
    }
    return bit;
}

void check_mask(Sheet& s, const Pixels& wanted) {
    const auto w = s.page().right, h = s.page().bottom;
    const auto result = s.read();
    CHECK(result.size() == wanted.size());
    const auto test = [&](int x, int y) {
        return x >= 0 && x < w && y >= 0 && y < h && wanted[std::size_t(y * w + x)] != 0;
    };
    std::size_t area = 0;
    Bounds bounds{};
    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
        const auto i = std::size_t(y * w + x);
        const bool selected = test(x, y);
        if (selected) {
            ++area;
            bounds.include({x, y, x + 1, y + 1});
        }
        const bool edge = selected && !(test(x + 1, y) && test(x - 1, y) && test(x, y + 1) && test(x, y - 1));
        CHECK(result[i] == lasso::ReviewPixel{wanted[i], static_cast<std::uint16_t>(edge ? 65535 : 0), edge});
    }
    CHECK(s.state().selected == area && same(s.state().bounds, bounds));
}

void area_and_crossings() {
    constexpr int w = 149, h = 83;
    Sheet s(w, h);
    Pixels committed(w * h);
    std::minstd_rand rng(937);
    std::array<Action, 4> modes{Action::Replace, Action::Add, Action::Subtract, Action::Intersect};
    for (int n = 0; n < 56; ++n) {
        const auto mode = modes[std::size_t(n % 4)];
        s.click(mode, n % 3 == 0);
        std::vector<Point> loop;
        for (int i = 0; i < 9; ++i)
            loop.push_back({int(rng() % (w + 36)) - 18, int(rng() % (h + 20)) - 10});
        if (n == 0) loop = {{16, 14}, {134, 70}, {16, 70}, {134, 14}};
        if (n == 4) loop = {{0, 0}, {149, 0}, {149, 83}, {0, 83}};
        Pixels next = committed;
        for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
            const bool in = inside(loop, x, y);
            auto& value = next[std::size_t(y * w + x)];
            if (mode == Action::Replace) value = in ? 65535 : 0;
            if (mode == Action::Add && in) value = 65535;
            if (mode == Action::Subtract && in) value = 0;
            if (mode == Action::Intersect && !in) value = 0;
        }
        const auto prior = s.state();
        CHECK(s.stage(loop).result.changed);
        check_mask(s, next);
        s.render();
        CHECK(s.state().committed == prior.selected && s.state().undo == prior.undo);
        if (n % 7 == 6) {
            s.click(Action::Cancel);
            check_mask(s, committed);
            CHECK(s.state().undo == prior.undo);
            continue;
        }
        s.click(Action::Apply);
        CHECK(s.state().undo == prior.undo + (next != committed));
        if (n % 5 == 0 && next != committed) {
            s.click(Action::Undo);
            check_mask(s, committed);
            s.click(Action::Redo);
            check_mask(s, next);
        }
        committed = std::move(next);
    }
    CHECK(!s.session.document().undo_depth() && !s.session.document().target().revision);
}

void sparse_and_limits() {
    Sheet s(32768, 32768);
    const auto start = box(0, 0, 2, 1), end = box(32765, 32766, 32768, 32768);
    const std::array<lasso::Contour, 2> contours{start, end};
    s.click(Action::Add);
    CHECK(s.run(Action::Stage, Stage{contours}).result.changed && s.state().selected == 8);
    s.render();
    const auto paper = s.bounds(Action::Stage);
    CHECK(pixel(s.view, {paper.x, paper.y}) == workbench::Palette{}.focus);
    CHECK(pixel(s.view, center(paper)) == workbench::Palette{}.dim);
    const auto v = s.workspace.layout().visible;
    const auto overlay = s.edit->overlay(s.ctx, s.tools, v);
    CHECK(overlay.status == lasso::Status::Ok);
    CHECK(std::ranges::any_of(overlay.paint, [&](const auto& d) {
        return d.rgb == workbench::Palette{}.accent &&
               d.bounds.contains(v.x + v.width - 1, v.y + v.height - 1);
    }));
    CHECK(s.run(Action::Review, lasso::Review{s.page()}).result.verdict == Verdict::Invalid);
    CHECK(s.run(Action::Review, lasso::Review{{32760, 32760, 32768, 32768}}).selected == 6);
    s.click(Action::Apply);
    s.click(Action::Subtract);
    CHECK(s.stage(end).result.changed && s.state().selected == 2);
    s.click(Action::Apply);
    s.click(Action::Undo);
    CHECK(s.state().selected == 8 && s.state().redo == 1);
    s.click(Action::Add);
    CHECK(s.stage(start).result.changed);
    s.click(Action::Apply);
    CHECK(s.state().undo == 1 && s.state().redo == 1);
    s.click(Action::Redo);
    CHECK(s.state().selected == 2);
    s.click(Action::Intersect);
    CHECK(s.stage(end).result.changed && !s.state().selected);
    s.click(Action::Cancel);
    CHECK(s.state().selected == 2);
    const auto before = s.state();
    const Box flat{{{1, 1}, {2, 2}, {2, 2}, {3, 3}}};
    CHECK(s.stage(flat).result.verdict == Verdict::Invalid);
    CHECK(s.stage(box(-8, -8, -1, -1)).result.verdict == Verdict::Invalid);
    CHECK(s.stage(box(-lasso::max_coordinate - 1, 1, 2, 4)).result.verdict == Verdict::Invalid);
    CHECK(s.stage(std::vector<Point>(lasso::max_points + 1)).result.verdict == Verdict::Invalid);
    CHECK(s.state().token == before.token && !s.state().owner && s.state().selected == 2);

    Sheet history(8, 8);
    history.click(Action::Replace);
    for (std::size_t i = 0; i < transform::Selection::max_history; ++i) {
        CHECK(history.stage(box(0, 0, 3 + int(i % 2), 4)).result.changed);
        CHECK(history.run(Action::Apply).result.changed);
    }
    CHECK(history.stage(box(1, 1, 4, 5)).result.verdict == Verdict::Invalid);
    CHECK(!history.state().owner && history.state().undo == transform::Selection::max_history);
    history.render();
    CHECK(!history.control(Action::Stage).hit.enabled && !history.control(Action::Clear).hit.enabled);
    CHECK(history.control(Action::Undo).hit.enabled);
    CHECK(history.mouse(input::Action::Down, center(history.workspace.layout().visible)).verdict == Verdict::Invalid);
    CHECK(!history.state().captured);
    CHECK(history.run(Action::Undo).result.changed && history.state().redo == 1);
    CHECK(history.stage(box(1, 1, 4, 5)).result.changed);
    CHECK(history.run(Action::Apply).result.changed && !history.state().redo);
}

void local_changes() {
    constexpr int w = 2048, h = 1536;
    Sheet s(w, h);
    CHECK(s.run(Action::Replace).result.changed);
    CHECK(s.stage(box(0, 0, w, h)).state.selected == w * h);
    CHECK(s.run(Action::Apply).result.changed);
    const auto counters = s.workspace.counters();
    using Clock = std::chrono::steady_clock;
    std::array<long long, 10> samples{};
    for (std::size_t i = 0; i < samples.size(); ++i) {
        const bool add = i % 2;
        CHECK(s.run(add ? Action::Add : Action::Subtract).result.changed);
        const auto start = Clock::now();
        const auto stage = s.stage(box(1020, 764, 1028, 772));
        samples[i] = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - start).count();
        CHECK(stage.result.changed && stage.state.selected == w * h - (add ? 0u : 64u));
        CHECK(same(stage.state.bounds, s.page()));
        CHECK(s.run(Action::Review, lasso::Review{{1019, 763, 1029, 773}}).selected == (add ? 100u : 36u));
        CHECK(s.run(Action::Review, lasso::Review{{w - 2, h - 2, w, h}}).selected == 4);
        CHECK(s.run(Action::Apply).result.changed);
        s.render();
    }
    CHECK(s.workspace.counters().source_pixels == counters.source_pixels);
    CHECK(s.workspace.counters().full_frames == counters.full_frames);
    CHECK(!s.workspace.counters().ink_packets && !s.session.document().undo_depth());
    std::ranges::sort(samples);
    std::cout << "local mask update median " << (samples[4] + samples[5]) / 2 << " us\n";
}
} // namespace

void mask_checks() {
    ink_boundary();
    gutter_masks();
    area_and_crossings();
    sparse_and_limits();
    local_changes();
    std::cout << "mask boundaries, area, history and large paper checked\n";
}
} // namespace slopigment::studio::dockui::selection::tests
