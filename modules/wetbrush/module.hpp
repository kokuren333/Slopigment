// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "modules/brush/module.hpp"
#include "modules/color/module.hpp"
#include "modules/contract.hpp"
#include "pigment.hpp"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <variant>

namespace slopigment::studio::wetbrush {

struct Settings {
    color::Rgba16 paint{0, 0, 0, 65535};
    brush::Settings tip{};
    int pickup{16384};  // 0..65535, replacement at full pressure on opaque paint per px
    int refill{4096};   // fraction of the remainder replaced by fresh paint per px
    int deposit{49152}; // maximum coverage per px before tip opacity and load alpha
    MixMode mode{MixMode::pigment};
};

// The host supplies a pre-sampled colour from the authorized editable layer.
// One entry per spaced dab. Reload starts a fresh tap at the current centre.
struct SampledDab {
    color::Dab dab{};
    color::Rgba16 backdrop{};
    bool reload{};
};

// Optional five-read footprint for hosts with a colour surface. Only the
// pressure-mapped radius of the sampling tip is used. Outside taps are clear.
[[nodiscard]] color::Rgba16 sample_backdrop(const color::Surface& layer,
                                           const brush::Dynamics& sampling_tip,
                                           Sample centre) noexcept;

struct Command {
    color::StrokeKey key{};
    std::span<const SampledDab> dabs{};
    color::Phase phase{color::Phase::Single};
    std::uint64_t first{}; // includes skipped samples
    std::optional<Settings> settings{}; // Single or Begin only, otherwise inherited
};

struct Deposit {
    std::uint64_t index{}; // input index in this stroke
    color::RoundBrush brush{}; // ink includes the complete centre coverage
    color::Dab dab{};          // explicit full Fixed pressure, no second modulation
};

struct Result {
    color::PaintStatus status{};
    std::size_t written{};
};

struct State {
    color::StrokeKey last{};
    std::uint64_t received{};
    bool active{};
    color::Rgba16 carried{}; // before deposit, zero when inactive
    bool operator==(const State&) const = default;
};

// One serialized mixer for a document extent. The host owns the target,
// backdrop, output storage and any provisional painting. No surface writes.
class Mixer {
public:
    Mixer(int width, int height);

    // Supply the trusted live target separately from the command. Reserve
    // one output slot per input. Only the first written slots are replaced.
    // A changed live target abandons an active mix on the next call.
    [[nodiscard]] Result apply(Target live, const Command& command,
                               std::span<Deposit> output) noexcept;
    [[nodiscard]] State state() const noexcept;

private:
    int width_, height_;
    color::StrokeKey key_{};
    std::uint64_t received_{};
    bool active_{};
    Settings settings_{};
    brush::Dynamics dynamics_{};
    Rgba fresh_{}, load_{};
    double remainder_{};
    struct Tap {
        Rgba before{};
        double remainder{}, distance{};
        Sample peak{};
        std::uint16_t coverage{};
    } tap_{};

    void reload() noexcept;
    void close() noexcept;
    [[nodiscard]] color::Rgba16 release(const SampledDab& input, std::uint16_t opacity) noexcept;
    [[nodiscard]] std::optional<Deposit> transfer(const SampledDab& input) noexcept;
    [[nodiscard]] color::PaintStatus validate(Target live, const Command& command,
                                              std::size_t capacity) const noexcept;
};

// Bindings and UTF-8 JSON for offline hosts. The trusted live target and
// output buffer are provided by the host, never by a remote command.
struct Operation {
    using Binding = std::variant<decltype(&Mixer::apply), decltype(&Mixer::state),
                                 decltype(&sample_backdrop)>;
    std::string_view id;
    Binding invoke;
    unsigned version;
};
[[nodiscard]] std::span<const Operation> operations() noexcept;
[[nodiscard]] std::string_view catalogue() noexcept;

} // namespace slopigment::studio::wetbrush
