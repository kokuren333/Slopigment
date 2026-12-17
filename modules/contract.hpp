// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "layer_model.hpp"
#include "stroke.hpp"
#include <cstdint>

namespace slopigment::studio {
enum class Origin { Human, Assistant, Automation };
enum class Event { Begin, Move, End, Cancel };
struct InkEvent {
    Event event{};
    std::uint32_t pointer{};
    Sample sample{}; // document px, calibrated pressure (0..65535), contact
};
struct Target {
    std::uint64_t document{};
    std::uint64_t revision{};
    LayerId layer{};
    bool operator==(const Target&) const = default;
};
enum class Verdict { Ready, Busy, Stale, Invalid };
[[nodiscard]] constexpr Verdict check_proposal(Target live, Target proposed, bool drawing) {
    if (!live.document || !live.layer || !proposed.document || !proposed.layer)
        return Verdict::Invalid;
    if (live!=proposed) return Verdict::Stale;
    return drawing ? Verdict::Busy : Verdict::Ready;
}
} // namespace slopigment::studio
