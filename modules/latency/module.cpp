// SPDX-License-Identifier: Apache-2.0
#include "modules/latency/module.hpp"
#include "modules/integration/module.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <numeric>
#include <stdexcept>

namespace slopigment::studio::latency {
namespace {
using Clock = std::chrono::steady_clock;
using Outcome = std::optional<core::Result>;

struct Sheet {
    integration::Session session;
    desktop::Rect canvas;

    explicit Sheet(const Fixture& f)
        : session(1, f.width, f.height,
                  {.viewport = {f.width + 512, std::max(800, f.height), 96},
                   .brush = f.brush, .pressure = f.pressure}),
          canvas(session.workspace().layout().canvas()) {
        if (canvas.width < f.width || canvas.height < f.height)
            throw std::logic_error("trace does not fit the viewport");
        for (int i = 1; i < f.ink_layers; ++i)
            if (session.create_layer(session.document().target()) != Verdict::Ready)
                throw std::logic_error("could not prepare scratch layers");
    }

    input::PointerInput client(input::PointerInput p) const {
        p.x += canvas.x;
        p.y += canvas.y;
        return p;
    }
};

int core_width(const Canvas& ink, int x, int y) {
    const auto center = ink.alpha(x, y);
    if (!center) return 0;
    int top = y, bottom = y;
    while (ink.alpha(x, top - 1) == center) --top;
    while (ink.alpha(x, bottom + 1) == center) ++bottom;
    return bottom - top + 1;
}

bool marks(Phase p) {
    return p == Phase::Down || p == Phase::First || p == Phase::Move || p == Phase::Resume;
}

bool expected(const Step& step, const Outcome& result, const Sheet& sheet, const Report& r) {
    const auto& doc = sheet.session.document();
    const auto& ui = sheet.session.workspace();
    const auto p = step.phase;
    const bool accepted = p != Phase::Hover && p != Phase::Ignored;
    const bool drawing = p != Phase::Hover && p != Phase::DryUp && p != Phase::Up && p != Phase::Cancel;
    auto target = r.before;
    target.revision += r.commits;
    if (result.has_value() != accepted || doc.drawing() != drawing || ui.drawing() != drawing ||
        doc.target() != target || ui.target() != target || doc.undo_depth() != r.commits ||
        doc.redo_depth() != 0) return false;
    if (!result) return true;
    if (drawing && ui.owner() != step.packet.pointer) return false;
    if (result->verdict != Verdict::Ready || result->committed != (p == Phase::Up)) return false;
    const auto b = result->damage;
    if (b.empty()) return !marks(p) && p != Phase::Cancel;
    if (b.left < 0 || b.top < 0 || b.right > doc.layers().width() || b.bottom > doc.layers().height())
        return false;
    const auto& raw = step.packet;
    return p == Phase::Cancel || (marks(p) && b.left <= raw.x && raw.x < b.right &&
                                  b.top <= raw.y && raw.y < b.bottom);
}

// Zero-based nearest rank for a nonempty group, as in stroke_bench.
constexpr std::size_t rank_index(std::size_t n, std::size_t p) {
    return (n * p - 1) / 100;
}
static_assert(rank_index(100, 50) == 49 && rank_index(100, 95) == 94 && rank_index(100, 99) == 98);
static_assert(rank_index(3, 50) == 1 && rank_index(3, 95) == 2 && rank_index(1, 99) == 0);

Percentiles percentiles(std::vector<double>& us) {
    std::sort(us.begin(), us.end());
    const auto n = us.size();
    return {us[rank_index(n, 50)], us[rank_index(n, 95)], us[rank_index(n, 99)], us.back()};
}
} // namespace

std::string_view operations_json() noexcept {
    return
#include "latency_catalog.inc"
    ;
}

Report replay(Replay command, const Observer& observe) {
    const auto f = fixture(command);
    Sheet sheet(f);
    const auto& doc = sheet.session.document();
    Report r;
    r.before = doc.target();
    const auto& ink = doc.layers().canvas(r.before.layer);
    std::size_t down = 0;
    bool waiting = false;
    int start_x = 0, last_x = 0;
    Bounds band;
    for (const auto& step : f.steps) {
        const auto& raw = step.packet;
        const auto index = r.packets++;
        if (raw.action == input::Action::Down) {
            down = index;
            waiting = true;
        }
        if (raw.contact && step.phase != Phase::Ignored) {
            if (!raw.pressure) ++r.missing;
            else if (!*raw.pressure) ++r.zero;
        }
        const auto result = sheet.session.pointer(sheet.client(raw));
        if (!result) ++r.ignored;
        if (result && result->committed) ++r.commits;
        bool match = expected(step, result, sheet, r);
        if (marks(step.phase)) {
            band.include({0, std::max(0, raw.y - f.brush.radius), f.width,
                          std::min(f.height, raw.y + f.brush.radius + 1)});
            const auto tip = ink.alpha(raw.x, raw.y);
            if (!tip || !result || result->damage.empty()) {
                ++r.missed_tips;
                match = false;
            } else {
                ++r.marks;
                if (waiting) {
                    r.onsets.push_back({down, index, raw.pressure.value(), tip,
                                        core_width(ink, raw.x, raw.y)});
                    start_x = raw.x;
                    waiting = false;
                }
                last_x = raw.x;
            }
        }
        if (command.trace == Trace::ShortLines && step.phase == Phase::Up)
            r.middle_widths_px.push_back(core_width(ink, (start_x + last_x) / 2, raw.y));
        if (!match && !r.first_mismatch) r.first_mismatch = index;
        if (observe) observe(step, result, doc);
    }
    r.after = doc.target();
    r.tiles = ink.tile_count();
    r.undo_depth = doc.undo_depth();
    r.redo_depth = doc.redo_depth();
    // Same rolling alpha checksum as the stroke benchmark. No scan in benchmark().
    for (int y = band.top; y < band.bottom; ++y)
        for (int x = 0; x < f.width; ++x) {
            const auto a = ink.alpha(x, y);
            if (a) ++r.ink_pixels;
            r.alpha_checksum = r.alpha_checksum * 65537u + a;
        }
    return r;
}

Timings benchmark(Benchmark command) {
    if (!command.repetitions || command.repetitions > 100)
        throw std::invalid_argument("repetitions must be in 1..100");
    const auto f = fixture(command.input);
    struct SampleTime {
        Clock::duration elapsed;
        Outcome result;
    };
    struct Bucket {
        Distribution stats{};
        std::vector<double> us;
    };
    std::array<Bucket, static_cast<std::size_t>(Phase::Cancel) + 1> buckets;
    std::vector<SampleTime> samples(f.steps.size());
    for (unsigned run = 0; run <= command.repetitions; ++run) {
        Sheet sheet(f);
        for (std::size_t i = 0; i < f.steps.size(); ++i) {
            const auto packet = sheet.client(f.steps[i].packet);
            const auto begin = Clock::now();
            const auto result = sheet.session.pointer(packet);
            const auto end = Clock::now();
            samples[i] = {end - begin, result};
        }
        // Keep inspection, grouping, sorting and all reporting outside the trace.
        if (!run) continue;
        for (std::size_t i = 0; i < samples.size(); ++i) {
            const auto phase = f.steps[i].phase;
            auto& bucket = buckets.at(static_cast<std::size_t>(phase));
            auto& stats = bucket.stats;
            stats.phase = phase;
            const auto& [elapsed, result] = samples[i];
            bucket.us.push_back(std::chrono::duration<double, std::micro>(elapsed).count());
            if (!result) ++stats.ignored;
            else {
                if (result->verdict != Verdict::Ready) ++stats.rejected;
                if (!result->damage.empty()) ++stats.damaged;
                if (result->committed) ++stats.committed;
            }
        }
    }
    Timings report{f.steps.size(), {}};
    for (auto& bucket : buckets) {
        if (bucket.us.empty()) continue;
        bucket.stats.samples = bucket.us.size();
        bucket.stats.mean_sum_us = std::accumulate(bucket.us.begin(), bucket.us.end(), 0.0)
                                  / command.repetitions;
        bucket.stats.time = percentiles(bucket.us);
        report.groups.push_back(bucket.stats);
    }
    return report;
}
} // namespace slopigment::studio::latency
