// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "modules/contract.hpp"
#include <cstddef>
#include <cstdint>
#include <functional>
#include <iosfwd>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace slopigment::studio::qa {
// Observe the ink even when another layer hides it.
struct Snapshot {
    struct Layer {
        LayerId id;
        bool visible;
        std::uint16_t opacity;
        std::size_t tiles;
        std::vector<std::uint16_t> alpha;
        bool operator==(const Layer&) const = default;
    };
    Target target;
    std::size_t undo;
    std::vector<Layer> layers;
    std::vector<std::uint16_t> gray;
    bool operator==(const Snapshot&) const = default;
};
[[nodiscard]] Snapshot snapshot(const LayerModel& model, Target target, std::size_t undo);

struct Case {
    const char* name;
    void (*run)();
};
void require(bool ok, const char* reason);
void expect(Verdict actual, Verdict expected, const char* operation);
void expect(const Snapshot& actual, const Snapshot& expected);
// Run all independent cases, reporting each outcome even after a failure.
[[nodiscard]] bool run_cases(std::ostream& report, std::span<const Case> cases);
[[nodiscard]] bool run_regressions(std::ostream& report);
[[nodiscard]] bool run_gap_checks(std::ostream& report);
// Exercise the live document through Session, with local synthetic replies.
[[nodiscard]] bool run_session_checks(std::ostream& report);
// Separate probe for overlapping pointer numbers from two host interfaces.
[[nodiscard]] bool run_input_mix_checks(std::ostream& report);

// Stable IDs for deterministic, isolated CPU cases. No production dispatch.
[[nodiscard]] std::span<const Case> codec_cases() noexcept;
// Compare all recorded fields against an independently retained sequence.
// Returns the first differing index, including a missing or extra suffix.
[[nodiscard]] std::optional<std::size_t> first_sample_difference(
    std::span<const Sample> original, std::span<const Sample> replay) noexcept;
// Opt-in process with an external address-space cap. See DESIGN.ja.md.
[[nodiscard]] bool run_memory_checks(std::ostream& report);
// Compare stamped packets at InputFilter and Session without OS input.
[[nodiscard]] bool run_packet_checks(std::ostream& report);
// TSV inventory of missing route evidence, independent of case successes.
void write_acceptance_matrix(std::ostream& report);

#ifdef SLOPIGMENT_QA_ALLOCATIONS
#ifndef SLOPIGMENT_QA_BRIDGE
#error "The allocation probe requires the separately linked studio_bridge"
#endif
// Only the separately linked QA executable provides the allocation meter.
// All measured temporaries must be destroyed before the callback returns.
struct AllocationProbe {
    std::size_t fail_at, byte_limit; // one-based, zero disables the ordinal fault
    std::size_t calls{}, denied{}, live{}, peak{};
    void measure(const std::function<void()>& operation);
};
[[nodiscard]] AllocationProbe check_export_allocations();
#endif

// An optional second driver can check the same prefix synchronously.
// The snapshot is valid only for the duration of the callback.
struct OrderStep {
    char event;
    const Snapshot& expected;
    bool drawing;
    std::size_t redo;
    Verdict gate;
};
using OrderCheck = std::function<void(const OrderStep&)>;

// One synthetic job and a seeded document per call. No clocks or real input.
// D down, L/R/T ink, Z zero, B foreign zero, N foreign cancel, E lift,
// C cancel, K lost capture, F completion, X cancel job, V compare, A accept,
// U undo. Repeated or out-of-order events are intentional.
[[nodiscard]] bool valid_order(std::string_view order) noexcept;
[[nodiscard]] bool replay_order(std::string_view order, std::ostream& report,
                                bool verbose = false, const OrderCheck& check = {});
} // namespace slopigment::studio::qa
