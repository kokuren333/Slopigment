// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "modules/contract.hpp"
#include "pressure.hpp"
#include <array>
#include <compare>
#include <cstdint>
#include <map>
#include <optional>
#include <vector>

namespace slopigment::studio::input {
enum class Source { Pen, Mouse, PromotedMouse, Touch };
enum class Action { Down, Update, Up, Cancel, Disconnect };

// Nonzero counters assigned at acquisition. Increase connection on each
// device selection or reconnect (per source), contact on each Down across
// pointers in that connection, sequence on each packet within that contact.
// Retransmissions retain the original numbers. All zero = legacy input until
// the first numbered Down or Disconnect. Do not wrap counters.
struct PacketStamp {
    std::uint64_t connection{}, contact{}, sequence{};
};

// The adapter supplies document coordinates and classifies every mouse packet.
struct PointerInput {
    Source source{Source::Pen};
    std::uint32_t pointer{};
    Action action{Action::Update};
    int x{}, y{};
    bool in_range{}; // pen proximity, ignored for a mouse
    bool contact{};  // pen tip or primary mouse button
    std::optional<unsigned> pressure{}; // 0..1024, absent if unreported
    bool pressure_expected{}; // known pressure axis even if the first reading is missing
    PacketStamp stamp{}; // Disconnect addresses only source + connection
};

namespace detail {
// Same admission and lifetime rules on the drawing surface and trial sheet.
class Capture {
public:
    // Returns an accepted Down/Update or a normalized Up/Cancel. The caller
    // releases after taking the last point, including on a local abort.
    [[nodiscard]] std::optional<Action> accept(const PointerInput& input,
                                               bool allow_start = true) noexcept;
    [[nodiscard]] bool busy() const noexcept { return owner_.has_value(); }
    [[nodiscard]] std::uint32_t pointer() const noexcept { return owner_->pointer; }
    void release() noexcept { owner_.reset(); }

private:
    struct Owner {
        Source source;
        std::uint32_t pointer;
        PacketStamp stamp;
    };
    struct Stream {
        std::uint64_t connection{}, contact{}, retired{};
        [[nodiscard]] bool new_contact(PacketStamp id) noexcept;
        void disconnect(std::uint64_t removed) noexcept;
    };
    Stream pen_, mouse_;
    std::optional<Owner> owner_;
};
} // namespace detail

enum class InputStatus { Ignored, Accepted, ZeroPressure, MissingPressure, Busy };
struct FilterResult {
    InputStatus status{InputStatus::Ignored};
    std::optional<InkEvent> ink{};
    std::uint64_t completion{}; // nonzero on release, including a dry contact
};

// Feed one ordered stream per surface. Down reserves the pointer even while
// waiting for pressure. After Begin, a zero-pressure Move breaks interpolation
// without ending the contact. Keep earlier segments available for Cancel.
class InputFilter {
public:
    explicit InputFilter(PressureCurve curve = {}) noexcept : curve_(curve) {}
    // Use one entry point per packet. For a reentrant receiver, acknowledge
    // a nonzero completion only after committing or rolling back the contact.
    // Busy leaves the packet unconsumed. Retry it in order after completion.
    [[nodiscard]] FilterResult process_detailed(const PointerInput& input) noexcept;
    [[nodiscard]] bool complete(std::uint64_t completion) noexcept;

    // Convenience for strictly serial receivers. Release is immediate.
    [[nodiscard]] std::optional<InkEvent> process(const PointerInput& input) noexcept {
        return immediate(process_detailed(input));
    }
    [[nodiscard]] std::optional<InkEvent> cancel() noexcept; // surface-wide capture loss
    [[nodiscard]] bool busy() const noexcept { return capture_.busy(); }

private:
    PressureCurve curve_;
    detail::Capture capture_;
    std::uint64_t completion_{};
    bool finishing_{};
    bool expects_pressure_{};
    Sample last_{}; // contact becomes true at Begin

    FilterResult finish(Event event) noexcept;
    std::optional<InkEvent> immediate(FilterResult result) noexcept;
};

// Adapter-local identifiers, never a hardware serial or a pointer ID.
struct TrialDevice {
    std::uint64_t token{};
    std::uint32_t method{};
    auto operator<=>(const TrialDevice&) const = default;
};

enum class TrialStatus {
    Measuring, ShortLine, ZeroOnly, EndpointsOnly, Unreported, Missing, LowRange,
    TooLong, Ready, Fixed, Default, Closed
};

struct TrialDiagnostics {
    Source source{Source::Pen};
    std::uint32_t method{};
    std::uint64_t contacts{}, samples{};
    bool intermediate{};
};

// A snapshot of the same test marks under two mappings. No document canvas.
struct TrialPreview {
    static constexpr int width = 256, height = 128;
    PressureCurve curve;
    Canvas raw{width, height};
    Canvas adjusted{width, height};
};

class TrialSession {
public:
    static constexpr unsigned max_points_per_line = 4096;
    static constexpr int max_travel_per_line = 4096; // sum of |dx| + |dy| across inked segments
    explicit TrialSession(TrialDevice device);

    // Coordinates are local to the trial sheet. Only a device change requested
    // by the host can switch sources. Packet cancellation discards one line.
    void process(TrialDevice from, const PointerInput& input);
    void change_device(TrialDevice device);
    void reset();  // restart measurement, retaining accepted settings
    void cancel(); // close without applying anything

    [[nodiscard]] bool busy() const { return capture_.busy(); }
    [[nodiscard]] unsigned lines() const { return trial_.lines(); }
    [[nodiscard]] TrialStatus status() const { return status_; }
    [[nodiscard]] TrialDiagnostics diagnostics() const { return diagnostics_; }
    // The current mapping is per device and method. The candidate stays
    // separate until acceptance. Preview uses it when present, else current().
    [[nodiscard]] PressureCurve current() const;
    [[nodiscard]] std::optional<PressureCurve> candidate() const;
    [[nodiscard]] TrialPreview preview() const;

    // Manual alternatives also require accept(). None changes a live stroke.
    [[nodiscard]] bool choose_fixed();
    [[nodiscard]] bool choose_default();
    [[nodiscard]] bool accept();

private:
    struct Point {
        int x, y;
        unsigned raw;
    };
    struct Contact {
        int travel{};
        bool missing{}, intermediate{}, maximum{};
    };
    TrialDevice device_;
    std::map<TrialDevice, PressureCurve> settings_;
    PressureTrial trial_;
    std::array<std::vector<Point>, 3> marks_;
    detail::Capture capture_;
    Contact contact_{};
    TrialStatus status_{TrialStatus::Measuring};
    TrialDiagnostics diagnostics_;
    bool has_axis_{};

    void end_line();
    void discard_line();
};
} // namespace slopigment::studio::input
