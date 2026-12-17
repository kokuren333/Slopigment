// SPDX-License-Identifier: Apache-2.0
#include "modules/latency/module.hpp"
#include "product/uiqa/fixture.hpp"
#include "test_support.hpp"
#ifdef LATENCY_WORKBENCH
#include "product/workbench/module.hpp"
#endif
#include <algorithm>

namespace slopigment::studio::latency {
namespace {
const Canvas& ink(const core::Document& doc) {
    return doc.layers().canvas(doc.target().layer);
}

void same(const Canvas& a, const Canvas& b, Bounds area) {
    CHECK(a.tile_count() == b.tile_count());
    for (int y = area.top; y < area.bottom; ++y)
        for (int x = area.left; x < area.right; ++x)
            CHECK(a.alpha(x, y) == b.alpha(x, y));
}

std::uint16_t alpha(unsigned raw) {
    return static_cast<std::uint16_t>((raw * 65535u + 512u) / 1024u);
}

void check(const Report& r, std::size_t packets, std::size_t marks, std::size_t commits) {
    CHECK(!r.first_mismatch && !r.missed_tips);
    CHECK(r.packets == packets && r.marks == marks && r.commits == commits);
    CHECK(r.after == Target{r.before.document, r.before.revision + commits, r.before.layer});
    CHECK(r.undo_depth == commits && !r.redo_depth);
}

void contact_and_gaps() {
    uiqa::Page control;
    input::InputFilter diagnostic;
    const auto report = replay({Trace::Contact}, [&](const Step& s, const auto& result, const auto& doc) {
        const auto& p = s.packet;
        // The raw filter distinguishes missing and zero. Session reserves a dry
        // contact for both, even before the filter emits its first Begin.
        using input::InputStatus;
        const auto d = diagnostic.process_detailed(p);
        if (s.phase == Phase::Hover || s.phase == Phase::Ignored)
            CHECK(d.status == InputStatus::Ignored && !d.ink);
        else if (p.contact && !p.pressure.value_or(0)) {
            CHECK(d.status == (p.pressure ? InputStatus::ZeroPressure : InputStatus::MissingPressure));
            CHECK(d.ink.has_value() == (s.phase == Phase::Gap));
            if (d.ink) CHECK(d.ink->event == Event::Move && !d.ink->sample.pressure);
        } else {
            CHECK(d.status == InputStatus::Accepted);
            if (s.phase == Phase::First) CHECK(d.ink && d.ink->event == Event::Begin);
            if (s.phase == Phase::Resume) CHECK(d.ink && d.ink->event == Event::Move);
        }
        if (d.completion) CHECK(diagnostic.complete(d.completion));
        CHECK(diagnostic.busy() == doc.drawing());

        // Independent, unstamped control omits hover, retransmission and foreign Cancel.
        if (s.phase != Phase::Hover && s.phase != Phase::Ignored)
            control.point(p.action, p.x, p.pressure);
        else CHECK(!result);
        same(ink(doc), ink(control.doc), uiqa::Page::sheet);
        CHECK(doc.drawing() == control.doc.drawing());
        CHECK(doc.undo_depth() == control.doc.undo_depth());
        if (s.phase == Phase::DryDown || s.phase == Phase::Wait || s.phase == Phase::DryUp)
            CHECK(!ink(doc).tile_count() && !doc.undo_depth());
        if (s.phase == Phase::First) CHECK(ink(doc).alpha(24, 16) == 64);
    });
    check(report, 17, 5, 1);
    CHECK(report.ignored == 4 && report.zero == 3 && report.missing == 3);
    CHECK(report.onsets == std::vector<Onset>{{4, 6, 1, 64, 1}});
    const auto& c = ink(control.doc);
    for (int x : {4, 8, 16, 20, 60, 84, 104, 112, 120}) CHECK(c.alpha(x, 16) == 0);
    CHECK(c.alpha(40, 16) == 32768 && c.alpha(72, 16) == alpha(768) && c.alpha(96, 16) == 65535);
    const Canvas committed = c;
    CHECK(control.session.undo().committed && !ink(control.doc).tile_count());
    CHECK(control.session.redo().committed);
    same(committed, ink(control.doc), uiqa::Page::sheet);
    CHECK(report == replay({Trace::Contact}));
}

void pressure_axis() {
    uiqa::Page page;
    integration::Session fixed(95, page.width, page.height, {.pressure = {.fixed = true}});
    // Fixed pressure is opt-in for an absent axis. Neither an explicit zero
    // nor a missing reading on a known axis authorizes a mark.
    auto down = page.packet(input::Action::Down, 12, std::nullopt);
    const auto up = page.packet(input::Action::Up, 12);
    CHECK(page.session.pointer(down).value().damage.empty());
    CHECK(!page.session.pointer(up).value().committed);
    down.pressure_expected = true;
    CHECK(fixed.pointer(down).value().damage.empty() && !fixed.pointer(up).value().committed);
    down.pressure_expected = false;
    down.pressure = 0;
    CHECK(fixed.pointer(down).value().damage.empty() && !fixed.pointer(up).value().committed);
    down.pressure.reset();
    CHECK(!fixed.pointer(down).value().damage.empty() && fixed.pointer(up).value().committed);
    CHECK(ink(fixed.document()).alpha(12, 16) == 65535 && fixed.document().undo_depth() == 1);
}

void pressure_ramp() {
    std::vector<Sample> points;
    for (int i = 1; i <= 255; ++i) {
        const unsigned pressure = static_cast<unsigned>(i <= 128 ? i : 256 - i) * 8;
        points.push_back({16 + 4 * i, 16, alpha(pressure), true});
    }
    Canvas reference(1056, 48);
    draw_stroke(reference, {1}, points);
    std::size_t count = 0;
    const auto report = replay({Trace::Ramp}, [&](const Step& s, const auto&, const auto& doc) {
        if (s.phase == Phase::Up) {
            same(reference, ink(doc), {0, 0, 1056, 48});
            return;
        }
        const auto& tip = points.at(count++);
        CHECK(ink(doc).alpha(tip.x, tip.y) == tip.pressure);
        CHECK(ink(doc).alpha(tip.x + 2, tip.y) == 0);
    });
    check(report, 256, 255, 1);
    CHECK(count == points.size());
}

void short_widths() {
    for (auto profile : {Profile::Normal, Profile::Light, Profile::Firm}) {
        const auto report = replay({Trace::ShortLines, profile},
            [](const Step& s, const auto&, const auto& doc) {
                if (s.phase != Phase::Up) return;
                const auto& c = ink(doc);
                const int y = s.packet.y;
                CHECK(c.alpha(32, y + 3) > 0 && c.alpha(32, y + 3) < c.alpha(32, y));
                CHECK(!c.alpha(32, y + 4) && !c.alpha(8, y) && !c.alpha(56, y));
            });
        check(report, 130, 60, 20);
        CHECK(report.onsets.size() == 20 && report.zero == 50 && !report.missing);
        CHECK(report.middle_widths_px == std::vector<int>(20, 5));
        for (unsigned i = 0; i < 20; ++i) {
            const auto start = report.onsets[i];
            CHECK(start.first_index - start.down_index == 1 + i % 4);
            CHECK(start.core_width_px == 5 && start.raw == i + 1);
            // At raw 1..20 the two alternate first segments round to 2x and x/2.
            const unsigned scaled = profile == Profile::Light ? 2 * start.raw :
                                    profile == Profile::Firm ? (start.raw + 1) / 2 : start.raw;
            CHECK(start.alpha == alpha(scaled));
        }
    }
}

void cancellation() {
    Canvas saved(256, 96);
    Target target{};
    std::size_t history = 0;
    Bounds painted;
    const auto report = replay({Trace::Cancel}, [&](const Step& s, const auto& result, const auto& doc) {
        CHECK(result);
        if (s.phase == Phase::Up) {
            saved = ink(doc);
            target = doc.target();
            history = doc.history_bytes();
            CHECK(saved.alpha(24, 32) == 16384 && saved.tile_count() == 1 && history);
        } else if (s.phase == Phase::Cancel) {
            CHECK(doc.target() == target && doc.history_bytes() == history);
            CHECK(!doc.pending_bytes() && !doc.saved_tile_count() && !doc.drawing());
            same(saved, ink(doc), {0, 0, 256, 96});
            const auto b = result->damage;
            CHECK(b.left <= painted.left && b.top <= painted.top &&
                  b.right >= painted.right && b.bottom >= painted.bottom);
        } else if (target.document) {
            painted.include(result->damage);
            CHECK(ink(doc).alpha(24, 32) > saved.alpha(24, 32));
            if (s.packet.x == 232) {
                CHECK(doc.saved_tile_count() >= 2 && ink(doc).tile_count() > 1);
                CHECK(ink(doc).alpha(176, 64) == 65535 && !ink(doc).alpha(128, 48));
            }
        }
    });
    check(report, 10, 6, 1);
    CHECK(report.after == target && report.tiles == 1);
}

void interrupted_contacts() {
    enum class Stop { CaptureLost, Disconnect, RangeExit };
    using input::Action;
    for (auto stop : {Stop::CaptureLost, Stop::Disconnect, Stop::RangeExit}) {
        uiqa::Page p;
        p.dot(8);
        p.dot(100);
        CHECK(p.session.undo().committed);
        const auto target = p.doc.target();
        const auto bytes = p.doc.history_bytes();
        const Canvas saved = ink(p.doc);
        auto down = p.packet(Action::Down, 8, 1024);
        down.stamp = {1, 1, 1};
        auto move = p.packet(Action::Update, 90);
        move.stamp = {1, 1, 3};
        CHECK(p.session.pointer(down) && p.session.pointer(move));
        auto up = p.packet(Action::Up, 90);
        up.stamp = {1, 1, 2};
        CHECK(!p.session.pointer(up) && p.doc.drawing() && ink(p.doc).alpha(90, 16));
        std::optional<core::Result> result;
        if (stop == Stop::CaptureLost) result = p.session.capture_lost();
        else if (stop == Stop::Disconnect) {
            auto removed = p.packet(Action::Disconnect, 0, {}, 0);
            removed.stamp = {1, 0, 0};
            result = p.session.pointer(removed);
        } else {
            move.in_range = false;
            move.stamp.sequence = 4;
            result = p.session.pointer(move);
        }
        CHECK(result && !result->committed && !result->damage.empty());
        up.stamp.sequence = 5;
        CHECK(!p.session.pointer(up) && !p.ui.owner() && !p.doc.drawing());
        CHECK(p.doc.target() == target && p.doc.history_bytes() == bytes && !p.doc.pending_bytes());
        CHECK(p.doc.undo_depth() == 1 && p.doc.redo_depth() == 1);
        same(saved, ink(p.doc), p.sheet);
        CHECK(p.session.redo().committed && ink(p.doc).alpha(100, 16) == 32768);
    }
}

Report traversal(Trace trace, int stride, int radius, bool straight) {
    const auto f = fixture({trace});
    CHECK(f.width == 4096 && f.height == 4096 && f.ink_layers == 8 && f.brush.radius == radius);
    const auto n = static_cast<std::size_t>(3840 / stride + 1);
    CHECK(f.steps.size() == n + 1);
    std::vector<Sample> points;
    for (std::size_t i = 0; i < n; ++i) {
        const auto& p = f.steps[i].packet;
        CHECK(p.x == 128 + static_cast<int>(i) * stride);
        CHECK(p.contact && p.pressure && p.stamp.sequence == i + 1);
        CHECK(straight ? p.y == 2048 : p.y >= 1952 && p.y <= 2144);
        points.push_back({p.x, p.y, alpha(*p.pressure), true});
    }
    Canvas reference(4096, 4096);
    if (straight) {
        // Both input densities must reproduce a single segment, including its AA edges.
        const Sample line[]{{128, 2048, 32768, true}, {3968, 2048, 32768, true}};
        draw_stroke(reference, {16, 1}, line);
    } else {
        CHECK(points.front().y == 1952 && points[n / 2].y == 2144);
        CHECK(points.front().pressure == alpha(64) && points[n / 2].pressure == 65535);
        draw_stroke(reference, {radius}, points);
    }
    const auto report = replay({trace}, [&](const Step& s, const auto& result, const auto& doc) {
        CHECK(result);
        const auto& c = ink(doc);
        if (s.phase != Phase::Up) {
            CHECK(c.alpha(s.packet.x, s.packet.y) >= alpha(*s.packet.pressure));
            CHECK(result->damage.right - result->damage.left <= stride + 2 * radius + 1);
            CHECK(!doc.undo_depth());
            return;
        }
        const auto& layers = doc.layers();
        CHECK(layers.layer_count() == 9 && layers.layer_at(0).id == LayerModel::paper_id);
        for (std::size_t i = 1; i < 8; ++i) CHECK(!layers.canvas(layers.layer_at(i).id).tile_count());
        CHECK(doc.target().layer == layers.layer_at(8).id);
        const int band = (straight ? 0 : 96) + radius + 1;
        same(reference, c, {0, 2048 - band, 4096, 2048 + band + 1});
        // Probe every column of each segment, including across tile boundaries.
        for (std::size_t i = 1; i < n; ++i) {
            const auto a = points[i - 1], b = points[i];
            for (int j = 1; j <= stride; ++j) {
                const int y = (a.y * (stride - j) + b.y * j + stride / 2) / stride;
                CHECK(c.alpha(a.x + j, y));
            }
        }
    });
    check(report, n + 1, n, 1);
    return report;
}

void sparse_dense() {
    const auto line = traversal(Trace::LineDense, 1, 16, true);
    const auto sparse = traversal(Trace::LineSparse, 64, 16, true);
    CHECK(line.ink_pixels == 127581 && sparse.ink_pixels == line.ink_pixels);
    CHECK(line.alpha_checksum == sparse.alpha_checksum);
    // Pin the stroke raster as well as comparing the Session and direct Stroke
    // implementations. Review these baselines if the brush kernel changes.
    CHECK(traversal(Trace::CurveDense, 1, 16, false).alpha_checksum == 12745121650210370231ULL);
    CHECK(traversal(Trace::CurveSparse, 12, 16, false).alpha_checksum == 13199211041643892464ULL);
    CHECK(traversal(Trace::CurveThin, 1, 1, false).alpha_checksum == 6044881681153978769ULL);
    const auto dense = fixture({Trace::CurveDense});
    for (auto trace : {Trace::CurveThin, Trace::CurveSparse}) {
        const auto other = fixture({trace});
        for (const auto& step : other.steps) {
            const auto& p = step.packet;
            if (!p.contact) continue;
            const auto& peer = dense.steps.at(static_cast<std::size_t>(p.x - 128)).packet;
            CHECK(p.x == peer.x && p.y == peer.y && p.pressure == peer.pressure);
        }
    }
}

#ifdef LATENCY_WORKBENCH
void workbench_parity() {
    for (auto trace : {Trace::Contact, Trace::Cancel}) {
        const auto f = fixture({trace});
        integration::Session session(23, f.width, f.height);
        workbench::Workspace ui(session);
        CHECK(ui.activate(workbench::Actual).verdict == Verdict::Ready);
        CHECK(ui.command(trace == Trace::Contact ? gui::Size2 : gui::Size8).verdict == Verdict::Ready);
        const auto paper = ui.layout().paper;
        CHECK(paper.width == f.width && paper.height == f.height);
        const auto before = ui.counters();
        const auto report = replay({trace}, [&](const Step& s, const auto& result, const auto& doc) {
            auto p = s.packet;
            p.x += paper.x;
            p.y += paper.y;
            const auto routed = ui.pointer(p);
            CHECK(routed.committed == (result && result->committed));
            CHECK(routed.damage.empty() == (!result || result->damage.empty()));
            same(ink(doc), ink(session.document()), {0, 0, f.width, f.height});
        });
        CHECK(!report.first_mismatch && !ui.captured() && !session.document().drawing());
        const auto after = ui.counters();
        CHECK(before.builds == after.builds && before.measurements == after.measurements);
        CHECK(before.thumbnails == after.thumbnails && before.full_frames == after.full_frames);
        CHECK(ui.command(gui::Undo).committed && !ink(session.document()).tile_count());
    }
}
#endif

void command_errors() {
    CHECK(rejects([] { (void)replay({static_cast<Trace>(99)}); }));
    CHECK(rejects([] { (void)replay({Trace::Contact, static_cast<Profile>(99)}); }));
    for (unsigned n : {0u, 101u}) CHECK(rejects([n] { (void)benchmark({{}, n}); }));
}
} // namespace

void regressions() {
    contact_and_gaps();
    pressure_axis();
    pressure_ramp();
    short_widths();
    cancellation();
    interrupted_contacts();
    sparse_dense();
#ifdef LATENCY_WORKBENCH
    workbench_parity();
#endif
    command_errors();
}
} // namespace slopigment::studio::latency
