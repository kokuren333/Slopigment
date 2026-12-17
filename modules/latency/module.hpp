// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "modules/contract.hpp"
#include "modules/core/module.hpp"
#include "modules/input/module.hpp"
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string_view>
#include <vector>

namespace slopigment::studio::latency {

enum class Trace {
    Contact, Ramp, ShortLines, Cancel, LineDense, LineSparse, CurveDense, CurveSparse, CurveThin
};
enum class Profile { Normal, Light, Firm };

// Both commands own a fresh scratch session. No live document handle or OS events.
struct Replay {
    Trace trace = Trace::Contact;
    Profile profile = Profile::Normal;
};
struct Benchmark {
    Replay input{};
    unsigned repetitions = 20; // 1..100, after one unreported warm-up
};
[[nodiscard]] std::string_view operations_json() noexcept;

// Nominal input groups. Each packet belongs to exactly one group even on rejection.
enum class Phase { Hover, DryDown, Wait, DryUp, Down, First, Move, Gap, Resume, Ignored, Up, Cancel };
struct Step {
    Phase phase;
    input::PointerInput packet; // document px, raw pressure 0..1024 or missing
};
struct Fixture {
    int width, height, ink_layers;
    Brush brush;
    PressureCurve pressure;
    std::vector<Step> steps;
};
[[nodiscard]] Fixture fixture(Replay command);
[[nodiscard]] std::string_view name(Trace trace);
[[nodiscard]] std::string_view name(Profile profile);
[[nodiscard]] std::string_view name(Phase phase);

struct Onset {
    std::size_t down_index, first_index; // zero-based packet positions
    unsigned raw;
    std::uint16_t alpha;
    int core_width_px; // vertical run at peak coverage on the first mark
    bool operator==(const Onset&) const = default;
};
struct Report {
    Target before{}, after{};
    std::size_t packets{}, ignored{}, zero{}, missing{}, marks{}, missed_tips{}, commits{};
    std::size_t tiles{}, undo_depth{}, redo_depth{};
    std::size_t ink_pixels{};
    std::uint64_t alpha_checksum{}; // final selected layer, full rows spanning the trace
    std::optional<std::size_t> first_mismatch; // first unexpected routing, ink or history
    std::vector<Onset> onsets;
    std::vector<int> middle_widths_px; // ShortLines only
    bool operator==(const Report&) const = default;
};

// Read-only, synchronous, after each packet. References expire on return.
using Observer = std::function<void(const Step&, const std::optional<core::Result>&,
                                    const core::Document&)>;
[[nodiscard]] Report replay(Replay command, const Observer& observe = {});

struct Percentiles {
    double p50_us{}, p95_us{}, p99_us{}, max_us{};
};
struct Distribution {
    Phase phase;
    std::size_t samples{}, ignored{}, rejected{}, damaged{}, committed{};
    Percentiles time{};
    double mean_sum_us{}; // sum of this phase's call times per trace, averaged over runs
};
struct Timings {
    std::size_t packets_per_run{};
    std::vector<Distribution> groups;
};
[[nodiscard]] Timings benchmark(Benchmark command);

} // namespace slopigment::studio::latency
