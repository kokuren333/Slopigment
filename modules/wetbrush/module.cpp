// SPDX-License-Identifier: Apache-2.0
#include "modules/wetbrush/module.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <new>
#include <stdexcept>

namespace slopigment::studio::wetbrush {
namespace {
constexpr int full = 65535;
using color::PaintStatus;
using color::Phase;
using color::Pressure;
using color::Rgba16;

bool inside(Sample s, int width, int height) noexcept {
    return s.x >= 0 && s.x < width && s.y >= 0 && s.y < height;
}

bool valid(Rgba16 p) noexcept {
    return p.r <= p.a && p.g <= p.a && p.b <= p.a;
}

double unit(int level) noexcept {
    return static_cast<double>(level) / full;
}

Rgba straight(Rgba16 p) noexcept {
    if (!p.a) return {0, 0, 0, 0};
    const double a = p.a;
    return {p.r / a, p.g / a, p.b / a, unit(p.a)};
}

std::uint16_t rounded(double value) noexcept {
    return static_cast<std::uint16_t>(value + 0.5);
}

Rgba16 premultiply(Rgba p, std::uint16_t alpha) noexcept {
    return {rounded(p.r * alpha), rounded(p.g * alpha), rounded(p.b * alpha), alpha};
}

// The fraction left untouched multiplies over adjacent lengths. Keep the
// reservoir in the pigment API's precision across dabs and packet boundaries.
double fraction(double rate, double length) noexcept {
    if (length == 1 || rate == 0 || rate == 1) return rate;
    return -std::expm1(length * std::log1p(-rate));
}

struct Exchange {
    double fresh{}, pickup{}, area{};
};

Exchange exchange(const SampledDab& input, const Settings& settings, double length) noexcept {
    const double alpha = unit(input.backdrop.a);
    const double take = unit(settings.pickup) * unit(input.dab.sample.pressure) * alpha;
    const double replenish = (1 - take) * unit(settings.refill);
    if (!take) return {fraction(replenish, length), 0, 0};

    // Split total replacement into old, fresh and picked paint. The fresh
    // ratio belongs to the unpicked portion, pickup to the contacted area.
    const double rate = take + replenish;
    const double change = fraction(rate, length);
    const double fresh = change * (replenish / rate);
    const double picked = change * (take / rate);
    const double area = fraction(alpha, length);
    return {fresh ? fresh / ((1 - change) + fresh) : 0, std::min(1.0, picked / area), area};
}

PaintStatus validate_dabs(std::span<const SampledDab> dabs, const brush::Dynamics& dynamics) noexcept {
    std::uint64_t area = 0;
    for (const auto& input : dabs) {
        if (!valid(input.backdrop)) return PaintStatus::Invalid;
        switch (input.dab.pressure) {
        case Pressure::Calibrated:
        case Pressure::Fixed: break;
        case Pressure::Missing:
            if (input.dab.sample.pressure) return PaintStatus::Invalid;
            break;
        default: return PaintStatus::Unsupported;
        }
        const auto diameter = dynamics.map(input.dab.sample).diameter();
        area += static_cast<std::uint64_t>(diameter * diameter);
        if (area > color::DabPainter::max_area) return PaintStatus::Limit;
    }
    return PaintStatus::Ok;
}
} // namespace

Rgba16 sample_backdrop(const color::Surface& layer, const brush::Dynamics& sampling_tip,
                       Sample centre) noexcept {
    const int r = sampling_tip.map(centre).radius;
    if (!r || !inside(centre, layer.width(), layer.height())) return {};
    const int x = centre.x, y = centre.y;
    const auto c = layer.pixel(x, y);
    const auto l = layer.pixel(x - r, y), right = layer.pixel(x + r, y);
    const auto t = layer.pixel(x, y - r), b = layer.pixel(x, y + r);
    auto average = [&](std::uint16_t Rgba16::*channel) {
        const int sum = 4 * (c.*channel) + l.*channel + right.*channel + t.*channel + b.*channel;
        return static_cast<std::uint16_t>((sum + 4) / 8);
    };
    return {average(&Rgba16::r), average(&Rgba16::g), average(&Rgba16::b), average(&Rgba16::a)};
}

Mixer::Mixer(int width, int height) : width_(width), height_(height) {
    if (width < 1 || height < 1 || width > color::Surface::max_side || height > color::Surface::max_side)
        throw std::invalid_argument("wet brush dimensions outside colour surface limits");
}

State Mixer::state() const noexcept {
    return {key_, received_, active_, active_ ? premultiply(load_, rounded(load_.a * full)) : Rgba16{}};
}

void Mixer::reload() noexcept {
    load_ = fresh_;
    remainder_ = 0;
    tap_ = {};
}

void Mixer::close() noexcept {
    active_ = false;
    fresh_ = {0, 0, 0, 0};
    reload();
}

PaintStatus Mixer::validate(Target live, const Command& command, std::size_t capacity) const noexcept {
    using enum PaintStatus;
    const auto& key = command.key;
    const auto target = check_proposal(live, key.target, false);
    if (!key.id || target == Verdict::Invalid) return Invalid;
    if (target == Verdict::Stale) return Stale;
    if (key.origin != Origin::Human && key.origin != Origin::Assistant && key.origin != Origin::Automation)
        return Unsupported;
    switch (command.phase) {
    case Phase::Single:
    case Phase::Begin:
        if (active_) return Busy;
        if (key.id <= key_.id || command.first) return OutOfOrder;
        break;
    case Phase::Append:
    case Phase::Finish:
    case Phase::Cancel:
        if (!active_) return OutOfOrder;
        if (key_ != key) return Busy;
        if (command.first != received_) return OutOfOrder;
        if (command.settings || (command.phase == Phase::Cancel && !command.dabs.empty())) return Invalid;
        break;
    default: return Unsupported;
    }
    if (command.dabs.size() > color::DabPainter::max_dabs || command.dabs.size() > capacity
        || command.dabs.size() > std::numeric_limits<std::uint64_t>::max() - command.first) return Limit;
    return Ok;
}

// Integrate changing paint over one interval into a single source colour.
// No extra geometry or backdrop reads. Bound work even for distant centres.
Rgba16 Mixer::release(const SampledDab& input, std::uint16_t opacity) noexcept {
    constexpr int max_steps = 16;
    const int steps = std::min(max_steps, static_cast<int>(tap_.distance)); // length >= 1 px
    const double part = tap_.distance / steps;
    const auto ratio = exchange(input, settings_, part);
    auto picked = straight(input.backdrop);
    picked.a = 1; // coverage is already in ratio.area
    const double flow = unit(settings_.deposit) * unit(opacity);
    Rgba16 ink{};
    for (int i = 0; i < steps; ++i) {
        load_ = mix(load_, fresh_, ratio.fresh, settings_.mode);
        if (ratio.pickup) {
            // Only the contacted portion sees pigment mixing. Combine the
            // two areas linearly to avoid a dark fringe at low coverage.
            const auto wet = mix(load_, picked, ratio.pickup, settings_.mode);
            load_ = ratio.area == 1 ? wet : mix(load_, wet, ratio.area, MixMode::linear);
        }
        // Feed rounding error forward to avoid bias over long runs. Keep
        // sub-unit and fully opaque deposits independent of previous error.
        const double amount = full * fraction(flow * load_.a, part);
        const bool carry = amount >= 1 && amount < full;
        const double corrected = carry ? amount + remainder_ : amount;
        const auto alpha = rounded(corrected);
        remainder_ = carry ? corrected - alpha : 0;
        const auto source = premultiply(load_, alpha);
        ink = ink.a ? color::source_over(source, ink) : source;
    }
    return ink;
}

std::optional<Deposit> Mixer::transfer(const SampledDab& input) noexcept {
    const auto s = input.dab.sample;
    const auto tip = dynamics_.map(s);
    if (!tip.opacity || !inside(s, width_, height_)) {
        reload();
        return {};
    }
    if (input.reload) reload();
    const auto previous = tap_.peak;
    if (previous.contact && previous.x == s.x && previous.y == s.y) {
        if (s.pressure <= previous.pressure) return {};
        // Re-evaluate from the load before this centre. Extra reports during
        // a pressure ramp must not keep stirring in the same sample.
    } else {
        const double length = previous.contact ? std::hypot(s.x - previous.x, s.y - previous.y) : 1.0;
        tap_ = {load_, remainder_, length};
    }
    tap_.peak = s;
    load_ = tap_.before;
    remainder_ = tap_.remainder;
    auto ink = release(input, tip.opacity);
    if (ink.a <= tap_.coverage) return {};

    // Add only the centre alpha missing from the previous stationary peak,
    // accounting for the painter's source-over of consecutive Single requests.
    const auto prior = tap_.coverage;
    tap_.coverage = ink.a;
    if (prior) {
        const auto remaining = static_cast<std::uint32_t>(full - prior);
        const auto extra = static_cast<std::uint32_t>(ink.a - prior) * full;
        const auto alpha = static_cast<std::uint16_t>((extra + remaining / 2) / remaining);
        ink = premultiply(straight(ink), alpha);
    }
    return Deposit{received_, {ink, tip.radius}, {{s.x, s.y, full, true}, Pressure::Fixed}};
}

Result Mixer::apply(Target live, const Command& command, std::span<Deposit> output) noexcept {
    using enum PaintStatus;
    if (active_ && live != key_.target) {
        close();
        return {Stale};
    }
    if (auto status = validate(live, command, output.size()); status != Ok) return {status};
    if (command.phase == Phase::Cancel) {
        close();
        return {Ok};
    }

    // Check the complete packet before changing the load or writing output.
    auto dynamics = dynamics_;
    const auto settings = command.settings.value_or(Settings{});
    if (!active_) {
        const auto level = [](int n) { return 0 <= n && n <= full; };
        if (!valid(settings.paint) || !level(settings.pickup) || !level(settings.refill)
            || !level(settings.deposit)) return {Invalid};
        if (settings.mode != MixMode::linear && settings.mode != MixMode::pigment) return {Unsupported};
        try {
            dynamics = brush::Dynamics(settings.tip);
        } catch (const std::invalid_argument&) {
            return {Invalid};
        } catch (const std::bad_alloc&) {
            return {NoMemory};
        }
    }
    if (auto status = validate_dabs(command.dabs, dynamics); status != Ok) return {status};
    if (!active_) {
        settings_ = settings;
        dynamics_ = dynamics;
        key_ = command.key;
        received_ = 0;
        active_ = true;
        fresh_ = straight(settings_.paint);
        reload();
    }
    std::size_t written = 0;
    for (const auto& input : command.dabs) {
        if (const auto deposit = transfer(input)) output[written++] = *deposit;
        ++received_;
    }
    if (command.phase == Phase::Single || command.phase == Phase::Finish) close();
    return {Ok, written};
}
} // namespace slopigment::studio::wetbrush
